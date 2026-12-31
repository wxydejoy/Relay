#include "ProcessMonitor.h"

#ifdef Q_OS_WIN
#include <windows.h>
#include <tlhelp32.h>
#endif

ProcessMonitor::ProcessMonitor(QObject *parent)
    : QObject(parent)
{
    connect(&m_timer, &QTimer::timeout, this, &ProcessMonitor::poll);
}

void ProcessMonitor::setTargetProcesses(const QStringList &names)
{
    m_targets.clear();
    for (const QString &name : names)
        m_targets.append(name.toLower());
}

void ProcessMonitor::setPollIntervalMs(int ms)
{
    m_timer.setInterval(qMax(500, ms));
}

void ProcessMonitor::start()
{
    poll();
    m_timer.start();
}

void ProcessMonitor::stop()
{
    m_timer.stop();
}

void ProcessMonitor::refresh()
{
    poll();
}

bool ProcessMonitor::checkProcesses() const
{
#ifdef Q_OS_WIN
    if (m_targets.isEmpty())
        return false;

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return false;

    PROCESSENTRY32W entry;
    entry.dwSize = sizeof(entry);
    bool found = false;

    if (Process32FirstW(snap, &entry)) {
        do {
            const QString exe = QString::fromWCharArray(entry.szExeFile).toLower();
            if (m_targets.contains(exe)) {
                found = true;
                break;
            }
        } while (Process32NextW(snap, &entry));
    }

    CloseHandle(snap);
    return found;
#else
    return false;
#endif
}

void ProcessMonitor::poll()
{
    const bool now = checkProcesses();
    if (now == m_running)
        return;

    m_running = now;
    if (now)
        emit started();
    else
        emit stopped();
}
