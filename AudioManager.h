#ifndef AUDIOMANAGER_H
#define AUDIOMANAGER_H

#include <QObject>
#include <QString>
#include <QVector>

struct AudioDevice {
    QString id;
    QString name;
};

class AudioManager : public QObject
{
    Q_OBJECT
public:
    explicit AudioManager(QObject *parent = nullptr);
    ~AudioManager();

    QVector<AudioDevice> listOutputDevices() const;
    QString defaultDeviceId() const;
    QString deviceName(const QString &deviceId) const;
    bool setDefaultDevice(const QString &deviceId);

signals:
    void devicesChanged();

private:
    bool m_comInitialized = false;
};

#endif // AUDIOMANAGER_H
