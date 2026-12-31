#include "K20Reporter.h"

#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QJsonValue>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QTimer>
#include <QUrl>
#include <cmath>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

constexpr int kRequestTimeoutMs = 3000;
constexpr int kOfflineTimeoutMs = 2000;
constexpr int kGpuTimeoutMs = 700;
constexpr int kProbePrimaryEveryTicks = 12;

double round1(double v)
{
    return std::round(v * 10.0) / 10.0;
}

} // namespace

QString K20Reporter::configPath()
{
    QString base = qEnvironmentVariable("APPDATA");
    if (base.isEmpty())
        base = QDir::homePath();
    return QDir(base).filePath(QStringLiteral("k20-desk/desk.json"));
}

K20Reporter::K20Reporter(QObject *parent)
    : QObject(parent)
{
    m_nam = new QNetworkAccessManager(this);
    // 网关在局域网内，必须绕开系统代理（FlClash 等），与原 Rust 的 no_proxy 一致
    m_nam->setProxy(QNetworkProxy::NoProxy);

    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &K20Reporter::onTick);
}

K20Reporter::~K20Reporter()
{
    m_timer.stop();
    if (m_gpuProc && m_gpuProc->state() != QProcess::NotRunning) {
        m_gpuProc->kill();
        m_gpuProc->waitForFinished(300);
    }
}

void K20Reporter::setEnabled(bool enabled)
{
    m_enabled = enabled;
    reloadSettings();
}

void K20Reporter::reloadSettings()
{
    m_timer.stop();
    if (m_inflight) {
        QNetworkReply *r = m_inflight;
        m_inflight = nullptr;
        r->disconnect(this);
        r->abort();
        r->deleteLater();
    }
    if (m_gpuProc && m_gpuProc->state() != QProcess::NotRunning) {
        // 杀掉在途采样进程；其 finished/errorOccurred 会因 gen 不匹配被忽略
        m_gpuProc->disconnect(this);
        m_gpuProc->kill();
    }
    m_gpuProc = nullptr;
    resetRuntime();

    if (!m_enabled) {
        setState(State::Disabled, QStringLiteral("已关闭"));
        return;
    }

    loadConfig();
    if (!m_configValid) {
        setState(State::NotConfigured, QStringLiteral("未配置：") + m_configError);
        return;
    }

    m_channels.clear();
    m_channels.append(Channel{QStringLiteral("P-5G 有线"), m_primaryUrl});
    if (!m_altUrl.isEmpty()) {
        // 3093 网关需要 ?token= 才不 302；Bearer 头仍照常携带
        const QChar sep = m_altUrl.contains(QLatin1Char('?')) ? QLatin1Char('&') : QLatin1Char('?');
        m_channels.append(Channel{QStringLiteral("科盛-5G 无线"),
                                  m_altUrl + sep + QStringLiteral("token=") + m_token});
    }

    // 采一次 CPU 基线，首轮上报即可得到有效值
    sampleCpu(nullptr);

    QString altDesc;
    if (!m_altUrl.isEmpty())
        altDesc = QStringLiteral(" | 备 ") + m_altUrl;
    qInfo().noquote() << QStringLiteral("[K20] 启动上报：主 %1%2 每 %3 秒")
                             .arg(m_primaryUrl, altDesc).arg(m_intervalSec);

    setState(State::Connecting, QStringLiteral("连接中…"));
    scheduleNext(0);
}

void K20Reporter::resetRuntime()
{
    m_channels.clear();
    m_active = 0;
    m_recoveredTicks = 0;
    m_failures = 0;
    m_hasLoggedState = false;
    m_lastLoggedOk = false;
    m_lastLoggedChannel = 0;
    m_haveCpuBaseline = false;
    m_order.clear();
    m_orderPos = 0;
    m_lastError.clear();
    m_pendingBody.clear();
    m_tickGpu = QJsonObject();
    m_sampling = false;
    ++m_tickGen;
}

void K20Reporter::loadConfig()
{
    m_configValid = false;
    m_configError.clear();
    m_primaryUrl.clear();
    m_altUrl.clear();
    m_token.clear();
    m_intervalSec = 5;

    const QString path = configPath();
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        m_configError = QStringLiteral("读不到 %1").arg(QDir::toNativeSeparators(path));
        return;
    }

    QByteArray raw = file.readAll();
    if (raw.startsWith("\xEF\xBB\xBF"))
        raw.remove(0, 3);

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        m_configError = QStringLiteral("desk.json 不是合法 JSON");
        return;
    }

    const QJsonObject obj = doc.object();
    m_primaryUrl = obj.value(QStringLiteral("url")).toString().trimmed();
    m_token = obj.value(QStringLiteral("token")).toString().trimmed();
    m_altUrl = obj.value(QStringLiteral("alt_url")).toString().trimmed();
    int interval = obj.value(QStringLiteral("interval_sec")).toInt(5);
    if (interval < 1)
        interval = 1;
    m_intervalSec = interval;

    if (m_primaryUrl.isEmpty() || m_token.isEmpty()) {
        m_configError = QStringLiteral("desk.json 缺少 url 或 token");
        return;
    }
    m_configValid = true;
}

void K20Reporter::onTick()
{
    if (!m_enabled || !m_configValid)
        return;
    if (m_sampling)
        return;

    const quint64 gen = ++m_tickGen;
    m_sampling = true;
    m_tickGpu = QJsonObject();
    startGpuSample(gen);

    // nvidia-smi 卡住或不可用时，最多等 kGpuTimeoutMs 仍照常上报（不带 gpu 字段）
    QTimer::singleShot(kGpuTimeoutMs, this, [this, gen]() {
        if (gen != m_tickGen || !m_sampling)
            return;
        m_sampling = false;
        if (m_gpuProc && m_gpuProc->state() != QProcess::NotRunning)
            m_gpuProc->kill();
        m_gpuProc = nullptr;
        postSample();
    });
}

void K20Reporter::startGpuSample(quint64 gen)
{
    auto *proc = new QProcess(this);
    m_gpuProc = proc;

    connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this, proc, gen](int exitCode, QProcess::ExitStatus status) {
                const bool current = (gen == m_tickGen && m_sampling);
                if (current && status == QProcess::NormalExit && exitCode == 0) {
                    const QString text = QString::fromLocal8Bit(proc->readAllStandardOutput());
                    const QString line = text.section(QLatin1Char('\n'), 0, 0).trimmed();
                    const QStringList parts = line.split(QLatin1Char(','));
                    if (parts.size() >= 5) {
                        QJsonObject gpu;
                        const QString name = parts.at(0).trimmed();
                        if (!name.isEmpty())
                            gpu.insert(QStringLiteral("name"), name);
                        bool ok = false;
                        const double percent = parts.at(1).trimmed().toDouble(&ok);
                        if (ok)
                            gpu.insert(QStringLiteral("percent"), round1(percent));
                        const double temp = parts.at(2).trimmed().toDouble(&ok);
                        if (ok)
                            gpu.insert(QStringLiteral("temp_celsius"), round1(temp));
                        const double used = parts.at(3).trimmed().toDouble(&ok);
                        const double total = ok ? parts.at(4).trimmed().toDouble(&ok) : 0.0;
                        if (ok && total > 0.0)
                            gpu.insert(QStringLiteral("vram_percent"), round1(used / total * 100.0));
                        if (!gpu.isEmpty())
                            m_tickGpu = gpu;
                    }
                }
                if (m_gpuProc == proc)
                    m_gpuProc = nullptr;
                proc->deleteLater();
                finishGpuSample(gen);
            });
    connect(proc, &QProcess::errorOccurred, this, [this, proc, gen](QProcess::ProcessError err) {
        // 启动失败（没装 nvidia-smi / 不在 PATH）时不等超时，直接无 GPU 上报
        if (err != QProcess::FailedToStart)
            return;
        if (m_gpuProc == proc)
            m_gpuProc = nullptr;
        proc->deleteLater();
        finishGpuSample(gen);
    });

    proc->start(QStringLiteral("nvidia-smi"),
                {QStringLiteral("--query-gpu=name,utilization.gpu,temperature.gpu,memory.used,memory.total"),
                 QStringLiteral("--format=csv,noheader,nounits")});
}

void K20Reporter::finishGpuSample(quint64 gen)
{
    if (gen != m_tickGen || !m_sampling)
        return;
    m_sampling = false;
    postSample();
}

void K20Reporter::postSample()
{
    if (!m_enabled || !m_configValid || m_channels.isEmpty())
        return;

    m_pendingBody = QJsonDocument(buildBody()).toJson(QJsonDocument::Compact);

    // 先试当前渠道，失败当轮立刻试另一条；处于备渠道时每 12 轮探一次主渠道，主恢复即切回
    m_order.clear();
    if (m_channels.size() > 1) {
        if (m_active == 1) {
            ++m_recoveredTicks;
            if (m_recoveredTicks >= kProbePrimaryEveryTicks) {
                m_recoveredTicks = 0;
                m_order.append(0);
                m_order.append(1);
            } else {
                m_order.append(1);
                m_order.append(0);
            }
        } else {
            m_order.append(0);
            m_order.append(1);
        }
    } else {
        m_order.append(0);
    }
    m_orderPos = 0;
    m_lastError.clear();
    attemptNextChannel();
}

void K20Reporter::attemptNextChannel()
{
    while (m_orderPos < m_order.size()) {
        const int idx = m_order.at(m_orderPos);
        const QUrl url(m_channels.at(idx).url);
        if (!url.isValid() || url.scheme().isEmpty()) {
            m_lastError = QStringLiteral("上报地址无效");
            ++m_orderPos;
            continue;
        }

        QNetworkRequest req(url);
        req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        req.setRawHeader("Authorization", "Bearer " + m_token.toUtf8());
        req.setTransferTimeout(kRequestTimeoutMs);

        QNetworkReply *reply = m_nam->post(req, m_pendingBody);
        m_inflight = reply;
        connect(reply, &QNetworkReply::finished, this, [this, reply, idx]() {
            handleReply(reply, idx);
        });
        return;
    }
    handleAllFailed();
}

void K20Reporter::handleReply(QNetworkReply *reply, int channelIndex)
{
    if (m_inflight == reply)
        m_inflight = nullptr;
    reply->deleteLater();

    if (!m_enabled || !m_configValid)
        return;
    if (m_orderPos >= m_order.size() || m_order.at(m_orderPos) != channelIndex)
        return;

    const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (reply->error() == QNetworkReply::NoError && httpStatus >= 200 && httpStatus < 300) {
        handleSuccess(channelIndex);
        return;
    }

    if (reply->error() == QNetworkReply::NoError)
        m_lastError = QStringLiteral("HTTP %1").arg(httpStatus);
    else if (reply->error() == QNetworkReply::TimeoutError
             || reply->error() == QNetworkReply::OperationCanceledError)
        m_lastError = QStringLiteral("连接超时");
    else if (reply->error() == QNetworkReply::ConnectionRefusedError
             || reply->error() == QNetworkReply::HostNotFoundError
             || reply->error() == QNetworkReply::NetworkSessionFailedError
             || reply->error() == QNetworkReply::UnknownNetworkError)
        m_lastError = QStringLiteral("连不上网关");
    else
        m_lastError = reply->errorString();

    ++m_orderPos;
    attemptNextChannel();
}

void K20Reporter::handleSuccess(int channelIndex)
{
    if (m_active != channelIndex) {
        qInfo().noquote() << QStringLiteral("[K20] 上报渠道切换：%1 → %2")
                                 .arg(m_channels.value(m_active).name,
                                      m_channels.value(channelIndex).name);
        m_active = channelIndex;
    }
    if (m_active == 0)
        m_recoveredTicks = 0;
    m_failures = 0;

    const bool stateChanged = !m_hasLoggedState || !m_lastLoggedOk
                              || m_lastLoggedChannel != channelIndex;
    if (stateChanged) {
        qInfo().noquote() << QStringLiteral("[K20] 心跳恢复：%1")
                                 .arg(m_channels.at(channelIndex).name);
        m_lastLoggedOk = true;
        m_lastLoggedChannel = channelIndex;
        m_hasLoggedState = true;
    }

    setState(State::Online, QStringLiteral("在线 · %1").arg(m_channels.at(channelIndex).name));
    scheduleNext(m_intervalSec * 1000);
}

void K20Reporter::handleAllFailed()
{
    ++m_failures;
    const QString err = m_lastError.isEmpty() ? QStringLiteral("无可用渠道") : m_lastError;

    const bool stateChanged = !m_hasLoggedState || m_lastLoggedOk;
    if (stateChanged) {
        qWarning().noquote() << QStringLiteral("[K20] 心跳失败：%1（全渠道静默重试）").arg(err);
        m_lastLoggedOk = false;
        m_lastLoggedChannel = m_active;
        m_hasLoggedState = true;
    }

    setState(State::Failed, QStringLiteral("上报失败：%1").arg(err));

    int waitSec = m_intervalSec;
    if (m_failures >= 3)
        waitSec = qBound(5, m_intervalSec, 15);
    scheduleNext(waitSec * 1000);
}

void K20Reporter::scheduleNext(int ms)
{
    m_timer.start(qMax(1, ms));
}

void K20Reporter::setState(State state, const QString &text)
{
    if (m_state == state && m_statusText == text)
        return;
    m_state = state;
    m_statusText = text;
    emit statusChanged();
}

bool K20Reporter::sampleCpu(double *percent)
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

    double value = 0.0;
    if (m_haveCpuBaseline) {
        const quint64 dIdle = idle - m_prevIdle;
        const quint64 dKernel = kernel - m_prevKernel;
        const quint64 dUser = user - m_prevUser;
        const quint64 total = dKernel + dUser;
        if (total > 0) {
            const quint64 busy = total > dIdle ? total - dIdle : 0;
            value = qBound(0.0, double(busy) * 100.0 / double(total), 100.0);
        }
    }
    m_prevIdle = idle;
    m_prevKernel = kernel;
    m_prevUser = user;
    m_haveCpuBaseline = true;
    if (percent)
        *percent = value;
    return true;
#else
    if (percent)
        *percent = 0.0;
    return false;
#endif
}

QJsonObject K20Reporter::buildBody()
{
    double cpuPercent = 0.0;
    sampleCpu(&cpuPercent);

    double memPercent = 0.0;
    double usedGb = 0.0;
    double totalGb = 0.0;
#ifdef Q_OS_WIN
    MEMORYSTATUSEX st{};
    st.dwLength = sizeof(st);
    if (GlobalMemoryStatusEx(&st)) {
        const double totalBytes = double(st.ullTotalPhys);
        const double usedBytes = double(st.ullTotalPhys - st.ullAvailPhys);
        totalGb = round1(totalBytes / 1024.0 / 1024.0 / 1024.0);
        usedGb = round1(usedBytes / 1024.0 / 1024.0 / 1024.0);
        if (totalBytes > 0.0)
            memPercent = round1(usedBytes / totalBytes * 100.0);
    }
#endif

    QJsonObject cpu;
    cpu.insert(QStringLiteral("percent"), round1(cpuPercent));

    QJsonObject memory;
    memory.insert(QStringLiteral("percent"), memPercent);
    memory.insert(QStringLiteral("used_gb"), usedGb);
    memory.insert(QStringLiteral("total_gb"), totalGb);

    QJsonObject body;
    body.insert(QStringLiteral("online"), true);
    body.insert(QStringLiteral("cpu"), cpu);
    body.insert(QStringLiteral("memory"), memory);
    if (!m_tickGpu.isEmpty())
        body.insert(QStringLiteral("gpu"), m_tickGpu);
    return body;
}

void K20Reporter::sendOfflineNow()
{
    if (!m_enabled || !m_configValid)
        return;

    const QUrl url(m_primaryUrl);
    if (!url.isValid() || url.scheme().isEmpty())
        return;

    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setRawHeader("Authorization", "Bearer " + m_token.toUtf8());
    req.setTransferTimeout(kOfflineTimeoutMs);

    QNetworkReply *reply = m_nam->post(req, QByteArrayLiteral("{\"online\":false}"));
    if (!reply->isFinished()) {
        QEventLoop loop;
        QTimer guard;
        guard.setSingleShot(true);
        connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
        connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        guard.start(kOfflineTimeoutMs);
        loop.exec();
    }

    const bool ok = reply->error() == QNetworkReply::NoError;
    const QString err = reply->errorString();
    reply->deleteLater();
    if (ok)
        qInfo().noquote() << QStringLiteral("[K20] 退出：已向网关发送 offline");
    else
        qWarning().noquote() << QStringLiteral("[K20] 退出：offline 发送失败（%1）").arg(err);
}
