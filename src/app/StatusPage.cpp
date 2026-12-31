#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <wlanapi.h>
#endif

#include "StatusPage.h"
#include "network/AdminUtils.h"
#include "audio/AudioManager.h"
#include "audio/AudioSwitchController.h"
#include "k20/K20Reporter.h"
#include "network/NetworkAdapterController.h"
#include "core/SettingsManager.h"

#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

namespace {

const char *kGreen = "#2E7D32";
const char *kRed = "#BA1A1A";
const char *kOrange = "#B26A00";
const char *kPurple = "#6750A4";
const char *kGrey = "#79747E";

QString colorFor(K20Reporter::State state)
{
    switch (state) {
    case K20Reporter::State::Online: return QString::fromLatin1(kGreen);
    case K20Reporter::State::Connecting: return QString::fromLatin1(kOrange);
    case K20Reporter::State::Failed: return QString::fromLatin1(kRed);
    case K20Reporter::State::NotConfigured: return QString::fromLatin1(kOrange);
    case K20Reporter::State::Disabled:
    default: return QString::fromLatin1(kPurple);
    }
}

#ifdef _WIN32
struct AdapterInfo {
    QString name;
    bool up = false;
    bool hasIp = false;
    QString ip;
    bool hasGateway = false;
    unsigned long ifType = 0;
};

QList<AdapterInfo> queryAdapters()
{
    QList<AdapterInfo> out;
    ULONG size = 16384;
    QByteArray buffer;
    ULONG ret = ERROR_BUFFER_OVERFLOW;
    for (int attempt = 0; attempt < 3 && ret == ERROR_BUFFER_OVERFLOW; ++attempt) {
        buffer.resize(int(size));
        ret = GetAdaptersAddresses(
            AF_INET,
            GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER
                | GAA_FLAG_INCLUDE_GATEWAYS,
            nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()), &size);
    }
    if (ret != ERROR_SUCCESS)
        return out;

    for (PIP_ADAPTER_ADDRESSES a = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data());
         a; a = a->Next) {
        AdapterInfo info;
        info.name = QString::fromWCharArray(a->FriendlyName);
        info.up = (a->OperStatus == IfOperStatusUp);
        info.ifType = a->IfType;
        for (PIP_ADAPTER_UNICAST_ADDRESS ua = a->FirstUnicastAddress; ua; ua = ua->Next) {
            if (!ua->Address.lpSockaddr || ua->Address.lpSockaddr->sa_family != AF_INET)
                continue;
            const quint32 ip = ntohl(
                reinterpret_cast<const sockaddr_in *>(ua->Address.lpSockaddr)->sin_addr.s_addr);
            // 排除 0.0.0.0 与 169.254.x.x（APIPA）
            if (ip != 0 && (ip & 0xFFFF0000u) != 0xA9FE0000u) {
                info.hasIp = true;
                info.ip = QString::fromLatin1(
                    inet_ntoa(reinterpret_cast<const sockaddr_in *>(ua->Address.lpSockaddr)->sin_addr));
                break;
            }
        }
        for (PIP_ADAPTER_GATEWAY_ADDRESS gw = a->FirstGatewayAddress; gw; gw = gw->Next) {
            if (gw->Address.lpSockaddr && gw->Address.lpSockaddr->sa_family == AF_INET) {
                info.hasGateway = true;
                break;
            }
        }
        out.append(info);
    }
    return out;
}

// 接口是否存在于网络栈中（已禁用的网卡不会出现在接口表里）
bool interfaceExists(const QString &name)
{
    PMIB_IF_TABLE2 table = nullptr;
    if (GetIfTable2(&table) != NO_ERROR || !table)
        return false;
    bool found = false;
    for (ULONG i = 0; i < table->NumEntries; ++i) {
        if (QString::fromWCharArray(table->Table[i].Alias).compare(name, Qt::CaseInsensitive) == 0) {
            found = true;
            break;
        }
    }
    FreeMibTable(table);
    return found;
}

struct WifiState {
    bool connected = false;
    QString ssid;
};

WifiState queryWifi()
{
    WifiState state;
    HANDLE handle = nullptr;
    DWORD negotiated = 0;
    if (WlanOpenHandle(2 /* WLAN_API_VERSION_2_0 */, nullptr, &negotiated, &handle) != ERROR_SUCCESS)
        return state;

    PWLAN_INTERFACE_INFO_LIST list = nullptr;
    if (WlanEnumInterfaces(handle, nullptr, &list) == ERROR_SUCCESS && list) {
        for (DWORD i = 0; i < list->dwNumberOfItems; ++i) {
            const WLAN_INTERFACE_INFO &info = list->InterfaceInfo[i];
            if (info.isState != wlan_interface_state_connected)
                continue;
            DWORD size = 0;
            PWLAN_CONNECTION_ATTRIBUTES attrs = nullptr;
            WLAN_OPCODE_VALUE_TYPE op = wlan_opcode_value_type_invalid;
            if (WlanQueryInterface(handle, &info.InterfaceGuid, wlan_intf_opcode_current_connection,
                                   nullptr, &size, reinterpret_cast<PVOID *>(&attrs), &op)
                    == ERROR_SUCCESS && attrs) {
                const DOT11_SSID &ssid = attrs->wlanAssociationAttributes.dot11Ssid;
                const int len = int(qMin<DWORD>(ssid.uSSIDLength, sizeof(ssid.ucSSID)));
                const QByteArray raw(reinterpret_cast<const char *>(ssid.ucSSID), len);
                const QString utf8 = QString::fromUtf8(raw);
                state.ssid = utf8.contains(QChar::ReplacementCharacter)
                                 ? QString::fromLocal8Bit(raw)
                                 : utf8;
                state.connected = true;
                WlanFreeMemory(attrs);
                break;
            }
        }
        WlanFreeMemory(list);
    }
    WlanCloseHandle(handle, nullptr);
    return state;
}
#endif

QVBoxLayout *addCard(QVBoxLayout *pageLayout, const QString &title)
{
    auto *card = new QFrame();
    card->setObjectName("settingsCard");
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(14, 10, 14, 10);
    layout->setSpacing(5);

    auto *section = new QLabel(title);
    section->setObjectName("sectionLabel");
    layout->addWidget(section);

    pageLayout->addWidget(card);
    return layout;
}

void addInfoRow(QVBoxLayout *cardLayout, const QString &key, QLabel *value, QWidget *trailing = nullptr)
{
    auto *row = new QHBoxLayout();
    row->setSpacing(8);

    auto *keyLabel = new QLabel(key);
    keyLabel->setObjectName("infoKey");
    keyLabel->setFixedWidth(52);

    value->setObjectName("infoValue");
    value->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);

    row->addWidget(keyLabel);
    row->addWidget(value, 1);
    if (trailing)
        row->addWidget(trailing);
    cardLayout->addLayout(row);
}

void addResourceRow(QVBoxLayout *cardLayout, const QString &key,
                    QProgressBar **barOut, QLabel **valueOut)
{
    auto *row = new QHBoxLayout();
    row->setSpacing(8);

    auto *keyLabel = new QLabel(key);
    keyLabel->setObjectName("infoKey");
    keyLabel->setFixedWidth(40);

    auto *bar = new QProgressBar();
    bar->setObjectName("infoBar");
    bar->setRange(0, 100);
    bar->setValue(0);
    bar->setTextVisible(false);
    bar->setFixedHeight(6);

    auto *value = new QLabel(QStringLiteral("—"));
    value->setObjectName("infoValue");
    value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    value->setFixedWidth(126);

    row->addWidget(keyLabel);
    row->addWidget(bar, 1);
    row->addWidget(value);
    cardLayout->addLayout(row);

    *barOut = bar;
    *valueOut = value;
}

} // namespace

StatusPage::StatusPage(AudioManager *audio,
                       AudioSwitchController *audioController,
                       NetworkAdapterController *networkController,
                       K20Reporter *k20,
                       SettingsManager *settings,
                       QWidget *parent)
    : QWidget(parent),
      m_audio(audio),
      m_audioController(audioController),
      m_networkController(networkController),
      m_k20(k20),
      m_settings(settings)
{
    setObjectName("pageBody");
    setAttribute(Qt::WA_StyledBackground);
    m_uptime.start();
    buildUi();

    m_timer = new QTimer(this);
    m_timer->setInterval(2000);
    connect(m_timer, &QTimer::timeout, this, &StatusPage::onTick);
}

StatusPage::~StatusPage()
{
    if (m_gpuProc && m_gpuProc->state() != QProcess::NotRunning) {
        m_gpuProc->kill();
        m_gpuProc->waitForFinished(200);
    }
}

void StatusPage::buildUi()
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(9);

    /* ---------------- 运行状态 ---------------- */
    QVBoxLayout *stateCard = addCard(layout, QStringLiteral("运行状态"));

    m_audioState = new QLabel(QStringLiteral("—"));
    m_outputName = new QLabel(QStringLiteral("—"));
    m_netFlow = new QLabel(QStringLiteral("—"));
    m_wifiValue = new QLabel(QStringLiteral("—"));
    m_wiredValue = new QLabel(QStringLiteral("—"));
    m_k20Value = new QLabel(QStringLiteral("—"));

    addInfoRow(stateCard, QStringLiteral("音频"), m_audioState);
    addInfoRow(stateCard, QStringLiteral("输出"), m_outputName);
    addInfoRow(stateCard, QStringLiteral("流量"), m_netFlow);
    addInfoRow(stateCard, QStringLiteral("无线"), m_wifiValue);
    addInfoRow(stateCard, QStringLiteral("有线"), m_wiredValue);
    addInfoRow(stateCard, QStringLiteral("K20"), m_k20Value);

    /* ---------------- 主机负载 ---------------- */
    QVBoxLayout *resCard = addCard(layout, QStringLiteral("主机负载"));
    addResourceRow(resCard, QStringLiteral("CPU"), &m_cpuBar, &m_cpuValue);
    addResourceRow(resCard, QStringLiteral("内存"), &m_memBar, &m_memValue);
    addResourceRow(resCard, QStringLiteral("显卡"), &m_gpuBar, &m_gpuValue);

    /* ---------------- 程序信息 ---------------- */
    QVBoxLayout *appCard = addCard(layout, QStringLiteral("程序信息"));

    m_uptimeValue = new QLabel(QStringLiteral("—"));
    m_adminValue = new QLabel(QStringLiteral("—"));
    m_autoStartValue = new QLabel(QStringLiteral("—"));
    m_logValue = new QLabel(QStringLiteral("—"));

    m_openLogBtn = new QPushButton(QStringLiteral("打开"));
    m_openLogBtn->setObjectName("linkBtn");
    m_openLogBtn->setFixedSize(44, 22);
    m_openLogBtn->setCursor(Qt::PointingHandCursor);
    m_openLogBtn->setToolTip(QStringLiteral("打开 relay.log"));
    connect(m_openLogBtn, &QPushButton::clicked, this, []() {
        const QString dir = qEnvironmentVariable("LOCALAPPDATA") + QStringLiteral("/Relay");
        const QString logPath = dir + QStringLiteral("/relay.log");
        if (QFileInfo::exists(logPath))
            QDesktopServices::openUrl(QUrl::fromLocalFile(logPath));
        else
            QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    });

    addInfoRow(appCard, QStringLiteral("运行"), m_uptimeValue);
    addInfoRow(appCard, QStringLiteral("权限"), m_adminValue);
    addInfoRow(appCard, QStringLiteral("自启"), m_autoStartValue);
    addInfoRow(appCard, QStringLiteral("日志"), m_logValue, m_openLogBtn);

    layout->addStretch();
}

void StatusPage::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (m_timer)
        m_timer->start();
    m_tickCount = 0;
    refresh();
    startGpuSample();
}

void StatusPage::hideEvent(QHideEvent *event)
{
    QWidget::hideEvent(event);
    if (m_timer)
        m_timer->stop();
}

void StatusPage::onTick()
{
    refresh();
    // nvidia-smi 间隔放宽到 6 秒一次（另一路 K20 上报本身也在采样），降低开销
    if (++m_tickCount % 3 == 0)
        startGpuSample();
}

void StatusPage::refresh()
{
    if (!isVisible())
        return;
    refreshRunState();
    refreshNetwork();
    refreshK20();
    refreshResources();
    refreshProgram();
}

void StatusPage::setValue(QLabel *label, const QString &text, const QString &color, int elideWidth)
{
    if (!label)
        return;
    QFont f = label->font();
    f.setPixelSize(12);
    const QFontMetrics fm(f);
    label->setText(fm.elidedText(text, Qt::ElideRight, elideWidth));
    label->setToolTip(text);
    const QString c = color.isEmpty() ? QStringLiteral("#1B1B1F") : color;
    label->setStyleSheet(QStringLiteral("color: %1; font-size: 12px; font-weight: 600;").arg(c));
}

void StatusPage::refreshRunState()
{
    if (!m_audioState)
        return;

    // 音频
    if (!m_settings->autoSwitchEnabled()) {
        setValue(m_audioState, QStringLiteral("自动切换已关闭"), QString::fromLatin1(kGrey));
    } else if (m_audioController->gameRunning()) {
        QString text = QStringLiteral("程序已启动");
        QString color = QString::fromLatin1(kGreen);
        switch (m_audioController->switchState()) {
        case SwitchState::NoTargetDevice:
            text = QStringLiteral("程序已启动 · 未选择设备");
            color = QString::fromLatin1(kRed);
            break;
        case SwitchState::AlreadyOnTarget:
            text = QStringLiteral("程序已启动 · 已是目标设备");
            break;
        case SwitchState::Switched:
            text = QStringLiteral("程序已启动 · 已切换");
            break;
        case SwitchState::SwitchFailed:
            text = QStringLiteral("程序已启动 · 切换失败");
            color = QString::fromLatin1(kRed);
            break;
        case SwitchState::Idle:
        default:
            break;
        }
        setValue(m_audioState, text, color);
    } else {
        setValue(m_audioState, QStringLiteral("待机中"), QString::fromLatin1(kGrey));
    }

    const QString outName = m_audio->deviceName(m_audio->defaultDeviceId());
    setValue(m_outputName, outName.isEmpty() ? QStringLiteral("未知") : outName);
}

void StatusPage::refreshNetwork()
{
    if (!m_wiredValue)
        return;

#ifdef _WIN32
    const QString wiredName = m_settings->networkAdapterName().trimmed().isEmpty()
                                  ? QStringLiteral("以太网")
                                  : m_settings->networkAdapterName().trimmed();
    const QString configuredWifi = m_settings->wifiAdapterName().trimmed();
    const QList<AdapterInfo> adapters = queryAdapters();
    const WifiState wifi = queryWifi();

    // 有线网卡：按名称精确匹配
    const AdapterInfo *wired = nullptr;
    for (const AdapterInfo &a : adapters) {
        if (a.name.compare(wiredName, Qt::CaseInsensitive) == 0) {
            wired = &a;
            break;
        }
    }

    // 无线网卡：系统里还有 "* 9" 之类的 WiFi Direct 虚拟适配器（同为 IEEE80211 类型），
    // 不能简单取第一个，要按 配置名 > 有 IPv4 > 在线 > 非 "*" 虚拟口 的顺序挑选。
    const AdapterInfo *wifiAdapter = nullptr;
    auto findWifi = [&adapters](auto predicate) -> const AdapterInfo * {
        for (const AdapterInfo &a : adapters) {
            if (a.ifType == IF_TYPE_IEEE80211 && predicate(a))
                return &a;
        }
        return nullptr;
    };
    if (!configuredWifi.isEmpty()) {
        for (const AdapterInfo &a : adapters) {
            if (a.name.compare(configuredWifi, Qt::CaseInsensitive) == 0) {
                wifiAdapter = &a;
                break;
            }
        }
    }
    if (!wifiAdapter)
        wifiAdapter = findWifi([](const AdapterInfo &a) { return a.up && a.hasIp; });
    if (!wifiAdapter)
        wifiAdapter = findWifi([](const AdapterInfo &a) { return a.up; });
    if (!wifiAdapter)
        wifiAdapter = findWifi([](const AdapterInfo &a) { return !a.name.startsWith(QLatin1Char('*')); });

    // WiFi 行：SSID + IPv4
    const QString wifiFallbackName = configuredWifi.isEmpty() ? QStringLiteral("WLAN") : configuredWifi;
    if (wifi.connected) {
        const QString name = wifiAdapter ? wifiAdapter->name : wifiFallbackName;
        if (wifiAdapter && wifiAdapter->hasIp) {
            setValue(m_wifiValue, QStringLiteral("%1 · %2 · %3").arg(name, wifi.ssid.isEmpty() ? QStringLiteral("已连接") : wifi.ssid, wifiAdapter->ip),
                     QString::fromLatin1(kGreen));
        } else {
            setValue(m_wifiValue, QStringLiteral("%1 · %2 · 无 IPv4").arg(name, wifi.ssid.isEmpty() ? QStringLiteral("已连接") : wifi.ssid),
                     QString::fromLatin1(kOrange));
        }
    } else if (wifiAdapter) {
        if (wifiAdapter->hasIp)
            setValue(m_wifiValue, QStringLiteral("%1 · %2").arg(wifiAdapter->name, wifiAdapter->ip),
                     QString::fromLatin1(kGreen));
        else
            setValue(m_wifiValue, QStringLiteral("%1 · 未连接").arg(wifiAdapter->name), QString::fromLatin1(kGrey));
    } else if (interfaceExists(wifiFallbackName)) {
        setValue(m_wifiValue, QStringLiteral("%1 · 未连接").arg(wifiFallbackName), QString::fromLatin1(kGrey));
    } else {
        setValue(m_wifiValue, QStringLiteral("%1 · 未启用或未检测到").arg(wifiFallbackName), QString::fromLatin1(kGrey));
    }

    // 有线行：实际状态 + IPv4
    if (wired) {
        if (wired->hasIp)
            setValue(m_wiredValue, QStringLiteral("%1 · %2").arg(wired->name, wired->ip),
                     QString::fromLatin1(kGreen));
        else
            setValue(m_wiredValue, QStringLiteral("%1 · 已启用 · 未连接").arg(wired->name),
                     QString::fromLatin1(kGrey));
    } else if (interfaceExists(wiredName)) {
        setValue(m_wiredValue, QStringLiteral("%1 · 已启用 · 无 IPv4").arg(wiredName),
                 QString::fromLatin1(kGrey));
    } else if (m_networkController->isAdapterDisabled()) {
        setValue(m_wiredValue, QStringLiteral("%1 · 已禁用（Relay）").arg(wiredName),
                 QString::fromLatin1(kPurple));
    } else {
        setValue(m_wiredValue, QStringLiteral("%1 · 已禁用").arg(wiredName), QString::fromLatin1(kGrey));
    }
#endif

    // 网卡切换流程说明
    if (!m_settings->networkSwitchEnabled()) {
        setValue(m_netFlow, QStringLiteral("已关闭（网卡保持启用）"), QString::fromLatin1(kGrey));
        return;
    }
    QString color = QString::fromLatin1(kGrey);
    switch (m_networkController->state()) {
    case NetworkSwitchState::PreparingWifi: color = QString::fromLatin1(kOrange); break;
    case NetworkSwitchState::Disabled: color = QString::fromLatin1(kPurple); break;
    case NetworkSwitchState::Failed: color = QString::fromLatin1(kRed); break;
    case NetworkSwitchState::RestorePending:
    case NetworkSwitchState::Idle:
    default: break;
    }
    QString flow = m_networkController->statusDetail();
    if (flow.trimmed().isEmpty())
        flow = QStringLiteral("待机");
    setValue(m_netFlow, flow, color);
}

void StatusPage::refreshK20()
{
    if (!m_k20Value || !m_k20)
        return;
    setValue(m_k20Value, m_k20->statusText(), colorFor(m_k20->state()));
}

bool StatusPage::sampleCpu(double *percent)
{
#ifdef Q_OS_WIN
    FILETIME idleTime{};
    FILETIME kernelTime{};
    FILETIME userTime{};
    if (!GetSystemTimes(&idleTime, &kernelTime, &userTime))
        return false;

    auto toU64 = [](const FILETIME &ft) -> quint64 {
        return (static_cast<quint64>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    };
    const quint64 idle = toU64(idleTime);
    const quint64 kernel = toU64(kernelTime); // 含 idle
    const quint64 user = toU64(userTime);

    bool valid = false;
    if (m_haveCpuBaseline) {
        const quint64 dIdle = idle - m_prevIdle;
        const quint64 dKernel = kernel - m_prevKernel;
        const quint64 dUser = user - m_prevUser;
        const quint64 total = dKernel + dUser;
        if (total > 0) {
            const quint64 busy = total > dIdle ? total - dIdle : 0;
            if (percent)
                *percent = qBound(0.0, double(busy) * 100.0 / double(total), 100.0);
            valid = true;
        }
    }
    m_prevIdle = idle;
    m_prevKernel = kernel;
    m_prevUser = user;
    m_haveCpuBaseline = true;
    return valid;
#else
    if (percent)
        *percent = 0.0;
    return false;
#endif
}

void StatusPage::refreshResources()
{
    if (!m_cpuBar)
        return;

    // CPU
    double cpu = 0.0;
    if (sampleCpu(&cpu)) {
        m_cpuBar->setValue(qBound(0, int(cpu + 0.5), 100));
        m_cpuValue->setText(QStringLiteral("%1%").arg(QString::number(cpu, 'f', 0)));
        m_cpuValue->setToolTip(QString());
    } else {
        m_cpuBar->setValue(0);
        m_cpuValue->setText(QStringLiteral("—"));
    }

    // 内存
    bool memOk = false;
#ifdef Q_OS_WIN
    MEMORYSTATUSEX st{};
    st.dwLength = sizeof(st);
    if (GlobalMemoryStatusEx(&st) && st.ullTotalPhys > 0) {
        const double total = double(st.ullTotalPhys);
        const double used = double(st.ullTotalPhys - st.ullAvailPhys);
        const int pct = qBound(0, int(used / total * 100.0 + 0.5), 100);
        m_memBar->setValue(pct);
        m_memValue->setText(QStringLiteral("%1 / %2 GB")
                                .arg(used / 1024.0 / 1024.0 / 1024.0, 0, 'f', 1)
                                .arg(total / 1024.0 / 1024.0 / 1024.0, 0, 'f', 1));
        m_memValue->setToolTip(QStringLiteral("占用 %1%").arg(pct));
        memOk = true;
    }
#endif
    if (!memOk) {
        m_memBar->setValue(0);
        m_memValue->setText(QStringLiteral("—"));
    }

    // 显卡
    if (m_gpuHave) {
        m_gpuBar->setValue(qBound(0, int(m_gpuPercent + 0.5), 100));
        m_gpuValue->setText(QStringLiteral("%1% · %2°C")
                                .arg(QString::number(m_gpuPercent, 'f', 0))
                                .arg(QString::number(m_gpuTemp, 'f', 0)));
    } else {
        m_gpuBar->setValue(0);
        m_gpuValue->setText(m_gpuUnavailable ? QStringLiteral("未检测到") : QStringLiteral("—"));
    }
}

void StatusPage::startGpuSample()
{
#ifdef Q_OS_WIN
    if (m_gpuUnavailable)
        return;
    if (m_gpuProc && m_gpuProc->state() != QProcess::NotRunning)
        return;

    const quint64 gen = ++m_gpuGen;
    auto *proc = new QProcess(this);
    m_gpuProc = proc;

    connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this, proc, gen](int exitCode, QProcess::ExitStatus status) {
                if (gen == m_gpuGen && status == QProcess::NormalExit && exitCode == 0) {
                    const QString text = QString::fromLocal8Bit(proc->readAllStandardOutput());
                    const QString line = text.section(QLatin1Char('\n'), 0, 0).trimmed();
                    const QStringList parts = line.split(QLatin1Char(','));
                    if (parts.size() >= 5) {
                        bool okPct = false;
                        const double pct = parts.at(1).trimmed().toDouble(&okPct);
                        if (okPct) {
                            m_gpuHave = true;
                            m_gpuPercent = pct;
                            m_gpuTemp = parts.at(2).trimmed().toDouble();
                            m_gpuName = parts.at(0).trimmed();
                            const double used = parts.at(3).trimmed().toDouble();
                            const double total = parts.at(4).trimmed().toDouble();
                            const QString tip = total > 0.0
                                ? QStringLiteral("%1 · 显存 %2 / %3 MB").arg(m_gpuName)
                                      .arg(QString::number(used, 'f', 0))
                                      .arg(QString::number(total, 'f', 0))
                                : m_gpuName;
                            m_gpuValue->setToolTip(tip);
                            refreshResources();
                        }
                    }
                }
                if (m_gpuProc == proc)
                    m_gpuProc = nullptr;
                proc->deleteLater();
            });
    connect(proc, &QProcess::errorOccurred, this, [this, proc, gen](QProcess::ProcessError err) {
        if (err != QProcess::FailedToStart)
            return;
        if (gen == m_gpuGen)
            m_gpuUnavailable = true;
        if (m_gpuProc == proc)
            m_gpuProc = nullptr;
        proc->deleteLater();
        refreshResources();
    });

    // 卡住或不可用时最多等 800ms，下一次 tick 再试
    QTimer::singleShot(800, this, [this, gen]() {
        if (gen != m_gpuGen)
            return;
        if (m_gpuProc && m_gpuProc->state() != QProcess::NotRunning)
            m_gpuProc->kill();
    });

    proc->start(QStringLiteral("nvidia-smi"),
                {QStringLiteral("--query-gpu=name,utilization.gpu,temperature.gpu,memory.used,memory.total"),
                 QStringLiteral("--format=csv,noheader,nounits")});
#endif
}

void StatusPage::refreshProgram()
{
    if (!m_uptimeValue)
        return;

    // 运行时长
    const qint64 totalSec = m_uptime.elapsed() / 1000;
    const qint64 h = totalSec / 3600;
    const qint64 m = (totalSec % 3600) / 60;
    const qint64 s = totalSec % 60;
    const QString up = h > 0
        ? QStringLiteral("%1 小时 %2 分").arg(h).arg(m)
        : QStringLiteral("%1 分 %2 秒").arg(m).arg(s);
    setValue(m_uptimeValue, up);

    // 权限
    const bool admin = AdminUtils::isRunningAsAdmin();
    setValue(m_adminValue,
             admin ? QStringLiteral("管理员") : QStringLiteral("普通用户"),
             admin ? QString::fromLatin1(kGreen) : QString::fromLatin1(kRed));

    // 开机自启
    QString autoStart = QStringLiteral("已关闭");
    QString autoColor = QString::fromLatin1(kGrey);
    if (m_settings->isAutoStart()) {
        if (m_settings->autoStartMethod() == QStringLiteral("task")) {
            autoStart = QStringLiteral("登录任务（免 UAC）");
            autoColor = QString::fromLatin1(kGreen);
        } else {
            autoStart = QStringLiteral("启动项");
            autoColor = QString::fromLatin1(kOrange);
        }
    }
    setValue(m_autoStartValue, autoStart, autoColor);

    // 日志
    const QString logPath = qEnvironmentVariable("LOCALAPPDATA") + QStringLiteral("/Relay/relay.log");
    setValue(m_logValue, QStringLiteral("relay.log"), QString(), 180);
    m_logValue->setToolTip(logPath);
    if (m_openLogBtn)
        m_openLogBtn->setToolTip(QFileInfo::exists(logPath) ? logPath : QFileInfo(logPath).absolutePath());
}
