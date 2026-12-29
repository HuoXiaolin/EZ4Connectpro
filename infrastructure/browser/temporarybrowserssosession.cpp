#include "temporarybrowserssosession.h"
#include "browserlogincache.h"

#include "browserssosession.h"

#include <QTcpSocket>
#include <QUuid>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkProxy>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <utility>

#if defined(Q_OS_WIN)
#include <windows.h>
#include <shlwapi.h>
#elif defined(Q_OS_MACOS)
#include <CoreServices/CoreServices.h>
#endif

namespace
{
enum class Engine { Unknown, Chromium, Gecko };

const QString protocolError = QStringLiteral("无法连接临时浏览器。请重新打开，或换一个浏览器。");
const QStringList callbackPaths{"/passport/v1/auth/cas", "/passport/v1/auth/httpsOauth2"};

Engine browserEngine(const QString &program)
{
    const QString name = QFileInfo(program).completeBaseName().toLower();
    const QStringList gecko{"firefox", "firefox-esr", "zen", "zen-bin"};
    const QStringList chromium{"chrome", "google chrome", "google-chrome", "chromium", "chromium-browser",
                               "msedge", "microsoft edge", "microsoft-edge", "brave", "brave browser",
                               "brave-browser", "vivaldi"};
    if (gecko.contains(name))
    {
        return Engine::Gecko;
    }
    return chromium.contains(name) ? Engine::Chromium : Engine::Unknown;
}

QString defaultBrowser()
{
#if defined(Q_OS_WIN)
    DWORD length = 0;
    if (AssocQueryStringW(ASSOCF_IS_PROTOCOL, ASSOCSTR_EXECUTABLE, L"https", L"open", nullptr, &length) == S_FALSE
        && length > 0)
    {
        std::wstring executable(length, L'\0');
        if (AssocQueryStringW(ASSOCF_IS_PROTOCOL, ASSOCSTR_EXECUTABLE, L"https", L"open", executable.data(), &length) == S_OK)
        {
            const QFileInfo path(QString::fromWCharArray(executable.c_str()));
            if (path.fileName().compare("chrome_proxy.exe", Qt::CaseInsensitive) == 0)
            {
                return QDir(path.absolutePath()).filePath("chrome.exe");
            }
            return path.absoluteFilePath();
        }
    }
#elif defined(Q_OS_MACOS)
    const auto url = CFURLCreateWithString(nullptr, CFSTR("https://localhost/"), nullptr);
    const auto application = LSCopyDefaultApplicationURLForURL(url, kLSRolesAll, nullptr);
    CFRelease(url);
    if (application)
    {
        const auto bundle = CFBundleCreate(nullptr, application);
        CFRelease(application);
        if (bundle)
        {
            const auto executable = CFBundleCopyExecutableURL(bundle);
            CFRelease(bundle);
            if (executable)
            {
                const auto path = CFURLCopyFileSystemPath(executable, kCFURLPOSIXPathStyle);
                const QString result = QString::fromCFString(path);
                CFRelease(path);
                CFRelease(executable);
                return result;
            }
        }
    }
#elif defined(Q_OS_LINUX)
    QProcess settings;
    settings.start("xdg-mime", {"query", "default", "x-scheme-handler/https"});
    if (settings.waitForFinished(1500) && settings.exitCode() == 0)
    {
        const QString id = QString::fromUtf8(settings.readAllStandardOutput()).trimmed();
        const QString desktopFile = QStandardPaths::locate(QStandardPaths::GenericDataLocation, "applications/" + id);
        if (!desktopFile.isEmpty())
        {
            const QSettings entry(desktopFile, QSettings::IniFormat);
            const QStringList command = QProcess::splitCommand(entry.value("Desktop Entry/Exec").toString());
            return QStandardPaths::findExecutable(command.value(0));
        }
    }
#endif
    return {};
}

bool isHttpUrl(const QUrl &url)
{
    return url.isValid() && !url.host().isEmpty() && !url.authority().contains('@')
        && (url.scheme() == "https" || url.scheme() == "http");
}
}

QStringList TemporaryBrowserSsoSession::availableBrowsers()
{
    QStringList programs;
    const auto append = [&programs](const QString &program)
    {
        const QFileInfo file(program);
        if (browserEngine(program) == Engine::Unknown || !file.isAbsolute() || !file.isFile() || !file.isExecutable())
            return;
        for (const auto &existing : std::as_const(programs))
            if (browserName(existing) == browserName(program)) return;
        programs.append(file.absoluteFilePath());
    };
    append(defaultBrowser());
#if defined(Q_OS_WIN)
    const QStringList files{"Google/Chrome/Application/chrome.exe", "Microsoft/Edge/Application/msedge.exe",
                            "Mozilla Firefox/firefox.exe", "Zen Browser/zen.exe", "BraveSoftware/Brave-Browser/Application/brave.exe"};
    const QStringList roots{qEnvironmentVariable("ProgramFiles"), qEnvironmentVariable("ProgramFiles(x86)"),
                            qEnvironmentVariable("LOCALAPPDATA")};
    for (const QString &file : files)
    {
        for (const QString &root : roots)
        {
            if (!root.isEmpty()) append(QDir(root).filePath(file));
        }
    }
#elif defined(Q_OS_MACOS)
    for (const QString &name : {"Google Chrome", "Microsoft Edge", "Firefox", "Zen", "Brave Browser"})
    {
        const QString executable = name == "Firefox" ? QStringLiteral("firefox") : name == "Zen" ? QStringLiteral("zen") : name;
        append("/Applications/" + name + ".app/Contents/MacOS/" + executable);
    }
#else
    for (const QString &name : {"google-chrome", "chromium", "microsoft-edge", "firefox", "zen", "brave-browser"})
    {
        append(QStandardPaths::findExecutable(name));
    }
#endif
    return programs;
}

QString TemporaryBrowserSsoSession::browserName(const QString &program)
{
    const auto name = QFileInfo(program).completeBaseName().toLower();
    if (name.contains("chrome")) return QStringLiteral("Chrome");
    if (name.contains("edge")) return QStringLiteral("Edge");
    if (name.contains("firefox")) return QStringLiteral("Firefox");
    if (name.contains("zen")) return QStringLiteral("Zen");
    if (name.contains("brave")) return QStringLiteral("Brave");
    if (name.contains("vivaldi")) return QStringLiteral("Vivaldi");
    return QStringLiteral("Chromium");
}

TemporaryBrowserSsoSession::TemporaryBrowserSsoSession(QObject *parent) : QObject(parent)
{
    process.setProcessChannelMode(QProcess::MergedChannels);
    socket.setProxy(QNetworkProxy::NoProxy);
    poll.setInterval(100);
    pageRetry.setSingleShot(true);
    pageRetry.setInterval(150);
    timeout.setSingleShot(true);
    silentTimeout.setSingleShot(true);
    silentTimeout.setInterval(2500);
    saveTimeout.setSingleShot(true);
    saveTimeout.setInterval(3000);
    loadNotice.setSingleShot(true);
    loadNotice.setInterval(8000);
    connect(&loadNotice, &QTimer::timeout, this, [this]()
    {
        if (!active || silent || !navigating || pageReady || !callback.isEmpty()) return;
        qWarning().noquote() << browserName(browserProgram) << "尚未收到认证页加载确认";
        emit loginPageSlow();
    });
    connect(&silentTimeout, &QTimer::timeout, this, &TemporaryBrowserSsoSession::showInteractiveBrowser);
    connect(&saveTimeout, &QTimer::timeout, this, &TemporaryBrowserSsoSession::complete);
    connect(&poll, &QTimer::timeout, this, &TemporaryBrowserSsoSession::findChromiumEndpoint);
    connect(&pageRetry, &QTimer::timeout, this, &TemporaryBrowserSsoSession::findLoginPage);
    connect(&timeout, &QTimer::timeout, this, [this]()
    {
        qWarning().noquote() << browserName(browserProgram) << "浏览器等待超时"
                             << (resourceOnly ? "资源页" : pageReady ? "网页认证" : navigating ? "打开认证页" : "准备浏览器");
        if (resourceOnly) fail(QStringLiteral("打开资源页超时，请重新打开。"));
        else if (!navigating) fail(protocolError);
        else if (!pageReady) fail(QStringLiteral("认证页加载超时。请检查网络和登录地址后重试。"));
        else fail(QStringLiteral("本次登录已超时，请重新打开认证页。"));
    });
    connect(&process, &QProcess::readyReadStandardOutput, this, &TemporaryBrowserSsoSession::readBrowserOutput);
    connect(&process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error)
    {
        if (error == QProcess::FailedToStart)
        {
            fail(QStringLiteral("无法启动临时浏览器，可以改用系统默认浏览器。"));
        }
    });
    connect(&process, &QProcess::finished, this, [this]()
    {
        browserClosed(QStringLiteral("临时浏览器已关闭，可以重新打开登录页。"));
    });
    connect(&socket, &QWebSocket::connected, this, [this]()
    {
        if (gecko)
        {
            send("session.new", {{"capabilities", QJsonObject{}}}, [this](const QJsonObject &)
            {
                const QJsonArray events{"network.beforeRequestSent", "browsingContext.contextDestroyed",
                                        "browsingContext.domContentLoaded"};
                send("session.subscribe", {{"events", events}}, [this](const QJsonObject &) { findLoginPage(); });
            });
        }
        else
        {
            findLoginPage();
        }
    });
    connect(&socket, &QWebSocket::textMessageReceived, this, &TemporaryBrowserSsoSession::handleMessage);
    connect(&socket, &QWebSocket::disconnected, this, [this]() { browserClosed(protocolError); });
    connect(&socket, &QWebSocket::errorOccurred, this, [this](QAbstractSocket::SocketError error)
    {
        if (active)
        {
            if (callbackDelivered && (error == QAbstractSocket::RemoteHostClosedError || resourceTabClosed || portalOpened))
            {
                browserClosed(protocolError);
                return;
            }
            qWarning().noquote() << "临时浏览器本地连接失败" << socket.errorString();
            fail(protocolError);
        }
    });
}

TemporaryBrowserSsoSession::~TemporaryBrowserSsoSession()
{
    cancel();
}

void TemporaryBrowserSsoSession::start(const QUrl &url, const QUrl &server, const QString &browser,
                                       const QString &loginCache, bool resources, LaunchMode mode)
{
    cancel();
    if (process.state() != QProcess::NotRunning || !isHttpUrl(url) || !isHttpUrl(server))
    {
        emit failed(QStringLiteral("无法开启临时登录会话，请检查登录地址和 VPN 网关。"));
        return;
    }
    const QString program = browser.isEmpty() ? availableBrowsers().value(0) : browser;
    const Engine engine = browserEngine(program);
    if (engine == Engine::Unknown)
    {
        emit failed(QStringLiteral("未找到支持临时配置的浏览器，例如 Chrome、Edge、Firefox 或 Zen。"));
        return;
    }
    profile = std::make_unique<QTemporaryDir>(QDir::temp().filePath("EZ4Connectpro-login-XXXXXX"));
    if (!profile->isValid())
    {
        emit failed(QStringLiteral("无法创建临时浏览器配置目录。"));
        return;
    }
    if (!prepareStartPage()) return;

    loginUrl = url;
    gateway = server.adjusted(QUrl::RemovePath | QUrl::RemoveQuery | QUrl::RemoveFragment);
    const int defaultPort = gateway.scheme() == "https" ? 443 : 80;
    if (gateway.port() == defaultPort)
    {
        gateway.setPort(-1);
    }
    gecko = engine == Engine::Gecko;
    keepForResources = resources;
    browserProgram = program;
    cachePath = gecko ? QString{} : loginCache;
    savedCookies = BrowserLoginCache::load(cachePath, gateway);
    silent = mode == LaunchMode::RestoreInBackground && !savedCookies.isEmpty();
    if (silent) emit restoringLogin();
    else emit interactionRequired();
    launchBrowser();
}

// Serve only a static readiness marker. A file in the disposable browser
// profile can disappear before the browser reads its startup arguments.
bool TemporaryBrowserSsoSession::prepareStartPage()
{
    startServer = std::make_unique<QTcpServer>(this);
    startServer->setProxy(QNetworkProxy::NoProxy);
    if (!startServer->listen(QHostAddress::LocalHost))
    {
        cancel();
        emit failed(QStringLiteral("无法启动本机浏览器引导页，请重试或切换浏览器。"));
        return false;
    }
    const QByteArray host = "127.0.0.1:" + QByteArray::number(startServer->serverPort());
    const QByteArray path = "/start/" + QUuid::createUuid().toByteArray(QUuid::Id128);
    startPage = QUrl::fromEncoded("http://" + host + path);
    const QByteArray content = QByteArrayLiteral(
        "<!doctype html><html lang='zh-CN'><meta charset='utf-8'>"
        "<meta name='referrer' content='no-referrer'><meta name='color-scheme' content='light dark'>"
        "<title>EZ4Connectpro</title><style>body{max-width:32rem;margin:18vh auto;padding:0 24px;"
        "font:16px/1.6 system-ui,sans-serif}h1{font-size:22px}</style>"
        "<h1>EZ4Connectpro 正在准备页面</h1><p>页面会自动打开。若一直停在这里，请回到 EZ4Connectpro 重新打开或切换浏览器。</p>"
        "<script>location.replace('#ready')</script></html>");
    connect(startServer.get(), &QTcpServer::newConnection, this, [this, host, path, content]()
    {
        while (auto *client = startServer->nextPendingConnection())
        {
            client->setReadBufferSize(16384);
            connect(client, &QTcpSocket::disconnected, client, &QObject::deleteLater);
            QTimer::singleShot(5000, client, &QTcpSocket::abort);
            connect(client, &QTcpSocket::readyRead, client, [client, host, path, content]()
            {
                const auto request = client->peek(16384);
                const auto end = request.indexOf("\r\n\r\n");
                if (end < 0 && request.size() < 16384) return;
                const bool ok = end > 0 && request.startsWith("GET " + path + " HTTP/1.1\r\n")
                    && request.left(end + 2).toLower().contains("\r\nhost: " + host + "\r\n");
                client->readAll();
                client->write(ok ? "HTTP/1.1 200 OK\r\n" : "HTTP/1.1 404 Not Found\r\n");
                client->write("Connection: close\r\nCache-Control: no-store\r\nReferrer-Policy: no-referrer\r\n"
                              "X-Frame-Options: DENY\r\nContent-Type: text/html; charset=utf-8\r\n\r\n");
                if (ok) client->write(content);
                client->disconnectFromHost();
            });
        }
    });
    return true;
}

void TemporaryBrowserSsoSession::launchBrowser()
{
    if (!profile || !startServer) return; // Cancelled by the interaction dialog.
    pageAttempts = 0;
    QFile::remove(profile->filePath("DevToolsActivePort"));
    QStringList args;
    if (gecko)
    {
        QFile preferences(profile->filePath("user.js"));
        QByteArray prefs = "user_pref(\"browser.aboutwelcome.enabled\", false);\n"
                           "user_pref(\"browser.shell.checkDefaultBrowser\", false);\n";
        if (browserName(browserProgram) == "Zen")
            prefs += "user_pref(\"zen.welcome-screen.seen\", true);\n";
        if (!preferences.open(QIODevice::WriteOnly)
            || preferences.write(prefs) != prefs.size())
        {
            cancel();
            emit failed(QStringLiteral("无法初始化临时浏览器配置。"));
            return;
        }
        args = {"--no-remote", "--profile", profile->path(), "--remote-debugging-port", "0", startPage.toString(QUrl::FullyEncoded)};
    }
    else
    {
        args = {"--user-data-dir=" + profile->path(), "--remote-debugging-port=0", "--no-first-run",
                "--no-default-browser-check", "--disable-background-mode", "--new-window", startPage.toString(QUrl::FullyEncoded)};
        if (silent) args.prepend("--headless=new");
        poll.start();
    }
    active = true;
    // Allow cold parallel profile creation on busy PCs. Readiness still
    // advances immediately, and background recovery has its own short timer.
    timeout.start(22000);
    if (silent) silentTimeout.start();
    process.start(browserProgram, args);
}

void TemporaryBrowserSsoSession::startResources(const QUrl &server, const QString &clientDataFile, const QString &browser)
{
    if (BrowserLoginCache::gatewaySessionCookies(clientDataFile, server).isEmpty())
    {
        emit failed(QStringLiteral("当前线路没有可用的资源页会话，请先连接 VPN。"));
        return;
    }
    start(server.resolved(QUrl("/portal/")), server, browser, {}, true);
    if (!active) return;
    resourceOnly = true;
    resourceDataFile = clientDataFile;
    callbackDelivered = true; // Reuse the connected core session; no login or callback is needed.
}

void TemporaryBrowserSsoSession::showInteractiveBrowser()
{
    if (!active || !silent || !callback.isEmpty()) return;
    stopBrowser();
    if (process.state() != QProcess::NotRunning)
    {
        cancel();
        emit failed(QStringLiteral("登录浏览器尚未退出，请稍后重新打开。"));
        return;
    }
    silent = false;
    if (!prepareStartPage()) return;
    emit interactionRequired();
    launchBrowser();
}

void TemporaryBrowserSsoSession::readBrowserOutput()
{
    const QByteArray output = process.readAllStandardOutput();
    if (!active || !gecko || socket.state() != QAbstractSocket::UnconnectedState)
    {
        return;
    }
    browserOutput = (browserOutput + output).right(8192);
    static const QRegularExpression endpoint(R"(WebDriver BiDi listening on ws://(127\.0\.0\.1|localhost|\[::1\]):(\d+)[/\r\n])");
    const auto match = endpoint.match(QString::fromUtf8(browserOutput));
    if (match.hasMatch())
    {
        const QString host = match.captured(1) == "[::1]" ? QStringLiteral("::1") : QStringLiteral("127.0.0.1");
        openEndpoint(host, match.captured(2).toInt(), "/session");
    }
}

void TemporaryBrowserSsoSession::findChromiumEndpoint()
{
    if (!active || !profile) return;
    QFile file(profile->filePath("DevToolsActivePort"));
    if (file.open(QIODevice::ReadOnly))
    {
        const auto lines = file.read(256).split('\n');
        const QByteArray path = lines.value(1).trimmed();
        if (path.startsWith("/devtools/browser/") && path.size() > 18)
        {
            openEndpoint("127.0.0.1", lines.value(0).trimmed().toInt(), QString::fromLatin1(path));
        }
    }
}

void TemporaryBrowserSsoSession::openEndpoint(const QString &host, int port, const QString &path)
{
    if (port < 1 || port > 65535)
    {
        return;
    }
    poll.stop();
    QUrl endpoint;
    endpoint.setScheme("ws");
    endpoint.setHost(host);
    endpoint.setPort(port);
    endpoint.setPath(path);
    socket.open(endpoint);
}

void TemporaryBrowserSsoSession::findLoginPage()
{
    if (!active)
    {
        return;
    }
    const QString method = gecko ? QStringLiteral("browsingContext.getTree") : QStringLiteral("Target.getTargets");
    const QJsonObject params = gecko ? QJsonObject{{"maxDepth", 0}} : QJsonObject{};
    send(method, params, [this](const QJsonObject &result)
    {
        const QJsonArray pages = result.value(gecko ? "contexts" : "targetInfos").toArray();
        if (gecko && pageAttempts == 0 && browserName(browserProgram) == "Zen")
        {
            for (const auto &value : pages)
            {
                const auto page = value.toObject();
                const auto id = page.value("context").toString();
                if (!id.isEmpty() && page.value("url") == "about:blank") startupBlanks.insert(id);
            }
        }
        for (const auto &value : pages)
        {
            const QJsonObject page = value.toObject();
            if (!gecko && (page.value("type") != "page" || !page.value("subtype").toString().isEmpty())) continue;
            // Startup targets can report the command-line URL before any
            // document has loaded. Only our own page adds this fragment.
            const QUrl url(page.value("url").toString());
            if (url.fragment() != "ready" || url.adjusted(QUrl::RemoveFragment) != startPage) continue;
            const QString target = page.value(gecko ? "context" : "targetId").toString();
            if (target.isEmpty()) continue;
            attachPage(target);
            return;
        }
        // A first-run browser may replace the requested URL altogether. Never
        // hijack its welcome page or an arbitrary tab returned first in the list.
        if (++pageAttempts < 7) pageRetry.start();
        else
        {
            qInfo().noquote() << browserName(browserProgram) << "未找到本次起始页，正在新建专用标签页";
            createPage();
        }
    });
}

void TemporaryBrowserSsoSession::createPage()
{
    const QJsonObject params = gecko ? QJsonObject{{"type", "tab"}} : QJsonObject{{"url", "about:blank"}};
    send(gecko ? "browsingContext.create" : "Target.createTarget", params, [this](const QJsonObject &result)
    {
        attachPage(result.value(gecko ? "context" : "targetId").toString());
    });
}

void TemporaryBrowserSsoSession::attachPage(const QString &target)
{
    startServer.reset();
    if (target.isEmpty()) { fail(protocolError); return; }
    if (!gecko) { attachChromiumPage(target); return; }
    contextId = target;
    enableInterception();
}

void TemporaryBrowserSsoSession::attachChromiumPage(const QString &target)
{
    send("Target.attachToTarget", {{"targetId", target}, {"flatten", true}}, [this](const QJsonObject &attached)
    {
        sessionId = attached.value("sessionId").toString();
        if (sessionId.isEmpty()) { fail(protocolError); return; }
        send("Page.getFrameTree", {}, [this](const QJsonObject &frame)
        {
            contextId = frame.value("frameTree").toObject().value("frame").toObject().value("id").toString();
            enableInterception();
        });
    });
}

void TemporaryBrowserSsoSession::enableInterception()
{
    if (contextId.isEmpty())
    {
        fail(protocolError);
        return;
    }
    if (resourceOnly)
    {
        openResources(resourceDataFile);
        return;
    }
    QJsonArray patterns;
    for (const QString &path : callbackPaths)
    {
        if (gecko)
        {
            patterns.append(QJsonObject{{"type", "pattern"}, {"protocol", gateway.scheme()},
                                        {"hostname", gateway.host(QUrl::FullyEncoded)}, {"pathname", path}});
        }
        else
        {
            QUrl target = gateway;
            target.setPath(path);
            patterns.append(QJsonObject{{"urlPattern", target.toString(QUrl::FullyEncoded) + '*'}, {"resourceType", "Document"}});
        }
    }
    if (gecko)
    {
        send("network.addIntercept", {{"phases", QJsonArray{"beforeRequestSent"}}, {"urlPatterns", patterns},
                                      {"contexts", QJsonArray{contextId}}}, [this](const QJsonObject &result)
        { interceptId = result.value("intercept").toString(); restoreCookiesAndNavigate(); });
    }
    else
    {
        send("Page.enable", {}, [this, patterns](const QJsonObject &)
        {
            send("Fetch.enable", {{"patterns", patterns}}, [this](const QJsonObject &) { restoreCookiesAndNavigate(); });
        });
    }
}

void TemporaryBrowserSsoSession::restoreCookiesAndNavigate()
{
    if (gecko || savedCookies.isEmpty())
    {
        navigate();
        return;
    }
    send("Network.setCookies", {{"cookies", savedCookies}}, [this](const QJsonObject &) { navigate(); }, false);
}

void TemporaryBrowserSsoSession::navigate()
{
    navigating = true;
    timeout.start(5 * 60 * 1000);
    if (!silent)
    {
        loadNotice.start();
        emit openingLoginPage();
        showLoginPage();
    }
    const QString url = loginUrl.toString(QUrl::FullyEncoded);
    if (gecko)
    {
        send("browsingContext.navigate", {{"context", contextId}, {"url", url}, {"wait", "none"}}, [](const QJsonObject &) {});
    }
    else
    {
        send("Page.navigate", {{"url", url}}, [this](const QJsonObject &result)
        {
            if (callback.isEmpty() && !pageReady && !result.value("errorText").toString().isEmpty())
            {
                fail(QStringLiteral("浏览器未能打开认证页，请检查网络和登录地址后重试。"));
            }
        });
    }
}

void TemporaryBrowserSsoSession::showLoginPage()
{
    if (!active || silent || !navigating || contextId.isEmpty() || !callback.isEmpty() || callbackDelivered) return;
    send(gecko ? "browsingContext.activate" : "Page.bringToFront",
         gecko ? QJsonObject{{"context", contextId}} : QJsonObject{}, {}, false);
}

void TemporaryBrowserSsoSession::loginDocumentLoaded(const QUrl &url)
{
    if (!navigating || pageReady || callbackDelivered || !callback.isEmpty() || !isHttpUrl(url)) return;
    if (url.adjusted(QUrl::RemoveFragment) == startPage) return;
    pageReady = true;
    loadNotice.stop();
    if (!silent)
    {
        qInfo().noquote() << browserName(browserProgram) << "认证页已打开，等待网页验证";
        emit loginPageReady();
    }
}

void TemporaryBrowserSsoSession::send(const QString &method, const QJsonObject &params, Reply reply, bool required)
{
    const int id = ++nextCommand;
    const bool initialGeckoNavigation = gecko && method == "browsingContext.navigate" && callback.isEmpty();
    if (reply)
    {
        replies.insert(id, [this, method, required, initialGeckoNavigation, reply = std::move(reply)](const QJsonObject &event)
        {
            if (event.contains("error") || event.value("type").toString() == "error")
            {
                // Firefox reports the intentionally blocked CAS navigation as an error.
                // Once its ticket is captured, that late reply must not close the resource window.
                if (initialGeckoNavigation && !callback.isEmpty()) return;
                const QJsonValue error = event.value("error");
                const QString detail = error.toObject().value("message").toString();
                if (callbackDelivered && (error.toString() == "no such frame" || error.toString() == "no such window"
                    || detail.contains("No target with given id") || detail.contains("Session with given id not found")
                    || detail.contains("target navigated or closed", Qt::CaseInsensitive)))
                {
                    resourceTabWasClosed();
                    return;
                }
                qWarning() << "临时浏览器控制命令失败" << method;
                if (required) fail(protocolError);
                else reply({});
            }
            else
            {
                reply(event.value("result").toObject());
            }
        });
    }
    QJsonObject message{{"id", id}, {"method", method}, {"params", params}};
    if (!sessionId.isEmpty())
    {
        message.insert("sessionId", sessionId);
    }
    socket.sendTextMessage(QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact)));
}

void TemporaryBrowserSsoSession::handleMessage(const QString &message)
{
    if (!active)
    {
        return;
    }
    const QJsonObject event = QJsonDocument::fromJson(message.toUtf8()).object();
    if (Reply reply = replies.take(event.value("id").toInt()))
    {
        reply(event);
        return;
    }
    const QString method = event.value("method").toString();
    const QJsonObject params = event.value("params").toObject();
    if (!gecko && method == "Page.frameNavigated" && event.value("sessionId") == sessionId)
    {
        const auto frame = params.value("frame").toObject();
        if (frame.value("id") == contextId && !frame.contains("parentId") && !frame.contains("unreachableUrl"))
            loginDocumentLoaded(QUrl(frame.value("url").toString()));
        return;
    }
    if (gecko && method == "browsingContext.domContentLoaded")
    {
        const auto id = params.value("context").toString();
        if (params.value("url") != "about:blank") startupBlanks.remove(id);
        if (id == contextId) loginDocumentLoaded(QUrl(params.value("url").toString()));
        return;
    }
    if ((!sessionId.isEmpty() && method == "Target.detachedFromTarget" && params.value("sessionId") == sessionId)
        || (!contextId.isEmpty() && method == "browsingContext.contextDestroyed" && params.value("context") == contextId))
    {
        if (!callbackDelivered)
        {
            fail(QStringLiteral("登录页已关闭，可以重新打开登录页。"));
            return;
        }
        resourceTabWasClosed();
        return;
    }
    if ((gecko && method == "network.beforeRequestSent")
        || (!gecko && method == "Fetch.requestPaused" && event.value("sessionId").toString() == sessionId))
    {
        handleRequest(event.value("params").toObject());
    }
}

void TemporaryBrowserSsoSession::handleRequest(const QJsonObject &event)
{
    if (gecko && !event.value("isBlocked").toBool())
    {
        return;
    }
    const QJsonObject request = event.value("request").toObject();
    const QByteArray url = request.value("url").toString().toUtf8();
    const QString context = event.value(gecko ? "context" : "frameId").toString();
    const QString requestId = gecko ? request.value("request").toString() : event.value("requestId").toString();
    QJsonObject identity{{gecko ? "request" : "requestId", requestId}};
    if (!BrowserSsoSession::isCallback(url, gateway))
    {
        send(gecko ? "network.continueRequest" : "Fetch.continueRequest", identity);
        return;
    }
    if (!gecko)
    {
        identity.insert("errorReason", "Aborted");
    }
    const QString abortMethod = gecko ? QStringLiteral("network.failRequest") : QStringLiteral("Fetch.failRequest");
    if (!callback.isEmpty() || context != contextId || request.value("method").toString() != "GET"
        || (gecko && event.value("navigation").toString().isEmpty()))
    {
        send(abortMethod, identity);
        return;
    }

    // Abort the browser request before the one-use ticket is submitted by the VPN core.
    callback = url;
    silentTimeout.stop();
    loadNotice.stop();
    send(abortMethod, identity, [this](const QJsonObject &)
    {
        saveCookiesAndComplete();
    });
}

void TemporaryBrowserSsoSession::saveCookiesAndComplete()
{
    if (cachePath.isEmpty())
    {
        complete();
        return;
    }
    saveTimeout.start();
    send("Storage.getCookies", {}, [this](const QJsonObject &result)
    {
        if (!result.value("cookies").isArray()
            || !BrowserLoginCache::save(cachePath, gateway, result.value("cookies").toArray()))
            qWarning() << "无法保存本线路的浏览器登录记录，下次可能需要重新认证";
        complete();
    }, false);
}

void TemporaryBrowserSsoSession::complete()
{
    if (!active || callback.isEmpty() || callbackDelivered) return;
    const QByteArray result = callback;
    const bool restored = silent;
    if (keepForResources && !silent)
    {
        callbackDelivered = true;
        timeout.stop();
        saveTimeout.stop();
        // Leave the authenticated browser owned by this session until the user closes it.
        // The CAS callback remains blocked; the core consumes its ticket exactly once.
    }
    else cancel();
    qInfo().noquote() << (restored ? "已从本线路的浏览器登录记录恢复认证" : "浏览器登录票据已回传");
    emit callbackReceived(result);
}

void TemporaryBrowserSsoSession::openResources(const QString &clientDataFile)
{
    if (!active || !callbackDelivered) return;
    if (resourceTabClosed)
    {
        resourceTabClosed = false;
        resourceOnly = true;
        resourceDataFile = clientDataFile;
        timeout.start(20000);
        createPage();
        return;
    }
    if (contextId.isEmpty()) return;
    const QJsonArray cookies = BrowserLoginCache::gatewaySessionCookies(clientDataFile, gateway);
    if (cookies.isEmpty())
    {
        emit failed(QStringLiteral("当前线路的资源页会话不可用，请检查 VPN 连接状态。"));
        return;
    }
    const QUrl portal = gateway.resolved(QUrl("/portal/"));
    const auto open = [this, portal]()
    {
        const auto navigated = [this](const QJsonObject &)
        {
            portalOpened = true;
            timeout.stop();
            send(gecko ? "browsingContext.activate" : "Page.bringToFront",
                 gecko ? QJsonObject{{"context", contextId}} : QJsonObject{}, {}, false);
            qInfo().noquote() << "已在浏览器中打开官方资源页";
            emit resourcesOpened();
        };
        const auto navigatePortal = [this, portal, navigated](const QJsonObject &)
        {
            if (gecko)
                send("browsingContext.navigate", {{"context", contextId}, {"url", portal.toString()}, {"wait", "none"}}, navigated);
            else send("Page.navigate", {{"url", portal.toString()}}, navigated);
        };
        if (gecko)
        {
            if (interceptId.isEmpty()) navigatePortal({});
            else send("network.removeIntercept", {{"intercept", interceptId}}, [this, navigatePortal](const QJsonObject &result)
            { interceptId.clear(); navigatePortal(result); });
        }
        else send("Fetch.disable", {}, navigatePortal);
    };
    if (!gecko)
    {
        send("Network.setCookies", {{"cookies", cookies}}, [open](const QJsonObject &) { open(); });
        return;
    }
    auto remaining = std::make_shared<int>(cookies.size());
    for (const auto &value : cookies)
    {
        auto cookie = value.toObject();
        cookie.remove("url");
        cookie.insert("domain", gateway.host());
        cookie.insert("sameSite", "lax");
        cookie.insert("value", QJsonObject{{"type", "string"}, {"value", cookie.value("value")}});
        // This browser owns a fresh default user context. A context partition would
        // scope cookies to the aborted CAS error page rather than the VPN portal.
        send("storage.setCookie", {{"cookie", cookie}},
             [remaining, open](const QJsonObject &) { if (--*remaining == 0) open(); });
    }
}

void TemporaryBrowserSsoSession::stopBrowser()
{
    active = false;
    startServer.reset();
    timeout.stop();
    silentTimeout.stop();
    saveTimeout.stop();
    loadNotice.stop();
    navigating = false;
    pageReady = false;
    poll.stop();
    pageRetry.stop();
    replies.clear();
    sessionId.clear();
    startupBlanks.clear();
    contextId.clear();
    interceptId.clear();
    browserOutput.clear();
    callback.clear();

    if (process.state() != QProcess::NotRunning)
    {
        if (socket.state() == QAbstractSocket::ConnectedState)
        {
            send(gecko ? "browser.close" : "Browser.close");
            socket.flush();
        }
        else
        {
            process.terminate();
        }
        if (!process.waitForFinished(800))
        {
            process.kill();
            process.waitForFinished(500);
        }
    }
    if (socket.state() != QAbstractSocket::UnconnectedState) socket.abort();
}

void TemporaryBrowserSsoSession::cancel()
{
    stopBrowser();
    silent = false;
    savedCookies = {};
    callbackDelivered = false;
    resourceTabClosed = false;
    portalOpened = false;
    resourceOnly = false;
    resourceDataFile.clear();
    if (process.state() == QProcess::NotRunning)
    {
        profile.reset();
    }
}

void TemporaryBrowserSsoSession::resourceTabWasClosed()
{
    // Leave other tabs running. An explicit request can create a new portal tab.
    resourceTabClosed = true;
    sessionId.clear();
    contextId.clear();
    interceptId.clear();
    replies.clear();
    timeout.stop();
    // Zen may retain a blank startup window after the last visible window
    // closes. Only retire an unchanged, original blank with no other tabs.
    if (!startupBlanks.isEmpty())
    {
        QTimer::singleShot(500, this, [this]()
        {
            if (!active || !resourceTabClosed || startupBlanks.isEmpty()) return;
            send("browsingContext.getTree", {{"maxDepth", 0}}, [this](const QJsonObject &result)
            {
                if (!resourceTabClosed) return;
                const auto pages = result.value("contexts").toArray();
                if (pages.size() != 1) return;
                const auto page = pages.first().toObject();
                if (page.value("url") == "about:blank" && startupBlanks.contains(page.value("context").toString()))
                    browserClosed({});
            }, false);
        });
    }
}

void TemporaryBrowserSsoSession::browserClosed(const QString &loginError)
{
    if (!active) return;
    if (!callbackDelivered)
    {
        fail(loginError);
        return;
    }
    // Qt is still dispatching the socket/process close. Tear down after it unwinds.
    active = false;
    QTimer::singleShot(0, this, [this]() { if (!active) cancel(); });
}

void TemporaryBrowserSsoSession::fail(const QString &message)
{
    if (active)
    {
        if (silent && callback.isEmpty())
        {
            showInteractiveBrowser();
            return;
        }
        cancel();
        emit failed(message);
    }
}
