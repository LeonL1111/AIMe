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
