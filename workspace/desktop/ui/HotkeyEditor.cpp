/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "HotkeyEditor.hpp"
#include "../services/HotkeyCodec.hpp"
#include <QFocusEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPointer>
#include <Windows.h>
#include <stdexcept>

namespace aime::desktop {
namespace {
int virtualKey(const QMouseEvent &event) {
    return event.button() == Qt::LeftButton ? 1 : event.button() == Qt::RightButton ? 2
        : event.button() == Qt::MiddleButton ? 4 : event.button() == Qt::BackButton ? 5 : event.button() == Qt::ForwardButton ? 6 : 0;
}
int virtualKey(const QKeyEvent &event) {
    if (event.nativeVirtualKey()) return static_cast<int>(event.nativeVirtualKey());
    const auto key = event.key();
    if (key >= Qt::Key_F1 && key <= Qt::Key_F24) return 0x70 + key - Qt::Key_F1;
    if (key >= Qt::Key_A && key <= Qt::Key_Z) return 'A' + key - Qt::Key_A;
    if (key >= Qt::Key_0 && key <= Qt::Key_9)
        return (event.modifiers().testFlag(Qt::KeypadModifier) ? 0x60 : '0') + key - Qt::Key_0;
    if (event.modifiers().testFlag(Qt::KeypadModifier)) {
        if (key == Qt::Key_Plus) return 0x6B;
        if (key == Qt::Key_Minus) return 0x6D;
        if (key == Qt::Key_Asterisk) return 0x6A;
        if (key == Qt::Key_Slash) return 0x6F;
        if (key == Qt::Key_Period || key == Qt::Key_Comma) return 0x6E;
    }
    switch (key) {
    case Qt::Key_Space: return 0x20;
    case Qt::Key_Tab: case Qt::Key_Backtab: return 0x09;
    case Qt::Key_Return: case Qt::Key_Enter: return 0x0D;
    case Qt::Key_Backspace: return 0x08;
    case Qt::Key_Insert: return 0x2D;
    case Qt::Key_Delete: return 0x2E;
    case Qt::Key_Home: return 0x24;
    case Qt::Key_End: return 0x23;
    case Qt::Key_PageUp: return 0x21;
    case Qt::Key_PageDown: return 0x22;
    case Qt::Key_Up: return 0x26;
    case Qt::Key_Down: return 0x28;
    case Qt::Key_Left: return 0x25;
    case Qt::Key_Right: return 0x27;
    case Qt::Key_CapsLock: return 0x14;
    case Qt::Key_Control: return 0x11;
    case Qt::Key_Alt: return 0x12;
    case Qt::Key_Shift: return 0x10;
    default: return 0;
    }
}
}
HotkeyEditor::HotkeyEditor(QWidget *parent, bool allowPrimaryMouse)
    : QLineEdit(parent), allow_primary_mouse_(allowPrimaryMouse) {
    setMaxLength(64);
    setPlaceholderText(tr("未设置，或输入组合键"));
    setMinimumHeight(36);
}
bool HotkeyEditor::isCapturing() const { return capturing_; }
bool HotkeyEditor::beginCapture(const QStringList &otherBindings) {
    if (capturing_ || !isEnabled()) return false;
    QStringList normalized;
    try { for (const auto &binding : otherBindings) normalized.append(normalizeHotkey(binding, true)); }
    catch (const std::invalid_argument &error) { emit captureRejected(QString::fromUtf8(error.what())); return false; }
    setFocus(Qt::OtherFocusReason);
    if (!isEnabled() || !hasFocus()) {
        emit captureRejected(tr("请先将焦点置于当前编辑器")); return false;
    }
    previous_ = text(); others_ = normalized; ignored_.clear();
    for (const auto &trigger : hotkeyTriggers()) if (GetAsyncKeyState(trigger.virtualKey) & 0x8000) ignored_.insert(trigger.virtualKey);
    capturing_ = true; setReadOnly(true); setProperty("capturing", true);
    setText(tr("请松开按键后录制；Escape 取消"));
    setAccessibleDescription(tr("仅在本编辑器聚焦时录制，Escape或失焦取消。录制结果为本地草稿。"));
    emit capturingChanged(true); return true;
}
void HotkeyEditor::cancelCapture() {
    if (!capturing_) return;
    capturing_ = false; ignored_.clear(); others_.clear(); setReadOnly(false); setProperty("capturing", false);
    setText(previous_); setAccessibleDescription(tr("录制已取消，原草稿保留。"));
    emit capturingChanged(false);
}
void HotkeyEditor::record(int key, Qt::KeyboardModifiers modifiers) {
    if (ignored_.contains(key)) return;
    if (key == 0x10 || key == 0x11 || key == 0x12) return;
    try {
        QStringList parts;
        if (modifiers.testFlag(Qt::MetaModifier)) parts.append(QStringLiteral("Win"));
        if (modifiers.testFlag(Qt::ControlModifier)) parts.append(QStringLiteral("Ctrl"));
        if (modifiers.testFlag(Qt::AltModifier)) parts.append(QStringLiteral("Alt"));
        if (modifiers.testFlag(Qt::ShiftModifier)) parts.append(QStringLiteral("Shift"));
        auto trigger = hotkeyTriggerName(key);
        if (key == 1) trigger = QStringLiteral("Mouse1");
        if (key == 2) trigger = QStringLiteral("Mouse2");
        if (trigger.isEmpty()) throw std::invalid_argument("不支持的按键");
        parts.append(trigger);
        const auto candidate = normalizeHotkey(parts.join('+'), allow_primary_mouse_);
        for (const auto &binding : others_) if (binding != QStringLiteral("none")
                && binding.section('+', -1) == candidate.section('+', -1))
            throw std::invalid_argument("每个 AIMe 动作必须使用不同主键");
        recorded_key_ = key;
        capturing_ = false; ignored_.clear(); others_.clear(); setReadOnly(false); setProperty("capturing", false);
        setText(candidate); setAccessibleDescription(tr("录制完成，等待应用并保存。"));
        QPointer<HotkeyEditor> guard(this);
        emit recorded(candidate);
        if (guard) emit capturingChanged(false);
    } catch (const std::invalid_argument &error) {
        ignored_.insert(key);
        const auto reason = QString::fromUtf8(error.what());
        setAccessibleDescription(reason); emit captureRejected(reason);
    }
}
bool HotkeyEditor::event(QEvent *event) {
    if (recorded_key_ && (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)
            && virtualKey(*static_cast<QKeyEvent *>(event)) == recorded_key_) {
        event->accept(); return true;
    }
    if (capturing_ && event->type() == QEvent::ShortcutOverride) { event->accept(); return true; }
    if (capturing_ && event->type() == QEvent::ContextMenu) { event->accept(); return true; }
    // QWidget normally handles Tab before keyPressEvent; explicit recording consumes it here.
    if (capturing_ && event->type() == QEvent::KeyPress) { keyPressEvent(static_cast<QKeyEvent *>(event)); return true; }
    if (capturing_ && event->type() == QEvent::WindowDeactivate) cancelCapture();
    return QLineEdit::event(event);
}
void HotkeyEditor::keyPressEvent(QKeyEvent *event) {
    if (!capturing_) { QLineEdit::keyPressEvent(event); return; }
    event->accept();
    if (event->key() == Qt::Key_Escape) { cancelCapture(); return; }
    if (!event->isAutoRepeat()) record(virtualKey(*event), event->modifiers());
}
void HotkeyEditor::keyReleaseEvent(QKeyEvent *event) {
    if (recorded_key_ && virtualKey(*event) == recorded_key_) { recorded_key_ = 0; event->accept(); return; }
    if (!capturing_) { QLineEdit::keyReleaseEvent(event); return; }
    ignored_.remove(virtualKey(*event)); event->accept();
}
void HotkeyEditor::mousePressEvent(QMouseEvent *event) {
    if (!capturing_) { QLineEdit::mousePressEvent(event); return; }
    event->accept();
    record(virtualKey(*event), event->modifiers());
}
void HotkeyEditor::mouseReleaseEvent(QMouseEvent *event) {
    if (recorded_key_ && virtualKey(*event) == recorded_key_) { recorded_key_ = 0; event->accept(); return; }
    if (!capturing_) { QLineEdit::mouseReleaseEvent(event); return; }
    ignored_.remove(virtualKey(*event)); event->accept();
}
void HotkeyEditor::focusOutEvent(QFocusEvent *event) {
    recorded_key_ = 0; cancelCapture(); QLineEdit::focusOutEvent(event);
}
}
