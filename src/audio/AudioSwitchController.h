#ifndef AUDIOSWITCHCONTROLLER_H
#define AUDIOSWITCHCONTROLLER_H

#include <QObject>
#include "AudioManager.h"
#include "core/ProcessMonitor.h"
#include "core/SettingsManager.h"

enum class SwitchState {
    Idle,
    NoTargetDevice,
    AlreadyOnTarget,
    SwitchFailed,
    Switched
};

enum class SwitchReason {
    None,
    Game
};

class AudioSwitchController : public QObject
{
    Q_OBJECT
public:
    AudioSwitchController(AudioManager *audio,
                          ProcessMonitor *gameMonitor,
                          SettingsManager *settings,
                          QObject *parent = nullptr);

    void reloadSettings();
    void retrySwitch();

    bool gameRunning() const { return m_gameMonitor->isRunning(); }
    SwitchState switchState() const { return m_state; }
    SwitchReason activeReason() const { return m_activeReason; }
    QString statusDetail() const { return m_detail; }
    QString activeTargetName() const;

signals:
    void statusChanged();

private slots:
    void onTriggerChanged();

private:
    SwitchReason desiredReason() const;
    QString resolveTargetDeviceId(SwitchReason reason) const;
    void applyDesired();
    void trySwitchTo(const QString &deviceId, SwitchReason reason);
    void tryRestore();
    void updateState();

    AudioManager *m_audio;
    ProcessMonitor *m_gameMonitor;
    SettingsManager *m_settings;

    QString m_savedDeviceId;
    bool m_switched = false;
    SwitchReason m_activeReason = SwitchReason::None;
    SwitchState m_state = SwitchState::Idle;
    QString m_detail;
};

#endif // AUDIOSWITCHCONTROLLER_H
