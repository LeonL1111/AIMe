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
| `bindRuntime(client, context, automaticPolling)` | Binds once; optionally discovers ready state and polls |
| `runtimeState()` | Returns owned model; const overload yields const access |
| `pollingInterval()` | Returns the current typed interval |

## Protected Event Handlers

Resize reflows two/four cards or a compact summary. Initial show bounds the native frame to the available work area. Window-state changes adjust minimized polling.

## Ownership and Lifecycle

QObject parenting owns widgets/model/timers/watcher. Client destruction stops timers and marks execution unknown. Window/client destruction does not terminate an observed Core. Binding twice throws.

## Thread Safety

The window, client and model belong to the GUI thread. Network operations are asynchronous. Refresh changes labels only, retaining draft text/selection/focus, saved state and parameter-table content.

## Inter-Class Interactions

Identity/status signals update the model; its changed signal refreshes existing labels. Instance-directory notifications and periodic checks cover atomic replacement or lost watcher events. Schema/namespace/instance must match before a phase is displayed, then ControlClient performs full ready/process verification.

## External Communication

Polling is 1 second visible, 5 seconds minimized and 10 seconds during reported trace protection. Client reads coalesce. Freshness is three polling intervals; old data stays marked historical and execution becomes unknown. No poll changes a Core setting or restarts a process.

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

启动使用显式 v2 上下文、`CoreSupervisor` 的自有句柄和 Core 固定参数 `cs2/ct_head`，只在当前实例目录没有可附着实例时启用。停止优先走认证 `shutdown`；只有由当前控制器自有的 Core 句柄才允许监督器超时终止。完整 Profile 应用和自动恢复运行留给后续 Profile 任务。
