#ifndef NETWORKADAPTERCONTROLLER_H
#define NETWORKADAPTERCONTROLLER_H

#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QElapsedTimer>

class ProcessMonitor;
class SettingsManager;

// 网卡切换状态，供 UI 显示
enum class NetworkSwitchState {
    Idle,            // 待机，网卡保持启用
    PreparingWifi,   // 监控进程已启动：正在启用/等待 WiFi 连接，尚未禁用有线
    Disabled,        // 监控进程运行中，有线网卡已禁用（流量走 WiFi）
    RestorePending,  // 上次异常退出时处于禁用状态
    Failed           // 操作失败（权限不足、WiFi 未连接等）
};

class NetworkAdapterController : public QObject
{
    Q_OBJECT
public:
    NetworkAdapterController(ProcessMonitor *gameMonitor,
                             SettingsManager *settings,
                             QObject *parent = nullptr);

    void reloadSettings();
    void restoreNow();   // 手动强制恢复有线网卡（托盘菜单）

    bool isAdministrator() const;   // 当前进程是否具备管理员权限
    NetworkSwitchState state() const { return m_state; }
    QString statusDetail() const { return m_detail; }
    bool isEnabled() const { return m_enabled; }
    bool isAdapterDisabled() const { return m_adapterDisabled; }

signals:
    void statusChanged();

private slots:
    void onGameStarted();
    void onGameStopped();
    void onSafetyTick();   // 兜底自检：进程已退出但网卡仍处于禁用态时恢复
    void onWifiWaitTick(); // 等待无线网卡连接并获取网络的轮询

private:
    enum class Step {
        None,
        WifiWait,   // 正在等待 WiFi 就绪
    };

    // 进程启动流程：检查权限 -> 启用 WiFi 并确认网络 -> 禁用有线
    void startGameSequence();
    void beginWaitWifi();
    void disableWiredNow();
    void cancelWifiWait(const QString &detail);

    void applyState(bool disable);
    void restoreIfDisabled(const QString &source);
    bool requireAdmin(QString *error) const;
    bool setAdapterAdminState(const QString &adapterName, bool enable, QString *error);
    bool queryAdapterEnabled(bool *enabled, QString *error) const;
    bool queryInterfaceState(const QString &adapterName, bool *enabled, bool *connected, QString *error) const;
    bool isWifiReady(const QString &wifiName, QString *error) const;
    bool hasOtherConnectedAdapter(QString *error) const;
    QString resolveWifiAdapterName(QString *error) const;
    QString detectWifiAdapterName() const;
    QStringList listInterfaceNames() const;
    void updateState(NetworkSwitchState state, const QString &detail);

    ProcessMonitor *m_gameMonitor;
    SettingsManager *m_settings;

    QTimer m_safetyTimer;
    QTimer m_wifiWaitTimer;
    QElapsedTimer m_wifiWaitElapsed;
    bool m_checking = false;   // 防止自检与信号回调并发执行 netsh
    Step m_step = Step::None;

    bool m_enabled = false;
    QString m_adapterName;      // 有线网卡（监控进程运行期间禁用）
    QString m_wifiAdapterName;  // 无线网卡（为空则自动检测）
    QString m_activeWifiName;   // 本轮流程实际使用的无线网卡名
    NetworkSwitchState m_state = NetworkSwitchState::Idle;
    QString m_detail;
    bool m_adapterDisabled = false;   // 有线网卡当前是否由本程序禁用
};

#endif // NETWORKADAPTERCONTROLLER_H
