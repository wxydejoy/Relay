#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#endif

#include "NetworkAdapterController.h"
#include "AdminUtils.h"
#include "core/ProcessMonitor.h"
#include "core/SettingsManager.h"

#include <QProcess>
#include <QSettings>
#include <QDebug>
#include <QRegularExpression>

namespace {

// 等待无线网卡连接并拿到可用网络（IPv4 + 默认网关）的最长时间
constexpr int kWifiWaitTimeoutMs = 25000;
constexpr int kWifiPollIntervalMs = 1000;

// netsh 的输出编码取决于启动方式：从 GUI 进程经管道重定向时写 UTF-8，
// 在活动代码页为 936 的控制台里则写 GBK。旧代码一律用 fromLocal8Bit 解码，
// 会把 UTF-8 的"管理状态: 已禁用"变成"绠＄悊鐘舵€: 宸插惎鐢"，导致状态解析失败。
// 日志/错误展示优先 UTF-8，明显非法时退回本地代码页。
QString decodeForDisplay(const QByteArray &bytes)
{
    const QString utf8 = QString::fromUtf8(bytes);
    if (!utf8.contains(QChar::ReplacementCharacter))
        return utf8;
    return QString::fromLocal8Bit(bytes);
}

// GBK 字节有可能碰巧构成合法 UTF-8，因此状态解析不能只试一种解码。
// 两种候选都试，以能解析出状态为准。
QStringList decodeCandidates(const QByteArray &bytes)
{
    QStringList list;
    const QString utf8 = QString::fromUtf8(bytes);
    const QString local = QString::fromLocal8Bit(bytes);
    list.append(utf8);
    if (local != utf8)
        list.append(local);
    return list;
}

// netsh 在中文系统输出 "已启用/已禁用"，英文系统输出 "Enabled/Disabled"。
// 用宽松匹配兼容两种语言。
bool parseAdminState(const QString &line, bool *enabled)
{
    const QString l = line.toLower();
    if (l.contains("disabled") || l.contains("已禁用") || l.contains("禁用")) {
        *enabled = false;
        return true;
    }
    if (l.contains("enabled") || l.contains("已启用")) {
        *enabled = true;
        return true;
    }
    return false;
}

// 连接状态："已连接/Connected" 与 "已断开连接/Disconnected" 必须区分，
// 后者包含"连接"字样但不能按已连接处理。
bool parseConnectedState(const QString &value, bool *connected)
{
    const QString v = value.trimmed().toLower();
    if (v.isEmpty())
        return false;
    if (v.contains("disconnected") || v.contains(QStringLiteral("断开"))) {
        *connected = false;
        return true;
    }
    if (v.contains("connected") || v.contains(QStringLiteral("已连接"))) {
        *connected = true;
        return true;
    }
    return false;
}

bool parseAdapterState(const QString &text, const QString &adapterName, bool *enabled)
{
    // netsh 带接口名查询时输出详细格式（不同 Windows 版本措辞略有差异）：
    //   "管理状态: 已启用" / "Admin State : Enabled" / "Administrative state: Enabled"
    // 优先解析该行（最可靠，不依赖接口名）
    for (const QString &line : text.split('\n')) {
        const QString l = line.toLower();
        if (l.contains(QStringLiteral("管理状态")) || l.contains("admin state") ||
            l.contains("administrative state")) {
            if (parseAdminState(line, enabled))
                return true;
        }
    }

    // 兼容表格格式："已启用  已连接  专用  以太网"
    for (const QString &line : text.split('\n')) {
        if (!line.contains(adapterName, Qt::CaseInsensitive))
            continue;
        const QString trimmed = line.trimmed();
        QString head = trimmed;
        const int idx = head.lastIndexOf(adapterName, Qt::CaseInsensitive);
        if (idx >= 0)
            head = head.left(idx).trimmed();
        if (parseAdminState(head, enabled))
            return true;
    }
    return false;
}

// 解析 "连接状态: 已连接" / "Connect State: Connected" / "Connection state: Connected"
bool parseConnectState(const QString &text, bool *connected)
{
    for (const QString &line : text.split('\n')) {
        const QString l = line.toLower();
        if (l.contains(QStringLiteral("连接状态")) || l.contains("connect state") ||
            l.contains("connection state")) {
            if (parseConnectedState(line, connected))
                return true;
        }
    }
    return false;
}

} // namespace

NetworkAdapterController::NetworkAdapterController(ProcessMonitor *gameMonitor,
                                                   SettingsManager *settings,
                                                   QObject *parent)
    : QObject(parent),
      m_gameMonitor(gameMonitor),
      m_settings(settings)
{
    connect(m_gameMonitor, &ProcessMonitor::started, this, &NetworkAdapterController::onGameStarted);
    connect(m_gameMonitor, &ProcessMonitor::stopped, this, &NetworkAdapterController::onGameStopped);

    // 兜底自检：即使 stopped 信号因轮询竞态丢失，也能在进程退出后恢复网卡
    m_safetyTimer.setInterval(3000);
    connect(&m_safetyTimer, &QTimer::timeout, this, &NetworkAdapterController::onSafetyTick);

    // 等待 WiFi 就绪的轮询（超时前不禁用有线，保证不断网）
    m_wifiWaitTimer.setInterval(kWifiPollIntervalMs);
    connect(&m_wifiWaitTimer, &QTimer::timeout, this, &NetworkAdapterController::onWifiWaitTick);
}

bool NetworkAdapterController::isAdministrator() const
{
    return AdminUtils::isRunningAsAdmin();
}

bool NetworkAdapterController::requireAdmin(QString *error) const
{
    if (AdminUtils::isRunningAsAdmin())
        return true;
    if (error) {
        *error = QStringLiteral("需要管理员权限才能切换网卡：请点击设置中的「获取管理员权限」重启程序");
    }
    return false;
}

void NetworkAdapterController::reloadSettings()
{
    m_enabled = m_settings->networkSwitchEnabled();
    m_adapterName = m_settings->networkAdapterName().trimmed();
    if (m_adapterName.isEmpty())
        m_adapterName = QStringLiteral("以太网");
    m_wifiAdapterName = m_settings->wifiAdapterName().trimmed();

    // 设置变更时取消未完成的等待流程，下面按最新状态重新评估
    m_wifiWaitTimer.stop();
    m_step = Step::None;

    if (m_enabled)
        m_safetyTimer.start();
    else
        m_safetyTimer.stop();

    // 崩溃恢复：上次禁用过网卡就先恢复，避免程序异常退出后永久断网。
    // 旧版本在 netsh 输出乱码误判失败时可能已实际禁用网卡却没写下标记；
    // 因此开机时若监控进程未运行且网卡处于禁用态，也视为孤儿状态一并恢复。
    QSettings flag("Relay", "Relay");
    const bool flagged = flag.value("networkAdapterDisabledByUs", false).toBool();
    const bool gameRunning = m_gameMonitor->isRunning();
    QString err;
    bool enabled = true;
    bool queryOk = true;
    if (flagged || (m_enabled && !gameRunning)) {
        queryOk = queryAdapterEnabled(&enabled, &err);
    }
    const bool orphaned = m_enabled && !gameRunning && queryOk && !enabled;
    if (flagged || orphaned) {
        if (!queryOk || !enabled) {
            // 状态不明时也尝试恢复一次，保证不把用户留在断网状态
            if (!setAdapterAdminState(m_adapterName, true, &err)) {
                // 恢复失败：保留标记并明确报错，不能谎称已恢复
                updateState(NetworkSwitchState::Failed,
                            QStringLiteral("恢复网卡「%1」失败：%2").arg(m_adapterName, err.trimmed()));
                return;
            }
            updateState(NetworkSwitchState::RestorePending,
                        flagged
                            ? QStringLiteral("已自动恢复上次异常退出时禁用的网卡「%1」").arg(m_adapterName)
                            : QStringLiteral("已自动恢复开机前处于禁用状态的网卡「%1」").arg(m_adapterName));
        }
        flag.setValue("networkAdapterDisabledByUs", false);
        m_adapterDisabled = false;
    }

    // 若当前监控进程已在运行（例如程序重启时进程还开着），立刻进入 启 WiFi -> 确认网络 -> 禁用有线 流程
    if (m_enabled && m_gameMonitor->isRunning()) {
        startGameSequence();
    } else if (m_adapterDisabled) {
        applyState(false);
    } else {
        updateState(NetworkSwitchState::Idle,
                    m_enabled
                        ? QStringLiteral("待机 · 进程启动后启用「%1」并禁用「%2」")
                              .arg(m_wifiAdapterName.isEmpty() ? QStringLiteral("WLAN") : m_wifiAdapterName,
                                   m_adapterName)
                        : QStringLiteral("网卡切换已关闭"));
    }
}

void NetworkAdapterController::restoreNow()
{
    restoreIfDisabled(QStringLiteral("手动恢复"));
}

void NetworkAdapterController::onGameStarted()
{
    if (m_enabled)
        startGameSequence();
}

void NetworkAdapterController::onGameStopped()
{
    if (m_step == Step::WifiWait) {
        m_wifiWaitTimer.stop();
        m_step = Step::None;
    }
    // 进程退出后主动恢复：不再依赖内存标志 m_adapterDisabled。
    // 旧逻辑只在标志为 true 时才恢复，一旦标志与实际状态不同步（例如上次禁用
    // 失败但网卡实际已被禁用），进程结束后网卡会一直保持禁用导致断网。
    if (m_enabled && !m_checking)
        restoreIfDisabled(QStringLiteral("进程已结束"));
}

// ---------------------------------------------------------------------------
// 进程启动流程：先打开 WiFi、确认网络可用，再禁用有线
// ---------------------------------------------------------------------------

void NetworkAdapterController::startGameSequence()
{
    QString err;
    if (!requireAdmin(&err)) {
        updateState(NetworkSwitchState::Failed, err);
        return;
    }
    beginWaitWifi();
}

void NetworkAdapterController::beginWaitWifi()
{
    m_wifiWaitTimer.stop();
    m_wifiWaitElapsed.invalidate();
    m_step = Step::WifiWait;

    QString err;
    const QString wifiName = resolveWifiAdapterName(&err);
    if (wifiName.isEmpty()) {
        m_step = Step::None;
        updateState(NetworkSwitchState::Failed,
                    QStringLiteral("未禁用「%1」：%2").arg(m_adapterName, err));
        return;
    }
    m_activeWifiName = wifiName;

    bool enabled = false;
    bool connected = false;
    if (!queryInterfaceState(wifiName, &enabled, &connected, &err)) {
        m_step = Step::None;
        updateState(NetworkSwitchState::Failed,
                    QStringLiteral("未禁用「%1」：读取无线网卡「%2」状态失败：%3")
                        .arg(m_adapterName, wifiName, err.trimmed()));
        return;
    }

    // 有线已被本程序禁用（如设置重载/进程仍在运行），WiFi 已就绪则保持禁用态
    if (!enabled) {
        updateState(NetworkSwitchState::PreparingWifi,
                    QStringLiteral("正在启用无线网卡「%1」...").arg(wifiName));
        if (!setAdapterAdminState(wifiName, true, &err)) {
            m_step = Step::None;
            updateState(NetworkSwitchState::Failed,
                        QStringLiteral("未禁用「%1」：启用无线网卡「%2」失败：%3")
                            .arg(m_adapterName, wifiName, err.trimmed()));
            return;
        }
        bool nowEnabled = false;
        bool nowConnected = false;
        if (!queryInterfaceState(wifiName, &nowEnabled, &nowConnected, &err) || !nowEnabled) {
            m_step = Step::None;
            updateState(NetworkSwitchState::Failed,
                        QStringLiteral("未禁用「%1」：启用无线网卡「%2」后状态异常：%3")
                            .arg(m_adapterName, wifiName, err.trimmed()));
            return;
        }
        connected = nowConnected;
    }

    if (connected && isWifiReady(wifiName, &err)) {
        disableWiredNow();
        return;
    }

    // WiFi 尚未就绪：轮询等待，超时前绝不动有线网卡
    updateState(NetworkSwitchState::PreparingWifi,
                QStringLiteral("已打开无线网卡「%1」，等待连接并确认网络（最长 %2 秒），确认前保持「%3」启用")
                    .arg(wifiName)
                    .arg(kWifiWaitTimeoutMs / 1000)
                    .arg(m_adapterName));
    m_wifiWaitElapsed.start();
    m_wifiWaitTimer.start();
}

void NetworkAdapterController::onWifiWaitTick()
{
    if (!m_enabled || m_step != Step::WifiWait) {
        m_wifiWaitTimer.stop();
        return;
    }

    if (!m_gameMonitor->isRunning()) {
        cancelWifiWait(QStringLiteral("进程已结束，未禁用「%1」").arg(m_adapterName));
        return;
    }

    QString err;
    if (!isWifiReady(m_activeWifiName, &err)) {
        if (m_wifiWaitElapsed.elapsed() >= kWifiWaitTimeoutMs) {
            m_wifiWaitTimer.stop();
            m_step = Step::None;
            updateState(NetworkSwitchState::Failed,
                        QStringLiteral("未禁用「%1」：无线网卡「%2」在 %3 秒内未确认网络（%4），已保持有线可用")
                            .arg(m_adapterName, m_activeWifiName)
                            .arg(kWifiWaitTimeoutMs / 1000)
                            .arg(err));
        }
        return;   // 继续等待下一个周期
    }

    m_wifiWaitTimer.stop();
    disableWiredNow();
}

void NetworkAdapterController::disableWiredNow()
{
    m_step = Step::None;

    QString err;
    if (!requireAdmin(&err)) {
        updateState(NetworkSwitchState::Failed, err);
        return;
    }
    if (!m_gameMonitor->isRunning()) {
        updateState(NetworkSwitchState::Idle,
                    QStringLiteral("进程已结束，未禁用「%1」").arg(m_adapterName));
        return;
    }

    // 二次确认 WiFi 依旧可用
    if (!isWifiReady(m_activeWifiName, &err)) {
        updateState(NetworkSwitchState::Failed,
                    QStringLiteral("未禁用「%1」：无线网卡「%2」网络不可用（%3）")
                        .arg(m_adapterName, m_activeWifiName, err));
        return;
    }

    // 安全闸门：禁用前确认仍有其他已连接网卡（WiFi 已确认则必然满足）
    if (!hasOtherConnectedAdapter(&err)) {
        updateState(NetworkSwitchState::Failed,
                    QStringLiteral("未禁用「%1」：%2").arg(m_adapterName, err.trimmed()));
        return;
    }

    bool wiredEnabled = true;
    if (!queryInterfaceState(m_adapterName, &wiredEnabled, nullptr, &err)) {
        updateState(NetworkSwitchState::Failed,
                    QStringLiteral("未禁用「%1」：读取有线网卡状态失败：%2")
                        .arg(m_adapterName, err.trimmed()));
        return;
    }
    if (wiredEnabled && !setAdapterAdminState(m_adapterName, false, &err)) {
        updateState(NetworkSwitchState::Failed,
                    QStringLiteral("切换失败：%1").arg(err.trimmed()));
        return;
    }

    m_adapterDisabled = true;
    QSettings flag("Relay", "Relay");
    flag.setValue("networkAdapterDisabledByUs", true);

    updateState(NetworkSwitchState::Disabled,
                QStringLiteral("已禁用「%1」· 流量走「%2」").arg(m_adapterName, m_activeWifiName));
}

void NetworkAdapterController::cancelWifiWait(const QString &detail)
{
    m_wifiWaitTimer.stop();
    m_step = Step::None;
    updateState(NetworkSwitchState::Idle, detail);
}

void NetworkAdapterController::restoreIfDisabled(const QString &source)
{
    if (m_checking)
        return;
    m_checking = true;

    m_wifiWaitTimer.stop();
    if (m_step == Step::WifiWait)
        m_step = Step::None;

    QString err;
    bool enabled = true;
    const bool queryOk = queryAdapterEnabled(&enabled, &err);
    if (!queryOk) {
        m_checking = false;
        updateState(NetworkSwitchState::Failed,
                    QStringLiteral("%1失败：%2").arg(source, err.trimmed()));
        return;
    }

    if (!enabled && !setAdapterAdminState(m_adapterName, true, &err)) {
        m_checking = false;
        updateState(NetworkSwitchState::Failed,
                    QStringLiteral("%1失败：%2").arg(source, err.trimmed()));
        return;
    }

    QSettings flag("Relay", "Relay");
    flag.setValue("networkAdapterDisabledByUs", false);
    m_adapterDisabled = false;
    m_checking = false;

    updateState(NetworkSwitchState::Idle,
                enabled
                    ? QStringLiteral("%1：网卡「%2」已处于启用状态").arg(source, m_adapterName)
                    : QStringLiteral("%1：已恢复网卡「%2」").arg(source, m_adapterName));
}

void NetworkAdapterController::onSafetyTick()
{
    // 兜底：只要监控进程没在运行，就周期性核对网卡实际状态。
    // 即使 stopped 信号丢失、或标志被重置，也能把误留在禁用态的网卡恢复。
    if (!m_enabled || m_checking || m_gameMonitor->isRunning())
        return;

    QString err;
    bool enabled = true;
    if (!queryAdapterEnabled(&enabled, &err))
        return;   // 查询失败时不改状态，下个周期再试，避免误报
    if (enabled)
        return;

    restoreIfDisabled(QStringLiteral("自检"));
}

void NetworkAdapterController::applyState(bool disable)
{
    QString err;
    if (!requireAdmin(&err)) {
        updateState(NetworkSwitchState::Failed, err);
        return;
    }
    if (disable && !hasOtherConnectedAdapter(&err)) {
        // 安全闸门：禁用目标网卡前必须确认还有另一块网卡处于连接状态，
        // 否则会导致整机断网（WiFi 未连、USB 网卡未插等情况）。
        updateState(NetworkSwitchState::Failed,
                    QStringLiteral("未禁用「%1」：%2").arg(m_adapterName, err.trimmed()));
        return;
    }
    if (!setAdapterAdminState(m_adapterName, !disable, &err)) {
        // 错误文本本身已包含权限提示（仅在实际权限相关时），不要再一概加"请以管理员身份运行"
        updateState(NetworkSwitchState::Failed,
                    QStringLiteral("切换失败：%1").arg(err.trimmed()));
        return;
    }

    m_adapterDisabled = disable;
    QSettings flag("Relay", "Relay");
    flag.setValue("networkAdapterDisabledByUs", disable);

    if (disable)
        updateState(NetworkSwitchState::Disabled,
                    QStringLiteral("已禁用「%1」· 流量走其他连接").arg(m_adapterName));
    else
        updateState(NetworkSwitchState::Idle,
                    QStringLiteral("已恢复「%1」").arg(m_adapterName));
}

bool NetworkAdapterController::setAdapterAdminState(const QString &adapterName, bool enable, QString *error)
{
    if (!requireAdmin(error))
        return false;

    QProcess proc;
    const QStringList args{
        QStringLiteral("interface"), QStringLiteral("set"), QStringLiteral("interface"),
        adapterName,
        enable ? QStringLiteral("admin=enabled") : QStringLiteral("admin=disabled")
    };
    proc.start(QStringLiteral("netsh"), args);
    if (!proc.waitForFinished(8000)) {
        if (error) *error = QStringLiteral("netsh 执行超时");
        proc.kill();
        return false;
    }
    const QByteArray out = proc.readAllStandardOutput();
    const QByteArray errb = proc.readAllStandardError();
    const QString text = decodeForDisplay(out + errb).trimmed();
    if (proc.exitCode() != 0) {
        QString msg = text.isEmpty() ? QStringLiteral("netsh 返回错误") : text;
        const QString lower = msg.toLower();
        if (lower.contains("elevat") || lower.contains("denied") ||
            msg.contains(QStringLiteral("提升")) || msg.contains(QStringLiteral("权限"))) {
            msg += QStringLiteral("（请点击「获取管理员权限」）");
        }
        if (error) *error = msg;
        return false;
    }
    // netsh 即使失败偶尔也返回 0，回读状态确认
    bool actual = false;
    if (!queryInterfaceState(adapterName, &actual, nullptr, error))
        return false;
    if (actual != enable) {
        if (error) *error = QStringLiteral("网卡状态未改变，请确认已获取管理员权限");
        return false;
    }
    return true;
}

bool NetworkAdapterController::hasOtherConnectedAdapter(QString *error) const
{
    QProcess proc;
    proc.start(QStringLiteral("netsh"),
               { QStringLiteral("interface"), QStringLiteral("show"), QStringLiteral("interface") });
    if (!proc.waitForFinished(8000)) {
        if (error) *error = QStringLiteral("netsh 查询网络连接超时");
        proc.kill();
        return false;
    }
    const QByteArray raw = proc.readAllStandardOutput() + proc.readAllStandardError();
    const QRegularExpression sep(QStringLiteral("\\s{2,}"));

    // 表格格式：
    //   管理员状态     状态           类型             接口名称
    //   已启用            已连接            专用               WLAN
    for (const QString &text : decodeCandidates(raw)) {
        for (const QString &line : text.split('\n')) {
            const QString trimmed = line.trimmed();
            if (trimmed.isEmpty() || trimmed.startsWith("--") ||
                trimmed.contains(QStringLiteral("接口名称")) ||
                trimmed.contains("Interface Name", Qt::CaseInsensitive))
                continue;

            const QStringList cols = trimmed.split(sep, Qt::SkipEmptyParts);
            if (cols.size() < 4)
                continue;

            const QString name = cols.mid(3).join(QStringLiteral(" ")).trimmed();
            if (name.isEmpty() || name.compare(m_adapterName, Qt::CaseInsensitive) == 0)
                continue;

            bool connected = false;
            if (parseConnectedState(cols.at(1), &connected) && connected) {
                if (error) error->clear();
                return true;
            }
        }
    }

    if (error) {
        *error = QStringLiteral("其他网卡均未连接（如需强制禁用请先连上 WiFi，或检查网卡名称是否为「%1」）")
                     .arg(m_adapterName);
    }
    return false;
}

bool NetworkAdapterController::queryAdapterEnabled(bool *enabled, QString *error) const
{
    QProcess proc;
    proc.start(QStringLiteral("netsh"),
               { QStringLiteral("interface"), QStringLiteral("show"), QStringLiteral("interface"),
                 m_adapterName });
    if (!proc.waitForFinished(8000)) {
        if (error) *error = QStringLiteral("netsh 查询超时");
        proc.kill();
        return false;
    }
    const QByteArray raw = proc.readAllStandardOutput() + proc.readAllStandardError();
    for (const QString &text : decodeCandidates(raw)) {
        if (parseAdapterState(text, m_adapterName, enabled))
            return true;
    }
    if (error) {
        const QString sample = decodeForDisplay(raw).trimmed().left(120);
        *error = QStringLiteral("无法读取网卡状态（netsh 输出：%1）").arg(sample);
    }
    return false;
}

bool NetworkAdapterController::queryInterfaceState(const QString &adapterName, bool *enabled,
                                                   bool *connected, QString *error) const
{
    QProcess proc;
    proc.start(QStringLiteral("netsh"),
               { QStringLiteral("interface"), QStringLiteral("show"), QStringLiteral("interface"),
                 adapterName });
    if (!proc.waitForFinished(8000)) {
        if (error) *error = QStringLiteral("netsh 查询超时");
        proc.kill();
        return false;
    }
    const QByteArray raw = proc.readAllStandardOutput() + proc.readAllStandardError();
    for (const QString &text : decodeCandidates(raw)) {
        bool e = false;
        bool c = false;
        const bool eok = parseAdapterState(text, adapterName, &e);
        const bool cok = parseConnectState(text, &c);
        if (eok && (connected == nullptr || cok)) {
            if (enabled) *enabled = e;
            if (connected) *connected = c;
            return true;
        }
    }
    if (error) {
        const QString sample = decodeForDisplay(raw).trimmed().left(120);
        *error = QStringLiteral("无法读取网卡「%1」状态（netsh 输出：%2）").arg(adapterName, sample);
    }
    return false;
}

// 确认无线网卡已连接且拿到了可用网络：IPv4 非 169.254 链路本地地址，并且有默认网关
bool NetworkAdapterController::isWifiReady(const QString &wifiName, QString *error) const
{
    bool enabled = false;
    bool connected = false;
    QString err;
    if (!queryInterfaceState(wifiName, &enabled, &connected, &err)) {
        if (error) *error = err.trimmed();
        return false;
    }
    if (!enabled) {
        if (error) *error = QStringLiteral("无线网卡未启用");
        return false;
    }
    if (!connected) {
        if (error) *error = QStringLiteral("无线网卡未连接");
        return false;
    }

#ifdef Q_OS_WIN
    ULONG size = 32768;
    QByteArray buffer(int(size), '\0');
    PIP_ADAPTER_ADDRESSES addrs = nullptr;
    for (int attempt = 0; attempt < 3; ++attempt) {
        // 注意：FirstGatewayAddress 只有传入 GAA_FLAG_INCLUDE_GATEWAYS 才会填充，
        // 漏掉该标志时网关列表恒为空，会导致 WiFi 永远“未确认”。
        const ULONG ret = GetAdaptersAddresses(
            AF_INET,
            GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER
                | GAA_FLAG_INCLUDE_GATEWAYS,
            nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()), &size);
        if (ret == ERROR_SUCCESS) {
            addrs = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data());
            break;
        }
        if (ret == ERROR_BUFFER_OVERFLOW) {
            buffer.resize(int(size));
            continue;
        }
        break;
    }

    if (addrs) {
        for (PIP_ADAPTER_ADDRESSES a = addrs; a; a = a->Next) {
            if (QString::fromWCharArray(a->FriendlyName).compare(wifiName, Qt::CaseInsensitive) != 0)
                continue;

            if (a->OperStatus != IfOperStatusUp) {
                if (error) *error = QStringLiteral("无线网卡未连接");
                return false;
            }

            bool hasIp = false;
            bool hasGateway = false;
            for (PIP_ADAPTER_UNICAST_ADDRESS ua = a->FirstUnicastAddress; ua; ua = ua->Next) {
                if (!ua->Address.lpSockaddr || ua->Address.lpSockaddr->sa_family != AF_INET)
                    continue;
                const quint32 ip = ntohl(
                    reinterpret_cast<const sockaddr_in *>(ua->Address.lpSockaddr)->sin_addr.s_addr);
                // 排除 0.0.0.0 与 169.254.x.x（APIPA：已关联但未拿到 DHCP）
                if (ip != 0 && (ip & 0xFFFF0000u) != 0xA9FE0000u) {
                    hasIp = true;
                    break;
                }
            }
            for (PIP_ADAPTER_GATEWAY_ADDRESS gw = a->FirstGatewayAddress; gw; gw = gw->Next) {
                if (gw->Address.lpSockaddr && gw->Address.lpSockaddr->sa_family == AF_INET) {
                    hasGateway = true;
                    break;
                }
            }
            if (!hasIp) {
                if (error) *error = QStringLiteral("无线网卡尚未获取 IPv4 地址");
                return false;
            }
            if (!hasGateway) {
                if (error) *error = QStringLiteral("无线网卡尚未获取默认网关");
                return false;
            }
            break;
        }
        // 未在 API 列表中找到匹配项时，退回仅依据 netsh 连接状态判断
    }
#endif

    if (error) error->clear();
    return true;
}

QStringList NetworkAdapterController::listInterfaceNames() const
{
    QStringList names;
    QProcess proc;
    proc.start(QStringLiteral("netsh"),
               { QStringLiteral("interface"), QStringLiteral("show"), QStringLiteral("interface") });
    if (!proc.waitForFinished(8000)) {
        proc.kill();
        return names;
    }
    const QByteArray raw = proc.readAllStandardOutput() + proc.readAllStandardError();
    const QRegularExpression sep(QStringLiteral("\\s{2,}"));
    for (const QString &text : decodeCandidates(raw)) {
        for (const QString &line : text.split('\n')) {
            const QString trimmed = line.trimmed();
            if (trimmed.isEmpty() || trimmed.startsWith("--") ||
                trimmed.contains(QStringLiteral("接口名称")) ||
                trimmed.contains("Interface Name", Qt::CaseInsensitive))
                continue;
            const QStringList cols = trimmed.split(sep, Qt::SkipEmptyParts);
            if (cols.size() < 4)
                continue;
            const QString name = cols.mid(3).join(QStringLiteral(" ")).trimmed();
            if (!name.isEmpty() && !names.contains(name, Qt::CaseInsensitive))
                names.append(name);
        }
    }
    return names;
}

QString NetworkAdapterController::detectWifiAdapterName() const
{
    const QStringList names = listInterfaceNames();

    static const QStringList exactCandidates{
        QStringLiteral("wlan"), QStringLiteral("wi-fi"), QStringLiteral("wifi"),
        QStringLiteral("wireless"), QStringLiteral("无线网络连接")
    };
    for (const QString &candidate : exactCandidates) {
        for (const QString &name : names) {
            if (name.compare(candidate, Qt::CaseInsensitive) == 0)
                return name;
        }
    }
    for (const QString &name : names) {
        const QString l = name.toLower();
        if (l.startsWith(QStringLiteral("wlan")) || l.contains(QStringLiteral("wi-fi")) ||
            l.contains(QStringLiteral("wifi")) || l.contains(QStringLiteral("wireless")) ||
            l.contains(QStringLiteral("无线"))) {
            return name;
        }
    }

    // 备选：从 `netsh wlan show interfaces` 的 "名称/Name : xxx" 读取
    QProcess proc;
    proc.start(QStringLiteral("netsh"), { QStringLiteral("wlan"), QStringLiteral("show"),
                                          QStringLiteral("interfaces") });
    if (!proc.waitForFinished(5000)) {
        proc.kill();
        return QString();
    }
    const QByteArray raw = proc.readAllStandardOutput() + proc.readAllStandardError();
    for (const QString &text : decodeCandidates(raw)) {
        for (const QString &line : text.split('\n')) {
            const int colon = line.indexOf(QLatin1Char(':'));
            if (colon < 0)
                continue;
            const QString key = line.left(colon).trimmed();
            if (key.compare(QStringLiteral("名称"), Qt::CaseInsensitive) != 0 &&
                key.compare(QStringLiteral("name"), Qt::CaseInsensitive) != 0)
                continue;
            const QString value = line.mid(colon + 1).trimmed();
            if (!value.isEmpty())
                return value;
        }
    }
    return QString();
}

QString NetworkAdapterController::resolveWifiAdapterName(QString *error) const
{
    if (!m_wifiAdapterName.isEmpty()) {
        const QStringList names = listInterfaceNames();
        if (names.isEmpty() || names.contains(m_wifiAdapterName, Qt::CaseInsensitive))
            return m_wifiAdapterName;
        if (error) {
            *error = QStringLiteral("未找到无线网卡「%1」（当前接口：%2）")
                         .arg(m_wifiAdapterName, names.join(QStringLiteral("、")));
        }
        return QString();
    }

    const QString detected = detectWifiAdapterName();
    if (detected.isEmpty() && error) {
        *error = QStringLiteral("未检测到无线网卡，请在设置中填写「无线网卡名称」");
    }
    return detected;
}

void NetworkAdapterController::updateState(NetworkSwitchState state, const QString &detail)
{
    m_state = state;
    m_detail = detail;
    emit statusChanged();
    qInfo() << "[NetworkAdapter]" << detail;
}
