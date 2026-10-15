/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include <QList>
#include <QString>
#include <array>

namespace aime::desktop {
struct HotkeyOption { const char *field; const char *command; const char *label; };
inline constexpr std::array<HotkeyOption, 7> hotkeyOptions = {{
    {"hotkey_pause", "set_hotkey_pause", "暂停"},
    {"hotkey_resume", "set_hotkey_resume", "恢复"},
    {"hotkey_ct_head", "set_hotkey_ct_head", "CT 头部"},
    {"hotkey_t_head", "set_hotkey_t_head", "T 头部"},
    {"hotkey_head_body_adaptive", "set_hotkey_head_body_adaptive", "切换头身自适应"},
    {"hotkey_key_tracking_toggle", "set_hotkey_key_tracking_toggle", "切换按键跟踪"},
    {"hotkey_tracking_trigger", "configure_key_tracking", "跟踪触发（按住）"},
}};
inline constexpr std::size_t trackingTriggerIndex = 6;
inline constexpr std::array<std::size_t, 7> hotkeyDisplayOrder = {0, 1, 2, 3, 5, 6, 4};
using HotkeyValues = std::array<QString, hotkeyOptions.size()>;
struct HotkeyTrigger { int virtualKey; QString name; bool standalone; };
const QList<HotkeyTrigger> &hotkeyTriggers();
QString hotkeyTriggerName(int virtualKey);
QString normalizeHotkey(const QString &value, bool allowPrimaryMouse = false);
HotkeyValues normalizeHotkeySet(const HotkeyValues &values);
}
