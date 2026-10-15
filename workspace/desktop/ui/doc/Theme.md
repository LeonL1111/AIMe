# Theme

`aime::desktop` 的 Qt Widgets 主题、字体和状态呈现函数。依赖 Qt 6.11.3 的 QApplication、QAccessibilityHints、QStyleHints、QFontDatabase 与 Windows 系统颜色；在 QApplication 创建后、GUI 线程调用。

普通主题用轻量分隔线标识功能分组，其它功能的并列模块使用完整边框；系统高对比度仍使用原生主题。标记 `metricDetail` 的技术指标使用正文字号，避免长运行环境标识压过运行状态。

## 函数

| 签名 | 行为 |
| --- | --- |
| `bool systemHighContrast()` | 读取 Qt 平台可访问性提示的 `Qt::ContrastPreference::HighContrast` |
| `void applyTheme(QApplication &app, bool systemTheme)` | 普通模式使用 Fusion、设计 tokens 和内嵌 QSS；系统模式恢复原生样式和系统字体，并采用当前高对比度颜色、清除控件调色板缓存。重复应用按系统字体计算，不累积放大 |
| `void applyTypography(QWidget &root)` | 根据根窗口正文设置次级 10.5/12、分组 13/12、页标题 1.25、指标 20/12 的比例；错误保持正文，Console保留系统等宽字体并跟随根窗口字号。按钮保留初始高度下限并随字体增长或恢复；表格行高随字体增长 |
| `void setStatusText(QLabel *label, const QString &text)` | 更新状态正文；正文未变时保留已有状态图形、文字选择与辅助说明，避免遥测刷新重复改写。随后调用 statusProperties 呈现当前状态 |
| `void statusProperties(QLabel *label, const QString &severity, bool pending = false, bool dirty = false)` | `label` 必须是有效的窗口子控件。severity 使用空串、`success`、`warning` 或 `error`；更新属性、辅助说明及确认/警告/错误/等待图形与已有文本。重复调用不累积图形，只重新 polish 属性变化的标签 |

## 生命周期与失败

QApplication 接管新 QStyle。原生样式名称与初始调色板保存在应用属性中；窗口销毁不会拥有或删除该状态。MainWindow 在设置通知和 Qt 对比度偏好信号后更新主题，回调由窗口上下文管理。

Fusion/原生样式不可用或 QSS 资源无法读取时抛出 `std::runtime_error`。入口处理初始化失败；运行中的 MainWindow 呈现 `GUI_THEME_UNAVAILABLE` 与 `ui-theme` 阶段。

## 示例

```cpp
#include "Theme.hpp"
#include <QApplication>
#include <QLabel>
#include <QWidget>
#include <QVBoxLayout>

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    aime::desktop::applyTheme(app, aime::desktop::systemHighContrast());
    QWidget window;
    QVBoxLayout layout(&window);
    QLabel status(QStringLiteral("配置已保存"), &window);
    layout.addWidget(&status);
    aime::desktop::setStatusText(&status, QStringLiteral("配置已保存"));
    aime::desktop::statusProperties(&status, QStringLiteral("success"));
    aime::desktop::applyTypography(window);
    window.show();
    return app.exec();
}
```

[Qt 对比度提示](https://doc.qt.io/qt-6.11/qaccessibilityhints.html)；[Qt 高 DPI 测试](https://doc.qt.io/qt-6/highdpi.html)。
