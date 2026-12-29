#ifndef TEMPORARYBROWSERSSOSESSION_H
#define TEMPORARYBROWSERSSOSESSION_H

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QProcess>
#include <QSet>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QTimer>
#include <QUrl>
#include <QWebSocket>

#include <functional>
#include <memory>

class TemporaryBrowserSsoSession : public QObject
{
    Q_OBJECT

public:
    enum class LaunchMode { ShowWindow, RestoreInBackground };

    explicit TemporaryBrowserSsoSession(QObject *parent = nullptr);
    ~TemporaryBrowserSsoSession() override;

    static QStringList availableBrowsers();
    static QString browserName(const QString &program);
    void start(const QUrl &loginUrl, const QUrl &gateway, const QString &browser = {}, const QString &loginCache = {},
               bool keepForResources = false, LaunchMode mode = LaunchMode::RestoreInBackground);
    void showLoginPage();
    void openResources(const QString &clientDataFile);
    void startResources(const QUrl &gateway, const QString &clientDataFile, const QString &browser = {});
    bool isActive() const { return active; }
    bool hasResourceTab() const { return active && callbackDelivered && !resourceTabClosed; }
    void cancel();

signals:
    void callbackReceived(const QByteArray &url);
    void failed(const QString &message);
    void restoringLogin();
    void interactionRequired();
    void openingLoginPage();
    void loginPageReady();
    void loginPageSlow();
    void resourcesOpened();

private:
    using Reply = std::function<void(const QJsonObject &)>;

    void readBrowserOutput();
    void findChromiumEndpoint();
    void openEndpoint(const QString &host, int port, const QString &path);
    void findLoginPage();
    void createPage();
    void attachPage(const QString &target);
    void attachChromiumPage(const QString &target);
    void enableInterception();
    void navigate();
    void loginDocumentLoaded(const QUrl &url);
    void restoreCookiesAndNavigate();
    void launchBrowser();
    bool prepareStartPage();
    void stopBrowser();
    void showInteractiveBrowser();
    void saveCookiesAndComplete();
    void complete();
    void send(const QString &method, const QJsonObject &params = {}, Reply reply = {}, bool required = true);
    void handleMessage(const QString &message);
    void handleRequest(const QJsonObject &event);
    void resourceTabWasClosed();
    void browserClosed(const QString &loginError);
    void fail(const QString &message);

    std::unique_ptr<QTemporaryDir> profile;
    QProcess process;
    QWebSocket socket;
    QTimer poll;
    QTimer pageRetry;
    QTimer timeout;
    QTimer silentTimeout;
    QTimer saveTimeout;
    QTimer loadNotice;
    QUrl startPage;
    std::unique_ptr<QTcpServer> startServer;
    QUrl loginUrl;
    QUrl gateway;
    QByteArray browserOutput;
    QByteArray callback;
    QHash<int, Reply> replies;
    QString sessionId;
    QSet<QString> startupBlanks;
    QString contextId;
    QString interceptId;
    QString browserProgram;
    QString cachePath;
    QString resourceDataFile;
    QJsonArray savedCookies;
    int nextCommand = 0;
    int pageAttempts = 0;
    bool navigating = false;
    bool pageReady = false;
    bool gecko = false;
    bool active = false;
    bool silent = false;
    bool keepForResources = false;
    bool callbackDelivered = false;
    bool resourceTabClosed = false;
    bool portalOpened = false;
    bool resourceOnly = false;
};

#endif // TEMPORARYBROWSERSSOSESSION_H
