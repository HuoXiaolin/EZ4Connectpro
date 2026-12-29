#include "loginwindow.h"

#include "presentation/presentationhelpers.h"

#include <QMessageBox>
#include <QPushButton>
#include <QKeyEvent>

LoginWindow::LoginWindow(QWidget *parent)
	: QDialog(parent),
	ui(new Ui::LoginWindow)
{
	ui->setupUi(this);

	setWindowModality(Qt::WindowModal);
	setAttribute(Qt::WA_DeleteOnClose);
    ui->verticalLayout->setContentsMargins(20, 18, 20, 16);
    ui->verticalLayout->setSpacing(14);
    PresentationHelpers::markPrimary(ui->buttonBox->button(QDialogButtonBox::Ok));
    ui->buttonBox->button(QDialogButtonBox::Ok)->setText("登录");
    ui->buttonBox->button(QDialogButtonBox::Cancel)->setText("取消");
    ui->saveLoginDetailCheckBox->setText("在此线路记住账号和密码");
    ui->usernameLineEdit->setPlaceholderText("VPN 账号");
    ui->passwordLineEdit->setPlaceholderText("VPN 密码");
    setMinimumWidth(415);

	connect(ui->buttonBox->button(QDialogButtonBox::Ok), &QPushButton::clicked,
		[&]()
		{
			if (!PresentationHelpers::confirmCredentials(
                    ui->usernameLineEdit->text(),
                    ui->passwordLineEdit->text()
                ))
				return;
			emit login(ui->usernameLineEdit->text(), ui->passwordLineEdit->text(), ui->saveLoginDetailCheckBox->isChecked());
			emit accept();
		}
	);

	connect(ui->passwordVisibleCheckBox, &QCheckBox::checkStateChanged,
		[&](Qt::CheckState state)
		{
			ui->passwordLineEdit->setEchoMode(state == Qt::Checked ? QLineEdit::Normal : QLineEdit::Password);
		}
	);
}

LoginWindow::~LoginWindow()
{
	delete ui;
}

void LoginWindow::setDetail(const QString& username, const QString& password)
{
	ui->usernameLineEdit->setText(username);
	ui->passwordLineEdit->setText(password);
}

void LoginWindow::keyPressEvent(QKeyEvent *event)
{
	if (event->key() == Qt::Key_Enter || event->key() == Qt::Key_Return)
		ui->buttonBox->button(QDialogButtonBox::Ok)->click();
	else if (event->key() == Qt::Key_Escape)
		reject();
	else
		QDialog::keyPressEvent(event);
}
