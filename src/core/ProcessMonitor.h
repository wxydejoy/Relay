#ifndef PROCESSMONITOR_H
#define PROCESSMONITOR_H

#include <QObject>
#include <QTimer>
#include <QStringList>

class ProcessMonitor : public QObject
{
    Q_OBJECT
public:
    explicit ProcessMonitor(QObject *parent = nullptr);

    void setTargetProcesses(const QStringList &names);
    void setPollIntervalMs(int ms);
    void start();
    void stop();
    void refresh();   // 目标列表变化后立即重新检测一次
    bool isRunning() const { return m_running; }
    bool isActive() const { return m_timer.isActive(); }

signals:
    void started();
    void stopped();

private slots:
    void poll();

private:
    bool checkProcesses() const;

    QTimer m_timer;
    QStringList m_targets;
    bool m_running = false;
};

#endif // PROCESSMONITOR_H
