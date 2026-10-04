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
inline constexpr std::array<HotkeyOption, 4> hotkeyOptions = {{
    {"hotkey_pause", "set_hotkey_pause", "暂停"},
    {"hotkey_resume", "set_hotkey_resume", "恢复"},
    {"hotkey_ct_head", "set_hotkey_ct_head", "CT 头部"},
    {"hotkey_t_head", "set_hotkey_t_head", "T 头部"},
}};
using HotkeyValues = std::array<QString, 4>;
struct HotkeyTrigger { int virtualKey; QString name; bool standalone; };
const QList<HotkeyTrigger> &hotkeyTriggers();
QString hotkeyTriggerName(int virtualKey);
QString normalizeHotkey(const QString &value);
HotkeyValues normalizeHotkeySet(const HotkeyValues &values);
}
