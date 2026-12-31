#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QMainWindow>
#include <QLabel>
#include <QComboBox>
#include <QPushButton>
#include <QLineEdit>
#include "audio/AudioManager.h"
#include "audio/AudioSwitchController.h"
#include "core/ProcessMonitor.h"
#include "core/ShortcutManager.h"
#include "core/SettingsManager.h"
#include "network/NetworkAdapterController.h"

class VirtualMicPage;
class ProcessSelectorCard;
class K20Reporter;
class StatusPage;
class QStackedWidget;

enum HotkeyId {
    HK_TOGGLE_WINDOW = 1
};

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);

    void restoreNetworkAdapter();   // 供托盘菜单调用，紧急恢复网卡
    void setActivePage(int index);  // 0 = 麦克风，1 = 音频，2 = 网卡，3 = 常规，4 = 状态
    void refreshAdminStatus();      // 刷新管理员权限状态显示
    void notifyElevationFailed(const QString &error); // 提权失败/取消后的提示
    QString k20StatusText() const;  // 供托盘菜单/提示使用的一句话状态

signals:
    void elevationRequested();      // 请求以管理员身份重启程序（由 main 负责单实例切换）
    void k20StatusChanged(const QString &text);

protected:
    void closeEvent(QCloseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private slots:
    void refreshDevices();
    void onAutoSwitchToggled(bool checked);
    void onNetworkSwitchToggled(bool checked);
    void onRestoreToggled(bool checked);
    void onAutoStartToggled(bool checked);
    void onSilentStartToggled(bool checked);
    void onDeviceChanged(int index);
    void onGlobalShortcut(int id);
    void onElevateClicked();
    void onWifiAdapterNameChanged();
    void onK20ReportToggled(bool checked);
    void updateK20Status();
    void updateStatus();

private:
    void setupUi();
    void setupShortcuts();
    void loadSettingsToUi();
    void populateDeviceCombo();
    void initProcessPickers();
    void updateAutoStartHint();

    AudioManager *m_audioManager;
    ProcessMonitor *m_gameMonitor;          // 音频切换触发监控
    ProcessMonitor *m_networkGameMonitor;   // 网卡切换触发监控（独立于音频那份列表）
    SettingsManager *m_settingsManager;
    AudioSwitchController *m_controller;
    NetworkAdapterController *m_networkController;
    K20Reporter *m_k20Reporter;
    ShortcutManager *m_shortcutManager;

    QLabel *m_statusDot;
    QLabel *m_statusLabel;
    QLabel *m_currentDeviceLabel;
    QLabel *m_networkStatusLabel;
    QLabel *m_generalHint = nullptr;
    QComboBox *m_deviceCombo;
    ProcessSelectorCard *m_audioPicker = nullptr;    // 音频页独立的触发进程列表
    ProcessSelectorCard *m_networkPicker = nullptr;   // 网卡页独立的触发进程列表
    QPushButton *m_autoSwitchBtn;
    QPushButton *m_networkSwitchBtn;
    QPushButton *m_restoreBtn;
    QPushButton *m_autoStartBtn;
    QPushButton *m_silentStartBtn;
    QLabel *m_adminStatusLabel = nullptr;
    QPushButton *m_elevateBtn = nullptr;
    QLineEdit *m_wifiAdapterEdit = nullptr;
    QLabel *m_k20StatusLabel = nullptr;
    QPushButton *m_k20ReportBtn = nullptr;

    // 页签：0 = 麦克风，1 = 音频，2 = 网卡，3 = 常规，4 = 状态
    VirtualMicPage *m_micPage = nullptr;
    StatusPage *m_statusPage = nullptr;
    QStackedWidget *m_pages = nullptr;
    QPushButton *m_tabBtns[5] = {};

    QPoint m_dragPosition;
};

#endif // MAINWINDOW_H
