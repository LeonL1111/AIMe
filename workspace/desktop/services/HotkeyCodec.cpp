/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "HotkeyCodec.hpp"
#include <QSet>
#include <QStringList>
#include <stdexcept>
#include <utility>

namespace aime::desktop {
const QList<HotkeyTrigger> &hotkeyTriggers() {
    static const QList<HotkeyTrigger> result = [] {
        QList<HotkeyTrigger> keys;
        keys.reserve(94);
        keys.append({1, QStringLiteral("Mouse1"), true});
        keys.append({2, QStringLiteral("Mouse2"), true});
        for (int index = 3; index <= 5; ++index)
            keys.append({index + 1, QStringLiteral("Mouse%1").arg(index), true});
        for (int index = 1; index <= 24; ++index)
            keys.append({0x70 + index - 1, QStringLiteral("F%1").arg(index), true});
        for (int key = 'A'; key <= 'Z'; ++key) keys.append({key, QString(QChar(key)), false});
        for (int key = '0'; key <= '9'; ++key) keys.append({key, QString(QChar(key)), false});
        for (int index = 0; index <= 9; ++index)
            keys.append({0x60 + index, QStringLiteral("Numpad%1").arg(index), true});
        for (const auto &[key, name] : {std::pair{0x6B, "NumpadAdd"}, {0x6D, "NumpadSubtract"},
                {0x6A, "NumpadMultiply"}, {0x6F, "NumpadDivide"}, {0x6E, "NumpadDecimal"}})
            keys.append({key, QString::fromLatin1(name), true});
        for (const auto &[key, name] : {std::pair{0x20, "Space"}, {0x09, "Tab"}, {0x0D, "Enter"},
                {0x08, "Backspace"}, {0x2D, "Insert"}, {0x2E, "Delete"}, {0x24, "Home"},
                {0x23, "End"}, {0x21, "PageUp"}, {0x22, "PageDown"}, {0x26, "Up"},
                {0x28, "Down"}, {0x25, "Left"}, {0x27, "Right"}, {0x14, "CapsLock"}})
            keys.append({key, QString::fromLatin1(name), false});
        return keys;
    }();
    return result;
}
QString hotkeyTriggerName(int virtualKey) {
    for (const auto &trigger : hotkeyTriggers()) if (trigger.virtualKey == virtualKey) return trigger.name;
    return {};
}
QString normalizeHotkey(const QString &value, bool allowPrimaryMouse) {
    const auto invalid = [](const char *reason) { throw std::invalid_argument(reason); };
    if (value.size() > 64 || value.toUtf8().size() > 64 || value.contains(QChar{0}))
        invalid("热键文本过长或包含无效字符");
    const auto raw = value.trimmed();
    if (raw.isEmpty() || raw.compare(QStringLiteral("none"), Qt::CaseInsensitive) == 0 || raw == QStringLiteral("未设置"))
        return QStringLiteral("none");
    bool ctrl = false, alt = false, shift = false;
    QSet<QString> seen;
    const HotkeyTrigger *trigger = nullptr;
    const auto parts = raw.split('+');
    for (const auto &part : parts) {
        const auto token = part.trimmed().toUpper();
        if (token.isEmpty()) invalid("组合键包含空按键");
        if (seen.contains(token)) invalid("组合键包含重复按键");
        seen.insert(token);
        if (token == QStringLiteral("CTRL") || token == QStringLiteral("CONTROL")) ctrl = true;
        else if (token == QStringLiteral("ALT")) alt = true;
        else if (token == QStringLiteral("SHIFT")) shift = true;
        else if (token == QStringLiteral("WIN") || token == QStringLiteral("WINDOWS") || token == QStringLiteral("META"))
            invalid("不支持 Windows 键组合");
        else if (token == QStringLiteral("ESC") || token == QStringLiteral("ESCAPE")) invalid("Escape 用于取消录制");
        else {
            if (trigger) invalid("组合键只能有一个非修饰主键");
            const auto name = token == QStringLiteral("LBUTTON") ? QStringLiteral("MOUSE1")
                : token == QStringLiteral("RBUTTON") ? QStringLiteral("MOUSE2") : token;
            for (const auto &key : hotkeyTriggers()) if (key.name.compare(name, Qt::CaseInsensitive) == 0) { trigger = &key; break; }
            if (!trigger) invalid("不支持的按键");
            if (!allowPrimaryMouse && (trigger->virtualKey == 1 || trigger->virtualKey == 2))
                invalid("鼠标左键和右键仅可设为跟踪触发");
        }
    }
    if (!trigger) invalid("必须包含一个非修饰主键");
    if (!trigger->standalone && !(ctrl || alt || shift)) invalid("字母、数字和导航键必须搭配 Ctrl、Alt 或 Shift");
    if ((alt && (trigger->virtualKey == 0x09 || trigger->virtualKey == 0x73))
            || (ctrl && alt && trigger->virtualKey == 0x2E)) invalid("该组合键被 Windows 保留");
    QStringList canonical;
    if (ctrl) canonical.append(QStringLiteral("Ctrl"));
    if (alt) canonical.append(QStringLiteral("Alt"));
    if (shift) canonical.append(QStringLiteral("Shift"));
    canonical.append(trigger->name);
    return canonical.join('+');
}
HotkeyValues normalizeHotkeySet(const HotkeyValues &values) {
    HotkeyValues result;
    QSet<QString> triggers;
    for (std::size_t index = 0; index < values.size(); ++index) {
        result[index] = normalizeHotkey(values[index], QString::fromLatin1(hotkeyOptions[index].field) == QStringLiteral("hotkey_tracking_trigger"));
        if (result[index] == QStringLiteral("none")) continue;
        const auto key = result[index].section('+', -1).toUpper();
        if (triggers.contains(key)) throw std::invalid_argument("每个 AIMe 动作必须使用不同主键");
        triggers.insert(key);
    }
    return result;
}
}
