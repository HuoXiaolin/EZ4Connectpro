#include <QFileInfo>
#include <QFileDialog>
#include <QDesktopServices>
#include <QMessageBox>
#include <QHostAddress>
#include <QStandardPaths>
#include <QScreen>
#include <QStyle>
#include <QTemporaryDir>

#include "settingwindow.h"

#include "application/vpnprofile.h"
#include "ui_settingwindow.h"
#include "application/applicationconstants.h"
#include "application/defaultsettings.h"
#include "infrastructure/storage/applicationpaths.h"
#include "presentation/presentationhelpers.h"
#include "presentation/dialogs/gatewayinput.h"

SettingWindow::SettingWindow(QWidget *parent, QSettings *inputSettings, const QString &profileId) :
    QDialog(parent),
    ui(new Ui::SettingWindow)
{
    ui->setupUi(this);

    this->settings = inputSettings;
    this->profileId = profileId;

    setWindowModality(Qt::WindowModal);
    setAttribute(Qt::WA_DeleteOnClose);
    setMinimumSize(580, 395);
    resize(width(), qBound(395, screen()->availableGeometry().height() - 90, 610));
    const auto name = readVpnProfile(*settings, profileId).name;
    ui->dialogHeading->setTextFormat(Qt::PlainText);
    ui->dialogHeading->setToolTip(name);
    ui->dialogHeading->setText("编辑配置  /  " + ui->dialogHeading->fontMetrics().elidedText(name, Qt::ElideRight, 350));
    ui->buttonBox->button(QDialogButtonBox::Cancel)->setText("取消");
    ui->buttonBox->button(QDialogButtonBox::Apply)->setText("应用");
    auto *saveButton = ui->buttonBox->button(QDialogButtonBox::Ok);
    saveButton->setText("保存");
    PresentationHelpers::markPrimary(saveButton);
    ui->serverPortSpinBox->setMaximumWidth(112);
    ui->footer->setStretch(0, 1);
    for (auto *page : findChildren<QScrollArea *>())
    {
        page->viewport()->setAutoFillBackground(false);
        page->widget()->setAutoFillBackground(false);
    }
    saveButton->setDefault(true);
    for (auto *button : findChildren<QPushButton *>()) button->setAutoDefault(button == saveButton);
    for (auto *edit : findChildren<QSpinBox *>()) edit->installEventFilter(this);
    ui->ssoBrowserModeCombo->installEventFilter(this);

    ui->ssoBrowserModeCombo->addItem("临时浏览器配置", "temporary");
    ui->ssoBrowserModeCombo->addItem("系统默认浏览器 · 需回传扩展", "system");
    loadSettings(settings);
    for (auto *button : {ui->autoIntranetRoutesCheckBox, ui->tunCheckBox, ui->dnsHijackCheckBox})
    {
        connect(button, &QCheckBox::toggled, this, &SettingWindow::updateRoutingControls);
    }
    for (auto *button : findChildren<QRadioButton *>())
    {
        connect(button, &QRadioButton::toggled, this, &SettingWindow::updateAuthentication);
    }
    connect(ui->ssoBrowserModeCombo, &QComboBox::currentIndexChanged, this, &SettingWindow::updateAuthentication);
    connect(ui->keepAliveCheckBox, &QCheckBox::toggled, ui->keepAliveUrlLineEdit, &QLineEdit::setEnabled);
    connect(ui->serverAddressLineEdit, &QLineEdit::editingFinished, this, [this]() {
        normalizeGateway(ui->serverAddressLineEdit, ui->serverPortSpinBox);
    });
    for (auto *input : findChildren<QLineEdit *>())
        connect(input, &QLineEdit::textEdited, ui->settingsFeedback, &QLabel::clear);
    for (auto *input : findChildren<QSpinBox *>())
        connect(input, &QSpinBox::valueChanged, ui->settingsFeedback, &QLabel::clear);
    for (auto *button : findChildren<QAbstractButton *>())
        connect(button, &QAbstractButton::toggled, ui->settingsFeedback, &QLabel::clear);
    connect(ui->ssoBrowserModeCombo, &QComboBox::currentIndexChanged, ui->settingsFeedback, &QLabel::clear);

    connect(ui->openLogDirectoryPushButton, &QPushButton::clicked, this, [this]()
    {
        if (!QDesktopServices::openUrl(
                QUrl::fromLocalFile(ApplicationPaths::logDirectory())
            ))
        {
            QMessageBox::warning(this, "日志目录", "无法打开日志目录。");
        }
    });

    connect(ui->portForwardingPushButton, &QPushButton::clicked,
            [&]()
            {
                extraSettingWindow = new ExtraSettingWindow(this);
                extraSettingWindow->setup(tcpPortForwarding, udpPortForwarding, customDNS, customProxyDomain, extraArguments);

                connect(extraSettingWindow, &ExtraSettingWindow::applied, this,
				[&](const QString& tcpForwarding, const QString& udpForwarding, const QString& customDNS_, const QString& customProxyDomain_, const QString& extraArg)
                    {
                        tcpPortForwarding = tcpForwarding;
                        udpPortForwarding = udpForwarding;
						customDNS = customDNS_;
						customProxyDomain = customProxyDomain_;
						extraArguments = extraArg;
                        feedback("高级规则已修改，请保存当前线路。");
                    });

                extraSettingWindow->show();
            });

    connect(saveButton, &QPushButton::clicked, this, [this]() { save(true); });
    connect(ui->buttonBox->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, [this]() { save(false); });

    connect(ui->resetDefaultPushButton, &QPushButton::clicked,
        [&]()
        {
            if (QMessageBox::warning(this, "恢复此线路默认值",
                "保留线路名称、网关、协议和代理端口，重置其他设置及登录信息。\n点击「保存」或「应用」后生效。",
                QMessageBox::Ok | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Ok) return;
            QTemporaryDir scratch;
            if (!scratch.isValid()) return feedback("无法准备默认配置。", true);
            QSettings defaults(scratch.filePath("defaults.ini"), QSettings::IniFormat);
            DefaultSettings::reset(defaults);
            const auto profile = readVpnProfile(*settings, this->profileId);
            writeVpnProfile(defaults, profile);
            defaults.setValue("ZJUConnect/SOCKS5Port", profile.socksPort);
            defaults.setValue("ZJUConnect/HTTPPort", profile.httpPort);
            defaults.remove("ZJUConnect/LoginDomain");
            loadSettings(&defaults);
            feedback("已载入默认值，尚未保存。");
        });

    connect(ui->passwordVisibleCheckBox, &QCheckBox::checkStateChanged,
        [&](Qt::CheckState state)
        {
            ui->passwordLineEdit->setEchoMode(state == Qt::Checked ? QLineEdit::Normal : QLineEdit::Password);
        });

    connect(ui->totpSecretVisibleCheckBox, &QCheckBox::checkStateChanged,
        [&](Qt::CheckState state)
        {
            ui->totpSecretLineEdit->setEchoMode(state == Qt::Checked ? QLineEdit::Normal : QLineEdit::Password);
        });

    connect(ui->certPasswordVisibleCheckBox, &QCheckBox::checkStateChanged,
        [&](Qt::CheckState state)
        {
            ui->certPasswordLineEdit->setEchoMode(state == Qt::Checked ? QLineEdit::Normal : QLineEdit::Password);
        });

    connect(ui->certFileBrowseButton, &QPushButton::clicked,
        [&]()
        {
            QString filename = QFileDialog::getOpenFileName(this, "选择证书文件",
                QStandardPaths::writableLocation(QStandardPaths::HomeLocation),
                "P12 Certificate(*.p12 *.pfx);;All Files(*.*)");
            if (!filename.isEmpty())
            {
                ui->certFileLineEdit->setText(filename);
            }
        });

    connect(ui->authSelectPushButton, &QPushButton::clicked, this, [&]() {
        if (!validateGateway()) return;
        authInfoWindow = new AuthInfoWindow(this);
        connect(authInfoWindow, &AuthInfoWindow::finishAuthInfo, this,
                [&](const QString &authType, const QString &loginDomain, const QString &loginUrl) {
                    if (authType == "auth/cas")
                    {
                        ui->casRadioButton->setChecked(true);
                        ui->loginUrlLineEdit->setText(loginUrl);
                    }
                    else if (authType == "auth/httpsOauth2")
                    {
                        ui->oauth2RadioButton->setChecked(true);
                        ui->loginUrlLineEdit->setText(loginUrl);
                    }
                    else if (authType == "auth/smsCheckCode")
                    {
                        ui->smsCheckCodeRadioButton->setChecked(true);
                    }
                    else
                    {
                        ui->pswRadioButton->setChecked(true);
                    }
                    ui->loginDomainLineEdit->setText(loginDomain);
        });
        authInfoWindow->fetchAuthInfo(ui->serverAddressLineEdit->text(), ui->serverPortSpinBox->value());
        authInfoWindow->show();
    });
}

SettingWindow::~SettingWindow()
{
    delete ui;
}

bool SettingWindow::shouldCheckCredential()
{
    // An empty pair is valid: the connection flow will ask for it at login.
    const bool passwordLogin = ui->atrustRadioButton->isChecked() ? ui->pswRadioButton->isChecked()
        : ui->certFileLineEdit->text().trimmed().isEmpty();
    return passwordLogin && (!ui->usernameLineEdit->text().isEmpty() || !ui->passwordLineEdit->text().isEmpty());
}

bool SettingWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::Wheel && !static_cast<QWidget *>(watched)->hasFocus())
    {
        event->ignore();
        return true;
    }
    return QDialog::eventFilter(watched, event);
}

void SettingWindow::feedback(const QString &text, bool error)
{
    auto *label = ui->settingsFeedback;
    label->setText(text);
    label->setProperty("error", error);
    label->style()->unpolish(label);
    label->style()->polish(label);
}

bool SettingWindow::validateGateway()
{
    if (normalizeGateway(ui->serverAddressLineEdit, ui->serverPortSpinBox)) return true;
    ui->tabWidget->setCurrentWidget(ui->loginTab);
    ui->serverAddressLineEdit->setFocus();
    feedback("请填写有效网关，去掉路径和查询参数。", true);
    return false;
}

void SettingWindow::save(bool closeAfterSave)
{
    if (!validateGateway()) return;
    if (ui->socks5PortSpinBox->value() == ui->httpPortSpinBox->value())
    {
        ui->tabWidget->setCurrentWidget(ui->routingTab);
        ui->httpPortSpinBox->setFocus();
        ui->httpPortSpinBox->selectAll();
        return feedback("HTTP 和 SOCKS5 需要不同的端口。", true);
    }
    if (ui->tunCheckBox->isChecked() && ui->tcpTunnelModeCheckBox->isChecked())
    {
        ui->tabWidget->setCurrentWidget(ui->advancedTab);
        ui->tcpTunnelModeCheckBox->setFocus();
        return feedback("使用 TUN 时请取消「禁用 L3 隧道」。", true);
    }
    if (shouldCheckCredential() && !PresentationHelpers::confirmCredentials(
            ui->usernameLineEdit->text(), ui->passwordLineEdit->text())) return;
    const bool authChanged = isAuthSettingChanged();
    applySettings();
    if (settings->status() != QSettings::NoError) return feedback("保存失败，请检查配置目录权限。", true);
    if (authChanged) ApplicationPaths::clearClientData(profileId);
    if (closeAfterSave) accept();
    else feedback("已应用到当前线路。");
}

void SettingWindow::updateAuthentication()
{
    const bool atrust = ui->atrustRadioButton->isChecked();
    const bool sso = ui->casRadioButton->isChecked() || ui->oauth2RadioButton->isChecked();
    const bool sms = ui->smsCheckCodeRadioButton->isChecked();
    ui->authInfoGroupBox->setVisible(atrust);
    ui->extraAuthGroupBox->setVisible(!atrust);
    ui->credentialGroup->setVisible(!atrust || ui->pswRadioButton->isChecked());
    ui->ssoBrowserModeLabel->setVisible(sso);
    ui->ssoBrowserModeCombo->setVisible(sso);
    ui->label_4->setVisible(sso);
    ui->loginUrlLineEdit->setVisible(sso);
    for (auto *label : {ui->label_5, ui->label_6, ui->label_7}) label->setVisible(sms);
    ui->countryCodeLineEdit->setVisible(sms);
    ui->phoneNumberLineEdit->setVisible(sms);
    ui->authHint->setText(sso ? (ui->ssoBrowserModeCombo->currentData() == "system"
        ? "系统默认浏览器需要启用回传扩展。已有会话有效时会直接连接。"
        : "需要认证时才打开临时浏览器，无需安装回传扩展。")
        : sms ? "留空时，连接前会提示输入手机号码。" : "可在连接时输入账号和密码。");
}

void SettingWindow::loadSettings(const QSettings *settings)
{
    ui->configVersionLabel->setText(
        "当前配置文件版本：" + QString::number(settings->value("Common/ConfigVersion").toInt()) +
        "\n程序配置文件版本：" +
        QString::number(ApplicationConstants::ConfigVersion)
    );
    ui->usernameLineEdit->setText(settings->value("Credential/Username").toString());
    ui->passwordLineEdit->setText(
        QByteArray::fromBase64(settings->value("Credential/Password").toString().toUtf8())
    );
    ui->totpSecretLineEdit->setText(settings->value("Credential/TOTPSecret").toString());
    ui->certFileLineEdit->setText(settings->value("Credential/CertFile").toString());
    ui->certPasswordLineEdit->setText(
        QByteArray::fromBase64(settings->value("Credential/CertPassword").toString().toUtf8())
    );
    ui->credentialsAsArgumentsCheckBox->setChecked(
        settings->value("ZJUConnect/CredentialsAsArguments", false).toBool()
    );

    ui->checkUpdateAfterStartCheckBox->setChecked(settings->value("Common/CheckUpdateAfterStart").toBool());
    ui->autoIntranetRoutesCheckBox->setChecked(automaticIntranetRoutesEnabled(*settings));
    ui->autoIntranetRoutesCheckBox->setToolTip("认证后启动虚拟网卡并应用网关下发的内网路由。");
    ui->reconnectTimeSpinBox->setValue(settings->value("Common/ReconnectTime").toInt());
    ui->autoReconnectCheckBox->setChecked(settings->value("Common/AutoReconnect").toBool());
	ui->systemProxyBypassLineEdit->setText(settings->value("Common/SystemProxyBypass").toString());
    const bool advancedNetwork = advancedNetworkOptionsEnabled(*settings);
    ui->serverAddressLineEdit->setText(settings->value("ZJUConnect/ServerAddress").toString());
    ui->serverPortSpinBox->setValue(settings->value("ZJUConnect/ServerPort").toInt());
    ui->dnsLineEdit->setText(settings->value("ZJUConnect/DNS").toString());
    ui->dnsAutoCheckBox->setChecked(settings->value("ZJUConnect/DNSAuto").toBool());
    ui->secondaryDnsLineEdit->setText(settings->value("ZJUConnect/SecondaryDNS").toString());
    ui->localDnsServerLineEdit->setText(
        advancedNetwork ? settings->value("ZJUConnect/LocalDNSServer").toString() : QString{}
    );
    ui->dnsServerBindLineEdit->setText(
        advancedNetwork ? settings->value("ZJUConnect/DNSServerBind").toString() : QString{}
    );
    ui->dnsTTLSpinBox->setValue(settings->value("ZJUConnect/DNSTTL").toInt());
    const auto profile = readVpnProfile(*settings, profileId);
    ui->socks5PortSpinBox->setValue(profile.socksPort);
    ui->httpPortSpinBox->setValue(profile.httpPort);
    ui->shadowsocksUrlLineEdit->setText(advancedNetwork ? settings->value("ZJUConnect/ShadowsocksURL").toString() : QString{});
    ui->dialDirectProxyLineEdit->setText(advancedNetwork ? settings->value("ZJUConnect/DialDirectProxy").toString() : QString{});
    ui->updateBestNodesIntervalSpinBox->setValue(
        settings->value("ZJUConnect/UpdateBestNodesInterval", 300).toInt());

    if (profile.protocolId == "atrust")
        ui->atrustRadioButton->setChecked(true);
    else
        ui->easyconnectRadioButton->setChecked(true);
    ui->loginDomainLineEdit->setText(settings->value("ZJUConnect/LoginDomain").toString());
    auto authType = settings->value("ZJUConnect/AuthType").toString();
    if (authType == "smsCheckCode")
        ui->smsCheckCodeRadioButton->setChecked(true);
    else if (authType == "cas")
        ui->casRadioButton->setChecked(true);
    else if (authType == "httpsOauth2")
        ui->oauth2RadioButton->setChecked(true);
    else
        ui->pswRadioButton->setChecked(true);
    ui->loginUrlLineEdit->setText(settings->value("ZJUConnect/LoginURL").toString());
    ui->ssoBrowserModeCombo->setCurrentIndex(settings->value(ApplicationConstants::SsoBrowserModeKey).toString() == "system" ? 1 : 0);
    ui->countryCodeLineEdit->setText(settings->value("ZJUConnect/PhoneCountryCode").toString());
    ui->phoneNumberLineEdit->setText(settings->value("ZJUConnect/PhoneNumber").toString());

    ui->multiLineCheckBox->setChecked(settings->value("ZJUConnect/MultiLine").toBool());
    ui->keepAliveCheckBox->setChecked(settings->value("ZJUConnect/KeepAlive").toBool());
    ui->keepAliveUrlLineEdit->setText(settings->value("ZJUConnect/KeepAliveURL", "").toString());
    ui->bindInterfaceLineEdit->setText(settings->value("ZJUConnect/BindInterface", "").toString());
    ui->outsideAccessCheckBox->setChecked(advancedNetwork && settings->value("ZJUConnect/OutsideAccess").toBool());

    ui->skipDomainResourceCheckBox->setChecked(settings->value("ZJUConnect/SkipDomainResource").toBool());
    ui->disableServerConfigCheckBox->setChecked(settings->value("ZJUConnect/DisableServerConfig").toBool());
    ui->proxyAllCheckBox->setChecked(settings->value("ZJUConnect/ProxyAll").toBool());
    
    ui->zjuDefaultCheckBox->setChecked(settings->value("ZJUConnect/ZJUDefault").toBool());
    ui->disableDNSCheckBox->setChecked(settings->value("ZJUConnect/DisableZJUDNS").toBool());
    ui->detailedDebugCheckBox->setChecked(settings->value("ZJUConnect/Debug").toBool());
    ui->debugPcapCheckBox->setChecked(
        settings->value("ZJUConnect/DebugPCAP", false).toBool()
    );
    ui->debugTlsLogCheckBox->setChecked(
        settings->value("ZJUConnect/DebugTLSLog", false).toBool()
    );

    ui->tunCheckBox->setChecked(tunEnabled(*settings));
    ui->tunCheckBox->setToolTip("开启后使用虚拟网卡。关闭后只启动本地代理。");
    ui->routeCheckBox->setChecked(settings->value("ZJUConnect/AddRoute").toBool());
    ui->dnsHijackCheckBox->setChecked(settings->value("ZJUConnect/DNSHijack").toBool());
    ui->fakeIPCheckBox->setChecked(settings->value("ZJUConnect/FakeIP").toBool());
    ui->tcpTunnelModeCheckBox->setChecked(advancedNetwork && settings->value("ZJUConnect/TCPTunnelMode").toBool());
    ui->autoDetectInterfaceCheckBox->setChecked(settings->value("ZJUConnect/AutoDetectInterface", false).toBool());

    tcpPortForwarding = advancedNetwork ? settings->value("ZJUConnect/TCPPortForwarding").toString() : QString{};
    udpPortForwarding = advancedNetwork ? settings->value("ZJUConnect/UDPPortForwarding").toString() : QString{};
	customDNS = settings->value("ZJUConnect/CustomDNS").toString();
	customProxyDomain = settings->value("ZJUConnect/CustomProxyDomain").toString();
    extraArguments = advancedNetwork ? settings->value("ZJUConnect/ExtraArguments").toString() : QString{};

    updateAuthentication();
    updateRoutingControls();
    ui->keepAliveUrlLineEdit->setEnabled(ui->keepAliveCheckBox->isChecked());

	ui->dnsLineEdit->setDisabled(ui->dnsAutoCheckBox->isChecked());
}

void SettingWindow::updateRoutingControls()
{
    const bool hasTun = ui->tunCheckBox->isChecked();
    ui->routeHint->setText(!hasTun ? "仅启动本地代理。连接后可自行设置系统代理，已有代理保持不变。"
        : ui->autoIntranetRoutesCheckBox->isChecked() ? "连接时申请管理员权限，自动添加网关下发的内网路由。"
        : "使用虚拟网卡，是否添加路由由下方选项决定。");
    ui->autoIntranetRoutesCheckBox->setEnabled(hasTun);
    ui->routeCheckBox->setEnabled(hasTun && !ui->autoIntranetRoutesCheckBox->isChecked());
    ui->dnsHijackCheckBox->setEnabled(hasTun);
    ui->fakeIPCheckBox->setEnabled(hasTun && ui->dnsHijackCheckBox->isChecked());
}

void SettingWindow::applySettings()
{
    settings->setValue("Credential/Username", ui->usernameLineEdit->text());
    settings->setValue("Credential/Password", QString(ui->passwordLineEdit->text().toUtf8().toBase64()));
    settings->setValue("Credential/TOTPSecret", ui->totpSecretLineEdit->text());
    const QString certificate = ui->certFileLineEdit->text().trimmed();
    settings->setValue("Credential/CertFile", certificate);
    settings->setValue("Credential/CertPassword", QString(ui->certPasswordLineEdit->text().toUtf8().toBase64()));
    settings->setValue(
        "ZJUConnect/CredentialsAsArguments",
        ui->credentialsAsArgumentsCheckBox->isChecked()
    );

    settings->setValue("Common/CheckUpdateAfterStart", ui->checkUpdateAfterStartCheckBox->isChecked());
    settings->setValue("Common/AutoIntranetRoutes", ui->autoIntranetRoutesCheckBox->isChecked());
    settings->remove("Common/AutoBrowserProxy");
    settings->remove("Common/AutoSetProxy");
    settings->remove("Common/ProxyMode");
    settings->setValue("Common/ReconnectTime", ui->reconnectTimeSpinBox->value());
    settings->setValue("Common/AutoReconnect", ui->autoReconnectCheckBox->isChecked());
    settings->setValue("Common/SystemProxyBypass", ui->systemProxyBypassLineEdit->text());


    settings->setValue("ZJUConnect/ServerAddress", ui->serverAddressLineEdit->text());
    settings->setValue("ZJUConnect/ServerPort", ui->serverPortSpinBox->value());
    settings->setValue("ZJUConnect/DNS", ui->dnsLineEdit->text());
    settings->setValue("ZJUConnect/DNSAuto", ui->dnsAutoCheckBox->isChecked());
    settings->setValue("ZJUConnect/SecondaryDNS", ui->secondaryDnsLineEdit->text());
    settings->setValue(
        "ZJUConnect/LocalDNSServer",
        ui->localDnsServerLineEdit->text().trimmed()
    );
    settings->setValue(
        "ZJUConnect/DNSServerBind",
        ui->dnsServerBindLineEdit->text().trimmed()
    );
    settings->setValue("ZJUConnect/DNSTTL", ui->dnsTTLSpinBox->value());
    settings->setValue("ZJUConnect/SOCKS5Port", ui->socks5PortSpinBox->value());
    settings->setValue("ZJUConnect/HTTPPort", ui->httpPortSpinBox->value());
    settings->setValue("ZJUConnect/ShadowsocksURL", ui->shadowsocksUrlLineEdit->text());
    settings->setValue("ZJUConnect/DialDirectProxy", ui->dialDirectProxyLineEdit->text());
    settings->setValue("ZJUConnect/UpdateBestNodesInterval", ui->updateBestNodesIntervalSpinBox->value());

    settings->setValue("ZJUConnect/Protocol", ui->atrustRadioButton->isChecked() ? "atrust" : "easyconnect");
    settings->setValue(
        "ZJUConnect/EasyConnectAuthType",
        certificate.isEmpty() ? "password" : "certificate"
    );
    settings->setValue("ZJUConnect/LoginDomain", ui->loginDomainLineEdit->text());
    QString authType;
    if (ui->smsCheckCodeRadioButton->isChecked())
        authType = "smsCheckCode";
    else if (ui->casRadioButton->isChecked())
        authType = "cas";
    else if (ui->oauth2RadioButton->isChecked())
        authType = "httpsOauth2";
    else
        authType = "psw";
    settings->setValue("ZJUConnect/AuthType", authType);
    settings->setValue("ZJUConnect/LoginURL", ui->loginUrlLineEdit->text());
    settings->setValue(ApplicationConstants::SsoBrowserModeKey, ui->ssoBrowserModeCombo->currentData().toString());
    settings->setValue("ZJUConnect/PhoneCountryCode", ui->countryCodeLineEdit->text());
    settings->setValue("ZJUConnect/PhoneNumber", ui->phoneNumberLineEdit->text());

    settings->setValue("ZJUConnect/MultiLine", ui->multiLineCheckBox->isChecked());
    settings->setValue("ZJUConnect/KeepAlive", ui->keepAliveCheckBox->isChecked());
    settings->setValue("ZJUConnect/KeepAliveURL", ui->keepAliveUrlLineEdit->text().trimmed());
    settings->setValue("ZJUConnect/BindInterface", ui->bindInterfaceLineEdit->text().trimmed());
    settings->setValue("ZJUConnect/OutsideAccess", ui->outsideAccessCheckBox->isChecked());

    settings->setValue("ZJUConnect/SkipDomainResource", ui->skipDomainResourceCheckBox->isChecked());
    settings->setValue("ZJUConnect/DisableServerConfig", ui->disableServerConfigCheckBox->isChecked());
    settings->setValue("ZJUConnect/ProxyAll", ui->proxyAllCheckBox->isChecked());

    settings->setValue("ZJUConnect/DisableZJUDNS", ui->disableDNSCheckBox->isChecked());
    settings->setValue("ZJUConnect/ZJUDefault", ui->zjuDefaultCheckBox->isChecked());
    settings->setValue("ZJUConnect/Debug", ui->detailedDebugCheckBox->isChecked());
    settings->setValue("ZJUConnect/DebugPCAP", ui->debugPcapCheckBox->isChecked());
    settings->setValue("ZJUConnect/DebugTLSLog", ui->debugTlsLogCheckBox->isChecked());

    settings->setValue("ZJUConnect/TunEnabled", ui->tunCheckBox->isChecked());
    settings->remove("ZJUConnect/EnableTun");
    settings->remove("ZJUConnect/TUNMode");
    settings->setValue("ZJUConnect/AddRoute", ui->routeCheckBox->isChecked());
    settings->setValue("ZJUConnect/DNSHijack", ui->dnsHijackCheckBox->isChecked());
    settings->setValue("ZJUConnect/FakeIP", ui->fakeIPCheckBox->isChecked());
    settings->setValue("ZJUConnect/TCPTunnelMode", ui->tcpTunnelModeCheckBox->isChecked());
    settings->setValue("ZJUConnect/AutoDetectInterface", ui->autoDetectInterfaceCheckBox->isChecked());


    settings->setValue("ZJUConnect/TCPPortForwarding", tcpPortForwarding);
    settings->setValue("ZJUConnect/UDPPortForwarding", udpPortForwarding);
    settings->setValue("ZJUConnect/CustomDNS", customDNS);
    settings->setValue("ZJUConnect/CustomProxyDomain", customProxyDomain);
    settings->setValue("ZJUConnect/ExtraArguments", extraArguments);

    settings->setValue(
        "Common/ConfigVersion",
        ApplicationConstants::ConfigVersion
    );

    settings->sync();
}

bool SettingWindow::isAuthSettingChanged()
{
    if (ui->atrustRadioButton->isChecked() == false &&
        settings->value("ZJUConnect/Protocol").toString() != "atrust")
        return false;
    if (ui->atrustRadioButton->isChecked() == true &&
        settings->value("ZJUConnect/Protocol").toString() != "atrust")
        return true;
    QString currentAuthType;
    if (ui->casRadioButton->isChecked())
        currentAuthType = "cas";
    else if (ui->oauth2RadioButton->isChecked())
        currentAuthType = "httpsOauth2";
    else if (ui->smsCheckCodeRadioButton->isChecked())
        currentAuthType = "smsCheckCode";
    else
        currentAuthType = "psw";

    return !ui->atrustRadioButton->isChecked() ||
           currentAuthType != settings->value("ZJUConnect/AuthType").toString() ||
           ui->loginDomainLineEdit->text() != settings->value("ZJUConnect/LoginDomain").toString() ||
           ((currentAuthType == "cas" || currentAuthType == "httpsOauth2") &&
            ui->loginUrlLineEdit->text() != settings->value("ZJUConnect/LoginURL").toString()) ||
           ui->serverAddressLineEdit->text() != settings->value("ZJUConnect/ServerAddress").toString() ||
           ui->serverPortSpinBox->value() != settings->value("ZJUConnect/ServerPort").toInt();
}
