#include "SettingsManager.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTextStream>

#ifdef Q_OS_WIN
#define REG_RUN "HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#endif

namespace {

#ifdef Q_OS_WIN
// 计划任务名：与产品同名，卸载时按名字清掉即可
const char *kTaskName = "Relay";

int runSchtasks(const QStringList &args)
{
    QProcess process;
    process.setProgram(QStringLiteral("schtasks.exe"));
    process.setArguments(args);
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start();
    if (!process.waitForFinished(8000))
        return -1;
    if (process.exitStatus() != QProcess::NormalExit)
        return -1;
    return process.exitCode();
}

bool logonTaskExists()
{
    return runSchtasks({QStringLiteral("/query"),
                        QStringLiteral("/tn"), QString::fromLatin1(kTaskName)}) == 0;
}

bool createLogonTask(const QString &exePath)
{
    // 优先用 XML 定义任务，因为 schtasks 命令行建出来的任务带几个默认限制：
    //   - ExecutionTimeLimit = PT72H，跑满 72 小时会被系统直接结束
    //   - DisallowStartIfOnBatteries = true，用电池就不启动
    // XML 里把这两条都关掉，任务才能长期常驻。
    QString user = qEnvironmentVariable("USERDOMAIN");
    const QString userName = qEnvironmentVariable("USERNAME");
    if (user.isEmpty() || userName.isEmpty())
        user = userName;
    else
        user += QLatin1Char('\\') + userName;

    QString command = exePath;
    command.replace(QLatin1Char('&'), QStringLiteral("&amp;"))
           .replace(QLatin1Char('<'), QStringLiteral("&lt;"))
           .replace(QLatin1Char('>'), QStringLiteral("&gt;"))
           .replace(QLatin1Char('"'), QStringLiteral("&quot;"));

    const QString xml = QStringLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-16\"?>\n"
        "<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\n"
        "  <RegistrationInfo>\n"
        "    <Description>Relay 登录后自动启动</Description>\n"
        "  </RegistrationInfo>\n"
        "  <Triggers>\n"
        "    <LogonTrigger>\n"
        "      <Enabled>true</Enabled>\n"
        "      <UserId>%1</UserId>\n"
        "    </LogonTrigger>\n"
        "  </Triggers>\n"
        "  <Principals>\n"
        "    <Principal id=\"Author\">\n"
        "      <UserId>%1</UserId>\n"
        "      <LogonType>InteractiveToken</LogonType>\n"
        "      <RunLevel>HighestAvailable</RunLevel>\n"
        "    </Principal>\n"
        "  </Principals>\n"
        "  <Settings>\n"
        "    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>\n"
        "    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>\n"
        "    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>\n"
        "    <AllowHardTerminate>true</AllowHardTerminate>\n"
        "    <StartWhenAvailable>true</StartWhenAvailable>\n"
        "    <RunOnlyIfNetworkAvailable>false</RunOnlyIfNetworkAvailable>\n"
        "    <AllowStartOnDemand>true</AllowStartOnDemand>\n"
        "    <Enabled>true</Enabled>\n"
        "    <Hidden>false</Hidden>\n"
        "    <RunOnlyIfIdle>false</RunOnlyIfIdle>\n"
        "    <WakeToRun>false</WakeToRun>\n"
        "    <ExecutionTimeLimit>PT0S</ExecutionTimeLimit>\n"
        "    <Priority>5</Priority>\n"
        "  </Settings>\n"
        "  <Actions Context=\"Author\">\n"
        "    <Exec>\n"
        "      <Command>%2</Command>\n"
        "    </Exec>\n"
        "  </Actions>\n"
        "</Task>\n")
        .arg(user, command);

    const QString xmlPath = QDir::temp().filePath(QStringLiteral("relay-task.xml"));
    bool xmlCreated = false;
    {
        QFile file(xmlPath);
        if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            QTextStream stream(&file);
            stream.setEncoding(QStringConverter::Utf16LE);
            stream.setGenerateByteOrderMark(true);
            stream << xml;
            stream.flush();
            file.close();

            xmlCreated = runSchtasks({QStringLiteral("/create"),
                                      QStringLiteral("/tn"), QString::fromLatin1(kTaskName),
                                      QStringLiteral("/xml"), xmlPath,
                                      QStringLiteral("/f")}) == 0;
        }
        QFile::remove(xmlPath);
    }
    if (xmlCreated)
        return true;

    // 退路：命令行参数方式。能跑，但带 72 小时上限。
    // /tr 不能自己包引号：任务计划会把引号当成路径的一部分导致启动失败。
    return runSchtasks({QStringLiteral("/create"),
                        QStringLiteral("/tn"), QString::fromLatin1(kTaskName),
                        QStringLiteral("/tr"), exePath,
                        QStringLiteral("/sc"), QStringLiteral("onlogon"),
                        QStringLiteral("/rl"), QStringLiteral("highest"),
                        QStringLiteral("/f")}) == 0;
}

void deleteLogonTask()
{
    if (!logonTaskExists())
        return;
    runSchtasks({QStringLiteral("/delete"),
                 QStringLiteral("/tn"), QString::fromLatin1(kTaskName),
                 QStringLiteral("/f")});
}
#endif

// 从旧名（ValorantAudioSwitcher）迁移一次配置，避免改名后设置全部丢失
void migrateLegacySettings()
{
    QSettings current(QStringLiteral("Relay"), QStringLiteral("Relay"));
    if (!current.allKeys().isEmpty())
        return;

    QSettings legacy(QStringLiteral("ValorantAudioSwitcher"), QStringLiteral("ValorantAudioSwitcher"));
    const QStringList keys = legacy.allKeys();
    if (keys.isEmpty())
        return;

    for (const QString &key : keys)
        current.setValue(key, legacy.value(key));
    current.sync();
}

// 开机自启实际要拉起的程序。开发构建目录下的副本随时可能被清掉，
// 所以当前跑的是 build 目录时，优先指向已安装的正式版本。
QString autoStartTarget()
{
    const QString current = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());

    const QString localAppData = qEnvironmentVariable("LOCALAPPDATA");
    if (!localAppData.isEmpty()) {
        const QString installed = QDir::toNativeSeparators(
            QDir(localAppData).filePath(QStringLiteral("Relay/Relay.exe")));
        if (QFileInfo::exists(installed)
            && current.contains(QStringLiteral("\\build\\"), Qt::CaseInsensitive)) {
            return installed;
        }
    }
    return current;
}

// 旧版本音频与网卡共用一份进程列表（键 monitoredProcesses / customProcesses），
// 现按功能拆成 monitored/audio、monitored/network 两份。首次升级时把旧列表
// 各复制一份过去，用户此前的勾选不会丢。
void migrateSharedProcessLists()
{
    QSettings s(QStringLiteral("Relay"), QStringLiteral("Relay"));
    if (!s.contains(QStringLiteral("monitoredProcesses"))
        && !s.contains(QStringLiteral("customProcesses"))) {
        return;
    }

    const QStringList selected = s.value(QStringLiteral("monitoredProcesses")).toStringList();
    const QStringList custom = s.value(QStringLiteral("customProcesses")).toStringList();

    if (!s.contains(QStringLiteral("monitored/audio")))
        s.setValue(QStringLiteral("monitored/audio"), selected);
    if (!s.contains(QStringLiteral("monitored/network")))
        s.setValue(QStringLiteral("monitored/network"), selected);
    if (!s.contains(QStringLiteral("custom/audio")))
        s.setValue(QStringLiteral("custom/audio"), custom);
    if (!s.contains(QStringLiteral("custom/network")))
        s.setValue(QStringLiteral("custom/network"), custom);

    s.remove(QStringLiteral("monitoredProcesses"));
    s.remove(QStringLiteral("customProcesses"));
    s.sync();
}

} // namespace

SettingsManager::SettingsManager(QObject *parent)
    : QObject(parent), m_settings("Relay", "Relay")
{
    migrateLegacySettings();
    migrateSharedProcessLists();
    refreshAutoStart();
}

void SettingsManager::refreshAutoStart()
{
    m_autoStartActive = false;
    m_autoStartMethod.clear();

#ifdef Q_OS_WIN
    QSettings run(REG_RUN, QSettings::NativeFormat);

    // 旧名留下的启动项先清掉，避免同名旧程序被拉起
    const QString legacyKey = QStringLiteral("ValorantAudioSwitcher");
    if (run.contains(legacyKey))
        run.remove(legacyKey);

    const bool wantEnabled = m_settings.value(QStringLiteral("autoStart"), false).toBool();
    const QString target = autoStartTarget();
    const QString savedTarget = m_settings.value(QStringLiteral("autoStartPath")).toString();
    const bool hasTask = logonTaskExists();
    const bool hasRunEntry = run.contains(QStringLiteral("Relay"));

    if (!wantEnabled) {
        // 设置里已关闭但系统里还有残留 → 清掉，避免"关了还在自启"
        if (hasRunEntry)
            run.remove(QStringLiteral("Relay"));
        if (hasTask)
            deleteLogonTask();
        return;
    }

    // 记录的目标和应该用的一致，直接沿用
    if (hasTask && savedTarget == target) {
        m_autoStartActive = true;
        m_autoStartMethod = QStringLiteral("task");
        return;
    }
    if (!hasTask && hasRunEntry && savedTarget == target) {
        m_autoStartActive = true;
        m_autoStartMethod = QStringLiteral("run");
        return;
    }

    // 否则按当前正确路径重建（典型场景：旧启动项指向已被清理的 build 目录）
    if (hasRunEntry)
        run.remove(QStringLiteral("Relay"));
    if (hasTask)
        deleteLogonTask();

    if (createLogonTask(target)) {
        m_autoStartMethod = QStringLiteral("task");
    } else {
        // 计划任务建不了（组策略限制等）时退回启动项，开机会有一次 UAC 确认
        run.setValue(QStringLiteral("Relay"), QStringLiteral("\"") + target + QStringLiteral("\""));
        m_autoStartMethod = QStringLiteral("run");
    }
    m_settings.setValue(QStringLiteral("autoStartPath"), target);
    m_autoStartActive = true;
#endif
}

void SettingsManager::setAutoStart(bool enable)
{
    m_settings.setValue(QStringLiteral("autoStart"), enable);
    m_settings.sync();

#ifdef Q_OS_WIN
    QSettings run(REG_RUN, QSettings::NativeFormat);
    // 统一走计划任务，先清掉可能存在的启动项副本
    if (run.contains(QStringLiteral("Relay")))
        run.remove(QStringLiteral("Relay"));

    if (!enable) {
        deleteLogonTask();
        m_settings.remove(QStringLiteral("autoStartPath"));
        m_autoStartActive = false;
        m_autoStartMethod.clear();
        return;
    }

    const QString target = autoStartTarget();
    if (createLogonTask(target)) {
        m_autoStartMethod = QStringLiteral("task");
    } else {
        run.setValue(QStringLiteral("Relay"), QStringLiteral("\"") + target + QStringLiteral("\""));
        m_autoStartMethod = QStringLiteral("run");
    }
    m_settings.setValue(QStringLiteral("autoStartPath"), target);
    m_autoStartActive = true;
#else
    Q_UNUSED(enable)
#endif
}

bool SettingsManager::isAutoStart() const
{
    return m_autoStartActive;
}

QString SettingsManager::autoStartMethod() const
{
    return m_autoStartMethod;
}


void SettingsManager::setAutoSwitchEnabled(bool enable)
{
    m_settings.setValue("autoSwitchEnabled", enable);
}

bool SettingsManager::autoSwitchEnabled() const
{
    return m_settings.value("autoSwitchEnabled", true).toBool();
}

void SettingsManager::setTargetDeviceId(const QString &id)
{
    m_settings.setValue("targetDeviceId", id);
}

QString SettingsManager::targetDeviceId() const
{
    return m_settings.value("targetDeviceId").toString();
}

void SettingsManager::setRestoreOnExit(bool enable)
{
    m_settings.setValue("restoreOnExit", enable);
}

bool SettingsManager::restoreOnExit() const
{
    return m_settings.value("restoreOnExit", true).toBool();
}

void SettingsManager::setPollIntervalMs(int ms)
{
    m_settings.setValue("pollIntervalMs", qBound(500, ms, 10000));
}

int SettingsManager::pollIntervalMs() const
{
    return m_settings.value("pollIntervalMs", 2000).toInt();
}

void SettingsManager::setSilentStart(bool enable)
{
    m_settings.setValue("silentStart", enable);
}

bool SettingsManager::silentStart() const
{
    return m_settings.value("silentStart", true).toBool();
}

void SettingsManager::setNetworkSwitchEnabled(bool enable)
{
    m_settings.setValue("networkSwitchEnabled", enable);
}

bool SettingsManager::networkSwitchEnabled() const
{
    // 默认关闭：需用户显式开启，避免误禁用网卡导致断网
    return m_settings.value("networkSwitchEnabled", false).toBool();
}

void SettingsManager::setNetworkAdapterName(const QString &name)
{
    m_settings.setValue("networkAdapterName", name);
}

QString SettingsManager::networkAdapterName() const
{
    return m_settings.value("networkAdapterName", "以太网").toString();
}

void SettingsManager::setWifiAdapterName(const QString &name)
{
    m_settings.setValue("wifiAdapterName", name.trimmed());
}

QString SettingsManager::wifiAdapterName() const
{
    return m_settings.value("wifiAdapterName", "").toString().trimmed();
}

void SettingsManager::setK20ReportEnabled(bool enable)
{
    m_settings.setValue("k20ReportEnabled", enable);
}

bool SettingsManager::k20ReportEnabled() const
{
    return m_settings.value("k20ReportEnabled", true).toBool();
}

namespace {

// 常见游戏/应用进程预设。exe 名保持在 ProcessMonitor 中统一转小写比较。
const QVector<QPair<QString, QString>> &processCatalog()
{
    static const QVector<QPair<QString, QString>> catalog{
        {QStringLiteral("valorant-win64-shipping.exe"), QStringLiteral("无畏契约 VALORANT")},
        {QStringLiteral("league of legends.exe"), QStringLiteral("英雄联盟 LOL")},
        {QStringLiteral("cs2.exe"), QStringLiteral("反恐精英 2 / CS2")},
        {QStringLiteral("dota2.exe"), QStringLiteral("DOTA 2")},
        {QStringLiteral("apex legends.exe"), QStringLiteral("Apex 英雄")},
        {QStringLiteral("r5apex.exe"), QStringLiteral("Apex 英雄 (旧版)")},
        {QStringLiteral("overwatch.exe"), QStringLiteral("守望先锋")},
        {QStringLiteral("fortniteClient-Win64-Shipping.exe"), QStringLiteral("堡垒之夜")},
        {QStringLiteral("pubg.exe"), QStringLiteral("绝地求生 PUBG")},
        {QStringLiteral("tslgame.exe"), QStringLiteral("绝地求生 (旧版)")},
        {QStringLiteral("eldenring.exe"), QStringLiteral("艾尔登法环")},
        {QStringLiteral("cyberpunk2077.exe"), QStringLiteral("赛博朋克 2077")},
        {QStringLiteral("gta5.exe"), QStringLiteral("GTA V")},
        {QStringLiteral("blackmythwukong.exe"), QStringLiteral("黑神话：悟空")},
        {QStringLiteral("naraka.exe"), QStringLiteral("永劫无间")},
        {QStringLiteral("minecraft.exe"), QStringLiteral("我的世界")},
        {QStringLiteral("wow.exe"), QStringLiteral("魔兽世界")},
        {QStringLiteral("steam.exe"), QStringLiteral("Steam")},
        {QStringLiteral("msedge.exe"), QStringLiteral("Edge 浏览器")},
        {QStringLiteral("chrome.exe"), QStringLiteral("Chrome 浏览器")}
    };
    return catalog;
}

QStringList defaultMonitoredProcesses()
{
    // 迁移旧行为：默认覆盖 VALORANT + LOL
    return {QStringLiteral("valorant-win64-shipping.exe"), QStringLiteral("league of legends.exe")};
}

} // namespace

QStringList SettingsManager::commonProcesses()
{
    QStringList result;
    for (const auto &entry : processCatalog())
        result.append(entry.first);
    return result;
}

QString SettingsManager::processLabel(const QString &exe)
{
    const QString lower = exe.trimmed().toLower();
    for (const auto &entry : processCatalog()) {
        if (entry.first.toLower() == lower)
            return entry.second;
    }
    return exe.trimmed();
}

QStringList SettingsManager::monitoredProcesses(const QString &scope) const
{
    const QString key = QStringLiteral("monitored/%1").arg(scope);
    if (!m_settings.contains(key))
        return defaultMonitoredProcesses();
    return m_settings.value(key).toStringList();
}

void SettingsManager::setMonitoredProcesses(const QString &scope, const QStringList &processes)
{
    QStringList cleaned;
    for (const QString &p : processes) {
        const QString name = p.trimmed();
        if (!name.isEmpty() && !cleaned.contains(name, Qt::CaseInsensitive))
            cleaned.append(name);
    }
    m_settings.setValue(QStringLiteral("monitored/%1").arg(scope), cleaned);
}

QStringList SettingsManager::customProcesses(const QString &scope) const
{
    return m_settings.value(QStringLiteral("custom/%1").arg(scope)).toStringList();
}

void SettingsManager::setCustomProcesses(const QString &scope, const QStringList &processes)
{
    m_settings.setValue(QStringLiteral("custom/%1").arg(scope), processes);
}

QStringList SettingsManager::targetProcesses() const
{
    return monitoredProcesses(QStringLiteral("audio"));
}


void SettingsManager::saveShortcut(int id, quint32 modifiers, quint32 vk, const QString &description, bool enabled)
{
    m_settings.beginGroup(QString("shortcuts/%1").arg(id));
    m_settings.setValue("modifiers", modifiers);
    m_settings.setValue("vk", vk);
    m_settings.setValue("description", description);
    m_settings.setValue("enabled", enabled);
    m_settings.endGroup();
}

QMap<int, ShortcutConfig> SettingsManager::loadShortcuts()
{
    QMap<int, ShortcutConfig> result;
    m_settings.beginGroup("shortcuts");
    const QStringList keys = m_settings.childGroups();
    for (const QString &key : keys) {
        bool ok = false;
        const int id = key.toInt(&ok);
        if (!ok)
            continue;

        ShortcutConfig cfg;
        cfg.id = id;
        cfg.modifiers = m_settings.value(key + "/modifiers", 0).toUInt();
        cfg.vk = m_settings.value(key + "/vk", 0).toUInt();
        cfg.description = m_settings.value(key + "/description", "").toString();
        cfg.enabled = m_settings.value(key + "/enabled", true).toBool();

        if (cfg.enabled && cfg.modifiers != 0 && cfg.vk != 0)
            result[id] = cfg;
    }
    m_settings.endGroup();
    return result;
}
