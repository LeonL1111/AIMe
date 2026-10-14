/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "../../desktop/services/HotkeyCodec.hpp"
#include "../../desktop/ui/HotkeyEditor.hpp"
#include <QApplication>
#include <QFile>
#include <QFocusEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QPushButton>
#include <QShortcut>
#include <QSignalSpy>
#include <QTest>
#include <QVBoxLayout>
#include <stdexcept>

namespace dt = aime::desktop;
class HotkeyEditorTests final : public QObject {
    Q_OBJECT
private slots:
    void frozenFrontendVectors() {
        QFile input(QString::fromUtf8(AIME_HOTKEY_BASELINE));
        if (!input.open(QIODevice::ReadOnly)) QFAIL("Unable to read frozen frontend vectors");
        const auto document = QJsonDocument::fromJson(input.readAll());
        if (document.isNull() || !document.isObject()) QFAIL("Frozen frontend vectors are invalid JSON");
        int checked = 0;
        for (const auto &raw : document.object().value("vectors").toArray()) {
            const auto vector = raw.toObject();
            if (vector.value("operation") != "normalize_hotkey") continue;
            const auto text = vector.value("input").toString();
            if (vector.contains("expected")) QCOMPARE(dt::normalizeHotkey(text), vector.value("expected").toString());
            else QVERIFY_EXCEPTION_THROWN(dt::normalizeHotkey(text), std::invalid_argument);
            ++checked;
        }
        QCOMPARE(checked, 6);
    }
    void normalizationAndRejection() {
        QCOMPARE(dt::normalizeHotkey(QStringLiteral(" shift + control + alt + a ")), QStringLiteral("Ctrl+Alt+Shift+A"));
        QCOMPARE(dt::normalizeHotkey(QStringLiteral("CONTROL+CTRL+f24")), QStringLiteral("Ctrl+F24"));
        QCOMPARE(dt::normalizeHotkey(QStringLiteral(" 未设置 ")), QStringLiteral("none"));
        QCOMPARE(dt::normalizeHotkey(QStringLiteral(" shift + numpaddivide ")), QStringLiteral("Shift+NumpadDivide"));
        QCOMPARE(dt::normalizeHotkey(QStringLiteral("mouse5")), QStringLiteral("Mouse5"));
        for (const auto *raw : {"F0", "F25", "F01", "F1x", "Numpad10", "Ctrl+", "Ctrl++F1", "Shift+Shift+F1",
                "A", "7", "Tab", "Home", "Ctrl+Alt+Delete", "Alt+Tab", "Shift+Alt+F4", "Win+F1", "Meta+F1",
                "Escape", "Ctrl+Escape", "Mouse1", "Mouse2", "MBUTTON", "Ctrl+F1+F2"})
            QVERIFY_EXCEPTION_THROWN(dt::normalizeHotkey(QString::fromLatin1(raw)), std::invalid_argument);
        QVERIFY_EXCEPTION_THROWN(dt::normalizeHotkey(QString(65, 'x')), std::invalid_argument);
        QVERIFY_EXCEPTION_THROWN(dt::normalizeHotkey(QStringLiteral("F1") + QChar{0}), std::invalid_argument);
        const dt::HotkeyValues values = {QStringLiteral("F8"), QStringLiteral("Ctrl+F8"), QStringLiteral("none"), QStringLiteral("none")};
        QVERIFY_EXCEPTION_THROWN(dt::normalizeHotkeySet(values), std::invalid_argument);
        const auto none = dt::normalizeHotkeySet({QString{}, QStringLiteral("NONE"), QStringLiteral("未设置"), QStringLiteral("none")});
        for (const auto &value : none) QCOMPARE(value, QStringLiteral("none"));
        QVERIFY_EXCEPTION_THROWN(dt::normalizeHotkeySet({QStringLiteral("F8"), QStringLiteral("none"),
            QStringLiteral("none"), QStringLiteral("none"), QStringLiteral("Ctrl+F8")}), std::invalid_argument);
    }
    void cancelFocusAndLocalCapture() {
        QWidget panel; QVBoxLayout layout(&panel); dt::HotkeyEditor editor(&panel); QPushButton other("Other", &panel);
        layout.addWidget(&editor); layout.addWidget(&other); panel.show(); QVERIFY(QTest::qWaitForWindowExposed(&panel));
        panel.activateWindow(); QVERIFY(QTest::qWaitForWindowActive(&panel));
        editor.setText(QStringLiteral("Alt+A")); QSignalSpy recorded(&editor, &dt::HotkeyEditor::recorded);
        QVERIFY(editor.beginCapture()); QTest::keyClick(&editor, Qt::Key_Escape);
        QVERIFY(!editor.isCapturing()); QCOMPARE(editor.text(), QStringLiteral("Alt+A")); QCOMPARE(recorded.size(), 0);
        QVERIFY(editor.beginCapture()); other.setFocus(); QCoreApplication::processEvents();
        QVERIFY(!editor.isCapturing()); QCOMPARE(editor.text(), QStringLiteral("Alt+A"));
        QVERIFY(editor.beginCapture()); QTest::keyClick(&editor, Qt::Key_F23, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(editor.text(), QStringLiteral("Ctrl+Shift+F23")); QCOMPARE(recorded.size(), 1); QVERIFY(!editor.isReadOnly());
    }
    void primaryMouseIsScopedToTrackingTrigger() {
        for (const auto &binding : {QStringLiteral("Mouse1"), QStringLiteral("Ctrl+Mouse2")}) {
            QCOMPARE(dt::normalizeHotkey(binding, true), binding);
            QVERIFY_EXCEPTION_THROWN(dt::normalizeHotkey(binding), std::invalid_argument);
            dt::HotkeyValues values{};
            values.back() = binding;
            QCOMPARE(dt::normalizeHotkeySet(values).back(), binding);
            values.front() = binding;
            QVERIFY_EXCEPTION_THROWN(dt::normalizeHotkeySet(values), std::invalid_argument);
        }
        QCOMPARE(dt::normalizeHotkey(QStringLiteral("shift+rbutton"), true), QStringLiteral("Shift+Mouse2"));
        QWidget panel; QVBoxLayout layout(&panel);
        dt::HotkeyEditor trigger(&panel, true), action(&panel); QPushButton record("Record", &panel);
        layout.addWidget(&trigger); layout.addWidget(&action); layout.addWidget(&record);
        connect(&record, &QPushButton::clicked, &trigger, [&] { trigger.beginCapture(); });
        panel.show(); QVERIFY(QTest::qWaitForWindowExposed(&panel));
        panel.activateWindow(); QVERIFY(QTest::qWaitForWindowActive(&panel));
        QSignalSpy recorded(&trigger, &dt::HotkeyEditor::recorded);
        QTest::mouseClick(&record, Qt::LeftButton);
        QVERIFY(trigger.isCapturing()); QCOMPARE(recorded.size(), 0);
        QTest::mouseClick(&trigger, Qt::LeftButton);
        QCOMPARE(trigger.text(), QStringLiteral("Mouse1")); QCOMPARE(recorded.size(), 1);
        QVERIFY(trigger.beginCapture()); QTest::mouseClick(&trigger, Qt::RightButton, Qt::ControlModifier);
        QCOMPARE(trigger.text(), QStringLiteral("Ctrl+Mouse2")); QCOMPARE(recorded.size(), 2);
        QVERIFY(trigger.beginCapture()); QTest::keyClick(&trigger, Qt::Key_Escape);
        QCOMPARE(trigger.text(), QStringLiteral("Ctrl+Mouse2"));
        QVERIFY(action.beginCapture({QStringLiteral("Mouse1")}));
        QSignalSpy rejected(&action, &dt::HotkeyEditor::captureRejected);
        QTest::mouseClick(&action, Qt::LeftButton);
        QCOMPARE(rejected.size(), 1); QVERIFY(action.isCapturing());
        QTest::keyClick(&action, Qt::Key_F20);
        QCOMPARE(action.text(), QStringLiteral("F20"));
    }
    void captureRejectsAndAllowsRetry() {
        dt::HotkeyEditor editor; editor.show(); QVERIFY(QTest::qWaitForWindowExposed(&editor));
        editor.activateWindow(); QVERIFY(QTest::qWaitForWindowActive(&editor));
        QSignalSpy rejected(&editor, &dt::HotkeyEditor::captureRejected), recorded(&editor, &dt::HotkeyEditor::recorded);
        QVERIFY(editor.beginCapture({QStringLiteral("Ctrl+F9")}));
        QTest::keyClick(&editor, Qt::Key_F9); QCOMPARE(rejected.size(), 1); QVERIFY(editor.isCapturing());
        QTest::keyClick(&editor, Qt::Key_A); QCOMPARE(rejected.size(), 2); QVERIFY(editor.isCapturing());
        QTest::keyClick(&editor, Qt::Key_A, Qt::AltModifier); QCOMPARE(recorded.size(), 1); QCOMPARE(editor.text(), QStringLiteral("Alt+A"));
        QVERIFY(editor.beginCapture()); QTest::mouseClick(&editor, Qt::MiddleButton, Qt::MetaModifier);
        QVERIFY(editor.isCapturing()); QTest::mouseClick(&editor, Qt::MiddleButton, Qt::ControlModifier);
        QCOMPARE(editor.text(), QStringLiteral("Ctrl+Mouse3")); QCOMPARE(recorded.size(), 2);
    }
    void shortcutTabEnterAndNativeVirtualKey() {
        QWidget panel; QVBoxLayout layout(&panel); dt::HotkeyEditor editor(&panel); QPushButton other("Other", &panel);
        layout.addWidget(&editor); layout.addWidget(&other); QShortcut shortcut(QKeySequence("Ctrl+1"), &panel);
        QSignalSpy activated(&shortcut, &QShortcut::activated), submitted(&editor, &QLineEdit::returnPressed);
        panel.show(); QVERIFY(QTest::qWaitForWindowExposed(&panel));
        panel.activateWindow(); QVERIFY(QTest::qWaitForWindowActive(&panel));
        QVERIFY(editor.beginCapture()); QTest::keyClick(&editor, Qt::Key_1, Qt::ControlModifier);
        QCOMPARE(editor.text(), QStringLiteral("Ctrl+1")); QCOMPARE(activated.size(), 0);
        QVERIFY(editor.beginCapture()); QTest::keyClick(&editor, Qt::Key_Tab, Qt::ControlModifier);
        QCOMPARE(editor.text(), QStringLiteral("Ctrl+Tab")); QVERIFY(editor.hasFocus());
        QVERIFY(editor.beginCapture()); QTest::keyClick(&editor, Qt::Key_Return, Qt::ControlModifier);
        QCOMPARE(editor.text(), QStringLiteral("Ctrl+Enter")); QCOMPARE(submitted.size(), 0);
        QVERIFY(editor.beginCapture());
        QKeyEvent native(QEvent::KeyPress, Qt::Key_Home, Qt::KeypadModifier, 0, 0x67, 0);
        QApplication::sendEvent(&editor, &native); QCOMPARE(editor.text(), QStringLiteral("Numpad7"));
        QTest::keyClick(&editor, Qt::Key_Tab); QTRY_VERIFY(other.hasFocus());
    }
    void recordedMainKeyRepeatsStayLocalUntilRelease() {
        QWidget panel; QVBoxLayout layout(&panel); dt::HotkeyEditor editor(&panel);
        layout.addWidget(&editor); QShortcut shortcut(QKeySequence("Ctrl+1"), &panel);
        QSignalSpy activated(&shortcut, &QShortcut::activated), submitted(&editor, &QLineEdit::returnPressed);
        panel.show(); QVERIFY(QTest::qWaitForWindowExposed(&panel)); panel.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&panel));
        for (int key : {Qt::Key_Return, Qt::Key_1}) {
            QVERIFY(editor.beginCapture()); QTest::keyPress(&editor, static_cast<Qt::Key>(key), Qt::ControlModifier);
            QVERIFY(!editor.isCapturing());
            for (int index = 0; index < 3; ++index) {
                QKeyEvent repeat(QEvent::KeyPress, key, Qt::ControlModifier, QString{}, true);
                QApplication::sendEvent(&editor, &repeat);
                QKeyEvent override(QEvent::ShortcutOverride, key, Qt::ControlModifier);
                QApplication::sendEvent(&editor, &override); QVERIFY(override.isAccepted());
            }
            QCOMPARE(submitted.size(), 0); QCOMPARE(activated.size(), 0);
            QTest::keyRelease(&editor, static_cast<Qt::Key>(key), Qt::ControlModifier);
        }
        QTest::keyClick(&editor, Qt::Key_Return); QCOMPARE(submitted.size(), 1);
    }
};
QTEST_MAIN(HotkeyEditorTests)
#include "HotkeyEditorTests.moc"
