# HotkeyEditor

Qt Widgets的QLineEdit子类，依赖HotkeyCodec，为热键页录制本地草稿。QObject父对象管理生命周期，不可复制/移动；操作限定GUI线程。

| 公共 API | 行为 |
| --- | --- |
| `HotkeyEditor(QWidget *parent = nullptr, bool allowPrimaryMouse = false)` | 最多64字符的文本编辑器；跟踪触发显式开放左右键录制，其它动作保持拒绝 |
| `beginCapture(QStringList otherBindings = {})` | 校验其他绑定，获得实际焦点后录制；返回是否成功。开始时已按下的主键须释放后再录制 |
| `cancelCapture()` | 恢复录制前文本，退出只读捕获状态 |
| `isCapturing() const` | 查询捕获状态 |

| 信号 | 语义 |
| --- | --- |
| `capturingChanged(bool)` | 开始、完成或取消 |
| `recorded(QString)` | 规范组合成为草稿，尚未提交 |
| `captureRejected(QString)` | 输入、主键冲突或焦点错误；拒绝后允许释放再试 |

## 受保护事件接口

`event`在捕获时消费ShortcutOverride、ContextMenu和Tab事件，窗口失活取消。`keyPressEvent`/`keyReleaseEvent`优先使用nativeVirtualKey并以Qt键码回退；Escape取消，自动重复忽略。`mousePressEvent`/`mouseReleaseEvent`支持中键和侧键，跟踪触发编辑器还允许左右键；开始录制时已按下的主按钮须先释放。`focusOutEvent`取消并调用QLineEdit处理。捕获中的Enter/Tab作为组合主键，不触发面板提交或焦点遍历；普通编辑保持QLineEdit行为。

组件不操作Core或文件。主窗口显式应用走ProfileCoordinator的完整运行确认和原子Settings保存；未确认或保存失败保留草稿。Core全局热键保持原HotkeyManager行为。

面板以“未设置”显示空绑定；现有 HotkeyCodec 将其与 `none` 规范化为相同协议值，文件和 Core 绑定仍使用 `none`。录制取消恢复原显示文本，明确清除仅形成本地草稿。

## 使用示例

```cpp
#include "HotkeyEditor.hpp"
#include <QApplication>

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    aime::desktop::HotkeyEditor editor;
    editor.setText(QStringLiteral("none"));
    editor.show();
    return app.exec();
}
```
