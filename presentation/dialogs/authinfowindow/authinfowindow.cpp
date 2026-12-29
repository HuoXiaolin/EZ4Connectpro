#include "authinfowindow.h"
#include "presentation/presentationhelpers.h"

#include "infrastructure/coreprocess/consoleoutputdecoder.h"
#include "infrastructure/coreprocess/coreexecutable.h"

#include <QMetaEnum>

#include <QDebug>
#include <QDialogButtonBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QPushButton>
#include <QKeyEvent>
#include <QProcess>

AuthInfoWindow::AuthInfoWindow(QWidget *parent)
    : QDialog(parent),
    ui(new Ui::AuthInfoWindow)
{
    ui->setupUi(this);

    setWindowModality(Qt::WindowModal);
    setAttribute(Qt::WA_DeleteOnClose);
    resize(500, 320);
    ui->verticalLayout->setContentsMargins(20, 18, 20, 16);
    ui->verticalLayout->setSpacing(12);
    ui->buttonBox->button(QDialogButtonBox::Ok)->setText("选择");
    PresentationHelpers::markPrimary(ui->buttonBox->button(QDialogButtonBox::Ok));
    ui->buttonBox->button(QDialogButtonBox::Cancel)->setText("取消");
    ui->authInfoListWidget->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    ui->authInfoListWidget->setTextElideMode(Qt::ElideRight);

    ui->buttonBox->button(QDialogButtonBox::Ok)->setEnabled(false);
    connect(
        ui->authInfoListWidget,
        &QListWidget::currentItemChanged,
        this,
        [this](QListWidgetItem *current)
        {
            ui->buttonBox->button(QDialogButtonBox::Ok)->setEnabled(
                current != nullptr
            );
        }
    );

    connect(this, &QDialog::accepted, [&]() {
        QListWidgetItem *selectedItem = ui->authInfoListWidget->currentItem();
        if (!selectedItem)
            return;
        emit finishAuthInfo(selectedItem->data(Qt::UserRole).toString(),
                            selectedItem->data(Qt::UserRole + 1).toString(),
                            selectedItem->data(Qt::UserRole + 2).toString());
    });

    proc_ = new QProcess(this);
    connect(proc_, &QProcess::readyReadStandardOutput, this,
            [this]() { stdoutBuf_ += proc_->readAllStandardOutput(); });
    connect(proc_, &QProcess::readyReadStandardError, this,
            [this]() { stdoutBuf_ += proc_->readAllStandardError(); });
    connect(proc_, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this](int exitCode, QProcess::ExitStatus exitStatus) {
                QString output = ConsoleOutputDecoder::decode(stdoutBuf_);
                QJsonParseError jsonError;
                QJsonDocument doc = QJsonDocument::fromJson(output.toUtf8(), &jsonError);
                if (jsonError.error != QJsonParseError::NoError)
                {
                    qWarning().noquote() << "解析可用认证方式失败：" + jsonError.errorString();
                    ui->label->setText("获取认证方式失败，请检查服务器信息后重试。");
                    return;
                }
                if (!doc.isArray())
                {
                    qWarning().noquote() << "解析可用认证方式失败：可用认证方式不是列表";
                    ui->label->setText("服务器没有返回有效的认证方式列表。");
                    return;
                }
                QJsonArray arr = doc.array();
                for (QJsonValueRef v : arr) {
                    QJsonObject obj = v.toObject();
                    QString authName = obj.value("authName").toString();
                    QString authType = obj.value("authType").toString();
                    QString loginDomain = obj.value("loginDomain").toString();
                    QString loginUrl = obj.value("loginUrl").toString();
                    const auto type = authType.section('/', -1);
                    const QString readable = type == "cas" ? "CAS 单点登录" : type == "httpsOauth2" ? "OAuth2 登录"
                        : type == "smsCheckCode" ? "短信验证码" : type == "psw" ? "账号密码" : type;
                    const QString description = loginDomain.isEmpty() ? readable : readable + " · 登录域 " + loginDomain;
                    auto *item = new QListWidgetItem(authName.isEmpty() ? description : authName + '\n' + description);
                    item->setToolTip(item->text());
                    item->setData(Qt::UserRole, authType);
                    item->setData(Qt::UserRole + 1, loginDomain);
                    item->setData(Qt::UserRole + 2, loginUrl);
                    ui->authInfoListWidget->addItem(item);
                }
                if (arr.size() == 1) ui->authInfoListWidget->setCurrentRow(0);
                ui->label->setText(
                    arr.isEmpty()
                        ? "服务器没有返回可用的认证方式。"
                        : "选择认证方式，双击可直接使用。"
                );
            });
    connect(proc_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        qWarning().noquote()
            << QString("获取可用认证方式失败：")
                   + QMetaEnum::fromType<QProcess::ProcessError>().valueToKey(error);
        ui->label->setText("获取认证方式失败，请检查核心程序和服务器信息。");
    });
}

AuthInfoWindow::~AuthInfoWindow()
{
    proc_->disconnect(this);
    if (proc_->state() != QProcess::NotRunning) proc_->kill();
    delete ui;
}

void AuthInfoWindow::fetchAuthInfo(const QString& serverAddress, int port)
{
    stdoutBuf_.clear();
    stderrBuf_.clear();
    ui->authInfoListWidget->clear();
    ui->buttonBox->button(QDialogButtonBox::Ok)->setEnabled(false);
    ui->label->setText("正在获取认证方式，请稍候...");
    proc_->start(CoreExecutable::path(),
                 {"-protocol", "atrust", "-server", serverAddress, "-port", QString::number(port), "-auth-info"});
    qInfo().noquote() << "正在获取可用认证的方式...";
}
