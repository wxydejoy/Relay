#include "VirtualMicEngine.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QThread>
#include <QTimer>
#include <QtGlobal>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <utility>

#ifdef Q_OS_WIN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <objbase.h>
#include <mmreg.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#endif

namespace {

const int kPort = 27183;
const char *kSocketName = "virtualmic";
const char *kServiceComponent = "com.weiekko.virtualmic/.MicService";
const int kSourceRate = 48000;      // 手机端固定 48kHz / 16bit / 单声道
const int kSourceChannels = 1;

QString runAdb(const QStringList &args, int timeoutMs = 8000)
{
    QProcess proc;
    proc.setProgram(VirtualMicEngine::adbPath());
    proc.setArguments(args);
    proc.start();
    if (!proc.waitForStarted(timeoutMs)) {
        proc.kill();
        return {};
    }
    if (!proc.waitForFinished(timeoutMs)) {
        proc.kill();
        proc.waitForFinished(1500);
    }
    return QString::fromLocal8Bit(proc.readAllStandardOutput())
         + QString::fromLocal8Bit(proc.readAllStandardError());
}

// 目标格式为 IEEE float 时返回 true（共享模式的混音格式绝大多数是 32bit float）
bool isFloatFormat(const WAVEFORMATEX *wfx)
{
    static const GUID kSubtypeFloat =
        {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

    if (wfx->wFormatTag == WAVE_FORMAT_IEEE_FLOAT)
        return true;
    if (wfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
        const auto *ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE *>(wfx);
        return std::memcmp(&ext->SubFormat, &kSubtypeFloat, sizeof(GUID)) == 0;
    }
    return false;
}

// 独占模式要自己构造格式，免得依赖 mmreg.h 里 KSDATAFORMAT_SUBTYPE_PCM 的宏展开
const GUID kSubtypePcm =
    {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

// 把单声道 16bit PCM 重采样/扩声道写入目标缓冲，返回已消费的源帧数。
// step = 每输出一帧需要前进的源帧数。等于 srcRate/dstRate 时是纯格式转换；
// 略大于 1 时表示"源比消费端快"，多消耗一点源来抵消两条独立时钟的速率差
// （CABLE Input 独占模式实测只能消费 0.985× 实时，必须先把这个差值吃掉，
// 否则源端水位单调上涨、定期被兜底裁剪，听感就是周期性断续）。
int fillBuffer(BYTE *buf, UINT32 frames, const QByteArray &pcm, int dstRate,
               int channels, bool floatOut, float gain, double step, float *peakOut)
{
    const auto *src = reinterpret_cast<const short *>(pcm.constData());
    const int srcFrames = pcm.size() / 2;
    double pos = 0.0;
    float peak = 0.0f;

    for (UINT32 i = 0; i < frames; ++i) {
        float value = 0.0f;
        const int idx = int(pos);
        if (idx < srcFrames) {
            float sample = src[idx] / 32768.0f;
            if (step != 1.0 && idx + 1 < srcFrames) {
                const float next = src[idx + 1] / 32768.0f;
                sample += (next - sample) * float(pos - idx);
            }
            value = sample * gain;
        }
        if (value > 1.0f)
            value = 1.0f;
        if (value < -1.0f)
            value = -1.0f;

        const float magnitude = value < 0.0f ? -value : value;
        if (magnitude > peak)
            peak = magnitude;

        if (floatOut) {
            auto *dst = reinterpret_cast<float *>(buf);
            for (int c = 0; c < channels; ++c)
                dst[i * channels + c] = value;
        } else {
            auto *dst = reinterpret_cast<short *>(buf);
            const short s = short(value * 32767.0f);
            for (int c = 0; c < channels; ++c)
                dst[i * channels + c] = s;
        }
        pos += step;
    }

    if (peakOut)
        *peakOut = peak;
    return int(pos);
}

} // namespace

class VirtualMicThread : public QThread
{
    Q_OBJECT
public:
    VirtualMicThread(QString deviceId, float gainDb, QObject *parent = nullptr)
        : QThread(parent), m_deviceId(std::move(deviceId)), m_gainDb(gainDb) {}

    void requestStop() { m_stop.store(true); }
    void setGainDb(float gainDb) { m_gainDb.store(gainDb); }

signals:
    void levelReady(float dbfs, bool clipped);
    void linkState(bool connected, QString detail);
    void reconnectNeeded();   // 连续连不上本地转发端口，需要重建 adb forward

protected:
    void run() override;

private:
    QString m_deviceId;
    std::atomic<float> m_gainDb;
    std::atomic<bool> m_stop{false};
};

void VirtualMicThread::run()
{
#ifdef Q_OS_WIN
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    WSADATA wsaData;
    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
        emit linkState(false, QStringLiteral("网络初始化失败"));
        CoUninitialize();
        return;
    }

    IMMDeviceEnumerator *enumerator = nullptr;
    IMMDevice *device = nullptr;
    IAudioClient *client = nullptr;
    IAudioRenderClient *render = nullptr;
    WAVEFORMATEX *mixFormat = nullptr;
    HANDLE bufferEvent = nullptr;
    SOCKET sock = INVALID_SOCKET;
    QByteArray pcm;
    bool linkUp = false;
    bool started = false;

    // 诊断输出同时写 stderr 和 %LOCALAPPDATA%\Relay\vmic.log —— GUI 双击启动时
    // stderr 没有落脚点，现场排查只能靠文件。线程生命周期内覆盖写一份。
    FILE *diagLog = nullptr;
    {
        QByteArray dir = qgetenv("LOCALAPPDATA");
        if (dir.isEmpty())
            dir = QByteArray("C:/Windows/Temp");
        const QString path = QString::fromLocal8Bit(dir) + QStringLiteral("/Relay/vmic.log");
        diagLog = std::fopen(path.toLocal8Bit().constData(), "w");
    }
    auto diag = [diagLog](const char *fmt, ...) {
        char line[512];
        va_list ap;
        va_start(ap, fmt);
        std::vsnprintf(line, sizeof(line), fmt, ap);
        va_end(ap);
        std::fputs(line, stderr);
        std::fflush(stderr);
        if (diagLog) {
            std::fputs(line, diagLog);
            std::fflush(diagLog);
        }
    };

    auto cleanup = [&]() {
        if (client)
            client->Stop();
        if (sock != INVALID_SOCKET) {
            closesocket(sock);
            sock = INVALID_SOCKET;
        }
        if (bufferEvent)
            CloseHandle(bufferEvent);
        if (mixFormat)
            CoTaskMemFree(mixFormat);
        if (render)
            render->Release();
        if (client)
            client->Release();
        if (device)
            device->Release();
        if (enumerator)
            enumerator->Release();
        WSACleanup();
        if (diagLog) {
            std::fclose(diagLog);
            diagLog = nullptr;
        }
        CoUninitialize();
    };

    // 设备被禁用 / 拔出 / 驱动重启后，这条渲染流就作废了，必须整个重开
    auto deviceLost = [](HRESULT hr) {
        return hr == AUDCLNT_E_DEVICE_INVALIDATED || hr == AUDCLNT_E_SERVICE_NOT_RUNNING;
    };
    auto releaseAudio = [&]() {
        if (client)
            client->Stop();
        if (render) {
            render->Release();
            render = nullptr;
        }
        if (client) {
            client->Release();
            client = nullptr;
        }
        if (bufferEvent) {
            CloseHandle(bufferEvent);
            bufferEvent = nullptr;
        }
        if (mixFormat) {
            CoTaskMemFree(mixFormat);
            mixFormat = nullptr;
        }
        if (device) {
            device->Release();
            device = nullptr;
        }
        if (enumerator) {
            enumerator->Release();
            enumerator = nullptr;
        }
    };

    const std::wstring wideId = m_deviceId.toStdWString();
    bool reopen = false;


    for (;;) {
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                    __uuidof(IMMDeviceEnumerator),
                                    reinterpret_cast<void **>(&enumerator)))) {
            emit linkState(false, QStringLiteral("无法访问音频设备"));
            cleanup();
            return;
        }

        HRESULT hr = S_OK;
        if (m_deviceId.isEmpty()) {
            hr = enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &device);
        } else {
            hr = enumerator->GetDevice(wideId.c_str(), &device);
        }
        if (FAILED(hr)) {
            emit linkState(false, QStringLiteral("找不到目标音频设备，请重新选择"));
            cleanup();
            return;
        }

        if (FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void **>(&client)))) {
            emit linkState(false, QStringLiteral("无法打开目标音频设备"));
            cleanup();
            return;
        }

        if (FAILED(client->GetMixFormat(&mixFormat))) {
            emit linkState(false, QStringLiteral("无法获取设备格式"));
            cleanup();
            return;
        }

        // 三级递降，目标是尽量压低缓冲：
        //   1) 独占 5ms —— CABLE Input 只有本程序写入，独占不影响别的应用读 CABLE Output
        //   2) 共享 + 引擎最小周期（虚拟声卡通常 10ms）
        //   3) 共享 20ms —— 原行为，保证任何驱动都能跑起来
        bool opened = false;

        // 默认共享模式。实测过独占：CABLE Input 的独占消费速率依赖请求的缓冲大小，
        // 20ms→0.985×、11ms→0.762×，都不足以实时；且独占会锁死设备。
        // 共享模式 22ms、fps=48200，时钟由 audio engine 统一，是唯一稳定的路。
        // VMIC_EXCLUSIVE=1 仅供实验。
        const bool forceExclusive = qEnvironmentVariableIntValue("VMIC_EXCLUSIVE") == 1;
        if (forceExclusive) {
            auto *ex = reinterpret_cast<WAVEFORMATEXTENSIBLE *>(
                CoTaskMemAlloc(sizeof(WAVEFORMATEXTENSIBLE)));
            if (ex) {
                ZeroMemory(ex, sizeof(WAVEFORMATEXTENSIBLE));
                ex->Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
                ex->Format.nChannels = 2;
                ex->Format.nSamplesPerSec = kSourceRate;
                ex->Format.wBitsPerSample = 16;
                ex->Format.nBlockAlign =
                    WORD(ex->Format.nChannels * ex->Format.wBitsPerSample / 8);
                ex->Format.nAvgBytesPerSec =
                    ex->Format.nSamplesPerSec * ex->Format.nBlockAlign;
                ex->Format.cbSize =
                    WORD(sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX));
                ex->Samples.wValidBitsPerSample = 16;
                ex->dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
                ex->SubFormat = kSubtypePcm;

                WAVEFORMATEX *closest = nullptr;
                const HRESULT supported = client->IsFormatSupported(
                    AUDCLNT_SHAREMODE_EXCLUSIVE, &ex->Format, &closest);
                if (closest)
                    CoTaskMemFree(closest);

                // 实测 CABLE Input 的设备周期是 10.5ms（504 帧）：5 秒内只收到 476 次
                // 事件回调。缓冲必须 ≥ 设备周期，否则每周期少喂 24 帧、等效消费
                // 速率掉到 0.952×。取 11ms（110000 REFERENCE_TIME）略高于周期。
                int wasapiMs = qEnvironmentVariableIntValue("VMIC_WASAPI_MS");
                if (wasapiMs <= 0)
                    wasapiMs = 11;
                const REFERENCE_TIME exBuffer = REFERENCE_TIME(wasapiMs) * 10000;
                const HRESULT exHr = (supported == S_OK)
                    ? client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE,
                                          AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                          exBuffer, exBuffer, &ex->Format, nullptr)
                    : supported;
                diag("[vmic] exclusive try: supported=0x%08lx init=0x%08lx req=%dms\n",
                     static_cast<unsigned long>(supported),
                     static_cast<unsigned long>(exHr), wasapiMs);
                if (SUCCEEDED(exHr)) {
                    CoTaskMemFree(mixFormat);
                    mixFormat = &ex->Format;   // cleanup() 里统一 CoTaskMemFree
                    opened = true;
                } else {
                    CoTaskMemFree(ex);
                }
            }
        }

        if (!opened) {
            REFERENCE_TIME defaultPeriod = 0;
            REFERENCE_TIME minPeriod = 0;
            if (FAILED(client->GetDevicePeriod(&defaultPeriod, &minPeriod)) || minPeriod <= 0)
                minPeriod = 100000; // 10ms 兜底

            const HRESULT minHr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                                     AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                                     minPeriod, 0, mixFormat, nullptr);
            diag( "[vmic] shared try: period=%lld minHr=0x%08lx\n",
                         static_cast<long long>(minPeriod),
                         static_cast<unsigned long>(minHr));
            if (FAILED(minHr)) {
                const REFERENCE_TIME bufferDuration = 200000; // 20ms 原值
                const HRESULT fallbackHr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                                              AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                                              bufferDuration, 0, mixFormat, nullptr);
                diag( "[vmic] shared fallback 20ms: hr=0x%08lx\n",
                             static_cast<unsigned long>(fallbackHr));
                if (FAILED(fallbackHr)) {
                    emit linkState(false, QStringLiteral("音频设备初始化失败"));
                    cleanup();
                    return;
                }
            }
        }

        bufferEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!bufferEvent || FAILED(client->SetEventHandle(bufferEvent))) {
            emit linkState(false, QStringLiteral("音频事件创建失败"));
            cleanup();
            return;
        }

        UINT32 bufferFrames = 0;
        if (FAILED(client->GetBufferSize(&bufferFrames))
            || FAILED(client->GetService(__uuidof(IAudioRenderClient),
                                         reinterpret_cast<void **>(&render)))
            || FAILED(client->Start())) {
            emit linkState(false, QStringLiteral("音频流启动失败"));
            cleanup();
            return;
        }

        started = true;
        const int dstRate = int(mixFormat->nSamplesPerSec);
        const int channels = qMax(1, int(mixFormat->nChannels));
        const bool floatOut = isFloatFormat(mixFormat);

        // 诊断：实际落到哪一档缓冲，换算成毫秒，便于现场核对延迟预算
        diag( "[vmic] opened=%s frames=%u rate=%d ch=%d float=%d latency=%.2fms\n",
                     opened ? "exclusive" : "shared", bufferFrames, dstRate, channels,
                     int(floatOut),
                     dstRate > 0 ? 1000.0 * bufferFrames / dstRate : 0.0);

        pcm.reserve(kSourceRate * 2 * 2);
        QElapsedTimer meterClock;
        meterClock.start();
        QElapsedTimer linkClock;
        linkClock.start();

        // ---- 自适应抖动缓冲 ----
        // 手机端数据是成批到达的：安卓 HAL 按周期交付，一次可能给几十毫秒的量，
        // 中间这段时间一个字节都没有。若"有数据就立刻写出"，WASAPI 的缓冲会被
        // 拉空，听感就是断断续续。这里维持一个目标水位，攒够才允许消费；
        // 每次拉空就把水位抬 10ms，连续 3 秒不拉空就降 5ms，让水位自动收敛到
        // 这台机器真实抖动所需的最小值。
        const int srcRate = kSourceRate;
        const int prefillStep = qMax(1, srcRate / 100);          // 10ms
        const int prefillHalf = qMax(1, srcRate / 200);          // 5ms
        const int prefillMin = qMax(srcRate / 50, 240);           // 20ms 下限
        const int prefillMax = qMax(prefillMin, srcRate * 120 / 1000); // 120ms 上限，别把延迟堆高
        int prefillFrames = qBound(prefillMin, srcRate * 30 / 1000, prefillMax);
        // 现场调参用：VMIC_PREFILL_MS=60 可固定水位，跳过自适应
        const int envPrefill = qEnvironmentVariableIntValue("VMIC_PREFILL_MS");
        if (envPrefill > 0)
            prefillFrames = qBound(prefillMin, envPrefill * srcRate / 1000, prefillMax);
        bool primed = false;
        int underruns = 0;
        int shortWrites = 0;
        // 自适应重采样：baseStep 只做 48k→设备采样率的格式换算，drainRatio 负责
        // 两条独立时钟（手机晶振 vs CABLE Input 晶振）的速率差。
        // 注意：共享模式下 audio engine 自己会重采样，fps 实测 48200（差 0.4%），
        // 不需要再叠一层；实测强行叠加反而把 ratio 冲到 1.035、制造断供。
        // 因此默认关闭，仅 VMIC_ASRC=1 时启用（配独占模式实验用）。
        const double baseStep = double(kSourceRate) / double(dstRate);
        const bool useAsrc = qEnvironmentVariableIntValue("VMIC_ASRC") == 1;
        double drainRatio = 1.0;
        qint64 cleanSinceMs = 0;
        qint64 diagMs = 0;
        qint64 writes = 0;
        qint64 emptyWritable = 0;
        qint64 framesWritten = 0;
        qint64 fpsMarkFrames = 0;
        qint64 fpsMarkMs = 0;
        qint64 connectFailingSinceMs = -1;   // 首次 connect 失败的时刻，-1 = 未在失败
        qint64 lastEventMs = linkClock.elapsed();

        // 先把缓冲填满静音，避免起播时的爆音
        emit linkState(false, QStringLiteral("等待手机连接…"));

        while (!m_stop.load()) {
            reopen = false;
            // 1) 维护到手机端的连接
            if (sock == INVALID_SOCKET) {
                SOCKET candidate = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
                sockaddr_in addr{};
                addr.sin_family = AF_INET;
                addr.sin_port = htons(kPort);
                addr.sin_addr.s_addr = inet_addr("127.0.0.1");
                if (::connect(candidate, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == 0) {
                    u_long nonBlocking = 1;
                    ioctlsocket(candidate, FIONBIO, &nonBlocking);
                    sock = candidate;
                    connectFailingSinceMs = -1;
                } else {
                    closesocket(candidate);
                    // adb 的端口转发绑定在单次 USB 连接上：手机重新枚举、adb 服务重启后
                    // 转发就没了，光在这里重试 connect 永远连不上。持续失败一段时间就让
                    // 界面线程去重建转发，之后每 5 秒再试一次直到连上。
                    if (connectFailingSinceMs < 0) {
                        connectFailingSinceMs = linkClock.elapsed();
                    } else if (linkClock.elapsed() - connectFailingSinceMs >= 5000) {
                        connectFailingSinceMs = linkClock.elapsed();
                        emit reconnectNeeded();
                    }
                    ::Sleep(300);
                }
            }

            if (sock != INVALID_SOCKET) {
                char chunk[8192];
                for (;;) {
                    const int received = ::recv(sock, chunk, sizeof(chunk), 0);
                    if (received > 0) {
                        pcm.append(chunk, received);
                        if (!linkUp) {
                            linkUp = true;
                            emit linkState(true, QStringLiteral("已连接 · 传输中"));
                        }
                    } else if (received == 0) {
                        closesocket(sock);
                        sock = INVALID_SOCKET;
                        if (linkUp) {
                            linkUp = false;
                            emit linkState(false, QStringLiteral("手机端已断开，正在重连…"));
                        }
                        break;
                    } else if (WSAGetLastError() != WSAEWOULDBLOCK) {
                        // 连接被重置 / adb 服务退出时 recv 返回 -1（不是"暂无数据"）。
                        // 这个 socket 已经死了，必须丢弃并回到重连分支，
                        // 否则会一直抱着一具尸体收不到任何数据。
                        closesocket(sock);
                        sock = INVALID_SOCKET;
                        connectFailingSinceMs = linkClock.elapsed();
                        if (linkUp) {
                            linkUp = false;
                            emit linkState(false, QStringLiteral("手机端已断开，正在重连…"));
                        }
                        break;
                    } else {
                        break; // 暂无数据
                    }
                }
            }

            // 最多缓存 2 秒，防止延迟越积越大
            const int maxBuffered = kSourceRate * 2 * 2;
            if (pcm.size() > maxBuffered)
                pcm.remove(0, pcm.size() - maxBuffered);

            // 2) 等音频设备要数据
            const DWORD wait = WaitForSingleObject(bufferEvent, 60);
            if (wait == WAIT_OBJECT_0) {
                lastEventMs = linkClock.elapsed();
            } else if (linkClock.elapsed() - lastEventMs > 2000) {
                // 共享模式正常每 10ms 一次事件。超过 2 秒一次都没有 = 流已经作废
                // （设备被禁用/拔出、驱动重启、睡眠唤醒）。不重开的话界面还显示
                // "已连接"，声音却全丢。
                reopen = true;
                break;
            } else {
                continue;
            }

            UINT32 padding = 0;
            const HRESULT padHr = client->GetCurrentPadding(&padding);
            if (FAILED(padHr)) {
                if (deviceLost(padHr)) {
                    reopen = true;
                    break;
                }
                continue;
            }
            const UINT32 writable = bufferFrames - padding;
            if (writable == 0) {
                ++emptyWritable;
                if (linkClock.elapsed() - diagMs >= 5000) {
                    diagMs = linkClock.elapsed();
                    diag("[vmic] STALL pad=%u buf=%u writes=%lld empty=%lld pcm=%dms under=%d\n",
                         unsigned(padding), unsigned(bufferFrames),
                         static_cast<long long>(writes), static_cast<long long>(emptyWritable),
                         int(pcm.size() / 2) * 1000 / srcRate, underruns);
                }
                continue;
            }

            BYTE *target = nullptr;
            const HRESULT bufferHr = render->GetBuffer(writable, &target);
            if (FAILED(bufferHr)) {
                if (deviceLost(bufferHr)) {
                    reopen = true;
                    break;
                }
                continue;
            }

            const float gain = std::pow(10.0f, m_gainDb.load() / 20.0f);

            // 喂满这一块需要多少源帧
            const int needFrames = qMax(1, int(std::ceil(writable * double(srcRate)
                                                        / double(dstRate))));
            const int availFrames = pcm.size() / 2;

            bool writeSilence = false;
            if (!primed) {
                if (availFrames < prefillFrames) {
                    writeSilence = true;   // 起播前攒水位，先出静音让流活着
                } else {
                    primed = true;
                    cleanSinceMs = linkClock.elapsed();
                }
            } else if (availFrames < needFrames) {
                // 断供：照常写出（fillBuffer 自动给不足的部分补静音），不退回攒水位
                // 状态。退回的话每次断供都要重新攒满水位，那段时间全是静音，
                // 听感比单纯的短缺口更差。
                ++underruns;
                prefillFrames = qMin(prefillFrames + prefillStep, prefillMax);
                cleanSinceMs = linkClock.elapsed();
            }

            float peak = 0.0f;
            int consumed = 0;
            if (writeSilence) {
                // 全静音，且不消耗 pcm —— 水位继续累积，下一轮才有东西可播
                std::memset(target, 0, size_t(writable) * mixFormat->nBlockAlign);
            } else {
                consumed = fillBuffer(target, writable, pcm, dstRate, channels,
                                      floatOut, gain, baseStep * drainRatio, &peak);
                if (consumed > availFrames)
                    ++shortWrites;
            }
            render->ReleaseBuffer(writable, 0);
            ++writes;
            framesWritten += writable;

            if (consumed > 0)
                pcm.remove(0, qMin(pcm.size(), consumed * 2));

            if (useAsrc && consumed > 0) {
                const double errSec = double(pcm.size() / 2 - prefillFrames) / srcRate;
                drainRatio = qBound(0.95, drainRatio * (1.0 + 0.02 * errSec), 1.05);
            }

            // 连续 3 秒没拉空就降 5ms，慢慢逼近真实抖动所需的最小水位
            if (primed && prefillFrames > prefillMin
                && linkClock.elapsed() - cleanSinceMs > 3000) {
                prefillFrames = qMax(prefillMin, prefillFrames - prefillHalf);
                cleanSinceMs = linkClock.elapsed();
            }

            if (linkClock.elapsed() - diagMs >= 5000) {
                diagMs = linkClock.elapsed();
                const qint64 spanMs = diagMs - fpsMarkMs;
                const qint64 fps = spanMs > 0
                    ? (framesWritten - fpsMarkFrames) * 1000 / spanMs : 0;
                diag("[vmic] buf=%dms pcm=%dms under=%d writes=%lld empty=%lld fps=%lld ratio=%.4f\n",
                     prefillFrames * 1000 / srcRate,
                     availFrames * 1000 / srcRate, underruns,
                     static_cast<long long>(writes), static_cast<long long>(emptyWritable),
                     static_cast<long long>(fps), drainRatio);
                fpsMarkFrames = framesWritten;
                fpsMarkMs = diagMs;
            }

            if (meterClock.elapsed() >= 45) {
                meterClock.restart();
                const float dbfs = peak > 0.00001f ? 20.0f * std::log10(peak) : -120.0f;
                emit levelReady(dbfs, peak >= 0.995f);
            }
        }

        if (!reopen || m_stop.load())
            break;

        // 输出设备作废：关掉音频侧，等设备回到活动状态（重新启用、蓝牙耳机连回），
        // 再回到循环开头重开。期间把到手机的连接也断掉，免得音频白白积压。
        releaseAudio();
        if (sock != INVALID_SOCKET) {
            closesocket(sock);
            sock = INVALID_SOCKET;
        }
        linkUp = false;
        emit levelReady(-120.0f, false);
        emit linkState(false, QStringLiteral("输出设备已断开，正在等待恢复…"));

        IMMDeviceEnumerator *probe = nullptr;
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                       __uuidof(IMMDeviceEnumerator),
                                       reinterpret_cast<void **>(&probe)))) {
            while (!m_stop.load()) {
                IMMDevice *candidate = nullptr;
                const HRESULT probeHr = m_deviceId.isEmpty()
                    ? probe->GetDefaultAudioEndpoint(eRender, eMultimedia, &candidate)
                    : probe->GetDevice(wideId.c_str(), &candidate);
                DWORD state = 0;
                const bool active = SUCCEEDED(probeHr) && candidate
                    && SUCCEEDED(candidate->GetState(&state))
                    && (state & DEVICE_STATE_ACTIVE);
                if (candidate)
                    candidate->Release();
                if (active)
                    break;
                ::Sleep(500);
            }
            probe->Release();
        }
    }

    if (!started) {
        if (diagLog)
            std::fclose(diagLog);
        return;
    }

    cleanup();
#else
    emit linkState(false, QStringLiteral("当前平台不支持"));
#endif
}

VirtualMicEngine::VirtualMicEngine(QObject *parent)
    : QObject(parent)
{
}

VirtualMicEngine::~VirtualMicEngine()
{
    stop();
}

QString VirtualMicEngine::adbPath()
{
    const QStringList candidates = {
        QStringLiteral("C:/platform-tools/adb.exe"),
        QStringLiteral("C:/adb/adb.exe"),
    };
    for (const QString &path : candidates) {
        if (QFileInfo::exists(path))
            return path;
    }
    return QStringLiteral("adb");
}

QVector<AdbDeviceInfo> VirtualMicEngine::listAdbDevices()
{
    return parseAdbDevices(runAdb({QStringLiteral("devices"), QStringLiteral("-l")}, 5000));
}

void VirtualMicEngine::listAdbDevicesAsync(
    std::function<void(const QVector<AdbDeviceInfo> &)> onDone)
{
    runAdbAsync({QStringLiteral("devices"), QStringLiteral("-l")},
                [onDone](bool, const QString &output) {
                    if (onDone)
                        onDone(parseAdbDevices(output));
                });
}

void VirtualMicEngine::runAdbAsync(const QStringList &args,
                                    std::function<void(bool, const QString &)> onDone)
{
    auto *process = new QProcess(QCoreApplication::instance());
    process->setProgram(adbPath());
    process->setArguments(args);
    process->setProcessChannelMode(QProcess::MergedChannels);
    QObject::connect(process, &QProcess::finished, process,
                     [process, onDone](int exitCode, QProcess::ExitStatus status) {
        const QString output = QString::fromLocal8Bit(process->readAllStandardOutput());
        const bool ok = status == QProcess::NormalExit && exitCode == 0
            && !output.contains(QStringLiteral("error"), Qt::CaseInsensitive);
        process->deleteLater();
        if (onDone)
            onDone(ok, output);
    });
    // 超时保护：adb 卡住（设备离线、授权弹窗）时不能留一堆僵尸进程
    QTimer::singleShot(7000, process, [process]() {
        if (process->state() != QProcess::NotRunning)
            process->kill();
    });
    process->start();
}

void VirtualMicEngine::reestablishLinkAsync(const QString &serial)
{
    if (serial.isEmpty())
        return;

    const QString portArg = QStringLiteral("tcp:%1").arg(kPort);
    const QString target = QStringLiteral("localabstract:%1").arg(QLatin1String(kSocketName));

    // 先清掉可能残留的旧转发（不存在时 adb 会报错，忽略即可），再重建
    runAdbAsync({QStringLiteral("-s"), serial, QStringLiteral("forward"),
                 QStringLiteral("--remove"), portArg},
                [serial, portArg, target](bool, const QString &) {
        runAdbAsync({QStringLiteral("-s"), serial, QStringLiteral("forward"), portArg, target},
                    [serial](bool ok, const QString &) {
            // 转发建好了再补前台服务：手机端服务可能已被系统回收
            if (ok) {
                runAdbAsync({QStringLiteral("-s"), serial, QStringLiteral("shell"),
                             QStringLiteral("am"), QStringLiteral("start-foreground-service"),
                             QStringLiteral("-n"), QLatin1String(kServiceComponent)});
            }
        });
    });
}

QVector<AdbDeviceInfo> VirtualMicEngine::parseAdbDevices(const QString &output)
{
    QVector<AdbDeviceInfo> devices;
    const QStringList lines = output.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString &raw : lines) {
        const QString line = raw.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1String("List of devices"))
            || line.startsWith(QLatin1Char('*'))) {
            continue;
        }
        const QStringList parts = line.split(QRegularExpression(QStringLiteral("\\s+")),
                                             Qt::SkipEmptyParts);
        if (parts.size() < 2)
            continue;

        AdbDeviceInfo info;
        info.serial = parts.at(0);
        info.state = parts.at(1);
        for (int i = 2; i < parts.size(); ++i) {
            if (parts.at(i).startsWith(QLatin1String("model:"))) {
                info.model = parts.at(i).mid(6);
                info.model.replace(QLatin1Char('_'), QLatin1Char(' '));
            }
        }
        if (info.model.isEmpty())
            info.model = info.serial;
        devices.append(info);
    }
    return devices;
}

bool VirtualMicEngine::forwardPort(const QString &serial, QString *error)
{
    const QString portArg = QStringLiteral("tcp:%1").arg(kPort);
    runAdb({QStringLiteral("-s"), serial, QStringLiteral("forward"),
            QStringLiteral("--remove"), portArg}, 4000);
    const QString output = runAdb({QStringLiteral("-s"), serial, QStringLiteral("forward"),
                                   portArg,
                                   QStringLiteral("localabstract:%1").arg(QLatin1String(kSocketName))},
                                  6000);
    if (output.contains(QLatin1String("error"), Qt::CaseInsensitive)) {
        if (error)
            *error = QStringLiteral("端口转发失败：%1").arg(output.trimmed());
        return false;
    }
    return true;
}

bool VirtualMicEngine::startPhoneService(const QString &serial)
{
    const QString output = runAdb({QStringLiteral("-s"), serial, QStringLiteral("shell"),
                                   QStringLiteral("am"), QStringLiteral("start-foreground-service"),
                                   QStringLiteral("-n"), QLatin1String(kServiceComponent)}, 8000);
    return !output.contains(QLatin1String("Exception"), Qt::CaseInsensitive)
        && !output.contains(QLatin1String("Error"), Qt::CaseInsensitive);
}

void VirtualMicEngine::stopPhoneService(const QString &serial)
{
    if (serial.isEmpty())
        return;
    runAdb({QStringLiteral("-s"), serial, QStringLiteral("shell"),
            QStringLiteral("am"), QStringLiteral("stopservice"),
            QStringLiteral("-n"), QLatin1String(kServiceComponent)}, 5000);
}

bool VirtualMicEngine::start(const QString &outputDeviceId, const QString &serial,
                             float gainDb, QString *error)
{
    if (m_running)
        return true;
    if (serial.isEmpty()) {
        if (error)
            *error = QStringLiteral("未选择手机");
        return false;
    }

    QString forwardError;
    if (!forwardPort(serial, &forwardError)) {
        if (error)
            *error = forwardError;
        return false;
    }

    startPhoneService(serial);

    m_thread = new VirtualMicThread(outputDeviceId, gainDb, this);
    connect(m_thread, &VirtualMicThread::levelReady, this, &VirtualMicEngine::levelChanged);
    connect(m_thread, &VirtualMicThread::linkState, this, [this](bool connected, const QString &detail) {
        emit linkChanged(connected, detail);
        const bool hardFailure = !connected
            && (detail.contains(QStringLiteral("找不到"))
                || detail.contains(QStringLiteral("失败")));
        if (hardFailure)
            emit failed(detail);
    });
    m_serial = serial;
    connect(m_thread, &VirtualMicThread::reconnectNeeded, this, [this]() {
        reestablishLinkAsync(m_serial);
    });
    connect(m_thread, &QThread::finished, this, [this]() {
        m_running = false;
        if (m_thread) {
            m_thread->deleteLater();
            m_thread = nullptr;
        }
    });

    m_thread->start();
    m_running = true;
    return true;
}

void VirtualMicEngine::stop()
{
    if (!m_thread)
        return;
    m_thread->requestStop();
    if (!m_thread->wait(3000)) {
        m_thread->terminate();
        m_thread->wait(1000);
    }
    m_thread->deleteLater();
    m_thread = nullptr;
    m_running = false;
}

void VirtualMicEngine::setGainDb(float gainDb)
{
    if (m_thread)
        m_thread->setGainDb(gainDb);
}

#include "VirtualMicEngine.moc"
