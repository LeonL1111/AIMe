# MainWindow

## Class Overview

`aime::desktop::MainWindow` presents the five AIMe Qt Widgets pages, independent connection/Core/saved state, four cards and the original eight status groups.

## Project Structure and Dependencies

MainWindow composes existing Pages, RuntimeStateModel, ControlClient, Qt Widgets and the embedded theme. Layout uses grids, scroll areas and form layouts; compact mode replaces the cards below 600 logical pixels of height.

## Class Hierarchy and Role

`QMainWindow` → `MainWindow`. It owns the model, poll/freshness timers and instance watcher, and observes a caller-owned client with QPointer.

## Public Methods

| Method | Behavior |
| --- | --- |
| `setDataLocation(path)` | Shows validated data location |
| `bindRuntime(client, context, automaticPolling, contextFile, options, automaticConfiguration)` | Binds once; normally discovers/starts and confirms configuration; diagnostics can separately disable polling or automatic configuration |
| `runtimeState()` | Returns owned model; const overload yields const access |
| `parameterEditModel()` | Returns owned parameter model, with a const overload |
| `pollingInterval()` | Returns the current typed interval |
| `parameterPollingInterval()` | Returns the complete-parameter polling interval |

## Protected Event Handlers

Resize reflows two/four cards or a compact summary. Initial show bounds the native frame to the available work area. Window-state changes adjust minimized polling.

## Ownership and Lifecycle

QObject parenting owns widgets/models/timers/watcher/controller/coordinator. Client destruction stops timers and marks execution unknown. Closing waits for active configuration transactions; owned Core then receives shutdown, while an attached Core is disconnected. Permanent close intent blocks automatic start/resume and cancels a pending restart. Binding twice throws.

## Thread Safety

The window, client and model belong to the GUI thread. Network operations are asynchronous. Refresh changes labels only, retaining draft text/selection/focus, saved state and parameter-table content.

## Inter-Class Interactions

Identity/status signals update the model; its changed signal refreshes existing labels. Instance-directory notifications and periodic checks cover atomic replacement or lost watcher events. Schema/namespace/instance must match before a phase is displayed, then ControlClient performs full ready/process verification.

## External Communication

Polling is 1 second visible, 5 seconds minimized and 10 seconds during reported trace protection. Client reads coalesce. Freshness is three polling intervals; old data stays marked historical and execution becomes unknown. Normal initial discovery starts once when no instance exists and Settings is valid; attaching an existing instance preserves its configuration and running state.

## Usage Example

```cpp
#include "MainWindow.hpp"
#include "ControlClient.hpp"

void showPanel(aime::desktop::MainWindow &window,
               aime::desktop::ControlClient &client,
               const aime::runtime::RuntimeContext &context) {
    window.bindRuntime(client, context);
    window.show();
}
```


## A14 运行控制

运行页通过 `AppController` 将暂停、继续、停止、目标、游戏灵敏度和跟踪强度映射到 Core 原命令。ControlClient 对请求进行有界排队：暂停和停止优先，设置请求在 Core 返回前显示 Pending；拒绝结果以 ack 呈现，超时不会自动重发，而是关闭该请求并重新读取状态。

启动使用显式 v2 上下文和 `CoreSupervisor` 的自有句柄。新 Core 初始暂停；Profile、基础值和热键全部确认且 Settings 提交后，再重读运行配置，按原启动习惯继续运行。129参数编辑、基本设置草稿/无效输入、恢复冲突或关闭意图都会阻止自动继续和手动继续。Apply、保存重试和显式恢复均委托 ProfileCoordinator，页面不直接写文件或发 TCP。诊断绑定关闭自动配置，用于原只读/暂停控制矩阵。

参数页的 v1 导入动作使用原生 QFileDialog 选择旧 Settings；打开前和选择后均核对草稿、操作及关闭状态。文件读取和原 Profile 校验委托 ProfileCoordinator 的单文件线程，再走原 CAS/基础设置确认/保存。页面显示 Settings 保存、catalog 失败提示与继承默认模板原因。
