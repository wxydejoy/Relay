#include "TrayIcon.h"
#include "MainWindow.h"
#include <QApplication>
#include <QIcon>
#include <QStyle>

TrayIcon::TrayIcon(MainWindow *mainWindow, QObject *parent)
    : QSystemTrayIcon(parent), m_mainWindow(mainWindow)
{
    // 与主窗口共用应用图标（:/ui/relay.png）
    setIcon(qApp->windowIcon());
    setToolTip("Relay");

    m_menu = new QMenu();

    // K20 屏上报状态（不可点击，仅展示）
    m_k20Action = m_menu->addAction(QStringLiteral("K20 屏：未启用"));
    m_k20Action->setEnabled(false);
    m_menu->addSeparator();

    QAction *showAction = m_menu->addAction("显示主窗口");
    connect(showAction, &QAction::triggered, m_mainWindow, &MainWindow::show);

    QAction *restoreNetAction = m_menu->addAction("恢复有线网卡");
    connect(restoreNetAction, &QAction::triggered, m_mainWindow, &MainWindow::restoreNetworkAdapter);

    m_menu->addSeparator();

    QAction *quitAction = m_menu->addAction("退出");
    connect(quitAction, &QAction::triggered, qApp, &QApplication::quit);

    setContextMenu(m_menu);

    connect(this, &QSystemTrayIcon::activated, this, &TrayIcon::onTrayIconActivated);
}

void TrayIcon::setK20Status(const QString &text)
{
    if (m_k20Action)
        m_k20Action->setText(text);
    setToolTip(QStringLiteral("Relay · ") + text);
}

void TrayIcon::onTrayIconActivated(QSystemTrayIcon::ActivationReason reason)
{
    if (reason == QSystemTrayIcon::Trigger) {
        if (m_mainWindow->isVisible()) {
            m_mainWindow->hide();
        } else {
            m_mainWindow->show();
            m_mainWindow->raise();
            m_mainWindow->activateWindow();
        }
    }
}
