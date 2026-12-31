#ifndef VIRTUALMICPAGE_H
#define VIRTUALMICPAGE_H

#include <QWidget>

#include <QVector>

class AudioManager;
class QTimer;
class VirtualMicEngine;
struct AdbDeviceInfo;
class QComboBox;
class QLabel;
class QProgressBar;
class QPushButton;
class QSlider;

/**
 * “虚拟麦克风”页：手机采集 -> adb 转发 -> 本机虚拟声卡。
 * 视觉沿用主界面既有的 settingsCard / sectionLabel / deviceCombo 等样式。
 */
class VirtualMicPage : public QWidget
{
    Q_OBJECT
public:
    explicit VirtualMicPage(QWidget *parent = nullptr);
    ~VirtualMicPage();

    void shutdown();
    void autoStartIfAvailable();   // 程序启动时自动开麦（手机在线才尝试）
    void probeAndAutoConnect();    // 手机没插/连接失败时定期探测，插上即自动连

private slots:
    void refreshPhones();
    void onToggleRunning(bool running);
    void onAutoStartToggled(bool on);
    void onGainChanged(int value);
    void onLevel(float dbfs, bool clipped);
    void onLinkChanged(bool connected, const QString &detail);
    void onFailed(const QString &message);

private:
    void buildUi();
    QString selectedSerial() const;
    // 输出目标固定为 CABLE Input：按设备名解析，不依赖驱动重装会变化的 GUID
    QString fixedCableInputId() const;
    void setState(const QString &text, const QString &dotColor);
    void setRunningUi(bool running);
    void loadSettings();
    void saveSettings();
    void rebuildPhoneCombo(const QVector<AdbDeviceInfo> &devices);

    AudioManager *m_audioManager;
    VirtualMicEngine *m_engine;

    QComboBox *m_phoneCombo;
    QLabel *m_stateDot;
    QLabel *m_stateLabel;
    QLabel *m_hintLabel;
    QLabel *m_gainValue;
    QLabel *m_clipLabel;
    QSlider *m_gainSlider;
    QProgressBar *m_levelBar;
    QPushButton *m_runButton;
    QPushButton *m_autoStartBtn = nullptr;   // 启动时自动开麦

    QTimer *m_autoConnectTimer = nullptr;
    bool m_autoStartWanted = false;     // 用户是否希望麦克风开着（手动停止后置 false）
    bool m_probing = false;             // 正在异步探测手机，防止重复请求
    qint64 m_retryNotBefore = 0;        // 启动失败后的退避：此时间点之前不再重试
};

#endif // VIRTUALMICPAGE_H
