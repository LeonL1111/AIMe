/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include <QLineEdit>
#include <QSet>
#include <QStringList>

namespace aime::desktop {
class HotkeyEditor final : public QLineEdit {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(HotkeyEditor)
public:
    explicit HotkeyEditor(QWidget *parent = nullptr, bool allowPrimaryMouse = false);
    bool beginCapture(const QStringList &otherBindings = {});
    void cancelCapture();
    bool isCapturing() const;
signals:
    void capturingChanged(bool capturing);
    void recorded(const QString &binding);
    void captureRejected(const QString &reason);
protected:
    bool event(QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
private:
    void record(int virtualKey, Qt::KeyboardModifiers modifiers);
    bool capturing_ = false;
    bool allow_primary_mouse_ = false;
    QString previous_;
    QStringList others_;
    QSet<int> ignored_;
    int recorded_key_ = 0;
};
}
