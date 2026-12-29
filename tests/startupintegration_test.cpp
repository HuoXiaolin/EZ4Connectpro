#include <QAction>
#include <QApplication>
#include <QDesktopServices>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkProxy>
#include <QStyleHints>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QLabel>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QMenu>
#include <QProcess>
#include <QTableWidget>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdio>

#include "application/applicationconstants.h"
#include "application/applicationlogger.h"
#include "application/commandlineoptions.h"
#include "infrastructure/browser/browserssosession.h"
#include "infrastructure/browser/temporarybrowserssosession.h"
#include "infrastructure/logging/applicationlogfile.h"
#include "infrastructure/platform/autostart.h"
#include "infrastructure/platform/privileges.h"
#include "infrastructure/settings/profilemanager.h"
#include "infrastructure/storage/applicationpaths.h"
#include "presentation/main/mainwindow.h"
#include "presentation/main/traycontroller.h"

namespace
{
QString scenario;
int elevationCalls = 0;
bool elevatedBatch = false;
bool elevatedSilent = false;
bool registered = true;
int registrationWrites = 0;
}

class ResourceUrlProbe : public QObject
{
    Q_OBJECT
public:
    QUrl url;
    int count = 0;
public slots:
    void open(const QUrl &value) { url = value; ++count; }
};

// Exercise the real startup UI and connection coordinator without touching UAC or Run.
bool Privileges::isElevated() { return false; }
bool Privileges::relaunchElevated(const QString &, bool silent, bool startupBatch)
{
    ++elevationCalls;
    elevatedBatch = startupBatch;
    elevatedSilent = silent;
    return scenario == "elevate";
}
void Privileges::waitForPreviousInstance(int, char **) {}
AutoStart::RegistrationStatus AutoStart::registrationStatus()
{
    return registered ? RegistrationStatus::Registered : RegistrationStatus::Missing;
}
bool AutoStart::setEnabled(bool enabled)
{
    ++registrationWrites;
    registered = enabled;
    return true;
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QLocale::setDefault(QLocale(QLocale::Chinese, QLocale::SimplifiedChineseScript, QLocale::China));
#if defined(Q_OS_WINDOWS)
    QFont applicationFont = app.font();
    applicationFont.setFamily("Microsoft YaHei UI");
    if (applicationFont.pointSizeF() <= 0) applicationFont.setPointSizeF(9.75);
    app.setFont(applicationFont);
#endif
    app.setApplicationName("EZ4Connectpro");
    app.setApplicationDisplayName("EZ4Connectpro");
    app.setApplicationVersion(PROJ_VER);
    scenario = CommandLineOptions::value(app.arguments(), "--scenario");
    if (scenario == "signature") qputenv("EZ4_QA_SIGNATURE_FAILURE", "1");
    ResourceUrlProbe resourceUrls;
    const bool temporaryPortal = scenario == "manual-portal-temporary";
    const bool manualPortal = scenario == "manual-portal" || temporaryPortal;
    const bool slowPage = scenario == "sso-slow";
    const bool interactive = scenario == "sso-interactive" || slowPage;
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    if (slowPage) app.styleHints()->setColorScheme(Qt::ColorScheme::Dark);
#endif
    const bool loginTest = scenario == "sso-retry" || interactive;
    const bool testResourcePage = scenario == "resources" || manualPortal || loginTest;
    QTcpServer login;
    int requests = 0;
    if (loginTest)
    {
        qputenv("EZ4_QA_SSO_PROMPT", "1");
        login.setProxy(QNetworkProxy::NoProxy);
        if (!login.listen(QHostAddress::LocalHost)) return 2;
        QObject::connect(&login, &QTcpServer::newConnection, &login, [&]()
        {
            auto *client = login.nextPendingConnection();
            QObject::connect(client, &QTcpSocket::disconnected, client, &QObject::deleteLater);
            QObject::connect(client, &QTcpSocket::readyRead, client, [&, client, bytes = QByteArray{}]() mutable
            {
                bytes += client->readAll();
                if (!bytes.contains("\r\n\r\n")) return;
                if (bytes.startsWith("GET /login ")) ++requests;
                QTimer::singleShot(slowPage ? 9500 : 0, client, [client]()
                {
                    client->write("HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nConnection: close\r\n\r\n"
                                  "<!doctype html><title>EZ4 login fixture</title><form><input></form>");
                    client->disconnectFromHost();
                });
            });
        });
    }
    if (testResourcePage)
    {
        QDesktopServices::setUrlHandler("http", &resourceUrls, "open");
        QDesktopServices::setUrlHandler("https", &resourceUrls, "open");
    }
    QTemporaryDir directory;
    if (!directory.isValid()) return 2;
    ApplicationPaths::setProfileRoot(directory.path());
    ProfileManager storage;
    storage.createProfile("office");
    storage.createProfile("manual");
    storage.createProfile("lab");
    const QStringList ids{QString{}, "office", "manual", "lab"};
    QTcpServer ports[8];
    for (auto &port : ports) if (!port.listen(QHostAddress::LocalHost)) return 2;
    for (int index = 0; index < ids.size(); ++index)
    {
        QSettings settings(storage.profilePath(ids[index]), QSettings::IniFormat);
        settings.setValue("Common/ConfigVersion", ApplicationConstants::ConfigVersion);
        settings.setValue("Common/CheckUpdateAfterStart", false);
        settings.setValue("Common/AutoIntranetRoutes", false);
        settings.setValue("Common/ConnectAfterStart", true);
        settings.setValue("Profile/DisplayName", QStringList{"办公线路", "备用线路", "手动线路", "测试线路"}[index]);
        settings.setValue("ZJUConnect/Protocol", "atrust");
        if (testResourcePage) settings.setValue(ApplicationConstants::SsoBrowserModeKey, temporaryPortal ? "temporary" : "system");
        settings.setValue("ZJUConnect/AuthType", manualPortal || loginTest ? "cas" : "psw");
        settings.setValue("ZJUConnect/ServerAddress", manualPortal || loginTest ? "127.0.0.1" : "office.example");
        if (loginTest) settings.setValue("ZJUConnect/LoginURL", QString("http://127.0.0.1:%1/login").arg(login.serverPort()));
        settings.setValue("ZJUConnect/ServerPort", 443);
        settings.setValue("ZJUConnect/TunEnabled", index == 0 && (scenario == "elevate" || scenario == "denied"));
        const int bindIndex = scenario == "conflict" && index == 1 ? 0 : index * 2;
        settings.setValue("ZJUConnect/SOCKS5Port", ports[bindIndex].serverPort());
        settings.setValue("ZJUConnect/HTTPPort", ports[bindIndex + 1].serverPort());
        settings.setValue("Credential/Username", "fixture");
        settings.setValue("Credential/Password", "Zml4dHVyZQ==");
        if (scenario == "workspace")
        {
            settings.setValue("Profile/DisplayName", QStringList{"办公线路", "研发中心", "园区内网",
                "联合实验室 · 工程技术中心跨园区协作专用测试网络长线路名称显示与滚动位置检查"}[index]);
            settings.setValue("ZJUConnect/ServerAddress", QStringList{"office.example", "dev.example",
                "campus.example", "lab.example"}[index]);
            settings.setValue("ZJUConnect/Protocol", index == 1 ? "easyconnect" : "atrust");
            settings.setValue("ZJUConnect/AuthType", "cas");
            settings.setValue("ZJUConnect/TunEnabled", index == 2);
            settings.setValue("Common/AutoIntranetRoutes", true);
            settings.setValue("ZJUConnect/DNSAuto", true);
            settings.setValue("ZJUConnect/SOCKS5Port", 11080 + index * 2);
            settings.setValue("ZJUConnect/HTTPPort", 11081 + index * 2);
        }
    }
    for (auto &port : ports) port.close();
    QStringList selected{QString{}, "office", "missing"};
    if (scenario == "empty") selected.clear();
    if (scenario == "resources") selected.removeAll("missing");
    if (scenario == "conflict") selected << "lab";
    if (scenario == "ui" || scenario == "signature") selected = QStringList{QString{}};
    if (scenario == "first-use")
    {
        QSettings fresh(storage.profilePath({}), QSettings::IniFormat);
        fresh.clear();
        fresh.sync();
    }
    if (!storage.saveStartupOptions({scenario != "disabled", true, selected})
        || !storage.setActiveProfile(scenario == "first-use" ? "" : "manual")) return 2;
    ApplicationLogger logger;
    ApplicationLogFile logfile(directory.filePath("test.log"));
    MainWindow window(&logger, &logfile);
    auto *coordinator = window.findChild<MainWindowCoordinator *>();
    if (!coordinator) return 2;
    QObject::connect(&app, &QApplication::aboutToQuit, &window, &MainWindow::cleanUpWhenQuit);
    const auto ready = [&](const QString &id)
    {
        const auto *runtime = coordinator->connectionFor(storage.profilePath(id));
        return runtime && runtime->session->isHttpProxyReady();
    };
    bool verified = false;
    int loginStep = 0;
    bool slowNotice = false;
    qint64 loginPid = 0;
    if (loginTest) QTimer::singleShot(0, window.findChild<QPushButton *>("pushButton1"), &QPushButton::click);
    if (manualPortal)
    {
        QFile cache(ApplicationPaths::clientDataFile("manual", true));
        if (!cache.open(QIODevice::WriteOnly)) return 2;
        cache.write(R"({"cookies":[{"scheme":"https","host":"127.0.0.1:443","name":"sid","value":"resource-fixture"}]})");
        cache.close();
        QTimer::singleShot(0, window.findChild<QPushButton *>("pushButton1"), &QPushButton::click);
    }
    int conflictDialogs = 0;
    int signatureDialogs = 0;
    int cleanShutdowns = 0;
    int ticks = 0;
    QTimer poll;
    poll.setInterval(30);
    QObject::connect(&poll, &QTimer::timeout, [&]()
    {
        ++ticks;
        if (auto *message = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()); message && scenario != "devices")
        {
            if (scenario == "signature")
            {
                if (!message->text().contains("签名校验失败") || !message->text().contains("10000008") || message->text().contains("超时"))
                    qFatal("Environment signature failure was misreported");
                const QString capture = qEnvironmentVariable("EZ4_SIGNATURE_CAPTURE");
                if (!capture.isEmpty() && !message->grab().save(capture)) qFatal("Could not capture signature error");
                ++signatureDialogs;
            }
            else
            {
                if (scenario != "conflict" || message->windowTitle() != "无法启动配置") qFatal("Unexpected startup dialog");
                ++conflictDialogs;
            }
            message->accept();
        }
        if (verified)
        {
            if (!coordinator->hasActiveConnections()) app.quit();
            return;
        }
        if (scenario == "first-use")
        {
            auto *start = window.findChild<QPushButton *>("pushButton1");
            if (QApplication::activeModalWidget() || !start || start->text() != "配置网关"
                || coordinator->hasActiveConnections()) qFatal("Fresh profile started without setup");
            start->click();
            auto *editor = window.findChild<SettingWindow *>();
            if (!editor || !editor->findChild<QLineEdit *>("serverAddressLineEdit")->text().isEmpty())
                qFatal("User was given an unrelated gateway");
            editor->reject();
            verified = true;
            return;
        }
        if (scenario == "ui" || scenario == "workspace" || scenario == "elevate") return;
        if (loginTest)
        {
            auto *dialog = window.findChild<QDialog *>("browserLoginDialog");
            if (!dialog || !dialog->isVisible()) return;
            auto *mode = dialog->findChild<QComboBox *>("ssoBrowserMode");
            auto *title = dialog->findChild<QLabel *>("ssoStatusTitle");
            auto *retry = dialog->findChild<QPushButton *>("ssoRetry");
            auto *show = dialog->findChild<QPushButton *>("ssoShowPage");
            auto *cancel = dialog->findChild<QPushButton *>("ssoCancel");
            auto *resume = window.findChild<QPushButton *>("resourcePageButton");
            auto *runtime = coordinator->connectionFor(storage.profilePath("manual"));
            auto *core = runtime->session->findChild<QProcess *>();
            auto *bridge = runtime->findChild<BrowserSsoSession *>();
            auto *browser = runtime->findChild<TemporaryBrowserSsoSession *>();
            if (!mode || !title || !retry || !show || !cancel || !resume || !core || !bridge || !browser
                || !core->processId() || (loginPid && loginPid != core->processId())
                || !resume->isEnabled() || resume->text() != "继续认证"
                || !window.findChild<QLabel *>("statusDetailLabel")->text().startsWith(title->text()))
                qFatal("Missing login controls, mismatched status or restarted VPN core");
            const auto capture = [&](const QString &stage)
            {
                const QString prefix = qEnvironmentVariable("EZ4_LOGIN_CAPTURE");
                if (!prefix.isEmpty() && !dialog->grab().save(prefix + "-" + stage + ".png"))
                    qFatal("Could not capture login UI");
            };
            if (!loginStep)
            {
                loginPid = core->processId();
                const auto entry = bridge->entryUrl();
                if (entry.isEmpty() || resourceUrls.count != 1 || show->isVisible()) qFatal("System login did not start");
                capture("system");
                dialog->hide();
                resume->click();
                if (!dialog->isVisible() || resourceUrls.count != 1) qFatal("Resume restarted login");
                if (!QMetaObject::invokeMethod(bridge, "handleTimeout") || !bridge->entryUrl().isEmpty()
                    || !title->text().contains("未完成")) qFatal("Timeout did not offer recovery");
                capture("failed");
                retry->click();
                if (resourceUrls.count != 2 || bridge->entryUrl().isEmpty() || bridge->entryUrl() == entry)
                    qFatal("Retry did not replace the expired link");
                if (interactive)
                {
                    if (mode->count() < 2 || mode->itemData(0).toString().isEmpty()) qFatal("No temporary browser");
                    mode->setCurrentIndex(0);
                    if (!bridge->entryUrl().isEmpty() || !browser->isActive()) qFatal("Switch did not replace the bridge");
                    capture("starting");
                    ++loginStep;
                    return;
                }
            }
            else if (loginStep == 1)
            {
                if (!slowNotice && title->text().contains("加载较慢"))
                {
                    if (!show->isVisible()) qFatal("Slow login hid the page action");
                    slowNotice = true;
                    capture("slow");
                }
                if (!title->text().contains("完成认证")) return;
                if (!show->isVisible() || requests != 1 || slowNotice != slowPage) qFatal("Login page not ready");
                capture("waiting");
                show->click();
                ++loginStep;
                return;
            }
            else if (loginStep < 10) { ++loginStep; return; }
            else if (requests != 1 || !browser->isActive()) qFatal("Showing the page restarted login");
            cancel->click();
            if (!bridge->entryUrl().isEmpty() || browser->isActive() || !runtime->auth->ssoStatus().isEmpty()
                || resume->isEnabled() || runtime->settings->value(ApplicationConstants::SsoBrowserModeKey) != "system")
                qFatal("Cancellation leaked a session or overwrote the user's preference");
            verified = true;
            return;
        }
        if (manualPortal)
        {
            if (!ready("manual")) return;
            const auto *runtime = coordinator->connectionFor(storage.profilePath("manual"));
            const auto *browser = runtime->findChild<TemporaryBrowserSsoSession *>();
            const auto *bridge = runtime->findChild<BrowserSsoSession *>();
            if (resourceUrls.count || !browser || browser->isActive() || !bridge || !bridge->entryUrl().isEmpty())
                qFatal("A connection without browser authentication opened a resource page");
            const auto *core = runtime->session->findChild<QProcess *>();
            if (!core || !core->processId()) qFatal("Manual connection core missing");
            auto *button = window.findChild<QPushButton *>("resourcePageButton");
            if (!button || !button->isEnabled()) qFatal("Connected resource action unavailable");
            if (!temporaryPortal)
            {
                const auto pid = core->processId();
                button->click();
                if (resourceUrls.count != 1 || resourceUrls.url != bridge->entryUrl() || resourceUrls.url.host() != "127.0.0.1"
                    || core->processId() != pid || !ready("manual")) qFatal("Explicit portal request did not use the active connection");
            }
            verified = true;
            coordinator->stopConnections();
            return;
        }
        if (scenario == "signature")
        {
            const auto *runtime = coordinator->connectionFor(storage.profilePath({}));
            if (!signatureDialogs || !runtime) return;
            if (signatureDialogs != 1 || runtime->session->state() != ConnectionState::Failed
                || coordinator->hasActiveConnections()) qFatal("Signature rejection was retried or ignored");
            verified = true;
            return;
        }
        if (scenario == "manual" || scenario == "empty" || scenario == "disabled")
        {
            if (ticks < 15) return;
            if (coordinator->hasActiveConnections() || elevationCalls) qFatal("Unrequested startup connection");
        }
        else if (scenario == "denied")
        {
            if (!ready("office")) return;
            if (coordinator->connectionFor(storage.profilePath({})) || elevationCalls != 1 || !elevatedBatch)
                qFatal("Denied batch retried UAC or started a TUN core");
        }
        else if (scenario == "conflict")
        {
            if (!ready({}) || !ready("lab") || !conflictDialogs) return;
            const auto *blocked = coordinator->connectionFor(storage.profilePath("office"));
            if (!blocked || blocked->session->isActive()) qFatal("Conflicting startup line was allowed");
        }
        else
        {
            if (!ready({}) || !ready("office")) return;
        }
        if (storage.activeProfile() != "manual" || ready("manual")) qFatal("Startup changed or connected the unrelated selected profile");
        verified = true;
        if (scenario == "resources")
        {
            if (resourceUrls.count) qFatal("Background connections unexpectedly opened a browser");
            auto *button = window.findChild<QPushButton *>("resourcePageButton");
            auto *list = window.findChild<QListWidget *>("profileList");
            if (!button || !list || button->isEnabled()) qFatal("Disconnected resource action should be disabled");
            for (const auto &id : {QString{}, QString("office")})
            {
                for (int i = 0; i < list->count(); ++i)
                {
                    if (list->item(i)->data(Qt::UserRole).toString() != id) continue;
                    list->setCurrentRow(i); emit list->itemClicked(list->item(i)); break;
                }
                QEventLoop selection;
                QTimer::singleShot(0, &selection, &QEventLoop::quit); selection.exec();
                auto *runtime = coordinator->connectionFor(storage.profilePath(id));
                auto *core = runtime->session->findChild<QProcess *>();
                const qint64 pid = core ? core->processId() : 0;
                if (!pid || !button->isEnabled()) qFatal("Connected resource action unavailable");
                const QString sid = "resource-fixture-" + id;
                QFile file(ApplicationPaths::clientDataFile(id, true));
                if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) qFatal("Could not write resource fixture");
                file.write(QJsonDocument(QJsonObject{{"cookies", QJsonArray{QJsonObject{
                    {"scheme", "https"}, {"host", "office.example:443"}, {"name", "sid"}, {"value", sid}}}}}).toJson());
                file.close();
                resourceUrls.url = QUrl{}; button->click();
                if (resourceUrls.url.host() != "127.0.0.1") qFatal("Resource action did not use the local session bridge");
                QNetworkAccessManager network; network.setProxy(QNetworkProxy::NoProxy);
                const auto get = [&](const QString &path)
                {
                    QNetworkRequest request(resourceUrls.url.resolved(QUrl(path))); request.setTransferTimeout(2000);
                    QEventLoop loop; auto *reply = network.get(request);
                    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit); loop.exec();
                    const auto data = QJsonDocument::fromJson(reply->readAll()).object(); delete reply; return data;
                };
                if (!get("metadata").value("resourceOnly").toBool()) qFatal("Resource action tried to start authentication");
                const auto data = get("resources");
                const auto cookies = data.value("cookies").toArray();
                if (cookies.size() != 1 || cookies.at(0).toObject().value("value") != sid || !ready(id)
                    || core->processId() != pid) qFatal("Resource action crossed profile sessions or interrupted the VPN core");
            }
            const QString capture = qEnvironmentVariable("EZ4_RESOURCES_CAPTURE");
            if (!capture.isEmpty())
            {
                window.show(); window.resize(980, 690);
                app.styleHints()->setColorScheme(Qt::ColorScheme::Light); app.processEvents();
                if (!window.grab().save(capture + "-light.png")) qFatal("Could not capture resource button");
                window.resize(window.minimumSize());
                app.styleHints()->setColorScheme(Qt::ColorScheme::Dark); app.processEvents();
                if (!window.grab().save(capture + "-dark.png")) qFatal("Could not capture compact resource button");
                int actionRow = -1;
                for (const auto *name : {"pushButton1", "pushButton2", "resourcePageButton", "manageTrustedDevicesButton", "settingPushButton", "profileActionsButton"})
                {
                    auto *action = window.findChild<QPushButton *>(name);
                    if (!action || action->isHidden()) qFatal("Expected direct action missing");
                    const QPoint position = action->mapTo(&window, QPoint{});
                    const int center = position.y() + action->height()/2;
                    if (actionRow < 0) actionRow = center;
                    if (qAbs(center-actionRow) > 1 || action->width() < action->sizeHint().width()
                        || position.x() + action->width() > window.width())
                        qFatal("Direct action %s clipped or not on one row: x=%d width=%d hint=%d y=%d row=%d window=%d",
                               name, position.x(), action->width(), action->sizeHint().width(), center, actionRow, window.width());
                }
            }
        }
        if (scenario == "devices")
        {
            auto *list=window.findChild<QListWidget *>("profileList");
            if(!list)qFatal("Workspace profile list missing");
            for (int i = 0; i < list->count(); ++i)
            {
                if (list->item(i)->data(Qt::UserRole).toString() != "office") continue;
                list->setCurrentRow(i);
                emit list->itemClicked(list->item(i));
                break;
            }
            // Workspace selection is queued to avoid rebuilding the list in its
            // click handler. Wait for that real user action before opening its menu.
            QEventLoop selection;
            QTimer::singleShot(0, &selection, &QEventLoop::quit);
            selection.exec();
            if (storage.activeProfile() != "office") qFatal("Connected profile was not selected");
            auto *button=window.findChild<QPushButton *>("profileActionsButton");
            auto *devices=window.findChild<QPushButton *>("manageTrustedDevicesButton");
            if(!button || !button->menu() || !devices || !devices->isEnabled() || devices->isHidden())qFatal("Direct device management blocked while connected");
            QMetaObject::invokeMethod(button->menu(),"aboutToShow",Qt::DirectConnection);
            for(auto *entry:button->menu()->actions())if(!entry->isSeparator() && (entry->isEnabled() || entry->text().contains("授信")))qFatal("Destructive action enabled or device manager still hidden in menu");
            QFile cache(ApplicationPaths::clientDataFile("office",true));
            if(!cache.open(QIODevice::WriteOnly|QIODevice::Truncate))qFatal("Could not write mock device data");
            cache.write(R"({"selfId":"this-computer","deviceTrusted":false,"currentTrustDeviceCount":2,
                "trustDeviceConfig":{"enable":true,"enableSelfBind":1,"limit":2},"data":[
                {"id":"retired-desktop","deviceName":"Office-PC","os":"Windows","osVersion":"10 x64",
                "lastLoginTime":"2026-11-16 09:40:14","lastLoginIp":"192.0.2.16","onlineStatus":false},
                {"id":"travel-notebook","deviceName":"Mobile-Notebook","os":"Windows","osVersion":"11 x64",
                "lastLoginTime":"2026-12-22 14:28:32","lastLoginIp":"192.0.2.23","onlineStatus":false}]})");
            cache.close();
            QList<QPair<QProcess *,qint64>> cores;
            for(const auto &id: {QString{},QString("office")}) {
                auto *core=coordinator->connectionFor(storage.profilePath(id))->session->findChild<QProcess *>();
                if(!core || !core->processId())qFatal("Active VPN core missing");
                cores.append({core,core->processId()});
            }
            int phase=0;
            QTimer devicePoll;devicePoll.setInterval(20);
            QObject::connect(&devicePoll,&QTimer::timeout,[&]{
                auto *dialog=window.findChild<QDialog *>("deviceTrustDialog");if(!dialog)return;
                auto *table=dialog->findChild<QTableWidget *>("deviceTrustTable");
                auto *status=dialog->findChild<QLabel *>("deviceTrustStatus");
                if(phase==0 && table && table->rowCount()==2) {
                    phase=1;table->selectRow(0);
                    const QString capture = qEnvironmentVariable("EZ4_DEVICE_CAPTURE");
                    if (!capture.isEmpty() && !dialog->grab().save(capture)) qFatal("Device capture failed");
                    QTimer::singleShot(0,dialog,[dialog]{auto *confirm=dialog->findChild<QMessageBox *>("deviceTrustConfirmation");if(!confirm)qFatal("Connected replacement confirmation missing");confirm->button(QMessageBox::Yes)->click();});
                    dialog->findChild<QPushButton *>("deviceTrustUnbind")->click();
                } else if(phase==1 && status && status->text().contains("换绑已完成")) {
                    if(!ready({}) || !ready("office"))qFatal("Device management interrupted VPN sessions");
                    for(const auto &entry:cores)if(entry.first->state()!=QProcess::Running || entry.first->processId()!=entry.second)qFatal("VPN core stopped or restarted during device management");
                    phase=2;devicePoll.stop();dialog->reject();
                }
            });
            devicePoll.start();devices->click();
            if(phase!=2)qFatal("Connected device replacement flow incomplete");
        }
        if (scenario == "shutdown")
        {
            for (const QString id : {QString{}, QString("office")})
            {
                auto *runtime = coordinator->connectionFor(storage.profilePath(id));
                auto *core = runtime->session->findChild<CoreProcess *>();
                if (!core) qFatal("Shutdown fixture core missing");
                QObject::connect(runtime->session, &ConnectionSession::stateChanged, core, [core](ConnectionState state)
                {
                    if (state == ConnectionState::Stopping)
                    {
                        emit core->outputRead("invalid SID during fixture shutdown");
                        emit core->error(ZJU_ERROR::AUTH_EXPIRED, "invalid SID during fixture shutdown");
                    }
                });
                QObject::connect(runtime->session, &ConnectionSession::finished, [&](ZJU_ERROR error)
                {
                    if (error != ZJU_ERROR::NONE) qFatal("Intentional shutdown was reported as authentication expiry");
                    ++cleanShutdowns;
                });
            }
            auto *tray = window.findChild<TrayController *>();
            if (!tray) qFatal("Shutdown tray controller missing");
            emit tray->quitRequested();
            return;
        }
        coordinator->stopConnections();
    });
    if (scenario == "workspace")
    {
        QTimer::singleShot(50, [&]()
        {
            const auto capture = [&](QWidget *widget, const QString &name) {
                app.processEvents();
                const QString prefix = qEnvironmentVariable("EZ4_UI_CAPTURE");
                if (!prefix.isEmpty() && !widget->grab().save(prefix + "-" + name + ".png")) qFatal("UI capture failed");
            };
            const auto key = [](QWidget *target, int code) {
                QKeyEvent down(QEvent::KeyPress, code, Qt::NoModifier);
                QApplication::sendEvent(target, &down);
                QKeyEvent up(QEvent::KeyRelease, code, Qt::NoModifier);
                QApplication::sendEvent(target, &up);
                QApplication::processEvents();
            };
            auto *list = window.findChild<QListWidget *>("profileList");
            auto *search = window.findChild<QLineEdit *>("profileSearch");
            auto *operate = window.findChild<QPushButton *>("pushButton1");
            auto *edit = window.findChild<QPushButton *>("settingPushButton");
            if (list->count() != 4 || !list->currentItem() || !operate->isEnabled()) qFatal("Workspace selection missing");
            capture(&window, "idle");
            search->setText("dev.example");
            if (list->count() != 1 || operate->isEnabled() || edit->isEnabled()) qFatal("Actions target a filtered-out line");
            key(search, Qt::Key_Return);
            if (storage.activeProfile() != "office" || !operate->isEnabled()) qFatal("Search selection failed");
            search->setText("no.such.line");
            if (list->count() || !window.findChild<QPushButton *>("resetFilters")->isVisible()) qFatal("No results cannot be reset");
            window.findChild<QPushButton *>("resetFilters")->click();
            key(list, Qt::Key_Home);
            if (storage.activeProfile() != "") qFatal("Keyboard selection did not activate first line");
            key(list, Qt::Key_Down);
            if (storage.activeProfile() != list->currentItem()->data(Qt::UserRole).toString()) qFatal("Keyboard selection diverged");
            window.resize(window.minimumSize());
            capture(&window, "compact");
            if (window.width() > 960) qFatal("Long line name expanded window");
            search->setText("campus");
            key(search, Qt::Key_Return);
            window.findChild<QPushButton *>("resetFilters")->click();
            window.resize(1060, 680);
            auto *logSearch = window.findChild<QLineEdit *>("logSearch");
            auto *log = window.findChild<QPlainTextEdit *>("logPlainTextEdit");
            logSearch->setText("alpha");
            logger.appendCoreOutput("[alpha] Connected\n[beta] Testing");
            if (log->blockCount() != 1 || !log->toPlainText().contains("alpha")) qFatal("Live filter mismatch");
            logSearch->clear();
            if (!log->toPlainText().contains("beta")) qFatal("Hidden log entry lost");
            window.findChild<QPushButton *>("clearLogPushButton")->click();
            if (!log->toPlainText().isEmpty()) qFatal("Could not clear log view");
            edit->click();
            app.processEvents();
            auto *dialog = window.findChild<SettingWindow *>();
            if (!dialog || !dialog->isVisible()) qFatal("Editor missing");
            auto *tabs = dialog->findChild<QTabWidget *>();
            auto *buttons = dialog->findChild<QDialogButtonBox *>();
            auto *tun = dialog->findChild<QCheckBox *>("tunCheckBox");
            auto *browser = dialog->findChild<QComboBox *>("ssoBrowserModeCombo");
            if (!tun->isChecked() || !browser->isVisible() || dialog->findChild<QLineEdit *>("usernameLineEdit")->isVisible())
                qFatal("Wrong initial controls for CAS");
            capture(dialog, "login");
            dialog->findChild<QRadioButton *>("smsCheckCodeRadioButton")->click();
            if (browser->isVisible() || !dialog->findChild<QLineEdit *>("phoneNumberLineEdit")->isVisible()) qFatal("SMS controls missing");
            dialog->findChild<QRadioButton *>("easyconnectRadioButton")->click();
            if (!dialog->findChild<QLineEdit *>("certFileLineEdit")->isVisible() || browser->isVisible()) qFatal("EasyConnect controls missing");
            capture(dialog, "easy");
            dialog->findChild<QRadioButton *>("atrustRadioButton")->click();
            dialog->findChild<QRadioButton *>("casRadioButton")->click();
            for (int i = 1; i < tabs->count(); ++i)
            {
                tabs->setCurrentIndex(i);
                capture(dialog, "tab" + QString::number(i));
                if (i == 3)
                {
                    dialog->findChild<QPushButton *>("portForwardingPushButton")->click();
                    auto *extra = dialog->findChild<ExtraSettingWindow *>();
                    if (!extra || !extra->isVisible()) qFatal("Missing advanced editor");
                    capture(extra, "extra");
                    extra->reject();
                }
            }
            auto *http = dialog->findChild<QSpinBox *>("httpPortSpinBox");
            http->setValue(dialog->findChild<QSpinBox *>("socks5PortSpinBox")->value());
            buttons->button(QDialogButtonBox::Ok)->click();
            if (!dialog->isVisible() || !http->isVisible() || dialog->findChild<QLabel *>("settingsFeedback")->text().isEmpty())
                qFatal("Conflicting ports were not caught in the editor");
            capture(dialog, "error");
            http->setValue(11203);
            tun->click();
            if (dialog->findChild<QCheckBox *>("autoIntranetRoutesCheckBox")->isEnabled()) qFatal("Inactive route switch enabled");
            buttons->button(QDialogButtonBox::Cancel)->click();
            QSettings stored(storage.profilePath("manual"), QSettings::IniFormat);
            if (stored.value("ZJUConnect/HTTPPort").toInt() == 11203 || !tunEnabled(stored)) qFatal("Cancel persisted changes");
            QTimer::singleShot(30, [&]() {
                auto *wizard = QApplication::activeModalWidget();
                if (!wizard) qFatal("Guide did not open");
                capture(wizard, "guide");
                wizard->close();
            });
            window.findChild<QPushButton *>("guidePushButton")->click();
            QTimer::singleShot(30, [&]() {
                auto *creation = QApplication::activeModalWidget();
                auto *name = creation->findChild<QLineEdit *>("vpnProfileNameEdit");
                auto *host = creation->findChild<QLineEdit *>("vpnGatewayEdit");
                auto *save = creation->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Save);
                name->setText("办公线路");
                host->setText("https://vpn.example:8443/");
                save->click();
                if (!creation->isVisible()) qFatal("Duplicate name accepted");
                name->setText("移动办公");
                host->setText("https://vpn.example:8443/path?invalid");
                save->click();
                if (!creation->isVisible()) qFatal("Login URL accepted as gateway");
                host->setText("https://vpn.example:8443/");
                creation->findChild<QComboBox *>("vpnRouting")->setCurrentIndex(1);
                creation->findChild<QLineEdit *>("vpnLoginDomain")->setText("CAS");
                creation->findChild<QLineEdit *>("vpnLoginDomain")->setFocus();
                capture(creation, "new");
                save->click();
            });
            window.findChild<QPushButton *>("newProfilePushButton")->click();
            QSettings added(storage.profilePath(storage.activeProfile()), QSettings::IniFormat);
            if (list->count() != 5 || tunEnabled(added) || added.value("ZJUConnect/LoginDomain") != "CAS"
                || added.value("ZJUConnect/ServerAddress") != "vpn.example" || added.value("ZJUConnect/ServerPort").toInt() != 8443)
                qFatal("Created profile not activated or missing fields");
            app.styleHints()->setColorScheme(Qt::ColorScheme::Dark);
            capture(&window, "dark");
            edit->click();
            app.processEvents();
            auto *editor = qobject_cast<SettingWindow *>(QApplication::activeModalWidget());
            if (!editor) qFatal("New profile could not be edited");
            editor->resize(editor->minimumSize());
            capture(editor, "edit-dark");
            editor->findChild<QCheckBox *>("tunCheckBox")->click();
            editor->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply)->click();
            if (!tunEnabled(added)) qFatal("Applied settings not saved");
            editor->findChild<QRadioButton *>("easyconnectRadioButton")->click();
            editor->findChild<QLineEdit *>("certFileLineEdit")->setText("example.pfx");
            editor->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply)->click();
            if (added.value("ZJUConnect/EasyConnectAuthType") != "certificate") qFatal("Certificate option not applied");
            editor->findChild<QLineEdit *>("certFileLineEdit")->clear();
            editor->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Apply)->click();
            if (added.value("ZJUConnect/EasyConnectAuthType") != "password") qFatal("Prompt-on-connect was lost");
            editor->reject();
            if (coordinator->hasActiveConnections() || registrationWrites) qFatal("Workspace edits started unrelated work");
            verified = true;
        });
    }
    if (scenario == "ui")
    {
        QTimer::singleShot(0, [&]()
        {
            QTimer::singleShot(50, [&]()
            {
                auto *dialog = QApplication::activeModalWidget();
                auto *list = dialog ? dialog->findChild<QListWidget *>("startupProfilesList") : nullptr;
                if (!list || list->count() != 4) qFatal("Startup multi-select list missing");
                for (int i = 0; i < list->count(); ++i)
                {
                    auto *item = list->item(i);
                    const auto id = item->data(Qt::UserRole).toString();
                    if (id.isEmpty() && item->checkState() != Qt::Checked) qFatal("Saved default profile selection was lost");
                    item->setCheckState(id.isEmpty() || id == "office" ? Qt::Checked : Qt::Unchecked);
                }
                const QString capture = qEnvironmentVariable("EZ4_STARTUP_CAPTURE");
                if (!capture.isEmpty() && !dialog->grab().save(capture)) qFatal("Could not capture startup settings");
                dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Save)->click();
            });
            window.findChild<QAction *>("startupSettingsAction")->trigger();
            const auto saved = storage.startupOptions();
            if (saved.profileIds != QStringList{QString{}, "office"} || !saved.enabled || !saved.silent || registrationWrites)
                qFatal("Startup UI did not persist both selections independently of registration");
            verified = true;
        });
    }
    QTimer::singleShot(slowPage ? 22000 : 10000, [&]() { qFatal("Startup scenario timed out: %s", qPrintable(scenario)); });
    poll.start();
    const int result = app.exec();
    if (scenario == "shutdown" && (cleanShutdowns != 2 || coordinator->hasActiveConnections()))
        qFatal("Application exited without completing both shutdowns");
    if (scenario == "elevate")
    {
        verified = elevationCalls == 1 && elevatedBatch && !coordinator->hasActiveConnections()
            && elevatedSilent == QSystemTrayIcon::isSystemTrayAvailable()
            && storage.startupOptions().profileIds == selected;
    }
    if (!verified || result) return 1;
    std::printf("Startup scenario %s passed; no real registry or UAC mutation.\n", qPrintable(scenario));
    return 0;
}

#include "startupintegration_test.moc"
