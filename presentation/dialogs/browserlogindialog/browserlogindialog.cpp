#include "browserlogindialog.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include "infrastructure/browser/temporarybrowserssosession.h"

BrowserLoginDialog::BrowserLoginDialog(bool systemDefault, QWidget *parent) : QDialog(parent)
{
    setObjectName("browserLoginDialog");
    setAttribute(Qt::WA_DeleteOnClose);
    setMinimumWidth(388);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 18, 20, 18);
    layout->setSpacing(12);

    title = new QLabel(this);
    title->setObjectName("ssoStatusTitle");
    title->setTextFormat(Qt::PlainText);
    layout->addWidget(title);
    detail = new QLabel(this);
    detail->setObjectName("ssoStatusDetail");
    detail->setTextFormat(Qt::PlainText);
    detail->setWordWrap(true);
    detail->setMinimumHeight(detail->fontMetrics().lineSpacing() * 2 + 4);
    detail->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    layout->addWidget(detail);

    auto *choice = new QHBoxLayout;
    auto *label = new QLabel("本次登录", this);
    choice->addWidget(label);
    mode = new QComboBox(this);
    mode->setObjectName("ssoBrowserMode");
    label->setBuddy(mode);
    mode->setAccessibleName("选择本次登录使用的浏览器");
    mode->setToolTip("切换后重新打开认证页，只对本次登录生效。");
    const auto programs = TemporaryBrowserSsoSession::availableBrowsers();
    for (const auto &path : programs)
        mode->addItem(TemporaryBrowserSsoSession::browserName(path) + " · 临时配置", path);
    if (programs.isEmpty()) mode->addItem("临时浏览器配置", QString{});
    mode->addItem("系统默认浏览器 · 需扩展", "system");
    if (systemDefault) mode->setCurrentIndex(mode->count() - 1);
    choice->addWidget(mode, 1);
    layout->addLayout(choice);

    extensionActions = new QWidget(this);
    auto *extensions = new QHBoxLayout(extensionActions);
    extensions->setContentsMargins(0, 0, 0, 0);
    extensions->addStretch();
    auto *exportExtension = new QPushButton("导出回传扩展", extensionActions);
    auto *copyLink = new QPushButton("复制登录链接", extensionActions);
    extensions->addWidget(exportExtension);
    extensions->addWidget(copyLink);
    layout->addWidget(extensionActions);

    auto *actions = new QHBoxLayout;
    showPage = new QPushButton("显示认证页", this);
    showPage->setObjectName("ssoShowPage");
    retry = new QPushButton("重新打开", this);
    retry->setObjectName("ssoRetry");
    auto *cancel = new QPushButton("取消登录", this);
    cancel->setObjectName("ssoCancel");
    for (auto *button : {showPage, retry, cancel, exportExtension, copyLink}) button->setAutoDefault(false);
    actions->addStretch();
    actions->addWidget(showPage);
    actions->addWidget(retry);
    actions->addWidget(cancel);
    layout->addLayout(actions);
    connect(mode, &QComboBox::currentIndexChanged, this, &BrowserLoginDialog::retryRequested);
    connect(showPage, &QPushButton::clicked, this, &BrowserLoginDialog::showPageRequested);
    connect(retry, &QPushButton::clicked, this, &BrowserLoginDialog::retryRequested);
    connect(copyLink, &QPushButton::clicked, this, &BrowserLoginDialog::copyLinkRequested);
    connect(exportExtension, &QPushButton::clicked, this, &BrowserLoginDialog::exportRequested);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
}

bool BrowserLoginDialog::useSystemBrowser() const
{
    return mode->currentData().toString() == "system";
}

QString BrowserLoginDialog::program() const
{
    return useSystemBrowser() ? QString{} : mode->currentData().toString();
}

void BrowserLoginDialog::setHint(const QString &message)
{
    detail->setText(message);
    adjustSize();
}

void BrowserLoginDialog::setStage(Stage stage, const QString &message)
{
    extensionActions->setVisible(useSystemBrowser());
    showPage->setVisible(stage == Stage::Opening || stage == Stage::Waiting || stage == Stage::Slow);
    const auto name = TemporaryBrowserSsoSession::browserName(program());
    switch (stage)
    {
    case Stage::Starting:
        title->setText("正在启动 " + name);
        setHint("正在准备独立的临时窗口，无需安装扩展。");
        break;
    case Stage::Opening:
        title->setText("正在打开认证页");
        setHint("请稍候。若看到浏览器欢迎页，可以点击「显示认证页」。");
        break;
    case Stage::Waiting:
        title->setText("请在 " + name + " 中完成认证");
        setHint("认证后自动连接。找不到网页时，点「显示认证页」。");
        break;
    case Stage::Slow:
        title->setText("认证页加载较慢");
        setHint("如果已看到登录表单，请继续认证。若仍是空白页，请重新打开或切换浏览器。");
        break;
    case Stage::System:
        title->setText("请在默认浏览器中登录");
        setHint("首次使用请加载回传扩展并刷新页面。选择临时配置可直接登录，无需扩展。");
        break;
    case Stage::Failed:
        title->setText("登录尚未完成");
        setHint(message);
        break;
    }
    if (!isVisible()) show();
    emit statusChanged(title->text());
}
