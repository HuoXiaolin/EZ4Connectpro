#include "vpnprofiledialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include "presentation/dialogs/authinfowindow/authinfowindow.h"
#include "presentation/dialogs/gatewayinput.h"
#include "presentation/presentationhelpers.h"

VpnProfileDialog::VpnProfileDialog(QWidget *parent, const QList<VpnProfile> &existing) : QDialog(parent)
{
    setObjectName("newLineDialog");
    setWindowTitle("新建线路");
    setMinimumWidth(510);
    for (const auto &profile : existing) names.append(profile.name);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(24, 20, 24, 20);
    layout->setSpacing(14);
    auto *title = new QLabel("新建线路", this);
    title->setObjectName("dialogHeading");
    layout->addWidget(title);
    auto *form = new QFormLayout;
    form->setVerticalSpacing(10);
    form->setHorizontalSpacing(20);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    layout->addLayout(form);

    nameEdit = new QLineEdit(this);
    nameEdit->setObjectName("vpnProfileNameEdit");
    nameEdit->setMaxLength(60);
    nameEdit->setPlaceholderText("例如 办公线路");
    protocolCombo = new QComboBox(this);
    protocolCombo->setObjectName("vpnProtocolCombo");
    const auto &protocols = vpnProtocolNames();
    for (auto it = protocols.cbegin(); it != protocols.cend(); ++it) protocolCombo->addItem(it.value(), it.key());
    serverEdit = new QLineEdit(this);
    serverEdit->setObjectName("vpnGatewayEdit");
    serverEdit->setPlaceholderText("域名、IP 或 https:// 地址");
    portEdit = new QSpinBox(this);
    portEdit->setObjectName("vpnGatewayPort");
    portEdit->setAccessibleName("网关端口");
    portEdit->setRange(1, 65535);
    portEdit->setValue(443);
    auto *gateway = new QHBoxLayout;
    gateway->setSpacing(8);
    portEdit->setMaximumWidth(106);
    gateway->addWidget(serverEdit, 1);
    gateway->addWidget(new QLabel("端口", this));
    gateway->addWidget(portEdit);
    form->addRow("线路名称", nameEdit);
    form->addRow("接入协议", protocolCombo);
    form->addRow("网关地址", gateway);

    authentication = new QComboBox(this);
    authentication->setObjectName("vpnAuthType");
    authentication->addItem("CAS 单点登录", "cas");
    authentication->addItem("OAuth2 登录", "httpsOauth2");
    authentication->addItem("账号密码", "psw");
    authentication->addItem("短信验证码", "smsCheckCode");
    auto *fetch = new QPushButton("从网关获取", this);
    fetch->setAutoDefault(false);
    auto *methods = new QHBoxLayout;
    methods->setSpacing(8);
    methods->addWidget(authentication, 1);
    methods->addWidget(fetch);
    form->addRow("认证方式", methods);
    domain = new QLineEdit(this);
    domain->setObjectName("vpnLoginDomain");
    domain->setPlaceholderText("可从网关获取，或填写管理员提供的登录域");
    form->addRow("登录域", domain);
    browser = new QComboBox(this);
    browser->setObjectName("vpnBrowserMode");
    browser->addItem("临时浏览器配置", "temporary");
    browser->addItem("系统默认浏览器 · 需回传扩展", "system");
    form->addRow("登录浏览器", browser);
    routing = new QComboBox(this);
    routing->setObjectName("vpnRouting");
    routing->addItem("TUN 自动路由", true);
    routing->addItem("本地代理", false);
    routing->setCurrentIndex(ProfileSetup{}.useTun ? 0 : 1);
    form->addRow("访问方式", routing);
    auto *caption = new QLabel(this);
    caption->setObjectName("dialogCaption");
    caption->setWordWrap(true);
    layout->addWidget(caption);
    help = new QLabel(this);
    help->setObjectName("validationMessage");
    help->setWordWrap(true);
    help->hide();
    layout->addWidget(help);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Save)->setText("创建线路");
    PresentationHelpers::markPrimary(buttons->button(QDialogButtonBox::Save));
    buttons->button(QDialogButtonBox::Cancel)->setText("取消");
    layout->addWidget(buttons);

    const auto refresh = [=, this]() {
        const bool atrust = protocolCombo->currentData() == "atrust";
        const auto method = authentication->currentData().toString();
        form->setRowVisible(methods, atrust);
        form->setRowVisible(domain, atrust);
        form->setRowVisible(browser, atrust && (method == "cas" || method == "httpsOauth2"));
        QString hint = routing->currentData().toBool()
            ? "连接时需要管理员权限，自动添加网关下发的内网路由。"
            : "启动本地代理，保留当前系统代理设置。";
        if (!atrust) hint += " 连接时输入账号密码，证书可在「编辑配置」中设置。";
        caption->setText(hint);
        help->hide();
        adjustSize();
    };
    connect(protocolCombo, &QComboBox::currentIndexChanged, this, refresh);
    connect(authentication, &QComboBox::currentIndexChanged, this, refresh);
    connect(routing, &QComboBox::currentIndexChanged, this, refresh);
    connect(serverEdit, &QLineEdit::editingFinished, this, [this]() { normalizeGateway(serverEdit, portEdit); });
    connect(serverEdit, &QLineEdit::textEdited, this, [this]() { loginUrl.clear(); help->hide(); });
    connect(nameEdit, &QLineEdit::textEdited, help, &QLabel::hide);
    connect(portEdit, &QSpinBox::valueChanged, this, [this]() { loginUrl.clear(); });
    connect(domain, &QLineEdit::textEdited, this, [this]() { loginUrl.clear(); });
    connect(authentication, &QComboBox::currentIndexChanged, this, [this]() { loginUrl.clear(); });
    connect(fetch, &QPushButton::clicked, this, [this]() {
        if (!checkGateway()) return;
        auto *dialog = new AuthInfoWindow(this);
        connect(dialog, &AuthInfoWindow::finishAuthInfo, this,
            [this](QString type, const QString &realm, const QString &url) {
                if (type.startsWith("auth/")) type.remove(0, 5);
                const int index = authentication->findData(type);
                if (index < 0)
                {
                    help->setText("此认证方式暂不支持，请选择其他方式。");
                    help->show();
                    return;
                }
                authentication->setCurrentIndex(index);
                domain->setText(realm);
                loginUrl = url;
                help->hide();
            });
        dialog->fetchAuthInfo(serverEdit->text(), portEdit->value());
        dialog->show();
    });
    connect(buttons, &QDialogButtonBox::accepted, this, &VpnProfileDialog::validateAndAccept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    refresh();
    nameEdit->setFocus();
}

VpnProfile VpnProfileDialog::profile() const { return editedProfile; }

ProfileSetup VpnProfileDialog::setup() const
{
    ProfileSetup setup;
    setup.useTun = routing->currentData().toBool();
    if (editedProfile.protocolId == "atrust")
    {
        setup.authType = authentication->currentData().toString();
        setup.loginDomain = domain->text().trimmed();
        setup.loginUrl = loginUrl;
        setup.browserMode = browser->currentData().toString();
    }
    return setup;
}

bool VpnProfileDialog::checkGateway()
{
    if (normalizeGateway(serverEdit, portEdit)) return true;
    serverEdit->setFocus();
    help->setText("请填写有效的网关地址，去掉登录路径和查询参数。");
    help->show();
    return false;
}

void VpnProfileDialog::validateAndAccept()
{
    const QString name = nameEdit->text().trimmed();
    if (name.isEmpty() || names.contains(name, Qt::CaseInsensitive))
    {
        nameEdit->setFocus();
        nameEdit->selectAll();
        help->setText(name.isEmpty() ? "请填写线路名称。" : "此名称已被使用，请换一个线路名称。");
        help->show();
        return;
    }
    if (!checkGateway()) return;
    editedProfile.name = name;
    editedProfile.protocolId = protocolCombo->currentData().toString();
    editedProfile.server = serverEdit->text();
    editedProfile.port = portEdit->value();
    accept();
}
