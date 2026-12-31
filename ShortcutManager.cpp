#include "ShortcutManager.h"
#include <QApplication>
#include <QDebug>

ShortcutManager::ShortcutManager(QObject *parent) : QObject(parent)
{
    qApp->installNativeEventFilter(this);
}

ShortcutManager::~ShortcutManager()
{
    unregisterAll();
}

bool ShortcutManager::registerShortcut(int id, UINT modifiers, UINT vk, const QString& description)
{
    if (m_hotkeys.contains(id)) {
        unregisterShortcut(id);
    }

    if (RegisterHotKey(NULL, id, modifiers, vk)) {
        HotkeyDef def;
        def.id = id;
        def.modifiers = modifiers;
        def.vk = vk;
        def.description = description.isEmpty() ? QString("Hotkey %1").arg(id) : description;
        def.keyString = keyToString(modifiers, vk);
        m_hotkeys[id] = def;
        qDebug() << "Registered hotkey:" << def.keyString << "-" << def.description;
        return true;
    }
    qWarning() << "Failed to register hotkey id" << id;
    return false;
}

void ShortcutManager::unregisterShortcut(int id)
{
    if (m_hotkeys.contains(id)) {
        UnregisterHotKey(NULL, id);
        m_hotkeys.remove(id);
    }
}

void ShortcutManager::unregisterAll()
{
    for (auto it = m_hotkeys.begin(); it != m_hotkeys.end(); ++it) {
        UnregisterHotKey(NULL, it.key());
    }
    m_hotkeys.clear();
}

bool ShortcutManager::isRegistered(int id) const
{
    return m_hotkeys.contains(id);
}

HotkeyDef ShortcutManager::getHotkey(int id) const
{
    return m_hotkeys.value(id, HotkeyDef{});
}

QList<HotkeyDef> ShortcutManager::allHotkeys() const
{
    return m_hotkeys.values();
}

QString ShortcutManager::keyToString(UINT modifiers, UINT vk)
{
    QStringList parts;

    if (modifiers & MOD_WIN)     parts << "Win";
    if (modifiers & MOD_CONTROL) parts << "Ctrl";
    if (modifiers & MOD_ALT)     parts << "Alt";
    if (modifiers & MOD_SHIFT)   parts << "Shift";

    // Convert VK to string
    if (vk >= VK_F1 && vk <= VK_F24) {
        parts << QString("F%1").arg(vk - VK_F1 + 1);
    } else if (vk >= 'A' && vk <= 'Z') {
        parts << QChar(vk);
    } else if (vk >= '0' && vk <= '9') {
        parts << QChar(vk);
    } else if (vk == VK_OEM_MINUS) {
        parts << "-";
    } else if (vk == VK_OEM_PLUS) {
        parts << "=";
    } else if (vk == VK_OEM_4) {
        parts << "[";
    } else if (vk == VK_OEM_6) {
        parts << "]";
    } else if (vk == VK_OEM_1) {
        parts << ";";
    } else if (vk == VK_OEM_7) {
        parts << "\'";
    } else if (vk == VK_OEM_COMMA) {
        parts << ",";
    } else if (vk == VK_OEM_PERIOD) {
        parts << ".";
    } else if (vk == VK_OEM_2) {
        parts << "/";
    } else if (vk == VK_OEM_5) {
        parts << "\\";
    } else if (vk == VK_SPACE) {
        parts << "Space";
    } else if (vk == VK_ESCAPE) {
        parts << "Esc";
    } else if (vk == VK_RETURN) {
        parts << "Enter";
    } else if (vk == VK_TAB) {
        parts << "Tab";
    } else if (vk == VK_BACK) {
        parts << "Backspace";
    } else if (vk == VK_DELETE) {
        parts << "Delete";
    } else if (vk == VK_INSERT) {
        parts << "Insert";
    } else if (vk == VK_HOME) {
        parts << "Home";
    } else if (vk == VK_END) {
        parts << "End";
    } else if (vk == VK_PRIOR) {
        parts << "PageUp";
    } else if (vk == VK_NEXT) {
        parts << "PageDown";
    } else if (vk == VK_UP) {
        parts << "Up";
    } else if (vk == VK_DOWN) {
        parts << "Down";
    } else if (vk == VK_LEFT) {
        parts << "Left";
    } else if (vk == VK_RIGHT) {
        parts << "Right";
    } else {
        parts << QString("VK(0x%1)").arg(vk, 0, 16).toUpper();
    }

    return parts.join("+");
}

bool ShortcutManager::nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result)
{
    if (eventType == "windows_generic_MSG" || eventType == "windows_dispatcher_MSG") {
        MSG *msg = static_cast<MSG *>(message);
        if (msg->message == WM_HOTKEY) {
            int id = static_cast<int>(msg->wParam);
            if (m_hotkeys.contains(id)) {
                emit shortcutActivated(id);
                return true;
            }
        }
    }
    return false;
}
