# AppController

`detachCoreForBackground()` 是显式后台继续入口，要求已验证的 Core 且无启停过程；自有 Core 还要求没有未确认控制请求。关闭客户端连接并释放监督句柄，不发送 shutdown，外部会话保持归属。普通窗口关闭对受管实例使用 `stop()`，运行模式不改变默认行为。

取消外部 Core 的附接时，`stop()` 仅断开尚未取得首个状态确认的连接并释放观察句柄；不发送 shutdown、不强制终止、不发出代表真实进程退出的 `stopped` 信号。Benchmark 保护期间拒绝取消。附接进行中不能启动或重启 Core，取消后可以重新连接原会话。

`bool setPreview(const QString &command, bool enabled)` accepts exactly the nine original PreviewOptions commands and delegates to the existing authenticated command queue. It returns false when unavailable or already pending; it does not gate on parameter-editing protection or modify configuration/Profile data. Core status acknowledgements determine the displayed preview state.

The existing 4000 ms stop deadline covers shutdown acknowledgement and observed process exit. Acknowledgement settles the request while retaining the remaining deadline for native preview/inference cleanup. Only the retained, identified owned process handle may be terminated if the deadline expires.

`AppController` 是运行页与 Core 生命周期服务之间的单一装配点。它绑定一个 `ControlClient` 和一个已校验的 v2 运行上下文，转发基础命令并把 Pending、ack 和未确认状态作为 Qt 信号提供给窗口。

启动使用 `CoreSupervisor` 的自有进程句柄、显式上下文和 `cs2` 目标；停止先发认证 `shutdown`，监督器只对自有进程执行期限终止。`requireStartupConfiguration(required)` 启用配置门禁，新启动实例首次状态就绪时发出 `ownedReady()`；窗口委托 ProfileCoordinator 完整确认后调用 `setConfigurationReady(ready)`。`resume()` 始终检查该门禁。停止会取消待重启意图；`restart()` 在停止成功后登记重启请求。
