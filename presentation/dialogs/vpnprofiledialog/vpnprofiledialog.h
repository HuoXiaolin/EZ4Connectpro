#ifndef VPNPROFILEDIALOG_H
#define VPNPROFILEDIALOG_H

#include <QDialog>

#include "application/profileservice.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QSpinBox;

class VpnProfileDialog : public QDialog
{
public:
    explicit VpnProfileDialog(QWidget *parent, const QList<VpnProfile> &existing);
    VpnProfile profile() const;
    ProfileSetup setup() const;

private:
    void validateAndAccept();
    bool checkGateway();

    VpnProfile editedProfile;
    QLineEdit *nameEdit;
    QComboBox *protocolCombo;
    QLineEdit *serverEdit;
    QSpinBox *portEdit;
    QComboBox *authentication;
    QComboBox *browser;
    QComboBox *routing;
    QLineEdit *domain;
    QString loginUrl;
    QStringList names;
    QLabel *help;
};

#endif // VPNPROFILEDIALOG_H
