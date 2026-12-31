#ifndef K20REPORTER_H
#define K20REPORTER_H

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QTimer>

class QNetworkAccessManager;
class QNetworkReply;
class QProcess;

// K20 屏状态上报。
// 原为独立后台程序 k20-desk-rs（Rust）：每 5 秒把主机 CPU/内存/GPU 用量
// POST 到 K20 屏网关，主备双渠道自动切换。合并进 Relay 后由本类接管：
// 仍读取同一份 %APPDATA%\k20-desk\desk.json（url / alt_url / token / interval_sec），
// 请求体字段与主备切换策略和原实现保持一致。
class K20Reporter : public QObject
{
    Q_OBJECT
public:
    enum class State {
        Disabled,       // 开关关闭
        NotConfigured,  // desk.json 缺失或不合法
        Connecting,     // 已启动，首轮心跳未返回
        Online,         // 最近一次心跳成功
        Failed          // 最近一次心跳全渠道失败
    };

    explicit K20Reporter(QObject *parent = nullptr);
    ~K20Reporter() override;

    void setEnabled(bool enabled);
    bool isEnabled() const { return m_enabled; }

    // 重新读取 desk.json 并重置状态机
    void reloadSettings();

    State state() const { return m_state; }
    bool isOnline() const { return m_state == State::Online; }
    QString statusText() const { return m_statusText; }
    static QString configPath();

    // 退出前调用：向主渠道发送 {"online": false}，最多阻塞 2 秒
    void sendOfflineNow();

signals:
    void statusChanged();

private:
    struct Channel {
        QString name;
        QString url;
    };

    void loadConfig();
    void resetRuntime();
    void onTick();
    void startGpuSample(quint64 gen);
    void finishGpuSample(quint64 gen);
    void postSample();
    void attemptNextChannel();
    void handleReply(QNetworkReply *reply, int channelIndex);
    void handleSuccess(int channelIndex);
    void handleAllFailed();
    void scheduleNext(int ms);
    void setState(State state, const QString &text);
    bool sampleCpu(double *percent);
    QJsonObject buildBody();

    // 配置（来自 desk.json）
    bool m_enabled = false;
    bool m_configValid = false;
    QString m_configError;
    QString m_primaryUrl;
    QString m_altUrl;
    QString m_token;
    int m_intervalSec = 5;
    QList<Channel> m_channels;

    QNetworkAccessManager *m_nam = nullptr;
    QProcess *m_gpuProc = nullptr; // 当前采样用的 nvidia-smi 进程（每次采样新建）
    QTimer m_timer;

    // 运行时状态（与原 Rust 实现的主备切换逻辑对应）
    State m_state = State::Disabled;
    QString m_statusText;
    int m_active = 0;
    int m_recoveredTicks = 0;
    int m_failures = 0;
    bool m_hasLoggedState = false;
    bool m_lastLoggedOk = false;
    int m_lastLoggedChannel = 0;

    // 单次采样与请求过程
    quint64 m_tickGen = 0;
    bool m_haveCpuBaseline = false;
    quint64 m_prevIdle = 0;
    quint64 m_prevKernel = 0;
    quint64 m_prevUser = 0;
    QJsonObject m_tickGpu;
    bool m_sampling = false;
    QByteArray m_pendingBody;
    QList<int> m_order;
    int m_orderPos = 0;
    QString m_lastError;
    QNetworkReply *m_inflight = nullptr;
};

#endif // K20REPORTER_H
