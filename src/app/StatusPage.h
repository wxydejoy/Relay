#ifndef STATUSPAGE_H
#define STATUSPAGE_H

#include <QElapsedTimer>
#include <QWidget>

class AudioManager;
class AudioSwitchController;
class NetworkAdapterController;
class K20Reporter;
class SettingsManager;
class QLabel;
class QProgressBar;
class QPushButton;
class QTimer;
class QProcess;

// 状态页：集中展示当前运行状态（音频 / 网卡 / K20 上报）、本机负载和程序信息。
// 只读页面，仅在可见时每 2 秒刷新一次，切走即停，避免后台空转。
class StatusPage : public QWidget
{
    Q_OBJECT
public:
    StatusPage(AudioManager *audio,
               AudioSwitchController *audioController,
               NetworkAdapterController *networkController,
               K20Reporter *k20,
               SettingsManager *settings,
               QWidget *parent = nullptr);
    ~StatusPage() override;

public slots:
    void refresh();

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private slots:
    void onTick();

private:
    void buildUi();
    void refreshRunState();
    void refreshNetwork();
    void refreshK20();
    void refreshResources();
    void refreshProgram();
    void startGpuSample();
    bool sampleCpu(double *percent);
    void setValue(QLabel *label, const QString &text, const QString &color = QString(),
                  int elideWidth = 250);

    AudioManager *m_audio;
    AudioSwitchController *m_audioController;
    NetworkAdapterController *m_networkController;
    K20Reporter *m_k20;
    SettingsManager *m_settings;

    QTimer *m_timer = nullptr;
    QElapsedTimer m_uptime;

    // 运行状态
    QLabel *m_audioState = nullptr;
    QLabel *m_outputName = nullptr;
    QLabel *m_netFlow = nullptr;
    QLabel *m_wifiValue = nullptr;
    QLabel *m_wiredValue = nullptr;
    QLabel *m_k20Value = nullptr;

    // 主机负载
    QProgressBar *m_cpuBar = nullptr;
    QProgressBar *m_memBar = nullptr;
    QProgressBar *m_gpuBar = nullptr;
    QLabel *m_cpuValue = nullptr;
    QLabel *m_memValue = nullptr;
    QLabel *m_gpuValue = nullptr;

    // 程序信息
    QLabel *m_uptimeValue = nullptr;
    QLabel *m_adminValue = nullptr;
    QLabel *m_autoStartValue = nullptr;
    QLabel *m_logValue = nullptr;
    QPushButton *m_openLogBtn = nullptr;

    // CPU 采样基线
    bool m_haveCpuBaseline = false;
    quint64 m_prevIdle = 0;
    quint64 m_prevKernel = 0;
    quint64 m_prevUser = 0;

    // GPU 采样（异步 nvidia-smi，带轮次编号防旧进程串话）
    QProcess *m_gpuProc = nullptr;
    bool m_gpuUnavailable = false;
    bool m_gpuHave = false;
    double m_gpuPercent = 0.0;
    double m_gpuTemp = 0.0;
    QString m_gpuName;
    quint64 m_gpuGen = 0;
    int m_tickCount = 0;
};

#endif // STATUSPAGE_H
