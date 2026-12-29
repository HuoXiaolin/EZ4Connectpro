#ifndef PRESENTATIONHELPERS_H
#define PRESENTATIONHELPERS_H

#include <QString>
#include <QPushButton>
#include <QStyle>

class QWidget;

namespace PresentationHelpers
{
// QDialogButtonBox may polish its standard buttons before the dialog assigns object names.
inline void markPrimary(QPushButton *button)
{
    button->setObjectName("primaryAction");
    button->style()->unpolish(button);
    button->style()->polish(button);
}

void retainSizeWhenHidden(QWidget *widget);
void showAboutDialog(QWidget *parent = nullptr);
bool confirmCredentials(const QString &username, const QString &password);
}

#endif // PRESENTATIONHELPERS_H
