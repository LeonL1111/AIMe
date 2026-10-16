# MainWindow

预览选项与热键两列表单按内容宽度左对齐，宽窗不会把成对操作拉到两端；窄窗仍按现有可用宽度与字体度量换行。GPU/Runtime 卡片保持完整值及可复制提示，技术标识使用正文层级。

热键页使用HotkeyCodec/HotkeyEditor编辑六项动作绑定与一项持续触发绑定，保留有焦点、已修改或录制中的草稿。编辑器采用Core确认值，不再逐项重复显示运行值；正常保存/取消回显消隐，录制、草稿、未保存与拒绝原因按条件显示。显式应用复用ProfileCoordinator；只有Idle且新鲜Core与已提交Settings一致后清除dirty。运行保护、未知/过期状态、配置事务、参数草稿和关闭意图阻止提交；取消可在断线后恢复最近确认值。关闭录制先取消捕获，后续关闭沿用进程归属流程。

其它功能小模块按可用宽度排为1–3列，头身自适应与按键跟踪优先同行；水平/垂直辅助独占一行，其内部两轴在空间足够时并列。语音提示位于其它功能，点击经新鲜Core确认快照和现有Profile事务保存，参数草稿、录制、配置事务及运行保护期间不可提交。该操作不读取或清空热键草稿；热键应用、取消及关闭保存不从语音控件取未确认值。语音保存失败沿用配置重试，当前模式及既有绑定保真。热键视觉顺序为暂停/恢复、CT/T、按键跟踪/跟踪触发、头身切换；宽窗每行两项，窄窗换行，Tab顺序与视觉顺序一致。

其它功能页提供身体瞄点高度滑块与整数百分比输入，10%～90%、默认28%、步进1%。候选值显式应用时以`(50−高度百分比)/100`换算原`control.body_anchor_offset_ratio`，复用完整确认快照单项事务；仅该字段改变。刷新将整数控件定位到最近整数，不写回精细值；精确值在跟踪参数页可查，不重复显示运行高度/比例及当前瞄点。草稿、确认中、冲突与保存失败按条件反馈，保存失败可原样重试；已有高级参数草稿或编辑、保护、失效及未确认操作阻止提交。局部候选仍未提交时关闭保持窗口并提供应用/恢复当前值路径。

首次显示以可用工作区与实际窗口边框的尺寸差居中定位，窗口恰好占满偶数高度时也保持顶边位于工作区内。

## Class Overview

`aime::desktop::MainWindow` presents seven AIMe Qt Widgets pages through a fixed sidebar: run, preview, tracking parameters, other functions, benchmark, hotkeys and diagnostics. Existing page object names are stable identifiers; service polling and test navigation use those identifiers. Sidebar selection and the retained page container stay synchronized. The common header shows identity and connection. Core state belongs to the run controls; configuration feedback belongs to basic settings and appears for active, draft, unsaved or failed states. Runtime controls, four cards and the eight detailed status groups belong to the run page and keep their existing sources.

## Project Structure and Dependencies

MainWindow composes existing Pages, RuntimeStateModel, ControlClient, Qt Widgets and the embedded theme. Layout uses grids, scroll areas and form layouts; compact mode replaces the cards below 600 logical pixels of height.

## Class Hierarchy and Role

`QMainWindow` → `MainWindow`. It owns the model, poll/freshness timers and instance watcher, and observes a caller-owned client with QPointer.

## Public Methods

| Method | Behavior |
| --- | --- |
| `setDataLocation(path)` | Retains the validated data location in the status bar's accessible description |
| `bindRuntime(client, context, automaticPolling, contextFile, options, automaticConfiguration)` | Binds once; normally discovers/starts and confirms configuration; diagnostics can separately disable polling or automatic configuration |
| `runtimeState()` | Returns owned model; const overload yields const access |
| `parameterEditModel()` | Returns owned parameter model, with a const overload |
| `pollingInterval()` | Returns the current typed interval |
| `parameterPollingInterval()` | Returns the complete-parameter polling interval |

## Protected Event Handlers

Resize reflows run-page cards or a compact run summary. The common header scrolls necessary error feedback and leaves the page viewport available. Pages retain titles and omit purpose captions; font/style changes update typography and sidebar row metrics. Initial show bounds the native frame to the available work area. Windows settings notifications and Qt contrast signals schedule a window-owned theme refresh; failures have an explicit UI error. Pending operations, protection and cancelled-close reasons appear conditionally. Normal command history and telemetry source footnotes are omitted; source information remains available in explicit details and accessible descriptions.

## Ownership and Lifecycle

诊断页由六入口工具栏和等宽 Console 组成：来源、复制所选、复制错误代码、错误详情、导出全部及导出所选。单个 typed 事件才启用代码/详情；多选复制按可见顺序。详情保留事件/实例/请求/操作及原生错误，只在输入事件详情中提供重试、明确确认后切换和受控验证。普通后台初始化与轮询不产生成功弹窗；日志读写健康变化直接写入 Console，避免依赖故障日志写入造成递归。真实日志已加载的事件保留其原始时间和级别，不被即时提示覆盖。

GUI 本地错误保持绑定时的 Desktop 生产者实例，与写入磁盘的同一事件身份一致；受管 Core 启动或重启不改变此身份。Core 源事件及其关联仍使用当前 Core 实例，退出去重与父事件引用按 Core 身份判断。

日志健康依据读写错误及丢弃证据判断。`LogHealth::critical` 和 `runtime_log_last_critical_error` 表示已记录的业务错误，不表示日志写入故障。

事件详情将中文原因、恢复操作与技术证据分层，内容从顶部排列；事件、实例、请求、操作及原生值仍完整保留。导出完成提示使用提交时冻结的范围、日志数和关联事件数，不从稍后变化的列表或选择重新计算。

翻阅或选择时不强制滚到底部，底部且无选择时继续跟随；来源切换清除选择，实例变化清空模型及旧详情。输入操作仍遵守暂停、配置、Benchmark、录制及生命周期保护；验证窗口关闭/失焦沿用取消与位置恢复。窗口拥有异步回调上下文，关闭后不访问失效对象。

导出全部冻结源模型已加载全集，不受来源、默认显示级别或选择影响；导出所选冻结代理可见顺序的明确选择及其关联事件，不混入近期错误缓存。实例/集合/移出计数在点击时固定，后续日志、筛选和实例变化不改本次内容。结果使用diagnosticExportResult对话框交付真实路径，复制路径与打开所在文件夹只由用户点击触发，操作后对话框保持可用；目录不存在或打开请求被拒绝时显示反馈并记录DIAGNOSTIC_OPEN_DIRECTORY_FAILED，已保存事实保持。

QObject parenting owns widgets/models/timers/watcher/controller/coordinator. Client destruction stops timers and marks execution unknown. Closing waits for active configuration transactions; owned Core then receives shutdown, while an attached Core is disconnected. Permanent close intent blocks automatic start/resume and cancels a pending restart. Binding twice throws.

普通 X/Alt+F4 在所有运行模式下默认停止本窗口受管 Core，并等待 `stopped` 的真实进程终态。只有明确选择后台继续才调用 `detachCoreForBackground`；该入口要求已确认实例且没有未确认控制请求或配置草稿。Benchmark准备/采集/收尾期间显示“结束测试并退出”“后台继续”“取消”，默认取消，Esc取消。结束仅适用于已确认control_panel会话，等待原授权stop、worker真实退出、lease释放及报告读取，再停受管Core；准备失败、停止超时、身份/结果失败保持窗口并允许恢复。外部会话只允许后台或取消。后台选择等待正在准备的worker启动确认后关闭，不终止Core或worker。停止未开始或失败时保留窗口并恢复可操作状态；正在外部附接时取消连接，外部进程保持。

已应用但未保存或草稿保存失败时，关闭显示“保存并退出”“放弃保存并退出”“取消”，默认取消，Esc同样取消。保存复用原确认与原子提交，只有协调器确认成功并进入Idle才继续原退出流程；写入失败、版本冲突、断线或确认超时均保留窗口。明确放弃不修改运行值或旧文件，也不跳过Core归属与Benchmark保护。保存条件失效时禁用保存，重复关闭复用当前对话框。

本地高级参数、身体高度、基础数值和完整热键绑定草稿使用相同关闭选项。保存将完整参数草稿与基础设置、热键一起冻结到现有协调事务；无效输入、热键冲突、活动参数编辑、过期状态及运行保护会禁用保存。关闭对话框期间基础输入失焦不自动提交，取消保留所有选择，明确放弃沿用原进程停止流程。

结束测试退出的整体等待上限为90秒，覆盖30秒准备和60秒收尾；终态记录但worker仍在、租约未释放和报告读取均保持窗口。等待中再次关闭可选择取消退出或后台继续，已经发出的测试停止请求不被撤回。超时保留原会话与文件，并显示收尾未确认。

## Thread Safety

The window, client and model belong to the GUI thread. Network operations are asynchronous. Refresh changes labels only, retaining draft text/selection/focus, saved state and parameter-table content.

## Inter-Class Interactions

Identity/status signals update the model; its changed signal refreshes existing labels. Instance-directory notifications and periodic checks cover atomic replacement or lost watcher events. Schema/namespace/instance must match before a phase is displayed, then ControlClient performs full ready/process verification.

## External Communication

Polling is 1 second visible, 5 seconds minimized and 10 seconds during reported trace or Benchmark protection. Client reads coalesce. Freshness is three polling intervals; old data stays marked historical and execution becomes unknown. Normal initial discovery starts once when no instance exists and Settings is valid; attaching an existing instance preserves its configuration and running state.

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

启动使用显式 v2 上下文和 `CoreSupervisor` 的自有句柄。新 Core 初始暂停；Profile、基础值和热键全部确认且 Settings 提交后，再重读运行配置，仍保持暂停，用户明确继续后运行。133参数编辑、基本设置草稿/无效输入、恢复冲突或关闭意图阻止继续。Apply、保存重试和显式恢复均委托 ProfileCoordinator，页面不直接写文件或发 TCP。诊断绑定关闭自动配置，用于原只读/暂停控制矩阵。

参数页的 v1 导入动作使用原生 QFileDialog 选择旧 Settings；打开前和选择后均核对草稿、操作及关闭状态。文件读取和原 Profile 校验委托 ProfileCoordinator 的单文件线程，再走原 CAS/基础设置确认/保存。页面显示 Settings 保存、catalog 失败提示与继承默认模板原因。

## A21 实时预览控制

其它功能页头身自适应开关与身体高度共用同一卡片；开关读取同一ParameterEditModel确认值，点击经S1单项完整快照事务应用并保存。请求期间保留原确认值，未知状态为三态禁用；参数草稿、活动编辑、身体高度候选、测试保护或失效连接阻止切换。保存失败使用卡片共用重试入口，保持运行值及高级表一致。

实时预览页复用 PreviewOptions 的总开关及八项显示选项，经 AppController/ControlClient 发原布尔命令。打开/关闭按钮操作同一总开关；直接关闭原生窗口后，下一次 Core 状态同步复选框和按钮。Widgets 不持有帧、GPU纹理或原生窗口句柄。

各选项只显示新鲜 Core 确认值；Pending期间保留原值并禁用该选项。缺失/错误类型、失联或过期呈现三态“未知”，附禁用原因。默认区域仅按条件显示预览异常、捕获不可用或失效状态，普通生命周期/FPS不常驻；捕获与发布/覆盖/克隆计数在明确展开的详情中查看。参数草稿、tracking/Benchmark保护锁不阻止预览，但连接、状态新鲜度、启动/停止和关闭流程仍是门禁。
