# Qt 桌面容器

`workspace/desktop/app` 提供入口和 MainWindow，`ui/Pages` 组织五个页面，`ui/Theme` 使用 Fusion、QPalette 和嵌入的 QSS。源码和测试由 `desktop/CMakeLists.txt` 接入 workspace 的同一构建图。

页面依次为运行与状态、实时预览、跟踪诊断、Benchmark、热键与日志。初始状态为 Disconnected，Core 状态未知，设置尚未加载；暂无遥测的指标显示未获取原因。Core 控制、参数/Profile、预览、Benchmark 和热键写操作均禁用并保留说明。

Ctrl+1 至 Ctrl+5 切换页面，也可在页签栏使用方向键或 Ctrl+Tab。页面支持滚动；初始窗口以1120×860逻辑像素为基准，含窗口边框裁定在当前工作区。宽度小于950时概要卡片改为两列，高度小于600时改为紧凑文字；紧凑尺寸下暂停/停止入口保持可见。

通过显式上下文启动构建目录的 `bin/desktop/AIMe.exe`，仅加载邻接 Qt/CRT/Windows 插件，不启动 Core、Python 或 Tk。Qt 运行依赖的准备方式见 [BUILD.md](BUILD.md)。窗口关闭后退出当前 GUI；这一阶段没有启动后台工作者，也不读取真实用户设置。

系统高对比度偏好启用时保留系统样式、调色板和字体；普通深色模式沿用设计第8节的颜色，字体使用系统 Segoe UI 与中文回退。后续完整功能、混合显示器/DPI、辅助技术及业务验收继续按设计任务实施。

桌面回归测试：

```powershell
$env:Path = 'D:/VSBuildTools/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin;' + $env:Path
Set-Location workspace
& D:/SDKs/Qt/6.11.3/msvc2022_64/bin/qt-cmake.bat --preset test-release
cmake --build --preset test-release --target AIMeDesktopTests RuntimeContextTests
$env:Path = 'D:/VSBuildTools/VC/Redist/MSVC/14.44.35112/x64/Microsoft.VC143.CRT;D:/SDKs/Qt/6.11.3/msvc2022_64/bin;' + $env:Path
ctest --preset test-release -R '^AIMeDesktopTests$' --output-on-failure
```

测试检查五页顺序、三个独立状态、禁用动作、可访问名称、键盘导航与关闭、概要重排和760×460布局、字体放大、启动时系统主题保留、嵌入资源及四种上下文的 Qt 路径适配。CTest 自动先生成独立的 CPU 夹具。测试 PNG 留在该 preset 的 tests 目录，测试程序和 QtTest 不进入用户分发包。

入口接受 `--context <launch-context.json>` 和开发/测试所需的 `--workspace <root>`，通过 PathService 验证身份与路径后显示数据位置；错误终止启动。`--smoke-test` 自动关闭窗口，验证错误时直接返回1。没有显式上下文时报告 `CTX_CONTEXT_REQUIRED`，不选择数据域或加载设置。开发入口生成与发布包初始化分别由 D02 和 A29 接入，契约说明见 [RUNTIME_CONTEXT.md](RUNTIME_CONTEXT.md)。
