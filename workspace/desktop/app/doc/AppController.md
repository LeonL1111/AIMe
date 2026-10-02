# AppController

`AppController` 是运行页与 Core 生命周期服务之间的单一装配点。它绑定一个 `ControlClient` 和一个已校验的 v2 运行上下文，转发基础命令并把 Pending、ack 和未确认状态作为 Qt 信号提供给窗口。

启动使用 `CoreSupervisor` 的自有进程句柄、显式上下文和固定 `cs2/ct_head` 启动参数；停止先发认证 `shutdown`，监督器只对自有进程执行期限终止。当前阶段保持 Core 初始暂停，Profile 确认和自动恢复由后续任务接入。
