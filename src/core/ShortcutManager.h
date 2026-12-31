#ifndef SHORTCUTMANAGER_H
#define SHORTCUTMANAGER_H

#include <QObject>
#include <QAbstractNativeEventFilter>
#include <QMap>
#include <QString>
#include <windows.h>

struct HotkeyDef {
    int id;
    UINT modifiers;
    UINT vk;
    QString description;
    QString keyString;  // Human-readable, e.g. "Ctrl+Alt+R"
};

class ShortcutManager : public QObject, public QAbstractNativeEventFilter
{
    Q_OBJECT
public:
    explicit ShortcutManager(QObject *parent = nullptr);
    ~ShortcutManager();

    // Register a global hotkey
    bool registerShortcut(int id, UINT modifiers, UINT vk, const QString& description = "");

    // Unregister a specific hotkey
    void unregisterShortcut(int id);

    // Unregister all hotkeys
    void unregisterAll();

    // Get info about a registered hotkey
    bool isRegistered(int id) const;
    HotkeyDef getHotkey(int id) const;
    QList<HotkeyDef> allHotkeys() const;

    // Convert modifier+vk to human-readable string
    static QString keyToString(UINT modifiers, UINT vk);

    // Native event filter for WM_HOTKEY
    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) override;

signals:
    void shortcutActivated(int id);

private:
    QMap<int, HotkeyDef> m_hotkeys;
};

#endif // SHORTCUTMANAGER_H
