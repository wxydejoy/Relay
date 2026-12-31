#ifndef VIRTUALMICENGINE_H
#define VIRTUALMICENGINE_H

#include <QObject>
#include <QString>
#include <QVector>

#include <functional>

class VirtualMicThread;

struct AdbDeviceInfo {
    QString serial;
    QString model;
    QString state;
};

/**
 * 虚拟麦克风引擎：
 *   手机采集（com.weiekko.virtualmic/MicService）
 *     -> adb forward tcp:27183 localabstract:virtualmic
 *     -> 本类用 WASAPI 共享模式把 PCM 写进目标输出设备（通常是 CABLE Input）
 *   手机端蓝牙/耳机等其他应用不受影响，本类只负责接收与播放。
 */
class VirtualMicEngine : public QObject
{
    Q_OBJECT
public:
    explicit VirtualMicEngine(QObject *parent = nullptr);
    ~VirtualMicEngine();

    static QString adbPath();
    static QVector<AdbDeviceInfo> listAdbDevices();
    static QVector<AdbDeviceInfo> parseAdbDevices(const QString &output);
    static bool forwardPort(const QString &serial, QString *error);

    // 异步版本：不阻塞界面线程，回调在界面线程执行
    static void listAdbDevicesAsync(std::function<void(const QVector<AdbDeviceInfo> &)> onDone);
    static void runAdbAsync(const QStringList &args,
                            std::function<void(bool ok, const QString &output)> onDone = nullptr);
    // 链路断开后重建 adb 端口转发并补一次手机端前台服务
    static void reestablishLinkAsync(const QString &serial);
    static bool startPhoneService(const QString &serial);
    static void stopPhoneService(const QString &serial);

    bool start(const QString &outputDeviceId, const QString &serial, float gainDb, QString *error);
    void stop();
    bool isRunning() const { return m_running; }
    void setGainDb(float gainDb);

signals:
    void levelChanged(float dbfs, bool clipped);
    void linkChanged(bool connected, const QString &detail);
    void failed(const QString &message);

private:
    VirtualMicThread *m_thread = nullptr;
    QString m_serial;   // 当前连接的手机，断线重连时用它重建转发
    bool m_running = false;
};

#endif // VIRTUALMICENGINE_H
