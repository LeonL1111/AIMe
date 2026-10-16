# AIMe v2.1.1 功能修复与优化实施方案

制定日期：2026/10/13，Asia/Shanghai。状态：方案定稿，实施任务尚未开始。

项目根目录：`D:\AIMe2.0`。显式路径均相对于该根目录；测试包和用户数据路径单独列出绝对路径。文件简称按第4节目录定位表展开。

## 1. 目标、基线与实施边界

本版本完成五项功能：Logitech 优先检测及用户决定的 Windows 输入切换、统一运行保护和诊断、实时预览自由拖动、热键语音提示、长按触发的按键跟踪。复用当前 Qt Widgets 七页界面、Core、配置事务、日志诊断及发行流程。检测、目标跟踪、校准、X/Y 独立开关与比例、模型和原有业务算法保持既有行为。

核心业务基线为用户已经实机确认鼠标跟踪正常的第一版：

```text
D:\AIMe2.0\build\staging\hardware-test-20261012-58bdf8f\AIMe-v2.1-win-x64
源码提交：58bdf8f
release_id：v2.1-b75c636f7d4c27001
build_id：75c636f7d4c27001548ec9b5f43071601eb51b70cf037773072f424228da3007
```

原测试目录、原 release.json、原用户数据槽、历史构建和验证证据均保留。后续实施从当前工作区建立 `codex/v2.1.1` 分支，保留未提交文档与用户文件，针对输入选择策略恢复 Logitech 优先的业务依据；不整体回退工作区，不把当前 HEAD 的 Windows 优先策略作为默认实现。

本轮已经完成一轮针对性只读审计和静态配置核对；未修改业务源码、配置、系统或旧产物，未运行构建、测试套件、应用、签名和封装。下述任务、检查和命令全部用于后续实施。

以下范围继续独立保留：v2.0 的 `PROCESS_PEER_OPEN (Win32:5)` 启动异常；其它未证实的历史根因；独立 UI 评分、视觉整改和技术栈更换。已有 X/Y 状态审计仅作为回归检查依据，不扩大成本轮算法改造。

## 2. 已核实工程状态与继承规则

### 2.1 源码和有效证据

| 项目 | 本轮核对结果 | v2.1.1 处理规则 |
|---|---|---|
| 当前工作区 | `codex/v2.1@d68842e`；最近产品源码变更为 `fc0f50c` | 保留工作区成果，在新分支定向实施 |
| `58bdf8f..HEAD` 产品代码差异 | 仅 `workspace/src/MouseController.cpp` 改变后端顺序；另增加 `MouseControllerTests.cpp` 和 CMake 注册 | 不继承 Windows 优先顺序；继承有效测试结构，改写 Windows 必须优先的断言 |
| 检测、跟踪、校准、X/Y 主链 | 当前相关业务源码与 `58bdf8f` 相同 | 直接继承；新增功能在输入许可和状态边界接入 |
| 第一版软件验证 | 已有完整软件测试 55/55、完整目录集成及普通 Release 入口证据 | 作为历史基线；本次受影响代码修改后重新验证相关范围及既定最终验收 |
| 第二版测试 | 已有六项定向回归和 Windows 两轴桌面派发证据 | 复用测试设计，不转化为 Logitech、游戏效果或新增功能通过结论 |
| 测试入口期限 | 历史工具 39 项断言耗时 63.541 秒，但相应 CTest 60 秒期限失败 | 定位实际测试期限与耗时，保持断言，依据真实测量设置足够的测试预算并重新通过 |
| 第一版最新日志 | 10/12 22:47 初始化 Logitech；22:55:26 `CORE_RUNTIME_FAILED`；23:09:16 `CONTROL_TIMEOUT`；状态请求记录到 23:58:23 | 纳入运行诊断覆盖；原因仍未确认，不据此推翻用户已取得的跟踪成功 |
| 原始故障调查 | 清理 G HUB 并重启后第一版跟踪恢复；具体设备接口因果关系未证实 | 保留事实和证据边界，不改驱动或系统环境 |
| 七页 UI | 用户已确认现有视觉方向 | 使用现有控件、分组、间距、样式和键盘交互，验证新增功能即可 |

继承最新测试资产时，保留输入库 SHA 拒绝、零位移、关闭后的派发拒绝、受控桌面位移观察及资源恢复检查。`MouseControllerTests.cpp:34–35` 的 Windows 优先断言必须改为本方案的默认检测和显式切换断言；不原样复制整段策略。

### 2.2 真实运行配置依据

基线版本数据根目录：

```text
C:\Users\LENOVO\AppData\Local\AIMe2\releases\v2.1-b75c636f7d4c27001
```

已静态核对的配置如下：

| 对象 | 路径或标识 |
|---|---|
| Settings | 上述数据根的 `settings.json`；提交序号 34；最后写入 2026/10/12 23:32 |
| Settings 文件 SHA256 | `429810ebf9f2c9373acc37b4f6c6628ac579099446cd50b613b977553ba80368` |
| 唯一引用的 Profile | `profiles/9b2aa0758ead975321f3cab37299c8d85340058a0c2567bb24b0df0419f1714b.json` |
| Profile 文件 SHA256 | `9b2aa0758ead975321f3cab37299c8d85340058a0c2567bb24b0df0419f1714b` |
| Profile 规范化 SHA256 | `5436057F5C97AA5A1D5197BB3F947D67911695E2BD5581949E59F71403C9FE9F` |
| Tracking 参数清单 SHA256 | `6248340617B1D876BDBE7A223F5C9AFADCF705DA0F37DB59BE1C3CB30F5B8A12` |
| 模型契约 SHA256 | `256b07b084cef4d56cc20e35624e4dddcca18f45176ca07bd7938a090b42299b` |

当前磁盘配置为 X 开、Y 关，两轴需求比例均为 1.0；头身自适应开，身体偏移 0.22；目标 `t_head`；游戏灵敏度和跟踪强度均为 1.0。暂停 Mouse5、恢复 Mouse4、CT 头部 Alt+X、T 头部 Alt+Z、自适应 Alt+C。Profile 含现有 133 项参数，静态解码及参数校验通过。

这些数据代表本轮读取时的磁盘配置。与 22:47 启动会话及跟踪成功瞬间的配置字节同一性未证实，不能倒推当时的实时值。最新启动日志证实该会话使用 `cs2-window`、2560×1600；上述 Settings/Profile 本身没有捕获模式字段。

后续实施开始时再次确认源文件 SHA 和修改时间，记录新变化，制作归属于本项目的受控配置副本。新版本通过显式指定的 Settings 及其唯一 Profile 引用导入，旧槽只读；保留原 X/Y 值、比例、校准和全部既有参数。新增功能只补默认值，不借迁移重置原配置。

### 2.3 直接源码依据

| 依据 | 与本方案直接相关的事实 |
|---|---|
| `workspace/src/MouseController.cpp:27–38、66–111` | 已校验固定输入库路径/SHA和必要导出；初始化只按 `IbSendInit == Success` 选驱动，多候选遍历会自动回退 |
| `workspace/deps/IbInputSimulator/InputSimulator.hpp:12–30、46–47、126` | 有明确初始化错误枚举，移动仅返回 bool；现有接口没有实际选中设备句柄或游戏接收确认查询 |
| `workspace/src/main.cpp:2312–2322` | 输入初始化先于控制服务；目前后端初始化失败会使 Core 退出，无法在同一 Core 中完成 GUI 的选择与重试 |
| `workspace/src/RuntimeControl.cpp:569–578` | 最终派发已在参数互斥区内检查配置修订号、resetToken、暂停及 X/Y；适合增加独立输出许可 |
| `workspace/src/main.cpp:1539、2038–2065` | 控制器先生成位移，再最终派发；仅成功派发进入成功命令历史 |
| `workspace/src/AimRuntime.cpp:1397–1418` | 现有 `ContinuousAimController::cancel()` 已清理位置需求、速率、残余小数位移和制动状态，可复用 |
| `workspace/src/HotkeyManager.cpp:209–215、283–326` | 现有 2 ms 高位键状态轮询和一次按下触发机制；五个热键是边沿动作，长按许可应单独处理 |
| `workspace/src/RawInputMonitor.cpp:195–220、232–257` | 已有 Core 消息窗口及鼠标 Raw Input；可在同一窗口补键盘输入，复用现有鼠标按钮释放信息 |
| `workspace/src/DebugPreviewRenderer.cpp:299、336、371` | 初次及渲染/等待循环反复执行捕获避让 |
| `workspace/src/Win32PreviewWindow.cpp:356–368、690–732` | 跨屏/DPI有基础；整窗不在单一工作区或接近捕获区时会重选位置，造成回弹 |
| `workspace/tests/DebugPreviewTests.cpp:842–845` | 现有测试要求预览保持 `WDA_NONE`，可被外部录屏工具采集 |
| `workspace/desktop/services/LogService.cpp:68–69` | v1 日志字段为严格集合，直接添加字段会被读取器拒绝 |
| `workspace/desktop/services/DiagnosticService.cpp:98–104` | 导出会重新构造错误说明；新增原生域、状态和事件关联必须贯穿导出，不能仅改 Core 输出 |
| `workspace/desktop/services/SettingsStore.cpp:143、173` | Settings 使用契约 SHA 白名单及旧格式缺省规则，新契约必须保真兼容已有 adaptive 热键 |
| `workspace/desktop/app/MainWindow.cpp:837`、`ProfileCoordinator.cpp:582` | 基础偏好的非字符串值当前按数字处理，新增 bool 必须显式传递 |

## 3. 最终推荐技术路线

### 3.1 三项持久化设置与运行状态

仅在现有 Desktop Settings 基础偏好中增加三项：

| 字段 | 类型及默认值 | 界面 | Core 接入 |
|---|---|---|---|
| `hotkey_voice_enabled` | bool，`false` | 热键页“语音提示”复选框 | `set_hotkey_voice_enabled`，确认启用状态及语音可用状态 |
| `key_tracking_enabled` | bool，`false` | 其它功能页“按键跟踪”复选框 | `configure_key_tracking` 原子设置启用状态与触发键 |
| `hotkey_tracking_trigger` | string，`none` | 热键页“跟踪触发键” | 与启用状态一同校验、应用和回显 |

保持现有 133 项 Tracking 参数清单、X/Y 比例和算法 Profile 契约。新开关不写进 `control.x_enabled`、`control.y_enabled`、需求比例、灵敏度或跟踪强度。

后端选择属于当前 Core 实例的运行状态。每次新启动强制检测 Logitech；Windows 授权不写成下次自动选择的偏好。状态显示请求后端、当前后端、初始化结果、输入效果证据级别和最近切换结果。

Core 状态追加受版本能力约束的 `input_backend`、`output_permission`、`voice` 信息，保留已有 `driver` 字段。参数包和配置修订号沿用现有语义；另用独立的 `output_permission_revision` 表示许可变化，不能用它复位检测/跟踪算法。新控制命令沿用现有认证、实例和组件身份、请求大小及严格字段检查。能力中声明 `key_tracking_hold.v1`、`input_backend_choice.v1` 和 `hotkey_voice.v1`，GUI先确认对应能力，再应用新设置。

### 3.2 Logitech 检测及显式切换

#### 检测范围

1. 保留输入库绝对路径、SHA256、实际加载路径和必要导出的检查。失败记录确定的机器代码；不能通过换后端绕过载荷完整性和安全边界。
2. 每次启动明确调用 Logitech 的初始化接口，保留 `Send::Error` 实际返回值，区分设备不存在、打开失败、库错误和通用初始化失败。只有真实 Win32 API 失败时立即读取其 `GetLastError`；不把 IbInputSimulator 枚举值当 Win32 错误。
3. 当前 DLL 没有设备句柄查询能力，方案不改冻结第三方库、不伪造“已确认打开 LGS 某端点”。对端点归属、驱动活动及游戏接收效果不可直接确认的部分明确标记未知。已有 Raw Input 状态可作为观察能力，不能反推目标游戏收到辅助输入。
4. 普通启动不发送试探位移。初始化成功显示“Logitech 已初始化，实际输入效果待验证”；真实非零派发返回成功只显示“接口接受”，不升级为“跟踪已生效”。
5. 复用已有受控桌面位移观察方法，提供诊断页“验证当前输入”动作：用户主动触发，在受控诊断窗口前台、Core 暂停、无 Benchmark/配置事务、鼠标按钮释放且观察条件有效时，执行有限的水平/垂直位移观察。沿用现有恢复路径和焦点变化立即中止规则；发生用户移动等无法区分来源的情况给出“结果不确定”。通过仅代表桌面观察证据，游戏内效果由用户实测确认。禁止启动自动测试或在游戏窗口中自动试探。

#### 生命周期及用户交互

Core 的控制服务就绪与鼠标输出可用分开。可信输入库可加载但 Logitech 初始化失败时，Core 可保持管理连接，输入许可关闭，界面显示具体错误。模型、Runtime、硬件互斥、载荷完整性等强制条件失败仍沿用拒绝启动和安全清理机制。

输入状态固定为 `initializing → ready / unavailable`，切换为 `switching → ready / unavailable`。效果状态独立为 `unverified / api_accepted / desktop_observed / not_observed / inconclusive`；不自动产生“游戏已确认”的状态。

检测失败后，GUI通过现有错误呈现显示中文原因、机器代码和真实原生状态，询问“是否切换至 Windows Standard Input”，默认选择“保持当前状态”。拒绝后不发送输入；用户可在诊断页再次检测或重新作出选择。一次失败事件只提示一次，重试产生新操作结果，轮询不重复弹窗。

`set_input_backend` 只接受 `logitech` 或 `windows_standard`，必须带本实例的当前输入状态修订号及操作关联标识。Windows 请求只能来自用户明确确认。实现保留原 DLL 路径/SHA与移动接口，通过显式驱动类型初始化，取消自动遍历候选策略。

为避免初始化阻塞控制服务，命令先返回操作已受理及操作 ID；由已有 Core 主生命周期循环处理至多一个待执行后端操作，不另建后端框架。操作开始先在派发保护边界关闭许可、递增许可修订号并等待已有派发临界区退出，随后释放参数和一般状态锁，再执行 Destroy/Init。此时所有输出和输入验证均被阻断，输入生命周期操作由同一所有者串行处理；同一 DLL 操作和移动接口不得并发，状态查询仍能返回 switching。操作完成后再提交实际后端、初始化原生结果及新修订号。切换失败保持输出关闭，不自行切回另一种后端；控制超时后通过同一操作 ID 查询结果，不盲目重试。

切换成功仍保持原暂停状态，不自动恢复控制。若按键跟踪开启，重新使用前必须先观察释放再重新按下。旧位移、旧许可及旧操作不得被补发。

### 3.3 统一保护、稳定错误代码与日志诊断

扩展现有 `ErrorCode.hpp`，用小型公共错误事件类型和稳定代码目录携带：事件 ID、模块/阶段、代码、原生错误域/值、状态变化、操作/请求关联及结果。中文说明和处理建议由现有 `ErrorPresenter` 固定映射生成；运行事件只接受受限枚举和脱敏字段，不能把任意异常文本透传界面或导出。

现有代码保持稳定；新代码至少覆盖下表：

| 故障类 | 新增或明确化的稳定代码 | 处理 |
|---|---|---|
| 输入库和导出 | 沿用 `CORE_INPUT_LIBRARY_SHA256`，补 `INPUT_LIBRARY_LOAD_FAILED`、`INPUT_EXPORT_MISSING` | 保持强制完整性边界，显示真实加载原因 |
| Logitech 初始化 | `INPUT_DEVICE_NOT_FOUND`、`INPUT_DEVICE_OPEN_FAILED`、`INPUT_BACKEND_INIT_FAILED` | 保留 IbInputSimulator 原生枚举及请求后端，询问用户 |
| 后端切换 | `INPUT_BACKEND_SWITCH_REJECTED`、`INPUT_BACKEND_SWITCH_FAILED` | 记录操作 ID、确认结果，保持输出关闭 |
| 派发 | `INPUT_DISPATCH_FAILED` | 停止当前控制需求，标记输入异常，不自动换后端；由用户重检 |
| 输入验证 | `INPUT_EFFECT_NOT_OBSERVED`、`INPUT_EFFECT_INCONCLUSIVE` | 区分可复现不生效与验证条件不足；未执行验证仅显示待验证 |
| 捕获/许可 | `CAPTURE_WINDOW_UNAVAILABLE`、`CAPTURE_OUTPUT_MISMATCH`、`OUTPUT_CAPTURE_OVERLAP` | 保留既有捕获失配保护；关闭不安全输出 |
| 触发设置/监视 | `HOTKEY_TRIGGER_REQUIRED`、`HOTKEY_CONFLICT`、`INPUT_TRIGGER_MONITOR_UNAVAILABLE` | 拒绝无效事务，或保持按键跟踪的输出关闭 |
| 配置 | `CONFIG_APPLY_REJECTED`、`CONFIG_STATE_MISMATCH` | 回滚未提交变化，不将磁盘保存成功当作 Core 应用成功 |
| 语音 | `VOICE_INITIALIZATION_FAILED`、`VOICE_ZH_CN_UNAVAILABLE`、`VOICE_PLAYBACK_FAILED` | 只影响提示能力，中文显示可用状态，保存用户选择 |

`trigger_not_held`、双轴关闭、零位移、目标暂时不存在、正常暂停、许可修订变化等属于正常输出原因，不冒充驱动失败。最终派发返回类型改为含明确结果的结构，区分成功、正常阻断、配置/代次过期和驱动拒绝；只对最后一类记录 `INPUT_DISPATCH_FAILED`。

同时覆盖现有 Core 启动、自检、连接、暂停/恢复、硬件占用、捕获异常、检测线程异常、配置应用及关键依赖故障。在线程捕获异常处保留真实第一错误、阶段及原生状态；区分正常 shutdown 与故障 shutdown，故障不得以普通退出或通用后续超时覆盖首因。GUI保留现有 `CORE_*`、`CONTROL_*` 等代码兼容。连接超时记录请求阶段、耗时和结果；使用现有生命周期期限，不以扩大超时掩盖线程或通信问题。

日志继续写现有文件和轮转体系。因为 v1 读取器严格检查字段，新增结构化事件采用明确的 `aime.v2.log.v2` 记录格式；保留既有身份、时间、level、module、message、健康标志，在 v2 中增加经过校验的 `event` 对象。普通事件允许 `event=null`。`LogService` 严格支持旧 v1 和新 v2，分别检查字段集合；未知版本仍拒绝。更新 `LogEntry`、`LogModel`、`DiagnosticService` 以传递事件、真实原生域和关联标识，诊断导出采用显式的新结构版本并保留旧记录阅读。

每个故障由发生模块写一次事件，GUI展示和导出引用同一事件 ID；如记录 GUI 本地后续处理，使用独立模块和父事件关联，不重新制造相同首因。删除正常 `get_status/get_tracking_parameters` 的逐请求 Debug 记录；配置/控制变更记录结果，重复故障首次写入，后续按代码、后端、阶段、原生状态聚合计数，最多每 5 秒写摘要，状态变化立即写入。复用现有容量、截断、轮转、脱敏和日志故障处理，不建立第二套日志文件或无界错误队列。

### 3.4 按键跟踪：Core 内独立最终输出许可

#### 输入状态来源

保留原五个边沿动作。`HotkeyBindings` 增加 `trackingTrigger`，校验结果扩为六项，继续复用现有标准化、录制、保留键和主键冲突规则；触发键不加入一次性动作执行数组，而作为独立的长按状态。

推荐组合现有 Core 机制：

- 同一 `RawInputMonitor` 消息窗口增加键盘 usage `0x06`，保留原鼠标 usage `0x02`、输入消息和按钮事件。键盘释放及鼠标按钮释放撤销对应许可，保留快速释放边沿；重复 key-down 不产生新动作。
- 现有 2 ms 热键循环用于初始同步、组合键完整状态和失配校正；最终派发前再次读取主键及所需修饰键的当前高位状态。Raw Input 负责边沿保留，当前状态负责最后校验，两者都在 Core 内，不经过 GUI 网络轮询。
- 键盘状态管理不记录任意键盘文本或全局按键历史，只维护配置触发组合所需状态；支持现有可录制的键盘、Mouse3/4/5和组合键。保持 Mouse1/2、Esc、Win及系统保留组合的原限制。
- 只注册一个 Raw Input 接收窗口，设备变动、消息窗口关闭、监视注册失败或输入状态不可验证时撤销许可。微软文档明确同进程每类 Raw Input 只能注册一个接收窗口，故不另建并行键盘监听窗口。[RegisterRawInputDevices](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-registerrawinputdevices)

`GetAsyncKeyState` 只使用 `0x8000` 高位判定当前按下；低位的历史按下标志不可靠，不作为边沿证据。返回 0 按不满足许可处理，不能臆测为按住。[GetAsyncKeyState](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getasynckeystate) 键盘 Raw Input 的 `RI_KEY_BREAK` 用于识别释放。[RAWKEYBOARD](https://learn.microsoft.com/en-us/windows/win32/api/winuser/ns-winuser-rawkeyboard)

#### 许可和时序

按键跟踪关闭时不新增按键或焦点条件，保持原自动跟踪行为。开启时无有效触发键的设置事务拒绝；Core 启动、模式开启、触发键修改、后端切换及焦点恢复时先进入“等待释放”，避免已有长按直接激活新配置。

状态为 `waiting_release → released → held`。完整组合的新按下且焦点有效进入 held；主键或任何必需修饰键释放、焦点失效、开始录制、暂停、后端不可用或监听异常立即撤销许可。修改触发键时旧键立即无效；新键若已按住，必须释放后重按。目标短暂消失不伪造按键释放；目标重新获取时仍按原目标有效性和新鲜度检查，保持按住可恢复，但不补发历史需求。

`cs2-window` 使用已有捕获窗口/进程身份核对前台。`primary-center` 没有固定目标窗口时，仅在合法触发新按下时绑定当前位于捕获输出的前台窗口/进程，拒绝本应用、预览和录制对话框；该身份变化立即撤销，重新有效后仍需释放重按。不能把切屏后仍按住的键继承到新窗口。录制触发键期间通过现有控制连接关闭触发许可并抑制热键动作，结束、取消和异常退出均释放录制状态；退出后等待真实释放。该许可不改变用户暂停偏好。

最终输出要求同时满足：

```text
原目标、稳定性、捕获、配置、安全保护条件
且 当前配置修订号和 resetToken 有效
且 未暂停、未退出、后端可用、预览捕获安全
且 请求使用当前 output_permission_revision
且（按键跟踪关闭，或已armed且完整触发组合当前按住且焦点有效）
```

在 `RuntimeState::dispatchTrackingMovement` 的现有派发临界区完成最终检查，再按当前 X/Y 开关屏蔽对应分量，然后调用原 `MoveRelative`。沿用现有 `m_trackingParametersMutex` 串行化配置和派发，许可/切换状态提交使用同一保护边界；短快照和一般状态锁不得反向嵌套，修改时明确锁顺序，禁止持锁等待 GUI 或写磁盘。

释放处理先在上述保护边界撤销许可、递增许可修订号，再由控制线程清理本地输出需求。已计算但未派发的位移即使尚未清理，也会因旧许可修订号被拒绝。最终当前键状态检查再覆盖轮询之间的释放。应用能保证观测撤销后不再开始新的派发；已进入底层接口或已交给系统的输入不能物理撤回，这一边界须通过时序测试和实机观察验证，不能宣称绝对零延迟。

#### 控制需求清理与算法隔离

捕获线程和推理/跟踪线程继续运行，正常更新目标、估计、跟踪状态和预览。不能用 `setPaused` 模拟触发释放，因为暂停会停捕获并影响跟踪代次。

控制线程在生成新控制需求以及最终 `step/dispatch` 处识别输出许可。许可关闭期间不积累待发位移；复用 `controller.cancel()` 清零当前需求、两轴残余、制动和速率，丢弃尚未派发的本地计划及许可缓存。不要调用检测管线的全量 reset，不修改 X/Y 开关、比例、算法参数和目标选择。

`PendingCommandPredictor` 是已成功派发的效果历史，不是待执行队列，不会执行第二次移动。只允许真实成功派发进入该历史；对已发命令保留其原有限寿命，避免抹去仍存在的物理作用。许可关闭后不追加记录，不把历史当作新的待发需求。重新按下使用当前有效目标和新许可重新建立控制需求，避免旧 cachedDecision 或 controller.cancel 后的缺省轴状态重新授权输出。恢复前显式应用当前 X/Y tuning。

四种 X/Y 结果固定为：双关零输出；仅 X 仅水平；仅 Y 仅垂直；双开二维。任何比例设置均保留，不以 0/1 比例代替长按许可。

### 3.5 预览位置与捕获保护

保留原 Win32 独立窗口、置顶、非激活、渲染及关闭重开链。正常帧和无帧等待不得执行自动避让定位；无历史位置的首次创建才复用现有默认避让布局。

在窗口对象保存最后正常态物理屏幕坐标矩形及 DPI：用户移动/缩放结束、窗口位置变化及关闭前更新；不把最小化或最大化矩形覆盖为正常位置。同一 Core 会话重开恢复该位置。`WM_DPICHANGED` 采用完整建议矩形，用户拖动期间不叠加自动定位；允许跨屏接缝、负坐标副屏和部分越过屏幕边界。显示器移除或标题栏完全不可达时，才一次性恢复到可操作位置，不按“整窗必须在单一工作区”持续钳位。不增加跨 Core 的预览几何持久化设置。

已发现 Windows 现成的 `WDA_EXCLUDEFROMCAPTURE`，但它也会影响支持该机制的外部录屏；原项目明确保留外录可见契约，因此本方案继续 `WDA_NONE`，不采用全局排除。[SetWindowDisplayAffinity](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-setwindowdisplayaffinity)

取消强制挪窗后，捕获保护改为独立输出条件：预览正常可见矩形与当前实际捕获区域发生重叠时，保持窗口位置和预览显示，关闭鼠标辅助输出并显示“预览与捕获区域重叠，辅助输出已停止”。使用现有物理坐标和避让安全间距计算；不得通过改图像、遮挡像素或重训模型解决。该状态不写用户暂停设置，也不停止普通捕获与跟踪更新。

每次窗口位置、尺寸、可见性、DPI、捕获区域或拓扑变化均刷新该条件；拖动开始立即撤销许可，拖动结束核对安全区域，不能等待下一预览帧才停止输出。离开捕获区域后，仅当原暂停、按键触发及全部安全条件满足才允许新的控制需求；保持位置，不补发旧位移。隐藏或关闭预览清除该阻断。解除重叠、切换捕获窗口或改变有效焦点身份后，使用现有FramePacket捕获时间/序号建立新的安全采样边界，等待该边界之后的有效目标快照，不能复用含预览覆盖内容或旧窗口的cachedDecision。纯触发按下不全量复位跟踪，只使用原新鲜度范围内的当前合法快照。按键跟踪开启时，预览交互导致焦点变化仍遵循释放重按规则。

### 3.6 热键语音提示

已发现 Windows 原生 SAPI 可满足短中文播报，无需引入 Qt TextToSpeech、新运行时或外部音频库。采用一个受控的 Core 语音工作线程，使用 Windows SDK 的 SAPI/COM及已有 CMake 链接方式。按设置启用时初始化中文语音，关闭时清空待播、停止当前语音并释放资源；默认关闭不创建语音线程或语音对象。

在 `HotkeyManager::executeAction` 的实际结果边界生成播报事件。暂停/恢复只有状态确实变化才播“关/开”；CT/T 目标设置成功且实际目标改变才播目标名称；现有自适应切换仅在配置事务成功后按新开关值播“开/关”。不存在目标、Benchmark 锁拒绝、配置冲突、已处于同一状态或纯录制按键均不播报。长按触发的每个控制周期不播报。

语音线程独占 COM 对象，处理确认后的固定短语，待播容量为一个最新事件，使用动作序号和启用代次去重。SAPI采用异步文本方式；后来的操作清除旧待播，关闭设置或 Core 退出时清除全部播放请求。事件自操作确认起超过300ms尚未提交播放时丢弃，不补播；这是软件排队上限，真实出声时延仍须测量。不等待当前语音再处理热键，语音失败不阻塞控制线程。`SPF_ASYNC` 和 `SPF_PURGEBEFORESPEAK` 提供现成异步及清理能力。[SPEAKFLAGS](https://learn.microsoft.com/en-us/previous-versions/windows/desktop/ms717252(v=vs.85)) [ISpVoice::Speak](https://learn.microsoft.com/en-us/previous-versions/windows/desktop/ee125024(v=vs.85))

只枚举可由当前 SAPI 使用的中文 voice，选择与中文语言匹配的现有语音。未安装适用语音、COM 初始化失败、输出设备不可用时，保留用户设置，但“语音可用”状态为 false，中文诊断说明原因；不假装播报、不静默改成英文、不安装组件。本轮未验证本机中文语音的实际可用性；后续实机验收须核对声音、时延及中文目标读音。

### 3.7 配置事务、导入及 Benchmark

新字段进入现有 Settings 默认值、schema和严格类型检查；`MainWindow::changePreference`、`ProfileCoordinator::sendBasic` 明确区分 string/bool/number，沿用 `ControlClient::variantValue` 的 bool 处理。

按键跟踪的启用/触发键原子应用，建议请求固定为：`command=configure_key_tracking`、`enabled`、`binding`、`base_revision`；内部校验六项热键完整集合及新状态，不修改 Tracking 参数包。无主键、冲突、过期修订或 Benchmark 输出条件锁定时整个操作拒绝。已开启状态下清除触发键，GUI将“关闭模式+清除键”作为同一事务，不产生 enabled=true/binding=none 的中间态。

将三个字段加入现有基础偏好读取、默认、回显、草稿、清除/应用顺序、启动应用、状态确认、关闭保存及历史恢复。ProfileCoordinator 修改期间按现有事务保护暂停输出，先撤销触发许可，再提交完整新设置，确认 Core 状态后保存。失败还原受影响基础设置，保持安全暂停/许可撤销；不自动恢复用户已经暂停的状态。

旧 Settings 合同用明确 SHA 白名单逐版转换：保留当前已核实的 `30f7ba7480163880a47dfbfa5a226b0a82b225225af8c6fd6787e80fbb99fb4e` 和代码中已登记的更旧契约，不将“非新 SHA 且含 adaptive 热键”误判为非法。只对合法旧版本补这三个新默认值，未知合同继续拒绝。新设置仍保留现有原子写入、历史、并发校验及数据所有权。

现有 `ConfigurationService::readV1` 拒绝现代 Settings，catalog.latest 也不保证为指定基线，故扩展现有 Import 事务的现代 Settings 只读分支：用户显式指定受控副本，检查来源版本、旧契约、配置 SHA、唯一 Profile 引用及完整参数，经过预览/确认后写入新 release 数据槽。原文件不搬移、不重写；导入失配或应用失败不部分保存。保持原跟踪 Profile 导入/导出的含义，不能将仅导入 Profile 宣称为已导入基础设置和热键。

Benchmark 使用真实生产许可，不自动绕过按键跟踪。采集前将新模式、触发键、当前后端、效果证据和许可状态以白名单运行条件写入现有结果 `legacy_payload.runtime_conditions` 及报告；采集过程复用现有Trace、无输出原因和派发结果，仅补充直接相关的必要采集状态及可选字段，并同步直接消费者的兼容处理。复用现有数据结构、采集流程、metadata载体和报告机制，不重构架构、不新增Benchmark家族、不改变原有样本含义、指标算法或计算公式。对模式、触发键和后端修改沿用参数采集锁的拒绝边界；按下/释放属于真实运行变化，正常记录无输出原因。保留仅检测、实采、配置锁、停止、结果分析、历史与异常恢复功能。

Benchmark验证只补直接相关的必要测试与兼容性回归，优先覆盖新增运行条件/采集状态的类型、序列化、读取、报告回显、原记录兼容，以及受影响的采集锁和输出许可。复用仍然有效的既有指标和采集验证，不为轻量扩展额外增加Benchmark全量测试。仅在出现实际失败、实际跨模块影响，或现有阶段/最终验收要求确实需要时，扩大至相应范围，并记录扩大原因。项目既有验收门禁保持，其要求不转化为每次Benchmark小改都增加一次全量运行。

### 3.8 版本、产物和回退一致性

应用版本统一为 `v2.1.1`，CMake 项目为 `2.1.1`，PE File/Product Version 为 `2.1.1.0`。更新 `AIMe.json`、CMake版本约束、`RuntimeContext.schema.json`、`workspace/tools/RuntimeContext.py:315` 的版本身份检查、主窗版本显示及受影响测试夹具。尤其 `workspace/cmake/PeResources.cmake:15–16` 使用 `PROJECT_VERSION_PATCH`，不能继续生成 2.1.0.0。GUI版本文字使用现有构建版本来源，减少再次散落硬编码。

保持 application_id=AIMe2、Runtime r2、模型/供应商锁和算法身份。重新生成属于新字节的 build_id、组件身份、契约 SHA 和 release_id；不修改旧发行身份，不复用旧release槽。历史 v2.1 金样/Profile fixture和旧版本兼容测试保留原版本含义，不全仓替换历史版本字符串。

已发现现有 `release-candidate` 可直接提供完整未签目录，先复用这一流程。签后 `verify-local` 的 PreviousZip 和 `CandidateRuntimeChecks` 硬编码 v2.0基准，不能直接证明回退到本次指定第一版。最终路线为扩展现有回退验收，增加明确的 `PreviousDirectory` 入口，绑定原58bdf8f目录、release_id、完整文件清单SHA及只读配置来源，拒绝任意未批准身份。保留已有 PreviousZip 的旧工作流兼容，不伪造原未签目录的签名状态，不为满足参数在本轮或未授权阶段压缩旧包。

PreviousDirectory设计保留，T16的实施与验证属于正式签名封装阶段：仅在T19用户完整实机验收通过、并取得当次明确签封授权后执行。未签测试版阶段不提前实施该入口，也不将其适配/验证作为T17或T18的前置条件。正式签封前必须完成T16必要适配与验证，实际签后完整性及真实回退验收仍由T20执行。

回退验收复用现有完整性、数据槽隔离、会话/进程所有权、恢复记录和资源回收机制；实际恢复使用原基线目录与原槽，不迁回新版本数据，不改旧目录。不调试或修复 v2.0 的启动异常。

## 4. 按依赖排序的原子实施任务

每项完成后同步 MISSION_CONTROL 的任务/验证状态和下一步，提交仅包含该项必要源码、配置、测试及正式技术文档；本地 MC、过程日志和构建产物不提交。任务中“测试”是后续验收要求，本轮未执行。

任务编号保留，表按实际执行依赖排序。未签测试版及实机阶段为 `T01–T15 → T17 → T18 → T19`；用户完整实机通过且明确授权签封后，进入 `T16 → T20`。T16当前状态为“设计保留，待签封阶段实施”，不阻塞完整未签测试目录交付。

任务表中文件简称的唯一目录如下；同名头文件与实现文件按对应目录配对，不创建第二个项目根。

| 模块 | 文件实际目录 |
|---|---|
| Core头文件、实现、入口 | `workspace/include/*.hpp`、`workspace/src/*.cpp`；入口为 `workspace/src/main.cpp` |
| 公共运行与日志 | `workspace/common/` |
| GUI窗口与控制器 | `workspace/desktop/app/`；MainWindow、AppController均在此处 |
| GUI服务与配置协调 | `workspace/desktop/services/`；包括ProfileCoordinator、ControlClient、SettingsStore、ConfigurationService、CoreSupervisor、HotkeyCodec、LogService、ErrorPresenter、DiagnosticService |
| GUI控件和模型 | `workspace/desktop/ui/`、`workspace/desktop/models/` |
| 合同、默认配置和Core CMake | `workspace/contracts/`、`workspace/defaults/`、`workspace/cmake/`；设置模板为 `workspace/defaults/settings.template.json` |
| Core及GUI测试 | `workspace/tests/`、`workspace/tests/desktop/`；新KeyTrackingTests.cpp、HotkeyVoiceTests.cpp置于前者 |
| Runtime/Benchmark工具与结果 | `workspace/tools/RuntimeContext.py`、`workspace/benchmark/BenchmarkResult.py`及现有Benchmark metadata生成模块 |
| 项目构建发行CLI | `tools/AIMe.ps1`、`tools/aime.py`及同目录验证工具 |

| ID / 依赖 | 目标及文件、模块 | 行为、接口及兼容范围 | 完成条件、验证和回归 |
|---|---|---|---|
| T01 / 无 | 建立业务对照与实施分支；Git、原包、基线 Settings/Profile、现有构建记录 | 建立 codex/v2.1.1；记录当前未提交成果及原包/配置清单；明确继承测试资产与 Logitech 策略；旧源和旧槽只读 | 基线提交、release身份和真实文件对应；可恢复当前工作区；原目录和配置字节未改。只做身份与文档核对 |
| T02 / T01 | 版本身份贯通；AIMe.json、workspace/CMakeLists.txt、workspace/cmake/PeResources.cmake、workspace/contracts/RuntimeContext.schema.json、workspace/tools/RuntimeContext.py、MainWindow版本显示、相关fixture | 正确生成 v2.1.1/2.1.1.0；保持r2及历史契约；更新新版本合法身份及打包派生名称 | RuntimeContextTests、RuntimeCliContractTests、WorkerRuntimeTests、CoreContextTests、ReleaseMetadataTests、SigningMetadataTests、PeReleaseChecks及Cache隔离验证；Benchmark不得因旧版本硬编码拒绝新包 |
| T03 / T01 | 公共错误和日志格式；common/ErrorCode.hpp、RuntimeLog.hpp/.cpp、desktop/models/LogModel.*、services/LogService.*、ErrorPresenter.*、DiagnosticService.* | 固定事件类型/代码目录；v2结构化记录；严格v1/v2读取；中文映射、真实原生域、事件引用及去重限流 | RuntimeLogTests、LogServiceTests、DiagnosticServiceTests：旧日志兼容、未知字段/版本拒绝、域保真、同事件关联、聚合、敏感信息脱敏、容量和失败恢复 |
| T04 / T03 | 独立输出许可及派发结果；include/RuntimeControl.hpp、src/RuntimeControl.cpp、src/main.cpp | 许可快照/修订号、后端可用及预览安全字段；最终派发与状态提交串行；区分阻断和API失败；原X/Y检查保留 | 以现有dispatch回调做确定性检查：正常/暂停/双轴/过期修订/并发撤销；阻断不误报驱动失败；未开启新功能时原输出路径等价 |
| T05 / T03、T04 | 显式后端及可重试初始化；MouseController.hpp/.cpp、main.cpp、RuntimeControl.hpp/.cpp、MouseControllerTests.cpp、cmake/CoreTests.cmake | 每次初始化Logitech；可信库与驱动失败分层；管理就绪和输入就绪分离；单个异步切换操作及状态查询；无自动回退 | 模拟各Ib初始化错误、库/导出/路径/SHA失败、切换失败、陈旧操作、并发位移拒绝、Destroy/Init生命周期；有效默认Logitech。实际位移仅在受控诊断窗口检查 |
| T06 / T03、T05 | 后端中文交互及输入验证；desktop/app/AppController.*、MainWindow.*、services/ControlClient.*、CoreSupervisor.*、DiagnosticService.*、ui/Pages.* | 显示请求/实际后端、证据状态、错误与操作结果；单次确认Windows；拒绝后保持安全；诊断页复用受控验证动作 | AppController/ControlClient集成、GUI控件测试：拒绝/确认/超时后查询/重试/窗口关闭；无API成功即真实生效的误报；不增加跨启动后端偏好 |
| T07 / T02、T03 | 三项Settings合同及兼容默认；contracts/DesktopSettings.schema.json、defaults/settings.template.json、SettingsStore.hpp/.cpp、ConfigurationService.*、对应测试 | 三项正确类型和默认值；逐旧契约保真补值，保留adaptive；Tracking 133参数/模型合同不改 | SettingsStoreTests、ConfigurationServiceTests：合法v2.1/更旧输入、新默认、错误类型、未知SHA、历史恢复、并发写入；新版本槽隔离 |
| T08 / T04、T07 | Core长按状态来源；HotkeyManager.hpp/.cpp、RawInputMonitor.hpp/.cpp、RuntimeControl.hpp/.cpp、main.cpp、CoreTests.cmake | 六项热键校验、独立hold状态；同Raw Input窗口键盘/鼠标释放；当前键状态与焦点复核；新按下/释放armed语义；原五个动作不变 | WorkerControlTests及小型KeyTrackingTests：组合键、左右修饰键、Mouse3/4/5、键重复、短释放、监听失败、设备变化、启动已按住、无效/冲突设置及线程终止 |
| T09 / T04、T08 | 长按许可接入控制需求；main.cpp的controlWorker、RuntimeControl的configure_key_tracking/dispatch、相关状态和Trace | 独立许可关闭不暂停检测；不积累需求；复用cancel清残余；成功历史保持有限寿命；旧许可计划不能派发；当前XY tuning恢复 | 本方案第5.1矩阵全覆盖；AimRuntimeTests、TrackingConfigTests、WorkerControl集成、CoreInferenceInputsTests及校准回归；默认关闭与基线等价 |
| T10 / T03、T04 | 预览几何修复；Win32PreviewWindow.hpp/.cpp、DebugPreviewRenderer.hpp/.cpp、RuntimeControl与main.cpp hooks、DebugPreviewTests.cpp | 取消循环定位；用户矩形记忆、跨屏/DPI/重开恢复；仅不可达时修正；WDA_NONE；重叠/拖动以许可保护输出，不挪窗 | 正常/无帧连续更新位置不变，四边、接缝、负坐标、最小化、关闭重开、拓扑及DPI确定性检查；真实跨屏和外录另验；与按键许可组合不补发 |
| T11 / T03、T08 | Core语音与动作成功事件；新增include/HotkeyVoice.hpp、src/HotkeyVoice.cpp；HotkeyManager、RuntimeControl、main.cpp和Core链接目标 | 单个受控SAPI线程；默认无资源；确认且改变状态才播；最新事件去重、关闭清理、中文可用状态及HRESULT保真 | 用可注入语音输出/时钟做HotkeyVoiceTests：正确短语、失败/重复不播、快速操作不积压、关闭和并发终止、COM/voice/设备失败；动作原逻辑回归 |
| T12 / T07、T08、T09、T11 | 基础偏好事务贯通；ProfileCoordinator.hpp/.cpp、ControlClient.*、AppController.*、MainWindow.*、HotkeyCodec.* | string/bool/number传递；三新字段清除/应用/确认/回滚；trigger启用与键原子应用；草稿、启动恢复、关闭保存；控制能力检查 | ProfileCoordinatorTests、ControlClientTests、AppControllerIntegrationChecks、SettingsStoreTests：保存前确认、丢回应答、冲突、失败重试、暂停保持、Benchmark锁、重启恢复 |
| T13 / T07、T12 | 指定旧槽受控导入；ConfigurationService.*、SettingsStore.*、ProfileCoordinator.*、导入测试 | 显式选58bdf8f Settings副本及唯一Profile；现代格式读取分支；契约与引用核对；仅写新槽，保留原XY/参数/热键 | 正确旧配置逐值保真；Hash/引用/契约失配拒绝；源槽SHA不变；仅导Profile与完整Settings导入分清；事务中断无半保存 |
| T14 / T06、T10、T12 | 三项新增UI接入；ui/Pages.hpp/.cpp、HotkeyEditor.*、services/HotkeyCodec.*、app/MainWindow.*及GuiShellTests/HotkeyEditorTests | 热键页语音复选框和触发键行；其它功能页按键跟踪复选框；复用现有分区、录制、冲突、保存和回显；无其它设置页 | 默认关闭、禁用/错误/保存回显、Tab顺序、录制取消、滚动和字体缩放；七页原按钮功能回归；不进行视觉评分 |
| T15 / T09、T12 | 运行诊断及Benchmark轻量集成；main.cpp各worker错误出口、RuntimeControl控制结果、CoreSupervisor/AppController、benchmark/BenchmarkResult.py及既有metadata/采集记录生成点 | 正常/故障终止区分；首因保留；采集锁保护新输出条件；现有结构补白名单运行条件和必要采集状态；复用采集及报告流程、保留指标算法；减少轮询刷日志 | 原定运行诊断集成保持；Benchmark只补新增字段/状态的类型、读写、报告和原记录兼容，以及直接受影响的锁/许可检查，不额外全量测试；实际失败、跨模块影响或既定验收要求命中时才扩大并记录原因 |
| T17 / T05–T15 | 跨模块确定性及集成回归；现有Core/desktop/必要工具测试和第5节新增矩阵 | 关闭新功能的基线等价；三功能并发、配置事务、许可边界、退出/失败/取消；解决既有测试入口超时而不删断言；本阶段不依赖或实施T16回退适配 | 受影响定向检查通过，执行项目既定完整软件验收；Benchmark执行第3.7节限定的必要范围，不额外增加全量运行；实际扩大范围记录依据；测试资源正常/异常安全回收 |
| T18 / T17 | 正式代码完整未签测试目录；现有release-candidate/full-release流程及文档 | 新候选ID，冻结真实源码与锁；正式优化/依赖、真实Core/模型/Runtime和资源；普通无参数启动验证；保留原包；不等待PreviousDirectory适配 | payload-ready/R07；绝对路径、Git Commit、身份/完整性清单、实际测试结果及人工待验项齐全；交付目录新旧隔离，无签封 |
| T19 / T18 | 用户完整实机验收；完整实机说明和故障/验收记录 | 用户验证全部业务和第5节实机矩阵；按反馈定向修复后使失效证据重新有效 | 用户明确确认完整通过；所有阻塞问题有关闭依据，软件结果不代替实机结果；期间仍不签名/封装 |
| T16 / T01、T02、T19及用户明确签封授权 | 签封阶段的指定基线回退入口；tools/AIMe.ps1、tools/aime.py、workspace/tests/CandidateRuntimeChecks.py及直接工具fixture | 当前保留设计；完整实机通过并进入授权签封阶段后实施PreviousDirectory，绑定原58bdf8f身份/清单；保留PreviousZip兼容、新旧数据隔离和进程所有权；不操作v2.0故障 | 正式签封前完成必要适配与工具/兼容性验证：正确基准、Hash/身份失配、源/目标越界、并发进程、旧槽保留和拒绝误删；真实签后回退验收归T20；不提前执行、不阻塞T17/T18 |
| T20 / T16、T19及用户明确签封授权 | 现有最终签名发行链及指定基线回退；签名、时间戳、ZIP、完整性与恢复验收 | 确认T16适配与必要验证完成后，对已通过实机的源码/产物按工作流签封；实际字节/前提变化后重新满足失效门禁；原58bdf8f作为批准回退基准 | T16未完成不得开始正式签封；签名/时间戳/清单/ZIP及真实恢复验收通过，保存证据和恢复资源；资源回收与测试通过分别记录；发布状态准确 |

T06 的输入验证为明确用户发起的诊断行为，自动测试默认不移动真实鼠标。T08/T09 只新增许可和状态边界，不能顺带更换算法、修订控制比例或推广未证实的历史修复计划。

## 5. 验证矩阵及证据标准

### 5.1 按键跟踪软件矩阵

测试注入可控键状态、事件、焦点、时间、派发回调及故障，使用同步屏障重现“计算完成后释放、最终派发前修改、驱动调用正在进行”等时序，不只比较界面勾选或计数。记录触发观察时间、许可修订变化、每次派发开始及结果，证明撤销之后无新派发开始。

| 维度/用例 | 期望 | 必须验证的证据 |
|---|---|---|
| 默认模式关闭，触发键none或任意状态 | 自动跟踪行为与58bdf8f等价 | 原输入轨迹和参数计算不变，键状态不成为新条件 |
| 开启但未按住 | 检测、目标/估计/预览正常；鼠标输出为0 | 检测/跟踪序列持续推进，派发回调0次，残余为0 |
| 正常长按 | 在全部安全条件满足时输出，长按不重复执行热键动作 | 许可和当前组合一致，无重复armed或音频事件 |
| 松开主键或任一修饰键 | 立即撤销应用许可，后续新派发为0 | 已计算旧计划被拒绝；控制需求、小数残余、制动归零 |
| 小于2ms的快速释放/再次按下 | 释放边沿不被合并为一直held | Raw Input边沿、许可代次变化、旧计划拒绝，新按下使用新状态 |
| 连续key-down/自动重复 | 一次hold周期 | 不反复启用，不增加无界事件或日志 |
| 启动/启用/配置变更时键已按住 | 等待释放后新按下 | 没有继承旧长按，没有伪造按下 |
| X关Y关 | 即使held也无输出 | 不调用原生移动；不误报派发失败 |
| X开Y关 | held期间仅水平；释放后双向0 | 每次实际dy=0；原比例/校准保持 |
| X关Y开 | held期间仅垂直；释放后双向0 | 每次实际dx=0；原比例/校准保持 |
| X开Y开 | held期间二维输出 | 原二维计算/比例/限幅保持 |
| 四种XY × mode开关 × held/释放 | 全交叉通过 | X/Y应用后、最终调用前的真实分量及许可判断 |
| 修改/清除触发键，冲突和系统保留键 | 原子提交或完整拒绝，旧键失效 | 无半应用；enabled=true/none拒绝；共享主键冲突规则不削弱 |
| 修改XY/比例、历史配置恢复 | 不绕过许可，保持事务语义 | 新修订确认，过期位移拒绝，录制和保存状态一致 |
| 暂停/恢复 | 暂停阻断；恢复需满足原安全条件及新的触发armed规则 | 无残余补发；原暂停状态不被语音/预览/配置保存覆盖 |
| 目标消失后重新获取 | 无目标时0；held且新目标合法时可重新输出 | 旧目标需求不回放，原目标有效性及新鲜度检查执行 |
| 焦点切走、Alt+Tab、UI/预览/录制获焦 | 许可关闭；返回后先释放重按 | 前台身份、许可代次和真实派发一致 |
| 后端切换/初始化失败/派发拒绝 | 输出关闭且原因准确；无自动fallback | API和许可失败区分，原生错误保真，旧操作不恢复输入 |
| 消息窗口/键盘注册失败、设备拔插、Core退出 | 不维持held | 关闭许可，线程/窗口/注册资源终止，无输入泄漏 |
| Benchmark采集锁 | 新配置/后端变更拒绝；物理hold条件保持真实 | 不静默变回自动模式，运行条件元数据正确 |

除1.0比例外，在X/Y四组合中抽取合法非默认比例和不同既有校准设置，验证gate不修改需求比例。双轴关闭、正常未按住等不能被日志包装成故障。

### 5.2 其它软件与集成验证

- 后端：Logitech可用/不可用、库损坏/缺失导出、API返回true但无观察位移、用户拒绝/确认Windows、初始化超时及迟到结果、接口失败、切换期间并发输入、输入上下文不匹配。
- 诊断：第一错误与后续超时关联、Win32/NTSTATUS/HRESULT/IbInputSimulator域区分、旧日志读取、新日志严格校验、源/读取/导出一致、轮询不刷屏、重复故障聚合、脱敏及日志IO失败。
- 预览：无帧与正常帧不移动窗口；单屏边缘、双屏接缝、负坐标、100/150/200% DPI、正常/最小化关闭重开、显示器移除、捕获区域变化、重叠安全阻断、外部录屏可见。
- 语音：默认无播放、开启后成功动作短语、无变化/失败不播、快速切换不排队补播、播放中关闭立即清理、中文voice缺失、设备失败、Core退出。实际声音清晰度和及时性留给实机。
- 配置：旧Settings保真、新bool与string类型、触发组合冲突、保存前Core确认、写入失败/应答丢失/事务取消、Profile和基础配置的不同导入范围、旧槽不写、新槽身份隔离。
- Benchmark（定向）：仅新增运行条件及必要采集状态的类型、序列化、原记录兼容、直接消费者和报告回显，以及实际受影响的采集锁/输出许可；复用有效既有采集与指标证据，不额外增加全量测试。实际失败、跨模块影响或现有验收要求确需时，记录原因后扩大至对应范围。
- 原业务：检测/跟踪/校准/133参数、X/Y、自适应、全部原热键、预览标注、追踪录制、Benchmark采集/锁/结果/历史、实例保护、默认启动暂停和关闭受管Core、后台/退出/异常恢复。

各原子任务先执行直接受影响检查；涉及共享状态、并发、持久化合同、日志或发行链时，扩大至对应上下游。上述原业务条目是覆盖范围，不要求每次轻量改动重复运行所有条目；Benchmark的新增验证依第3.7节执行，只有实际失败、实际跨模块影响或既定验收要求确实需要才扩大。软件最终验收遵循现有完整流程，不能以最少单元断言替代集成和普通Release启动。

### 5.3 用户实机验收

先使用原58bdf8f目录与其原槽取得对照，再使用新v2.1.1目录与受控导入的新槽。用户依次验证：

1. Logitech默认状态、检测错误及明确切换结果，真实游戏鼠标跟踪；默认关闭新功能时原业务一致。
2. 七页全部原按钮、配置应用/保存/重启恢复/导入导出、自适应和校准。
3. 原全部热键、触发键录制/修改/冲突；语音开关、暂停/恢复及CT/T目标中文读音、快速切换和关闭即时停止。
4. 按键未按、长按、快速释放、重新按下；四种X/Y组合；合法非默认比例；目标消失重获、暂停恢复、修改触发键和Alt+Tab。
5. 预览四边拖动、跨屏往返、混合DPI、关闭重开、捕获区域重叠与离开后的安全恢复、外部录屏。
6. Benchmark真实采集、长按条件、参数锁、停止/结果/历史、故障中断和恢复。
7. Core启动/连接/退出、输入错误、超时、重试、异常恢复及长时间稳定性；核对诊断页与日志能说明实际事件。

实机记录绑定Git Commit、release_id/build_id、Core/GUI实际文件Hash、模型/Runtime、配置SHA、环境及测试结果。桌面观察、模拟回调和软件测试均不能替代这份用户确认。发现问题后只修复对应范围，并重跑因修改失效的验证；影响签封候选字节时重新生成正确身份和必要证据。

## 6. 完整未签测试版与后续发行门禁

### 6.1 未签测试目录

后续所有业务使用最终Release一致的真实代码、编译优化、模型、Runtime和锁定依赖；测试hook、FakeDetector、模拟输入、控制冒烟等仅用于对应测试目标，不可进入交付普通入口。

完成T17后使用现有流程，候选ID明确含版本、日期及实施提交短Hash，禁止覆盖已有目录。T18不依赖T16，PreviousDirectory回退工具的实施/验证延后，不阻塞本阶段完整未签测试版交付：

```powershell
& D:\AIMe2.0\tools\AIMe.ps1 -Action release-candidate -CandidateId "hardware-test-v2.1.1-YYYYMMDD-COMMIT"
```

示意参数在执行时必须替换为当时真实日期和Git Commit，不可按占位字面运行。现有工具冻结输入到 `build/release-inputs/<候选ID>`，以 `full-release` 构建到 `build/full-release/<候选ID>`，生成：

```text
D:\AIMe2.0\build\staging\<候选ID>\AIMe-v2.1.1-win-x64
```

候选状态止于 `payload-ready/R07`。目录包含真实 AIMe.exe、core/AIMeCore.exe、模型、Runtime、输入库、Qt/CRT和资源、contracts/defaults/licenses、真实Benchmark及其Runtime、release.json和必要使用说明。完成编译、既定自动化/集成/载荷校验，以及普通无参数启动、控制连接、默认暂停和退出清理验证。

交付说明写入该完整目录及项目实机说明，列出新目录绝对路径、Git Commit、源冻结/组件/版本身份、五项改动、实际测试命令/结果和未完成人工项；输入效果证据不能越级。新版本数据根随新release_id隔离，旧包及旧用户槽完整保留。

此阶段不执行 `internal-zip`、签名、时间戳或ZIP封装。正式交付、冻结输入、验证/完整性证据和回退基准保留；结束的临时测试窗口、监听、语音对象、线程、模拟上下文和可重建资源按已有生命周期机制安全回收，失败/取消同样执行恢复并记录。

### 6.2 实机确认后的签封

必须同时取得T19用户完整实机通过确认与当次明确签封授权，才进入正式签名封装阶段。该阶段先实施T16的PreviousDirectory回退适配并完成必要工具和兼容性验证；T16通过后，T20才执行现有链：`sign-candidate → signed-zip → verify-local → finalize-local`。`verify-local` 使用T16的批准基线目录入口，`finalize-local` 使用绑定实际候选的验收记录。保留SHA256签名、RFC3161时间戳、签后载荷、ZIP/完整性、独立验收、真实版本回退及系统恢复门禁。

签封前核对所签源码/业务字节与用户实测候选一致；T16只适配发行工具，不主动修改已实机候选的产品载荷或发行身份。如果工具改动实际影响载荷、版本身份或验收前提，按既有规则补充必要验证，不沿用失效确认。签名造成的允许字节变化按现有签名清单约束验证。业务源码、模型、Runtime、配置默认或保护机制变化必须重新满足相应实机/软件前提，不沿用旧字节的确认。最终产物及SHA、封存和回退证据由现有工作流生成于 `dist/local/<候选ID>`。

### 6.3 文档和恢复状态

实施过程中同步 `MISSION_CONTROL.md`、本方案任务状态、`CHANGELOG.md`、相关v2.1.1实机说明，以及现有故障记录中直接相关的已证实状态。旧调查和未证实原因保留，历史版本成功/失败分开。记录每次实际修改、对应验证、未验证项、当前分支/提交、真实候选路径和下一原子任务。

最终状态分开表示“方案完成”“软件验证完成”“完整未签测试版已交付”“用户实机通过”“签封及回退验收完成”。本方案定稿仅达到第一个状态，不能提前关闭完整业务验收或宣布任何新增功能已实现。

## 7. 实施状态（2026/10/14）

T01–T15 及 T12 配置修订/完整事务补核已完成并单目的提交；T17 既定完整软件验收 58 项均已取得有效通过结果。运行诊断与 Benchmark 条件集成提交为 `b6674cc`，最终软件兼容修复提交为 `dedbd695`。完整验收与必要修复后定向复查证据保存在 `build/verification/v2.1.1`；唯一曾受系统修饰键状态阻断的 Unicode 输入项已于 08:20 自然释放后补验通过，原保护及断言保留。

T18 已交付正式优化、完整真实载荷的未签名实机测试目录，候选ID为 `hardware-test-v2.1.1-20261014-876caac`，源码 `876caacd895bfca58936417b94dda504e7fdf8c8`，release_id为 `v2.1.1-b9f379937bae6be9b`。普通无参数启动、配置后保持默认暂停、认证控制及受管退出已通过；3617文件清单与冻结5897输入核验通过，状态payload-ready/R07。准确目录、组件身份、结果和人工事项见 `docs/v2.1.1/实机测试交付说明.md`。启动隐式恢复问题已按实际验收修复，完整受影响Profile/GUI复查通过。T19 用户完整实机验收尚未进行，T16/T20 依原授权门禁执行。原 `58bdf8f` 测试目录与旧槽继续保留。
