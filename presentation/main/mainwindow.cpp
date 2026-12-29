#include <QApplication>
#include <QMessageBox>
#include <QSysInfo>
#include <QNetworkInterface>
#include <QClipboard>
#include <QDesktopServices>
#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QInputDialog>
#include <QMargins>
#include <QStyle>
#include <QStyleHints>
#include <QTimer>

#include <algorithm>
#include <stdexcept>
#include <utility>

#ifdef Q_OS_WIN
#include <QtCore/qt_windows.h>
#endif

#include "mainwindow.h"

#include "application/applicationlogger.h"
#include "application/applicationconstants.h"
#include "application/commandlineoptions.h"
#include "application/settingsmigrator.h"
#include "presentation/dialogs/devicetrustdialog/devicetrustdialog.h"
#include "infrastructure/logging/applicationlogfile.h"
#include "infrastructure/settings/profilemanager.h"
#include "infrastructure/storage/applicationpaths.h"
#include "infrastructure/update/updatechecker.h"
#include "presentation/dialogs/configurationguidedialog/configurationguidedialog.h"
#include "presentation/dialogs/vpnprofiledialog/vpnprofiledialog.h"
#include "presentation/presentationhelpers.h"
#include "presentation/main/traycontroller.h"
#include "ui_mainwindow.h"

namespace
{
bool appendStyleSheet(const QString &path, QString &styleSheet)
{
    QFile styleFile(path);
    if (!styleFile.open(QIODevice::ReadOnly | QIODevice::Text))
    {
        qWarning().noquote() << "无法加载样式资源：" << path;
        return false;
    }

    styleSheet.append(QString::fromUtf8(styleFile.readAll()));
    styleSheet.append('\n');
    return true;
}
}

MainWindow::MainWindow(
    ApplicationLogger *logger,
    ApplicationLogFile *logFile,
    QWidget *parent
) :
    QMainWindow(parent),
    ui(new Ui::MainWindow),
    applicationLogger(logger),
    applicationLogFile(logFile)
{
    const QStringList arguments = QCoreApplication::arguments();
    const QString overrideConfigPath = CommandLineOptions::value(arguments, "--config-path");
    coordinator = new MainWindowCoordinator(this, overrideConfigPath, this);
    profileService = coordinator->profiles();

    const bool startupLaunch = arguments.contains(ApplicationConstants::AutoStartArgument);
    const bool explicitConnect = arguments.contains("--connect");
    ProfileManager profileStorage;
    if (!profileService->usesOverrideConfiguration())
    {
        profileStorage.migrateStartupOptions(*profileService->settings(), profileService->currentProfileId());
    }
    const auto startup = profileStorage.startupOptions();
    const bool silent = ((startupLaunch && startup.silent) || arguments.contains("--silent"))
        && QSystemTrayIcon::isSystemTrayAvailable();
    const bool requestedStartupProfiles = startupLaunch && startup.enabled && !startup.profileIds.isEmpty()
        && !explicitConnect && overrideConfigPath.isEmpty();

    currentProfileId = profileService->currentProfileId();
    settings = profileService->settings();

    const bool supported = profileService->currentVpnProfile().isSupported();
    const bool freshProfile = supported && !profileService->usesOverrideConfiguration()
        && currentProfileId.isEmpty() && settings->allKeys().isEmpty();
    upgradeSettings(!startupLaunch && !silent);
    if (freshProfile)
    {
        settings->setValue("ZJUConnect/ServerAddress", "");
        settings->remove("ZJUConnect/LoginDomain");
        settings->sync();
    }

    ui->setupUi(this);
#ifdef Q_OS_MACOS
    const QMargins centralMargins = ui->centralWidget->contentsMargins();
    ui->centralWidget->setContentsMargins(centralMargins.left(), 12, centralMargins.right(), centralMargins.bottom());
#endif
    QFont logFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
#ifdef Q_OS_WIN
    logFont.setFamily("Consolas");
#endif
    ui->logPlainTextEdit->setFont(logFont);
    QStyleHints *styleHints = QGuiApplication::styleHints();
    applyColorScheme(styleHints->colorScheme());
    connect(styleHints, &QStyleHints::colorSchemeChanged,
            this, &MainWindow::applyColorScheme);
    systemProxySession = coordinator->systemProxy();
    updateChecker = coordinator->updates();
    connect(updateChecker, &UpdateChecker::versionInfoChanged, this,
            [this](const VersionInfo &) { updateVersionInfo(); });
    connect(updateChecker, &UpdateChecker::checkFailed, this, [this](const QString &reason)
    {
        if (std::exchange(manualUpdateCheck, false))
        {
            QMessageBox::warning(this, "检查更新", reason);
        }
    });
    connect(updateChecker, &UpdateChecker::checkSucceeded, this,
            [this](const QString &latestVersion)
            {
                const bool manual = std::exchange(manualUpdateCheck, false);
                const QString currentVersion = QApplication::applicationVersion();
                if (!UpdateChecker::isNewerVersion(currentVersion, latestVersion))
                {
                    if (manual)
                    {
                        QMessageBox::information(this, "检查更新",
                            "当前版本 " + currentVersion + "\n最新发布 " + latestVersion);
                    }
                    return;
                }
                if (!manual && !isVisible())
                {
                    showNotification(ApplicationConstants::ApplicationName, "发现新版本 " + latestVersion);
                    return;
                }

                QMessageBox messageBox(this);
                messageBox.setWindowTitle("检查更新");
                messageBox.setTextFormat(Qt::PlainText);
                messageBox.setText("发现新版本 " + latestVersion);
                messageBox.setInformativeText("当前版本 " + currentVersion);
                auto *openRelease = messageBox.addButton("查看发布", QMessageBox::AcceptRole);
                messageBox.addButton("稍后", QMessageBox::RejectRole);
                messageBox.exec();
                if (messageBox.clickedButton() == openRelease)
                {
                    QDesktopServices::openUrl(QUrl(ApplicationConstants::LatestReleaseUrl));
                }
            });
    setupActivityLog();
    connect(systemProxySession, &SystemProxySession::busyChanged, this,
            &MainWindow::resetConnectionUi);
    connect(systemProxySession, &SystemProxySession::enabledChanged, this,
            &MainWindow::resetConnectionUi);
    setupTrayIcon();
    setupWorkspace();
    refreshProfiles();

    setWindowIcon(QIcon(QPixmap(":/resource/icon.png").scaled(
        512, 512, Qt::KeepAspectRatio, Qt::SmoothTransformation
    )));

    ui->applicationNameLabel->setText(QApplication::applicationDisplayName());

    updateVersionInfo();

    connect(ui->startupSettingsAction, &QAction::triggered, this, &MainWindow::showStartupSettings);

    connect(ui->openLogPushButton, &QPushButton::clicked,
            [this]()
            {
                const QString logFilePath = applicationLogFile->filePath();
                QFileInfo logFileInfo(logFilePath);

                if (logFileInfo.exists())
                {
                    QDesktopServices::openUrl(QUrl::fromLocalFile(logFilePath));
                }
                else
                {
                    QMessageBox::warning(this, "日志文件", "日志文件创建失败。");
                }
            });

    // 帮助-检查更新
    connect(ui->checkUpdateAction, &QAction::triggered, this, [this]()
    {
        manualUpdateCheck = true;
        updateChecker->check();
    });

    // 帮助-项目主页
    connect(ui->projectAction, &QAction::triggered,
            []()
            {
                QDesktopServices::openUrl(QUrl(ApplicationConstants::ProjectUrl));
            });

    // 帮助-关于本软件
    connect(ui->aboutAction, &QAction::triggered,
            [&]()
            {
                PresentationHelpers::showAboutDialog(this);
            });

    if (requestedStartupProfiles)
    {
        QTimer::singleShot(0, this, [this, ids = startup.profileIds]() { startStartupProfiles(ids); });
    }
    else if (explicitConnect && !freshProfile && supported && !profileService->recoveredUnsupportedProfile())
    {
        QTimer::singleShot(0, ui->pushButton1, &QPushButton::click);
    }

    if (supported && settings->value("Common/CheckUpdateAfterStart", true).toBool())
    {
        updateChecker->check();
    }
    else
    {
        updateChecker->markDisabled();
    }

    if (!silent)
    {
        show();
    }
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (quitting)
    {
        event->accept();
        return;
    }
    event->ignore();
    hide();
    showNotification(ApplicationConstants::ApplicationName, "程序已隐藏到系统托盘，单击图标可恢复窗口。", QSystemTrayIcon::MessageIcon::Information);
}

void MainWindow::changeEvent(QEvent *event)
{
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange)
    {
        const auto *stateChangeEvent = static_cast<QWindowStateChangeEvent *>(event);
        if (isMinimized() && !(stateChangeEvent->oldState() & Qt::WindowMinimized))
        {
            hide();
            showNotification(ApplicationConstants::ApplicationName, "程序已最小化到系统托盘，单击图标可恢复窗口。", QSystemTrayIcon::MessageIcon::Information);
        }
    }
}

void MainWindow::applyColorScheme(Qt::ColorScheme scheme)
{
    const QString themePath = scheme == Qt::ColorScheme::Dark
        ? QStringLiteral(":/resource/mainwindow-dark.qss")
        : QStringLiteral(":/resource/mainwindow-light.qss");

    QString styleSheet;
    if (!appendStyleSheet(QStringLiteral(":/resource/mainwindow.qss"), styleSheet)
        || !appendStyleSheet(themePath, styleSheet))
    {
        return;
    }

    setStyleSheet(styleSheet);
    updateWorkspaceIcons();
}

void MainWindow::setupTrayIcon()
{
    trayController = new TrayController(this);
    trayIcon = trayController->icon();
    connect(trayController, &TrayController::showWindowRequested, this, &MainWindow::restoreFromTray);
    connect(trayController, &TrayController::openPortalRequested, this, [this](const QString &path, bool login)
    {
        auto *runtime = coordinator->connectionFor(path);
        if (quitting || !runtime) return;
        if (login && !runtime->auth->ssoStatus().isEmpty()) runtime->auth->showSsoLogin();
        else if (!login && runtime->session->state() == ConnectionState::Running) runtime->auth->openResourcePage();
    });
    connect(trayController, &TrayController::connectionRequested, this, [this](const QString &path, bool start)
    {
        if (quitting) return;
        auto *runtime = coordinator->connectionFor(path);
        if (!start)
        {
            if (runtime && runtime->session->isActive()) runtime->session->stop();
            return;
        }
        if (runtime && runtime->session->isActive()) return;
        if (QApplication::activeModalWidget()) { restoreFromTray(); return; }
        for (const auto &profile : profileEntries)
        {
            if (profile.settingsPath == path)
            {
                const QString id = profile.id;
                if (path == settings->fileName() || switchProfile(id))
                {
                    resetFilters();
                    startSelectedProfile();
                }
                return;
            }
        }
    });
    connect(trayController, &TrayController::showProfileRequested, this, [this](const QString &path)
    {
        if (quitting) return;
        if (QApplication::activeModalWidget()) { restoreFromTray(); return; }
        for (const auto &profile : profileEntries)
        {
            if (profile.settingsPath == path)
            {
                const QString id = profile.id;
                if (path == settings->fileName() || switchProfile(id))
                {
                    resetFilters();
                    restoreFromTray();
                    updateTray();
                }
                return;
            }
        }
    });
    connect(trayController, &TrayController::disconnectAllRequested, coordinator, &MainWindowCoordinator::stopConnections);
    const auto showTask = [this](auto task) {
        return [this, task]() {
            restoreFromTray();
            if (!quitting && !QApplication::activeModalWidget()) (this->*task)();
        };
    };
    connect(trayController, &TrayController::newProfileRequested, this, showTask(&MainWindow::createProfile));
    connect(trayController, &TrayController::importRequested, this, showTask(&MainWindow::importConfiguration));
    connect(trayController, &TrayController::exportRequested, this, showTask(&MainWindow::exportConfiguration));
    connect(trayController, &TrayController::startupSettingsRequested, this, showTask(&MainWindow::showStartupSettings));
    connect(trayController, &TrayController::openLogRequested, ui->openLogPushButton, &QPushButton::click);
    connect(trayController, &TrayController::releaseProxyRequested, systemProxySession, &SystemProxySession::disable);
    connect(trayController, &TrayController::quitRequested, this, &MainWindow::gracefullyQuit);
}

void MainWindow::updateTray()
{
    QList<TrayConnection> connections;
    for (const auto &profile : profileEntries)
    {
        TrayConnection item;
        item.profile = profile;
        const auto *runtime = coordinator->connectionFor(profile.settingsPath);
        if (runtime)
        {
            item.state = runtime->session->state();
            item.ready = runtime->session->isHttpProxyReady();
            item.waitingForLogin = !runtime->auth->ssoStatus().isEmpty();
            item.ownsSystemProxy = systemProxySession->isOwnedBy(profile.settingsPath) && systemProxySession->isEnabled();
        }
        if (runtime && runtime->session->isActive())
        {
            item.routing = runtime->routing;
            item.profile.socksPort = runtime->socksPort;
            item.profile.httpPort = runtime->httpPort;
        }
        else
        {
            QSettings stored(profile.settingsPath, QSettings::IniFormat);
            item.routing = preferredIntranetRouting(stored);
        }
        connections.append(item);
    }
    trayController->updateConnections(connections, settings->fileName(), quitting,
                                     systemProxySession->isEnabled(), systemProxySession->isBusy());
}

void MainWindow::restoreFromTray()
{
    if (quitting)
    {
        return;
    }
    if (isMinimized())
    {
        setWindowState(windowState() & ~Qt::WindowMinimized);
    }
    show();

    QWidget *target = QApplication::activeModalWidget();
    if (!target)
    {
        target = this;
    }
    target->raise();
#ifdef Q_OS_WIN
    const HWND handle = reinterpret_cast<HWND>(target->winId());
    if (!SetForegroundWindow(handle) && !(GetWindowLongPtrW(handle, GWL_EXSTYLE) & WS_EX_TOPMOST))
    {
        // Show the window above other applications even if Windows withholds focus.
        constexpr UINT flags = SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE;
        if (SetWindowPos(handle, HWND_TOPMOST, 0, 0, 0, 0, flags))
        {
            SetWindowPos(handle, HWND_NOTOPMOST, 0, 0, 0, 0, flags);
        }
    }
#else
    target->activateWindow();
#endif
}

void MainWindow::refreshProfiles()
{
    profileEntries = profileService->vpnProfiles();
    refreshProfileList();
}

bool MainWindow::switchProfile(const QString &profileId)
{
    if (!profileService->usesOverrideConfiguration()
        && profileId == currentProfileId)
    {
        return true;
    }

    if (settingWindow != nullptr)
    {
        settingWindow->close();
    }

    if (!profileService->switchTo(profileId))
    {
        refreshProfiles();
        return false;
    }
    settings = profileService->settings();
    currentProfileId = profileService->currentProfileId();

    upgradeSettings();
    updateVersionInfo();
    refreshProfiles();

    qInfo().noquote() << "已切换到配置「" + profileService->currentVpnProfile().name.simplified() + "」。";
    return true;
}

void MainWindow::createProfile()
{
    VpnProfileDialog dialog(this, profileEntries);
    if (dialog.exec() != QDialog::Accepted)
    {
        return;
    }
    if (settingWindow)
    {
        settingWindow->close();
    }
    if (!profileService->createAndSwitch(dialog.profile(), dialog.setup()))
    {
        QMessageBox::critical(this, "创建失败", "无法保存新配置。");
        return;
    }
    settings = profileService->settings();
    currentProfileId = profileService->currentProfileId();
    ui->profileSearch->clear();
    ui->protocolFilter->setCurrentIndex(0);
    refreshProfiles();
    qInfo().noquote() << "已创建配置「" + profileService->currentVpnProfile().name + "」。";
}

void MainWindow::openConfigurationGuide()
{
    if (!profileService->currentVpnProfile().isSupported())
    {
        return;
    }
    if (selectedConnectionIsActive())
    {
        QMessageBox::warning(
            this,
            "无法修改配置",
            "请先断开 VPN 连接，再使用配置引导。"
        );
        return;
    }

    if (settingWindow != nullptr)
    {
        settingWindow->close();
    }

    const QString oldServerAddress =
        settings->value("ZJUConnect/ServerAddress").toString();
    const int oldServerPort =
        settings->value("ZJUConnect/ServerPort").toInt();
    const QString oldProtocol =
        settings->value("ZJUConnect/Protocol").toString();
    const QString oldAuthType =
        settings->value("ZJUConnect/AuthType").toString();
    const QString oldEasyConnectAuthType =
        settings->value("ZJUConnect/EasyConnectAuthType").toString();
    const QString oldLoginDomain =
        settings->value("ZJUConnect/LoginDomain").toString();
    const QString oldLoginUrl =
        settings->value("ZJUConnect/LoginURL").toString();

    ConfigurationGuideDialog guide(this, settings);
    if (guide.exec() != QDialog::Accepted)
    {
        return;
    }
    guide.applyTo(*settings);

    const bool authenticationSettingsChanged =
        oldServerAddress != settings->value("ZJUConnect/ServerAddress").toString()
        || oldServerPort != settings->value("ZJUConnect/ServerPort").toInt()
        || oldProtocol != settings->value("ZJUConnect/Protocol").toString()
        || oldAuthType != settings->value("ZJUConnect/AuthType").toString()
        || oldEasyConnectAuthType
            != settings->value("ZJUConnect/EasyConnectAuthType").toString()
        || oldLoginDomain != settings->value("ZJUConnect/LoginDomain").toString()
        || oldLoginUrl != settings->value("ZJUConnect/LoginURL").toString();
    if (authenticationSettingsChanged)
    {
        ApplicationPaths::clearClientData(currentProfileId);
    }

    refreshProfiles();
    qInfo().noquote() << "已通过配置引导更新当前配置";
}

void MainWindow::renameCurrentProfile()
{
    if (selectedConnectionIsActive())
    {
        return;
    }
    bool accepted = false;
    const QString settingsPath = settings->fileName();
    const QString oldName = profileService->currentVpnProfile().name;
    const QString name = QInputDialog::getText(this, "重命名配置", "配置名称", QLineEdit::Normal, oldName, &accepted).trimmed();
    if (!accepted || name == oldName || settings->fileName() != settingsPath || selectedConnectionIsActive())
    {
        return;
    }
    for (const auto &profile : std::as_const(profileEntries))
    {
        if (profile.settingsPath != settingsPath && name.compare(profile.name, Qt::CaseInsensitive) == 0)
        {
            QMessageBox::warning(this, "重命名失败", "此名称已被使用，请换一个线路名称。");
            return;
        }
    }
    if (name.size() > 60 || !profileService->renameDisplayName(name))
    {
        QMessageBox::warning(this, "重命名失败", "请输入 1 到 60 个字符的配置名称。");
        return;
    }
    refreshProfiles();
    if (!ui->profileList->currentItem()) resetFilters();
}

void MainWindow::deleteCurrentProfile()
{
    if (selectedConnectionIsActive())
    {
        QMessageBox::information(this, "配置正在使用", "请先断开此配置的连接。");
        return;
    }
    if (currentProfileId.isEmpty())
    {
        QMessageBox::warning(this, "删除失败", "默认配置不可删除。");
        return;
    }

    QMessageBox messageBox(this);
    const QString removedProfileId = currentProfileId;
    const QString removedSettingsPath = settings->fileName();
    messageBox.setWindowTitle("删除配置");
    messageBox.setTextFormat(Qt::PlainText);
    messageBox.setText("确认删除配置「" + profileService->currentVpnProfile().name + "」吗？");
    messageBox.addButton(QMessageBox::Yes)->setText("删除此线路");
    messageBox.addButton(QMessageBox::No)->setText("取消");
    messageBox.setDefaultButton(QMessageBox::No);
    if (messageBox.exec() != QMessageBox::Yes || settings->fileName() != removedSettingsPath || selectedConnectionIsActive())
    {
        return;
    }

    coordinator->forgetConnection(removedSettingsPath);
    if (settingWindow != nullptr)
    {
        settingWindow->close();
    }
    if (!profileService->removeCurrentAndSwitchToDefault())
    {
        QMessageBox::warning(this, "删除失败", "无法删除该配置文件。");
        return;
    }

    currentProfileId = profileService->currentProfileId();
    settings = profileService->settings();
    upgradeSettings();
    updateVersionInfo();
    refreshProfiles();
    qInfo().noquote() << "已删除配置：" + removedProfileId;
}

void MainWindow::clearLoginCache()
{
    const auto profile = profileService->currentVpnProfile();
    if (profile.protocolId != "atrust" || selectedConnectionIsActive())
    {
        return;
    }
    const auto answer = QMessageBox::question(this, "清理登录缓存",
        "清理「" + profile.name + "」的登录缓存后，下次连接需重新登录。",
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes || settings->fileName() != profile.settingsPath || selectedConnectionIsActive())
    {
        return;
    }
    if (!ApplicationPaths::clearClientData(profile.id))
    {
        QMessageBox::warning(this, "清理登录缓存", "无法删除此配置的登录缓存文件。");
        return;
    }
    qInfo().noquote() << "已清理「" + profile.name + "」的登录缓存";
}

void MainWindow::showDeviceManager()
{
    const auto profile = profileService->currentVpnProfile();
    if (profile.protocolId != "atrust" || profile.server.isEmpty() || quitting)
    {
        return;
    }
    DeviceTrustDialog dialog(profile, this);
    dialog.exec();
}

void MainWindow::upgradeSettings(bool interactive)
{
    if (!profileService->currentVpnProfile().isSupported())
    {
        return;
    }
    const SettingsMigrationAction action = SettingsMigrator::prepare(*settings);
    if (interactive && action == SettingsMigrationAction::RecommendReset)
    {
        QMessageBox msgBox;
        msgBox.setText("存在配置更新");
        msgBox.setInformativeText("建议恢复默认设置，以使用优化的配置。\n\n是否恢复默认设置？");
        msgBox.setStandardButtons(QMessageBox::Ok | QMessageBox::Cancel);
        msgBox.setDefaultButton(QMessageBox::Cancel);

        const bool reset = msgBox.exec() == QMessageBox::Ok;
        SettingsMigrator::finish(*settings, reset);
        if (reset)
        {
            QMessageBox::information(this, "完成", "已恢复默认设置。");
        }
        return;
    }
    SettingsMigrator::finish(*settings, false);
}

void MainWindow::updateVersionInfo()
{
    const VersionInfo &versionInfo = updateChecker->versionInfo();
    ui->versionLabel->setText("深信服 VPN   /   " + versionInfo.uiVersion);
    ui->versionLabel->setToolTip("当前版本 " + versionInfo.uiVersion + "\n最新发布 " + versionInfo.uiLatest);
    if (ui->profileList->currentItem()) updateProfileSummary();
}

void MainWindow::showNotification(const QString &title, const QString &content, QSystemTrayIcon::MessageIcon icon)
{
    trayIcon->showMessage(title, content, icon, 10000);
}

void MainWindow::cleanUpWhenQuit()
{
    // 保存配置
    if (profileService->currentVpnProfile().isSupported()
        && settings->value("Common/ConfigVersion", 0).toInt() <=
        ApplicationConstants::ConfigVersion)
    {
        settings->setValue(
            "Common/ConfigVersion",
            ApplicationConstants::ConfigVersion
        );
    }
    settings->sync();

    // 清除系统代理
    coordinator->prepareForShutdown();
}

void MainWindow::gracefullyQuit()
{
    quitting = true;
    updateTray();
    coordinator->stopConnections();
    if (!coordinator->hasActiveConnections())
    {
        qApp->quit();
    }
}

MainWindow::~MainWindow()
{
    delete coordinator;
    coordinator = nullptr;

    QObject::disconnect(applicationLogger, nullptr, this, nullptr);
    delete ui;
    ui = nullptr;
}
