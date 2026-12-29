#include "mainwindow.h"

#include <QApplication>
#include <QClipboard>
#include <QPainter>
#include <QScrollBar>
#include <QSysInfo>
#include <QSyntaxHighlighter>
#include <QTimer>

#include "application/applicationlogger.h"
#include "ui_mainwindow.h"

namespace
{
class ActivityHighlight final : public QSyntaxHighlighter
{
public:
    explicit ActivityHighlight(QPlainTextEdit *view) : QSyntaxHighlighter(view->document()), view(view)
    {
        view->installEventFilter(this);
    }

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == view && event->type() == QEvent::PaletteChange) rehighlight();
        return false;
    }

    void highlightBlock(const QString &line) override
    {
        if (!line.startsWith('[')) return;
        const int end = line.indexOf(']');
        if (end <= 0) return;
        const bool dark = view->palette().color(QPalette::Text).lightness() > 128;
        const QColor muted(dark ? "#a1abba" : "#666f7b");
        QColor color = muted;
        if (line.startsWith("[WARNING]")) color = QColor(dark ? "#efbf62" : "#905709");
        if (line.startsWith("[CRITICAL]") || line.startsWith("[FATAL]"))
            color = QColor(dark ? "#ffa3a3" : "#b23535");
        setFormat(0, end + 1, color);
        if (line.startsWith("[CORE] ["))
        {
            const int labelEnd = line.indexOf(']', end + 2);
            if (labelEnd > end) setFormat(end + 2, labelEnd - end - 1, QColor(dark ? "#91bbff" : "#1d5fbf"));
        }
    }

private:
    QPlainTextEdit *view;
};

enum class Symbol { Power, Add, Edit, Globe, Shield, Search, Copy, Guide };

QIcon symbol(Symbol type, QColor ink)
{
    QPixmap pixmap(64, 64);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(4, 4);
    p.setPen(QPen(ink, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    switch (type)
    {
    case Symbol::Power:
        p.drawArc(QRectF(2, 2.5, 12, 12), 125 * 16, 290 * 16);
        p.drawLine(8, 1, 8, 8);
        break;
    case Symbol::Add:
        p.drawLine(8, 2, 8, 14);
        p.drawLine(2, 8, 14, 8);
        break;
    case Symbol::Edit:
        p.drawPolygon(QPolygonF{{2, 14}, {3, 10}, {11.5, 1.5}, {14.5, 4.5}, {6, 13}});
        p.drawLine(10, 3, 13, 6);
        p.drawLine(9, 14, 14, 14);
        break;
    case Symbol::Globe:
        p.drawEllipse(QPoint(8, 8), 6, 6);
        p.drawEllipse(QPointF(8, 8), 2.6, 6);
        p.drawLine(2, 8, 14, 8);
        break;
    case Symbol::Shield:
        p.drawPolygon(QPolygonF{{8, 1}, {14, 3.5}, {13, 10}, {11, 13}, {8, 15},
                                {5, 13}, {3, 10}, {2, 3.5}});
        p.drawPolyline(QPolygonF{{5.5, 8}, {7.5, 10}, {11, 6}});
        break;
    case Symbol::Search:
        p.drawEllipse(QPoint(7, 7), 5, 5);
        p.drawLine(11, 11, 14, 14);
        break;
    case Symbol::Copy:
        p.drawRoundedRect(QRectF(6, 6, 8, 8), 1.5, 1.5);
        p.drawPolyline(QPolygonF{{3, 10}, {2, 10}, {2, 2}, {10, 2}, {10, 3}});
        break;
    case Symbol::Guide:
        p.drawEllipse(QPointF(8, 8), 6.5, 6.5);
        p.drawPolygon(QPolygonF{{5, 11}, {7, 7}, {11, 5}, {9, 9}});
        break;
    }
    p.end();
    pixmap.setDevicePixelRatio(4);
    return QIcon(pixmap);
}
}

void MainWindow::updateWorkspaceIcons()
{
    const QColor ink = ui->profileNameLabel->palette().color(QPalette::WindowText);
    const QColor muted = ui->versionLabel->palette().color(QPalette::WindowText);
    ui->newProfilePushButton->setIcon(symbol(Symbol::Add, ink));
    ui->guidePushButton->setIcon(symbol(Symbol::Guide, ink));
    ui->settingPushButton->setIcon(symbol(Symbol::Edit, ink));
    ui->resourcePageButton->setIcon(symbol(Symbol::Globe, ink));
    ui->manageTrustedDevicesButton->setIcon(symbol(Symbol::Shield, ink));
    ui->pushButton1->setIcon(symbol(Symbol::Power, ui->pushButton1->palette().color(QPalette::ButtonText)));
    for (auto *button : {ui->socksCopy, ui->httpCopy})
        button->setIcon(symbol(Symbol::Copy, muted));
    for (auto *input : {ui->profileSearch, ui->logSearch})
    {
        auto *action = input->findChild<QAction *>("searchIcon");
        if (!action)
        {
            action = input->addAction(QIcon(), QLineEdit::LeadingPosition);
            action->setObjectName("searchIcon");
            action->setEnabled(false);
        }
        action->setIcon(symbol(Symbol::Search, muted));
    }
}

void MainWindow::setupActivityLog()
{
    auto *view = ui->logPlainTextEdit;
    new ActivityHighlight(view);
    ui->logSearch->setToolTip("按线路名称或关键字筛选所有线路的日志");
    ui->openLogPushButton->setToolTip("打开完整日志文件");
    ui->clearLogPushButton->setToolTip("清空窗口中的所有日志，保留磁盘文件");
    ui->copyLogPushButton->setToolTip("复制当前显示的日志");
    const auto updateCount = [this, view]()
    {
        const int visible = view->document()->isEmpty() ? 0 : view->blockCount();
        ui->logCount->setText(ui->logSearch->text().trimmed().isEmpty()
            ? QString::number(visible) : QString("%1 / %2").arg(visible).arg(logLines.size()));
        ui->clearLogPushButton->setEnabled(!logLines.isEmpty());
        ui->copyLogPushButton->setEnabled(visible > 0);
    };
    const auto matches = [this](const QString &line)
    {
        return line.contains(ui->logSearch->text().trimmed(), Qt::CaseInsensitive);
    };
    connect(applicationLogger, &ApplicationLogger::entryAdded, this, [=, this](const QString &entry)
    {
        QStringList append;
        for (const auto &line : entry.split('\n', Qt::SkipEmptyParts))
        {
            logLines.append(line);
            if (matches(line)) append.append(line);
            if (logLines.size() > view->maximumBlockCount())
            {
                const auto removed = logLines.takeFirst();
                if (!ui->logSearch->text().trimmed().isEmpty() && matches(removed))
                {
                    // Expire only the oldest matching line. Keep a reader's selection and scroll position.
                    if (view->document()->isEmpty()) append.removeFirst();
                    else
                    {
                        QTextCursor first(view->document());
                        first.select(QTextCursor::BlockUnderCursor);
                        first.removeSelectedText();
                        first.deleteChar();
                    }
                }
            }
        }
        if (!append.isEmpty()) view->appendPlainText(append.join('\n'));
        updateCount();
    });
    connect(ui->logSearch, &QLineEdit::textChanged, this, [=, this](const QString &text)
    {
        QStringList filtered;
        for (const auto &line : std::as_const(logLines))
            if (matches(line)) filtered.append(line);
        view->setPlaceholderText(text.trimmed().isEmpty() ? "连接后，这里会显示各条线路的活动记录。"
                                                         : "没有匹配的日志，请更换关键字或清除筛选。");
        view->setPlainText(filtered.join('\n'));
        view->verticalScrollBar()->setValue(view->verticalScrollBar()->maximum());
        updateCount();
    });
    auto *feedback = new QTimer(this);
    feedback->setSingleShot(true);
    connect(feedback, &QTimer::timeout, this, [this]() { ui->copyLogPushButton->setText("复制"); });
    connect(ui->copyLogPushButton, &QPushButton::clicked, this, [=, this]()
    {
        QString text = view->toPlainText();
        if (ui->logSearch->text().trimmed().isEmpty())
            text.prepend(QApplication::applicationDisplayName() + " " + QApplication::applicationVersion()
                + " · " + QSysInfo::prettyProductName() + "\n当前配置：" + profileService->currentVpnProfile().name + "\n\n");
        QApplication::clipboard()->setText(text);
        ui->copyLogPushButton->setText("已复制");
        feedback->start(1500);
    });
    connect(ui->clearLogPushButton, &QPushButton::clicked, this, [=, this]()
    {
        logLines.clear();
        ui->logSearch->clear();
        view->clear();
        updateCount();
    });
    updateCount();
}
