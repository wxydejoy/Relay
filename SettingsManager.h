#ifndef SETTINGSMANAGER_H
#define SETTINGSMANAGER_H

#include <QObject>
#include <QSettings>
#include <QMap>
#include <QString>
#include <QStringList>

struct ShortcutConfig {
    int id;
    quint32 modifiers;
    quint32 vk;
    QString description;
    bool enabled;
};

class SettingsManager : public QObject
{
    Q_OBJECT
public:
    explicit SettingsManager(QObject *parent = nullptr);

    // 开机自启：优先写计划任务（登录触发 + 最高权限，不弹 UAC），失败回退启动项
    void setAutoStart(bool enable);
    bool isAutoStart() const;
    QString autoStartMethod() const;   // "task" / "run" / 空
    void refreshAutoStart();           // 探测系统真实状态，必要时按正确路径修复

    void setAutoSwitchEnabled(bool enable);
    bool autoSwitchEnabled() const;

    void setTargetDeviceId(const QString &id);
    QString targetDeviceId() const;

    void setRestoreOnExit(bool enable);
    bool restoreOnExit() const;

    void setPollIntervalMs(int ms);
    int pollIntervalMs() const;

    void setSilentStart(bool enable);
    bool silentStart() const;

    void setNetworkSwitchEnabled(bool enable);
    bool networkSwitchEnabled() const;

    void setNetworkAdapterName(const QString &name);
    QString networkAdapterName() const;

    // 无线网卡名称：留空表示自动检测（如 WLAN）
    void setWifiAdapterName(const QString &name);
    QString wifiAdapterName() const;

    // K20 屏状态上报：默认开启（合并前由独立的 k20-desk-rs 常驻上报）
    void setK20ReportEnabled(bool enable);
    bool k20ReportEnabled() const;

    // 监控进程：音频切换与网卡禁用各自独立一份（scope = "audio" / "network"），
    // 在任一页勾选/新增/删除都不会影响另一页。
    QStringList monitoredProcesses(const QString &scope) const;
    void setMonitoredProcesses(const QString &scope, const QStringList &processes);
    QStringList customProcesses(const QString &scope) const;
    void setCustomProcesses(const QString &scope, const QStringList &processes);
    static QStringList commonProcesses();   // 常见游戏/应用预设（exe 名）
    static QString processLabel(const QString &exe);

    QStringList targetProcesses() const;    // 音频切换用的那份

    void saveShortcut(int id, quint32 modifiers, quint32 vk, const QString &description, bool enabled = true);
    QMap<int, ShortcutConfig> loadShortcuts();

private:
    QSettings m_settings;
    bool m_autoStartActive = false;
    QString m_autoStartMethod;
};

#endif // SETTINGSMANAGER_H
