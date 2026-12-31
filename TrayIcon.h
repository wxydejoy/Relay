#ifndef TRAYICON_H
#define TRAYICON_H

#include <QSystemTrayIcon>
#include <QMenu>
#include <QAction>

class MainWindow;

class TrayIcon : public QSystemTrayIcon
{
    Q_OBJECT
public:
    explicit TrayIcon(MainWindow *mainWindow, QObject *parent = nullptr);
    void setK20Status(const QString &text);   // 托盘菜单 + 悬停提示显示 K20 上报状态

private slots:
    void onTrayIconActivated(QSystemTrayIcon::ActivationReason reason);

private:
    MainWindow *m_mainWindow;
    QMenu *m_menu;
    QAction *m_k20Action = nullptr;
};

#endif // TRAYICON_H
