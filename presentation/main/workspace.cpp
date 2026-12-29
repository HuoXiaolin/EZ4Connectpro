#include "mainwindow.h"

#include <QFile>
#include <QApplication>
#include <QClipboard>
#include <QPainter>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QStyle>
#include <QTimer>
#include <QToolTip>

#include "infrastructure/storage/applicationpaths.h"
#include "presentation/coordinators/authdialogcoordinator.h"
#include "presentation/coordinators/connectionuicontroller.h"
#include "presentation/main/traycontroller.h"
#include "ui_mainwindow.h"

namespace
{
enum ProfileRole { Id = Qt::UserRole, Path, Name, Detail, State, Status };

class LineDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const auto rect = option.rect.adjusted(1, 1, -1, -1);
        const bool selected = option.state & QStyle::State_Selected;
        const auto ink = option.palette.color(QPalette::Text);
        const bool dark = ink.lightness() > 128;
        const QColor muted(dark ? "#acb4bf" : "#606874");
        const QColor accent(dark ? "#8dbbff" : "#1d5fbf");
        if (selected || option.state & QStyle::State_MouseOver)
        {
            p->setPen(option.state & QStyle::State_HasFocus ? QPen(accent) : QPen(Qt::NoPen));
            p->setBrush(selected ? option.palette.color(QPalette::Highlight)
                                 : QColor(ink.red(), ink.green(), ink.blue(), 13));
            p->drawRoundedRect(rect, 7, 7);
        }
        const auto state = static_cast<ConnectionState>(index.data(State).toInt());
        QColor color = muted;
        if (index.data(Status) == "已连接") color = QColor(dark ? "#68dbab" : "#117350");
        else if (state == ConnectionState::Failed || state == ConnectionState::Interrupted)
            color = QColor(dark ? "#ffa6a6" : "#b13434");
        else if (state != ConnectionState::Disconnected) color = QColor(dark ? "#f4c361" : "#96600b");
        auto font = option.font;
        font.setPixelSize(12);
        p->setFont(font);
        const QRect body = rect.adjusted(12, 6, -11, -6);
        const QString status = index.data(Status).toString();
        const int labelWidth = p->fontMetrics().horizontalAdvance(status);
        p->setPen(color);
        p->drawText(body, Qt::AlignRight | Qt::AlignTop, status);
        p->setPen(muted);
        p->drawText(body, Qt::AlignLeft | Qt::AlignBottom,
                    p->fontMetrics().elidedText(index.data(Detail).toString(), Qt::ElideRight, body.width()));
        font.setPixelSize(14);
        font.setWeight(selected ? QFont::DemiBold : QFont::Normal);
        p->setFont(font);
        p->setPen(selected ? accent : ink);
        p->drawText(body.adjusted(0, -2, 0, 0), Qt::AlignLeft | Qt::AlignTop,
                    p->fontMetrics().elidedText(index.data(Name).toString(), Qt::ElideRight, body.width() - labelWidth - 8));
        p->restore();
    }
};

QString endpointText(const VpnProfile &profile)
{
    if (profile.server.isEmpty())
    {
        return "尚未填写网关";
    }
    const QString host = profile.server.contains(':') && !profile.server.startsWith('[')
        ? '[' + profile.server + ']' : profile.server;
    return host + ':' + QString::number(profile.port);
}

void refreshProperty(QWidget *widget, const char *name, const QVariant &value)
{
    if (widget->property(name) != value)
    {
        widget->setProperty(name, value);
        widget->style()->unpolish(widget);
        widget->style()->polish(widget);
        widget->update();
    }
}
}

void MainWindow::setupWorkspace()
{
    ui->profileList->setItemDelegate(new LineDelegate(ui->profileList));
    ui->profileList->setMouseTracking(true);
    ui->profileList->setFocusPolicy(Qt::StrongFocus);
    ui->profileSearch->setToolTip("搜索线路、协议或网关 (Ctrl+F)，按回车选中首个结果");
    ui->newProfilePushButton->setShortcut(QKeySequence::New);
    ui->newProfilePushButton->setToolTip("新建连接线路 (Ctrl+N)");
    ui->guidePushButton->setToolTip("分步修改当前线路的网关与认证方式");
    ui->profileNameLabel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    ui->endpointLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    ui->protocolFilter->addItem("全部协议", QString{});
    const auto &protocols = vpnProtocolNames();
    for (auto it = protocols.cbegin(); it != protocols.cend(); ++it)
    {
        ui->protocolFilter->addItem(it.value(), it.key());
    }
    auto *search = new QShortcut(QKeySequence::Find, this);
    connect(search, &QShortcut::activated, this, [this]() {
        ui->profileSearch->setFocus();
        ui->profileSearch->selectAll();
    });
    connect(ui->profileSearch, &QLineEdit::returnPressed, this, [this]() {
        if (!ui->profileList->count()) return;
        ui->profileList->setCurrentRow(0);
        ui->profileList->setFocus();
    });
    connect(ui->resetFilters, &QPushButton::clicked, this, &MainWindow::resetFilters);
    connect(ui->profileSearch, &QLineEdit::textChanged, this, &MainWindow::refreshProfileList);
    connect(ui->protocolFilter, &QComboBox::currentIndexChanged, this, &MainWindow::refreshProfileList);
    connect(ui->profileList, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *item)
    {
        if (!item) return;
        const QString id = item->data(Id).toString();
        const QString path = item->data(Path).toString();
        // A profile switch can rebuild the list. Wait for the selection event to finish.
        ui->controlPanel->setEnabled(path == settings->fileName());
        QTimer::singleShot(0, this, [this, id, path]()
        {
            auto *current = ui->profileList->currentItem();
            if (!quitting && current && current->data(Path) == path && path != settings->fileName())
                switchProfile(id);
        });
    });
    for (auto *copy : {ui->socksCopy, ui->httpCopy})
    {
        copy->setLayoutDirection(Qt::RightToLeft);
        connect(copy, &QPushButton::clicked, this, [copy]() {
            const QString address = copy->text();
            QApplication::clipboard()->setText(address);
            QToolTip::showText(copy->mapToGlobal(copy->rect().bottomLeft()), "已复制 " + address, copy, {}, 1400);
        });
    }
    connect(ui->newProfilePushButton, &QPushButton::clicked, this, &MainWindow::createProfile);
    connect(ui->settingPushButton, &QPushButton::clicked, this, &MainWindow::editSelectedProfile);
    connect(ui->guidePushButton, &QPushButton::clicked, this, &MainWindow::openConfigurationGuide);
    connect(ui->importConfigAction, &QAction::triggered, this, &MainWindow::importConfiguration);
    connect(ui->quickImportButton, &QPushButton::clicked, ui->importConfigAction, &QAction::trigger);
    connect(ui->exportConfigAction, &QAction::triggered, this, &MainWindow::exportConfiguration);

    auto *profileActions = new QMenu(ui->profileActionsButton);
    auto *rename = profileActions->addAction("重命名配置", this, &MainWindow::renameCurrentProfile);
    auto *remove = profileActions->addAction("删除配置", this, &MainWindow::deleteCurrentProfile);
    profileActions->addSeparator();
    auto *clearCache = profileActions->addAction("清理登录缓存", this, &MainWindow::clearLoginCache);
    connect(profileActions, &QMenu::aboutToShow, this, [this, rename, remove, clearCache]()
    {
        const auto profile = profileService->currentVpnProfile();
        const bool managed = !profileService->usesOverrideConfiguration();
        const bool isATrust = profile.protocolId == "atrust";
        const bool canChange = !selectedConnectionIsActive() && !quitting;
        rename->setVisible(managed);
        rename->setEnabled(canChange);
        remove->setVisible(managed && !profile.id.isEmpty());
        remove->setEnabled(canChange);
        clearCache->setVisible(isATrust);
        QFile cache(ApplicationPaths::clientDataFile(profile.id, false));
        clearCache->setEnabled(isATrust && cache.exists() && canChange);
    });
    ui->profileActionsButton->setMenu(profileActions);

    connect(ui->pushButton1, &QPushButton::clicked, this, &MainWindow::startSelectedProfile);
    connect(ui->resourcePageButton, &QPushButton::clicked, this, [this]()
    {
        auto *runtime = selectedConnection();
        if (runtime && !runtime->auth->ssoStatus().isEmpty()) runtime->auth->showSsoLogin();
        else openResourcePage();
    });
    connect(ui->manageTrustedDevicesButton, &QPushButton::clicked, this, &MainWindow::showDeviceManager);
    connect(ui->pushButton2, &QPushButton::clicked, this, [this]()
    {
        if (auto *runtime = selectedConnection())
        {
            runtime->controls->handleProxyClicked();
        }
    });
}

ProfileConnection *MainWindow::selectedConnection() const
{
    return coordinator->connectionFor(settings->fileName());
}

bool MainWindow::selectedConnectionIsActive() const
{
    const auto *runtime = selectedConnection();
    return runtime && runtime->session->isActive();
}

void MainWindow::openResourcePage()
{
    const auto profile = profileService->currentVpnProfile();
    auto *runtime = selectedConnection();
    if (quitting || profile.protocolId != "atrust" || !runtime || runtime->session->state() != ConnectionState::Running) return;
    runtime->auth->openResourcePage();
}

void MainWindow::resetFilters()
{
    const QSignalBlocker search(ui->profileSearch), filter(ui->protocolFilter);
    ui->profileSearch->clear();
    ui->protocolFilter->setCurrentIndex(0);
    refreshProfileList();
    if (auto *current = ui->profileList->currentItem()) ui->profileList->scrollToItem(current);
}

void MainWindow::refreshProfileList()
{
    const QString search = ui->profileSearch->text().trimmed();
    const QString protocol = ui->protocolFilter->currentData().toString();
    auto *list = ui->profileList;
    const QSignalBlocker blocker(list);
    const int scroll = list->verticalScrollBar()->value();
    const bool filtering = !protocol.isEmpty() || !search.isEmpty();
    const QString previous = list->currentItem() ? list->currentItem()->data(Path).toString() : QString{};
    int connected = 0;
    int count = 0;
    int selected = -1;
    for (const VpnProfile &profile : std::as_const(profileEntries))
    {
        const auto *runtime = coordinator->connectionFor(profile.settingsPath);
        TrayConnection line;
        if (runtime)
        {
            line.state = runtime->session->state();
            line.ready = runtime->session->isHttpProxyReady();
            line.waitingForLogin = !runtime->auth->ssoStatus().isEmpty();
        }
        if (line.state == ConnectionState::Running && line.ready) ++connected;
        const QString endpoint = endpointText(profile);
        const QString protocolName = profile.protocolName();
        const QString searchable = profile.name + ' ' + protocolName + ' ' + endpoint;
        if ((!protocol.isEmpty() && protocol != profile.protocolId) || !searchable.contains(search, Qt::CaseInsensitive))
            continue;
        auto *item = count < list->count() ? list->item(count) : new QListWidgetItem(list);
        const QString detail = protocolName + " · " + (profile.server.isEmpty() ? endpoint : profile.server);
        item->setText(profile.name + '\n' + detail + " · " + line.statusText());
        item->setData(Id, profile.id);
        item->setData(Path, profile.settingsPath);
        item->setData(Name, profile.name);
        item->setData(Detail, detail);
        item->setData(State, int(line.state));
        item->setData(Status, line.statusText());
        item->setSizeHint(QSize(0, 58));
        item->setToolTip(profile.name + '\n' + protocolName + " · " + line.statusText() + '\n' + endpoint);
        if (profile.settingsPath == settings->fileName()) selected = count;
        ++count;
    }
    while (list->count() > count) delete list->takeItem(list->count() - 1);
    list->setCurrentRow(selected);
    if (previous == settings->fileName()) list->verticalScrollBar()->setValue(scroll);
    else if (list->currentItem()) list->scrollToItem(list->currentItem());
    ui->profileCountLabel->setText(QString("已连接 %1 / %2").arg(connected).arg(profileEntries.size()));
    ui->profileFilterHint->setText(!count ? "没有匹配的线路" : filtering
        ? QString("找到 %1 条").arg(count) : QString("全部线路 · %1").arg(count));
    ui->resetFilters->setVisible(filtering);
    ui->controlPanel->setEnabled(true);
    resetConnectionUi();
}

void MainWindow::resetConnectionUi()
{
    updateProfileSummary();
    const auto *runtime = selectedConnection();
    updateConnectionState(runtime ? runtime->session->state() : ConnectionState::Disconnected);
}

void MainWindow::updateProfileSummary()
{
    const VpnProfile profile = profileService->currentVpnProfile();
    const bool supported = profile.isSupported();
    const QString name = supported ? profile.name : QStringLiteral("请选择或新建深信服配置");
    const QString endpoint = supported ? endpointText(profile) : QString{};
    ui->profileNameLabel->setToolTip(name);
    ui->profileDetailLabel->setText(profile.protocolName());
    ui->endpointLabel->setToolTip(endpoint);
    updateProfileLabels();
}

void MainWindow::resizeEvent(QResizeEvent *event)
{
    auto *list = ui->profileList;
    const bool visible = list->currentItem()
        && list->viewport()->rect().intersects(list->visualItemRect(list->currentItem()));
    QMainWindow::resizeEvent(event);
    updateProfileLabels();
    if (visible && list->currentItem()) list->scrollToItem(list->currentItem());
}

void MainWindow::updateProfileLabels()
{
    auto *name = ui->profileNameLabel;
    auto *host = ui->endpointLabel;
    const int width = qMax(180, ui->controlPanel->width() - 320);
    name->setText(name->fontMetrics().elidedText(name->toolTip(), Qt::ElideRight, width));
    host->setText(host->fontMetrics().elidedText(host->toolTip(), Qt::ElideMiddle, width + 200));
}

void MainWindow::updateConnectionState(ConnectionState state)
{
    const VpnProfile profile = profileService->currentVpnProfile();
    const auto *runtime = selectedConnection();
    const bool supported = profile.isSupported();
    const bool active = runtime && runtime->session->isActive();
    const bool running = state == ConnectionState::Running;
    const bool authenticating = state == ConnectionState::Starting || state == ConnectionState::Reconnecting;
    const QString loginStatus = authenticating && runtime ? runtime->auth->ssoStatus() : QString{};
    const IntranetRouting routing = active ? runtime->routing : preferredIntranetRouting(*settings);
    const bool usesTun = routing != IntranetRouting::LocalProxy;
    const bool proxyReady = running && runtime && runtime->session->isHttpProxyReady();
    const bool ownsProxy = runtime && systemProxySession->isOwnedBy(runtime->settings->fileName());
    const bool canEdit = supported && !active && !quitting;
    const bool managed = !profileService->usesOverrideConfiguration();
    const bool filteredOut = !ui->profileList->currentItem() && supported;
    const bool needsSetup = profile.server.isEmpty() || profile.port < 1 || profile.port > 65535;
    TrayConnection line;
    line.state = state;
    line.ready = proxyReady;
    line.waitingForLogin = !loginStatus.isEmpty();
    const QString button = state == ConnectionState::Stopping ? "断开中…"
        : active ? (running && proxyReady ? "断开连接" : "取消连接")
        : needsSetup ? "配置网关" : state == ConnectionState::Failed || state == ConnectionState::Interrupted
        ? "重新连接" : "连接 VPN";
    QString detail;
    QString appearance = "disconnected";
    if (!supported)
    {
        detail = "选择 aTrust 或 EasyConnect 配置后即可连接。";
    }
    else if (!active && needsSetup)
    {
        detail = "填写 VPN 网关和认证方式，或导入已有的 INI 配置。";
    }
    else if (running)
    {
        appearance = proxyReady ? "running" : "starting";
        if (usesTun)
        {
            if (!proxyReady) detail = "VPN 已认证，正在准备内网通道。";
            else if (routing == IntranetRouting::Configured && !settings->value("ZJUConnect/AddRoute").toBool())
                detail = "虚拟网卡已启动。当前线路未启用自动添加路由。";
            else detail = "内网分流已启动，可在常用浏览器输入内网网址。";
        }
        else if (ownsProxy && systemProxySession->isEnabled())
        {
            detail = "浏览器已接入系统代理。";
        }
        else if (ownsProxy && systemProxySession->isBusy())
        {
            detail = "正在检查并设置系统代理。";
        }
        else if (!proxyReady)
        {
            detail = "VPN 已连接，等待 HTTP 代理就绪。";
        }
        else if (systemProxySession->isEnabled())
        {
            detail = "本地代理已就绪。系统代理由另一条线路使用。";
        }
        else
        {
            detail = "本地代理已就绪。可复制上方地址，或按需设置系统代理。";
        }
    }
    else if (authenticating || state == ConnectionState::Stopping)
    {
        appearance = "starting";
        if (!loginStatus.isEmpty()) detail = loginStatus;
        else if (state == ConnectionState::Stopping) detail = "正在关闭此线路，其他线路不受影响。";
        else if (state == ConnectionState::Reconnecting) detail = "连接已中断，正在尝试重新连接。";
        else detail = "正在连接网关并检查登录状态。";
    }
    else if (state == ConnectionState::Failed || state == ConnectionState::Interrupted)
    {
        appearance = "failed";
        detail = "请查看活动日志中的连接原因。";
    }
    else
    {
        detail = usesTun ? "完成认证后自动建立内网通道。" : "连接后启动本地代理，保留现有系统代理设置。";
    }
    const auto auth = settings->value("ZJUConnect/AuthType", "psw").toString();
    const QString method = profile.protocolId == "easyconnect"
        ? (settings->value("ZJUConnect/EasyConnectAuthType").toString() == "certificate" ? "证书" : "账号密码")
        : auth == "cas" ? "CAS 单点登录" : auth == "httpsOauth2" ? "OAuth2 登录"
        : auth == "smsCheckCode" ? "短信验证码" : "账号密码";
    ui->authValue->setText(method);
    ui->modeValue->setText(!usesTun ? "本地代理" :
        routing == IntranetRouting::Automatic ? "TUN 自动路由" : "TUN 手动配置");
    ui->socksCopy->setText("127.0.0.1:" + QString::number(active ? runtime->socksPort : profile.socksPort));
    ui->httpCopy->setText("127.0.0.1:" + QString::number(active ? runtime->httpPort : profile.httpPort));
    for (auto *copy : {ui->socksCopy, ui->httpCopy})
        copy->setToolTip("复制" + QString(copy == ui->socksCopy ? " SOCKS5 " : " HTTP ") + "代理地址（配置值）");
    ui->networkSummary->setVisible(supported && !filteredOut && !needsSetup);
    if (filteredOut)
    {
        ui->profileNameLabel->setToolTip("请选择线路");
        ui->profileDetailLabel->clear();
        ui->endpointLabel->setToolTip({});
        updateProfileLabels();
        detail = "当前线路不在筛选结果中。选择其他线路或清除筛选，已有连接会保留。";
    }
    ui->statusIndicator->setVisible(supported && !filteredOut);
    ui->statusTitleLabel->setText(supported && !filteredOut ? line.statusText() : QString{});
    ui->statusDetailLabel->setText(detail);
    ui->pushButton1->setText(filteredOut ? "连接 VPN" : button);
    const bool canOperate = supported && !quitting && state != ConnectionState::Stopping;
    ui->pushButton1->setEnabled(canOperate && !filteredOut);
    ui->quickImportButton->setVisible(needsSetup && !filteredOut);
    ui->pushButton2->setVisible(running && !usesTun && !filteredOut);
    ui->pushButton2->setEnabled(!filteredOut && proxyReady && !quitting && !systemProxySession->isBusy()
        && (ownsProxy || !systemProxySession->isEnabled()));
    ui->pushButton2->setText(ownsProxy && systemProxySession->isEnabled() ? "释放系统代理" : "设置系统代理");
    ui->resourcePageButton->setVisible(profile.protocolId == "atrust" && !needsSetup && !filteredOut);
    ui->resourcePageButton->setText(loginStatus.isEmpty() ? "打开资源页" : "继续认证");
    ui->resourcePageButton->setEnabled((running || !loginStatus.isEmpty()) && !quitting && !filteredOut);
    ui->resourcePageButton->setToolTip(!loginStatus.isEmpty() ? "显示当前线路的登录窗口"
        : running ? "使用当前线路的登录会话打开官方应用资源页" : "连接成功后可打开官方应用资源页");
    ui->settingPushButton->setEnabled(canEdit && !filteredOut);
    ui->settingPushButton->setVisible(!needsSetup);
    ui->settingPushButton->setToolTip(active ? "断开此线路后可修改配置" : "编辑当前线路的认证和网络设置");
    ui->guidePushButton->setEnabled(canEdit && !filteredOut);
    ui->manageTrustedDevicesButton->setVisible(profile.protocolId == "atrust" && !needsSetup && !filteredOut);
    ui->manageTrustedDevicesButton->setEnabled(profile.protocolId == "atrust" && !profile.server.isEmpty() && !quitting && !filteredOut);
    ui->profileActionsButton->setEnabled(!quitting && canEdit && !filteredOut && (managed || profile.protocolId == "atrust"));
    ui->importConfigAction->setEnabled(!quitting);
    ui->exportConfigAction->setEnabled(supported && !quitting && !filteredOut);
    refreshProperty(ui->statusTitleLabel, "connectionState", appearance);
    refreshProperty(ui->statusIndicator, "connectionState", appearance);
    if (ui->pushButton1->property("activeSession") != QVariant(active))
    {
        refreshProperty(ui->pushButton1, "activeSession", active);
        updateWorkspaceIcons();
    }
    updateTray();
}

void MainWindow::importConfiguration()
{
    const QString path = QFileDialog::getOpenFileName(this, "导入配置文件",
        QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation), "INI 配置文件 (*.ini)");
    if (path.isEmpty() || quitting)
    {
        return;
    }
    if (settingWindow)
    {
        settingWindow->close();
    }
    const auto result = profileService->importProfile(path);
    if (result != ProfileFileResult::Success)
    {
        QString message = "无法读取有效的 INI 配置。请核对服务器地址和端口。";
        if (result == ProfileFileResult::UnsupportedProtocol)
        {
            message = "请选择 aTrust 或 EasyConnect 配置文件。";
        }
        else if (result == ProfileFileResult::NewerVersion)
        {
            message = "此配置文件需要更新版本的 EZ4Connectpro。";
        }
        else if (result == ProfileFileResult::WriteFailed)
        {
            message = "无法保存导入的配置。请检查配置目录是否可写。";
        }
        QMessageBox::warning(this, "导入配置文件", message);
        return;
    }
    settings = profileService->settings();
    currentProfileId = profileService->currentProfileId();
    ui->profileSearch->clear();
    ui->protocolFilter->setCurrentIndex(0);
    refreshProfiles();
    qInfo().noquote() << "已导入配置「" + profileService->currentVpnProfile().name + "」。";
}

void MainWindow::exportConfiguration()
{
    const QString selectedPath = settings->fileName();
    QFileDialog dialog(this, "导出当前配置（含已保存的账号和凭据）",
        QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation), "INI 配置文件 (*.ini)");
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setDefaultSuffix("ini");
    dialog.selectFile(QFileInfo(selectedPath).fileName());
    if (dialog.exec() != QDialog::Accepted || quitting)
    {
        return;
    }
    if (settings->fileName() != selectedPath)
    {
        QMessageBox::warning(this, "导出当前配置", "当前配置已切换，请重新选择要导出的配置。");
        return;
    }
    const QString path = dialog.selectedFiles().value(0);
    if (QFileInfo(path).suffix().compare("ini", Qt::CaseInsensitive) != 0)
    {
        QMessageBox::warning(this, "导出当前配置", "请选择扩展名为 .ini 的保存位置。");
        return;
    }
    const auto result = profileService->exportCurrentProfile(path);
    if (result != ProfileFileResult::Success)
    {
        QMessageBox::warning(this, "导出当前配置", result == ProfileFileResult::ProtectedDestination
            ? "此位置是正在使用的配置文件，请选择其他保存位置。"
            : "无法写入配置文件，请检查保存位置和权限。");
        return;
    }
    qInfo().noquote() << "已导出配置「" + profileService->currentVpnProfile().name + "」。";
}

void MainWindow::editSelectedProfile()
{
    if (selectedConnectionIsActive() || !profileService->currentVpnProfile().isSupported())
    {
        return;
    }
    if (settingWindow)
    {
        settingWindow->raise();
        settingWindow->activateWindow();
        return;
    }
    settingWindow = new SettingWindow(this, settings, currentProfileId);
    connect(settingWindow, &QDialog::finished, this, &MainWindow::refreshProfiles);
    settingWindow->show();
}

void MainWindow::startSelectedProfile()
{
    const auto profile = profileService->currentVpnProfile();
    if (!selectedConnectionIsActive() && (profile.server.isEmpty() || profile.port < 1 || profile.port > 65535))
        editSelectedProfile();
    else startProfile(profile, true);
}

void MainWindow::startProfile(const VpnProfile &profile, bool userInitiated)
{
    if (!profile.isSupported())
    {
        return;
    }
    auto *runtime = coordinator->connectionFor(profile.settingsPath);
    if (!runtime)
    {
        runtime = coordinator->createConnection(profile);
        runtime->controls = new ConnectionUiController(
            this, runtime->session, systemProxySession, runtime->auth, applicationLogger,
            [runtime]() { return runtime->settings; },
            [runtime]() { return runtime->profileId; },
            [this, runtime]() { return coordinator->reserveNetwork(runtime); },
            [this, runtime](const QString &, const QString &content, QSystemTrayIcon::MessageIcon icon)
            {
                showNotification(readVpnProfile(*runtime->settings, runtime->profileId).name, content, icon);
            }, runtime);
        connect(runtime->session, &ConnectionSession::stateChanged, this, [this](ConnectionState)
        {
            refreshProfileList();
        });
        connect(runtime->auth, &AuthDialogCoordinator::ssoStatusChanged, this, [this]()
        {
            refreshProfileList();
        });
        connect(runtime->session, &ConnectionSession::httpProxyReadyChanged, this, [this]()
        {
            refreshProfileList();
        });
        connect(runtime->session, &ConnectionSession::finished, this, [this](ZJU_ERROR)
        {
            if (quitting && !coordinator->hasActiveConnections())
            {
                qApp->quit();
            }
        });
    }
    if (!runtime->session->isActive())
    {
        runtime->auth->setShowLoginBrowserImmediately(userInitiated && profile.protocolId == "atrust");
        settings->sync();
        runtime->settings->sync();
    }
    runtime->controls->handleConnectClicked();
}
