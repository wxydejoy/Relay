#include "AudioSwitchController.h"

AudioSwitchController::AudioSwitchController(AudioManager *audio,
                                             ProcessMonitor *gameMonitor,
                                             SettingsManager *settings,
                                             QObject *parent)
    : QObject(parent),
      m_audio(audio),
      m_gameMonitor(gameMonitor),
      m_settings(settings)
{
    connect(m_gameMonitor, &ProcessMonitor::started, this, &AudioSwitchController::onTriggerChanged);
    connect(m_gameMonitor, &ProcessMonitor::stopped, this, &AudioSwitchController::onTriggerChanged);
}

void AudioSwitchController::reloadSettings()
{
    m_gameMonitor->setTargetProcesses(m_settings->targetProcesses());
    m_gameMonitor->setPollIntervalMs(m_settings->pollIntervalMs());

    if (m_settings->autoSwitchEnabled())
        m_gameMonitor->start();
    else
        m_gameMonitor->stop();

    applyDesired();
    updateState();
}

void AudioSwitchController::retrySwitch()
{
    if (m_switched)
        tryRestore();
    applyDesired();
    updateState();
}

void AudioSwitchController::onTriggerChanged()
{
    applyDesired();
    updateState();
}

SwitchReason AudioSwitchController::desiredReason() const
{
    if (m_settings->autoSwitchEnabled() && m_gameMonitor->isRunning())
        return SwitchReason::Game;
    return SwitchReason::None;
}

QString AudioSwitchController::resolveTargetDeviceId(SwitchReason reason) const
{
    if (reason == SwitchReason::Game)
        return m_settings->targetDeviceId();
    return {};
}

QString AudioSwitchController::activeTargetName() const
{
    const QString id = resolveTargetDeviceId(m_activeReason);
    if (id.isEmpty())
        return {};
    return m_audio->deviceName(id);
}

void AudioSwitchController::applyDesired()
{
    const SwitchReason desired = desiredReason();

    if (desired == SwitchReason::None) {
        tryRestore();
        return;
    }

    const QString targetId = resolveTargetDeviceId(desired);
    if (targetId.isEmpty())
        return;

    if (m_switched && m_activeReason == desired) {
        const QString currentId = m_audio->defaultDeviceId();
        if (currentId == targetId)
            return;
        m_switched = false;
    }

    trySwitchTo(targetId, desired);
}

void AudioSwitchController::trySwitchTo(const QString &deviceId, SwitchReason reason)
{
    if (deviceId.isEmpty() || m_switched)
        return;

    const QString currentId = m_audio->defaultDeviceId();
    if (currentId == deviceId) {
        m_switched = true;
        m_activeReason = reason;
        return;
    }

    m_savedDeviceId = currentId;
    if (m_audio->setDefaultDevice(deviceId)) {
        m_switched = true;
        m_activeReason = reason;
    }
}

void AudioSwitchController::tryRestore()
{
    if (!m_switched)
        return;

    if (m_settings->restoreOnExit() && !m_savedDeviceId.isEmpty())
        m_audio->setDefaultDevice(m_savedDeviceId);

    m_switched = false;
    m_activeReason = SwitchReason::None;
    m_savedDeviceId.clear();
}

void AudioSwitchController::updateState()
{
    const SwitchReason reason = desiredReason();

    if (reason == SwitchReason::None) {
        m_state = SwitchState::Idle;
        m_detail.clear();
        emit statusChanged();
        return;
    }

    const QString targetId = resolveTargetDeviceId(reason);
    if (targetId.isEmpty()) {
        m_state = SwitchState::NoTargetDevice;
        m_detail = QStringLiteral("未找到所选音频设备，请在下方选择目标设备");
        emit statusChanged();
        return;
    }

    const QString currentId = m_audio->defaultDeviceId();
    if (currentId == targetId) {
        m_state = SwitchState::AlreadyOnTarget;
        m_detail = QStringLiteral("当前已是目标设备");
        emit statusChanged();
        return;
    }

    if (m_switched) {
        m_state = SwitchState::Switched;
        m_detail.clear();
        emit statusChanged();
        return;
    }

    m_state = SwitchState::SwitchFailed;
    m_detail = QStringLiteral("切换失败，请尝试以管理员身份运行");
    emit statusChanged();
}
