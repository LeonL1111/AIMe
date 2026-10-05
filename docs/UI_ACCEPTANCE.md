# Qt Widgets UI 验收

技术依据是详细设计第 8 节与 A28。复用 Fusion、QPalette、范围受控的 QSS、原生五页与 Core 预览窗口。颜色、字体和布局调整由桌面模块承担。

## 矩阵

`UIAcceptanceDpi1`、`UIAcceptanceDpi1.5`、`UIAcceptanceDpi2` 检查实际窗口 DPR，并分别覆盖：

- 1920×1080、1366×768、1280×720 的像素工作区预算，扣除系统栏和实际窗口框后裁定逻辑窗口。
- 正常与 150% 正文字体，以及深色和原生主题的全部五页。
- 主要操作边界和字号高度、至少两行正文的页面视口、滚动可达性、完整 Tab 链及 Qt 可访问接口。
- 保存到构建树 `tests/A28-*.png` 的实际 Widgets 截图。

测试在 QApplication 创建前查询当前系统 DPI，用 Qt 官方 `QT_SCALE_FACTOR` 按目标 DPR 校准，仅作用于测试进程，不更改用户系统 DPI/分辨率。此矩阵是工作区预算与实际 Qt 渲染验收。

`UIAcceptanceMixedDpi` 使用 Qt 的屏幕缩放测试变量，在两块屏幕之间移动窗口并检查实际 screen/DPR。机器只有一块屏幕时报告明确跳过；双屏硬件证据与验证时间记录在 MISSION_CONTROL。

## 高对比度与辅助技术

单独执行 `nativeHighContrast` 时，设置 `AIME_TEST_SYSTEM_HIGH_CONTRAST=1`。测试先原子保存原始 HIGHCONTRAST 状态，在 Windows 临时启用高对比度，检查 QSS 清除、原生调色板（含表格）、五页、焦点和可访问接口，并恢复原始状态。原始状态保留在构建树的 `A28-high-contrast-original.json` 以便恢复；普通 CTest 不切换系统设置。

Qt 的 `QAccessibilityHints` 是实际系统对比度来源；MainWindow 监听偏好变化。Windows 设置/主题通知还会刷新系统字体。恢复原生主题会清除控件调色板缓存，避免表格沿用深色背景。

原生 UIA 用于复核实际窗口的控件名称、启用和屏幕状态；screen-vision 与 UI Element Ops 复用已安装工具。前台遮挡时使用 Widgets 自抓取图片与 UIA 数据分别验证，不将被遮挡的桌面图作为窗口图像证据。

## 状态和对比度

顶部独立表达连接、Core 和保存事实；Connecting 使用真实阶段及忙碌指示，主动断开使用中性色，连接丢失保留未知运行状态。Core 成功样式只在新鲜状态确认运行且未暂停时显示。保存文字保留实际提交状态，默认模板沿用中性色。错误横幅提供原因与下一步；参数输入错误、冲突、草稿与保存重试保留业务状态。状态标签用属性和图形表达 severity/pending/dirty，操作结果由相应服务确认。

`tokenContrast` 使用相对亮度公式验证实际主题 token：正文/次级/成功/警告/错误与四种背景的最小比值为 6.747:1，控件边界最小 3.125:1，焦点最小 6.968:1。这些数值描述深色 tokens；原生模式采用系统颜色与原生样式。

## 回归

现有 Widgets 回归继续验证 129 参数精度、代理过滤、选择/复制、草稿与焦点保留、状态正文未变时的文字选择、热键捕获/Escape、Profile 事务和原主要操作。真实 Core/worker Benchmark 集成检查保护期的 10 秒轮询，并覆盖启动、停止、关闭 GUI 后继续及会话恢复。

[Qt 高 DPI](https://doc.qt.io/qt-6/highdpi.html)；[Qt 对比度偏好](https://doc.qt.io/qt-6.11/qaccessibilityhints.html)；[Windows DPI 查询](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getdpiforsystem)。
