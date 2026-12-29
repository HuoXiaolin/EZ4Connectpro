#ifndef BROWSERLOGINDIALOG_H
#define BROWSERLOGINDIALOG_H

#include <QDialog>

class QComboBox;
class QLabel;
class QPushButton;

class BrowserLoginDialog final : public QDialog
{
    Q_OBJECT

public:
    enum class Stage { Starting, Opening, Waiting, Slow, System, Failed };

    explicit BrowserLoginDialog(bool systemDefault, QWidget *parent);
    bool useSystemBrowser() const;
    QString program() const;
    void setStage(Stage stage, const QString &message = {});
    void setHint(const QString &message);

signals:
    void statusChanged(const QString &title);
    void retryRequested();
    void showPageRequested();
    void copyLinkRequested();
    void exportRequested();

private:
    QComboBox *mode;
    QLabel *title;
    QLabel *detail;
    QWidget *extensionActions;
    QPushButton *showPage;
    QPushButton *retry;
};

#endif
