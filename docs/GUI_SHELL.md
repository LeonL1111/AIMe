# Qt 桌面容器

跟踪参数页：选中参数后点击筛选栏“详情 F1”，或在表格中按 F1，查看同一只读详情快照；包含精确值、单位、约束、状态与来源，不改变草稿。筛选无匹配项时入口禁用。运行和测试目标使用中文名称，协议及旧测试草稿值保留原值。

热键页保留原四动作及按键格式，每行支持手动输入、录制和清除。明确按下“录制”后接收组合，Escape或失焦恢复原草稿；同主键冲突提示并阻止提交。刷新保留草稿。“应用并保存热键”等待Core和Settings确认，拒绝/保存失败保留草稿并显示状态；“取消热键草稿”恢复最近确认值。Core全局热键保持原检测行为。

实时预览页提供 Core 原总开关及八项叠加选项、打开/关闭动作、原生窗口生命周期、错误、FPS和发布/覆盖/克隆计数。控件以新鲜且认证的 Core 状态为准；Pending保留确认值，未知字段、过期或失联显示三态和原因。参数编辑、tracking/Benchmark保护期间仍可调整预览。画面继续使用原Core Win32/OpenCV窗口；窗口用户关闭由状态轮询回显，Qt只承担控制和状态呈现。

构建 dev 桌面/Core 和 AppControllerHarness 后，执行 `shared/runtime/r2/python/python.exe -I -B -X utf8 workspace/tests/desktop/AppControllerIntegrationChecks.py --preview-only`，验证真实 Qt→Core 18 次布尔请求、640×640 Win32窗口、实际DPI、窗口用户关闭回显、重开与Qt按钮关闭预览，以及自有 Core 正常退出。该模式保持 Core 暂停，证据写入 `build/verification/A21/preview-integration.json`。

实时预览页将打开/关闭原生窗口及确认状态置于页首，启用开关与八项显示选项分组。发布/覆盖/克隆计数、捕获详情及数据来源通过“捕获与帧详情”按需展开；预览错误、明确过期和新鲜状态中的捕获失效/回退原因始终在主操作附近可见，捕获恢复后清除警告。详情支持 Space 切换，不发送 Core 命令。

ProfileCoordinatorTests 分别覆盖 tracking trace 和 Benchmark 参数保护期间的预览矩阵，Core拒绝/丢失回执、缺失/错误字段、过期、点击瞬间门禁和关闭流程。AIMeDesktopTests 验证9项辅助技术信息、最小窗口页首主操作和键盘详情展开，并将预览页顶部/操作区渲染截图写入构建测试目录。原 DebugPreviewTests 继续验证渲染、分辨率适配、窗口资源、WM_DPICHANGED、捕获区域避让和用户关闭/重开行为。

跟踪参数页按当前清单提供133参数/11模块、搜索、列排序、本地草稿、取消和复制。只读/派生值可选择和复制；当前值经认证通道读取完整Core快照。默认文本和非默认17位精度沿用原参数规范，失败输入、dirty及基线/当前版本冲突显式显示。无快照为“—”，断线保留标为历史的快照；刷新不改写草稿或活动编辑器。

参数页或其它功能页可见时每2秒读取，trace保护时10秒，离开这两页或最小化时暂停参数轮询。普通状态遥测保持原节奏。草稿保存在窗口会话中，“应用并保存”需要已认证、新鲜且版本一致的Core，等待完整确认和保存。“导入跟踪配置”及“恢复跟踪默认”可离线形成完整草稿，已有草稿、活动编辑或测试保护时先处理当前状态；明确完整草稿即使有0项字段差异，也需应用或取消，首次连接不会覆盖。API见 [ParameterEditModel](../workspace/desktop/models/doc/ParameterEditModel.md)、[ParameterTableModel](../workspace/desktop/models/doc/ParameterTableModel.md) 和 [ParameterValueDelegate](../workspace/desktop/ui/doc/ParameterValueDelegate.md)。

跟踪配置操作路径：

1. 跟踪参数 → 导入跟踪配置 → 选择完整Profile JSON或安全分析ZIP → 校验后核对“当前运行值 / 本地草稿”及版本冲突 → 明确应用并保存。选择对话框取消不发起工作；文件读取中的“取消导入”等待worker实际结束，保留原文件和已有草稿。已批准的旧来源先校验原身份，转换为当前完整草稿；当前来源不按缺项猜测。
2. 跟踪参数 → 导出已保存 → 明确选择新文件 → 完成后显示最后成功保存配置的导出结果，文档SHA256可在提示中查看。导出绑定已提交Settings的完整不可变Profile；草稿、仅已应用但未保存的运行值不代替该身份。无已保存配置禁用；不同的现有文件、活动数据槽和保护根均不覆盖。只读导出无需可写Core，并保持原保存失败状态。
3. 跟踪参数 → 恢复跟踪默认 → 核对完整草稿 → 明确应用并保存。仅载入当前清单的跟踪参数默认值，不改变基础设置、热键或性能测试草稿。取消草稿后恢复当前基线；基础设置的独立提交需先处理跟踪草稿，关闭窗口的明确联合保存仍可确认全部草稿。

配置操作使用既有Qt按钮、文件对话框和状态/错误呈现；窄布局将跟踪文件操作排列为纵向，保留键盘和滚动可达性。

其它功能 → 水平 / 垂直辅助提供各轴独立开关，默认均开启。点击或按 Space 后复用单项配置事务，先刷新完整参数，再进行版本校验、Core确认和保存；等待期间显示最近确认值，不把点击值当作运行结果。另一轴及其它参数保持完整快照原值。草稿、活动编辑、测试保护或失效连接会禁用快捷开关，断连显示未知三态；已应用但保存失败时保留确认运行值，并提供共用重试保存。双轴关闭不停止检测，两轴仍共用原带宽、阻尼、校准与二维安全保护。

每轴跟踪需求比例输入范围为0.5～1.5、默认1.0，保留当前原生双精度值。输入仅是本地候选，“应用本轴比例”经同一单项事务确认并保存；“恢复当前比例”只取消本轴输入，不取消高级参数草稿或另一轴候选。比例作用于校准后的需求，不替代全局跟踪强度、校准、带宽或阻尼。关闭窗口遇到未应用输入时，明确选择保存、放弃或取消；双轴输入可联合保存到完整Profile，非法输入或与高级表同字段草稿冲突会禁用关闭保存。

`--control-smoke` 等待身份、状态与完整参数快照，并把参数对象/精确revision/canonical SHA纳入只读报告；报告不包含认证凭据。实际集成检查使用原Python Profile oracle复核同一参数快照，不发送参数修改或resume。

`workspace/desktop/app` 提供入口和 MainWindow，`ui/Pages` 组织七个页面，`ui/Theme` 使用 Fusion、QPalette 和嵌入的 QSS。源码和测试由 `desktop/CMakeLists.txt` 接入 workspace 的同一构建图。

页面依次为运行与状态、实时预览、跟踪诊断、Benchmark、热键与日志。初始状态为 Disconnected，Core 状态未知，设置尚未加载；已有同一实例的 ready Core 时，正常面板自动校验并只读附着。连接、Core运行和保存状态分别显示，概要与原八组详情来自真实遥测。写操作按后续任务接入，当前仍禁用并保留说明。

Ctrl+1 至 Ctrl+7 切换七个页面，也可在左侧页面导航使用方向键；辅助技术的选中项与当前页面保持同步。页面支持滚动；初始窗口以1120×860逻辑像素为基准，含窗口边框裁定在当前工作区。宽度小于950时概要卡片改为两列，高度小于600时改为紧凑文字；紧凑尺寸下暂停/停止入口保持可见。

通过显式上下文启动构建目录的 `bin/desktop/AIMe.exe`，仅加载邻接 Qt/CRT/Windows 插件，不启动 Core、Python 或 Tk。Qt 运行依赖的准备方式见 [BUILD.md](BUILD.md)。窗口关闭后退出当前 GUI；这一阶段没有启动后台工作者，也不读取真实用户设置。

主题使用 Qt 原生对比度偏好通知，在系统模式恢复原生样式、调色板和字体；普通深色模式沿用设计第8节的 tokens，系统 Segoe UI 与中文回退。字体重新应用保持稳定，错误采用正文尺寸，等待/草稿/确认状态同时保留图形、文字及原因。顶部概要可滚动，主要运行操作保留独立布局；参数和报告表格以方向键浏览、F2 编辑、Tab 离开。布局和验证方法见 [UI 验收](UI_ACCEPTANCE.md)。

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

只读通信检查使用 `--control-smoke`。上下文必须指向已有 ready Core 的同一 instance，客户端异步发送 `get_identity` 和 `get_status`，核对模式/namespace、实际 Core 组件、契约及真实进程身份。开发模式允许 GUI 独立更新后连接保留的 Core；候选和发行要求冻结身份一致。该检查不发送恢复运行或其他业务写命令，关闭 GUI 只释放非自有 Core 的观察句柄。

检查结果默认写入本上下文 logs 目录的 control-smoke-<instance_id>.json；`--control-smoke-output <file>` 可指定同一 logs 目录内的其他文件。成功返回0，身份/通信失败返回2，结果文件写入失败返回3，启动/context/选项错误返回1。总检查截止6秒；身份握手默认2秒、状态交互350毫秒，响应上限1MiB。结果保留整数精度，凭据不进入结果或诊断。服务 API 见 [ControlClient](../workspace/desktop/services/doc/ControlClient.md)，正常面板的状态映射由 A13 接入。

已有 dev 桌面/Core 构建且 v2 硬件 Core 空闲时，可从项目根执行实际集成检查：

```powershell
& shared/runtime/r2/python/python.exe -I -B -X utf8 workspace/tests/desktop/ControlClientIntegrationChecks.py
```

该检查创建独立开发 channel，复用工具准备缓存，启动自有且初始暂停的真实 Core；验证当前 Qt GUI 的身份/状态读取、错误凭据拒绝、恢复和选项校验，最后认证 shutdown 关闭自有 Core。真实 GPU/输入初始化是该检查的环境要求；业务查询只读，测试不会发送 resume。每次运行的实例和日志留在该 channel 的开发数据目录，汇总证据位于 `build/verification/A12-<channel>-integration.json`；不同验证轮次应使用独立 channel，以同时保留原报告和绑定的运行字节。

正常面板可见时每秒读取状态，最小化时5秒，Core报告trace保护时10秒；同类读取合并。来源和更新时间随指标显示，超过三轮轮询预算的数据标为上次/已过期，Core运行状态改为未知。零有效样本的流水线P95、推理容量和抖动显示不可用；未锁定目标时不把目标年龄当有效测量。缺失值不填零，未来枚举原值可见，计数保留uint64精度。遥测刷新保留编辑内容、选择、焦点和保存状态。API见 [RuntimeStateModel](../workspace/desktop/models/doc/RuntimeStateModel.md) 与 [MainWindow](../workspace/desktop/app/doc/MainWindow.md)。

参数页的“应用并保存”先准备不可变 Profile，再等待原 Core CAS 与完整快照确认，随后原子保存 Settings。`AppliedUnsaved` 显示应用成功但保存失败，可单独重试保存；“恢复已保存配置”使用当前 revision 发出新 CAS。运行页基础设置同样在 Core 确认后保存。新启动实例在完整配置、磁盘提交及再次运行确认后自动继续；编辑或恢复冲突时保持暂停，附着现有 Core 保留其状态。关闭时等待当前配置事务，再按自有/附着归属处理进程。

有已构建 dev 桌面/Core 和 ProfileStartupHarness 时，可执行原生配置集成检查：

```powershell
& shared/runtime/r2/python/python.exe -I -B -X utf8 workspace/tests/desktop/ProfileCoordinatorIntegrationChecks.py
```

该检查在独立开发 channel 验证两次启动恢复和第二认证客户端的旧 revision 竞争。配置确认后短暂 resume 并立即 pause，最后认证停止精确自有 Core；不会模拟鼠标或键盘输入。`--observe-ui` 在第二轮已确认暂停时留出截图窗口。诊断模式 `--smoke-test`、`--control-smoke` 保持不自动配置/恢复运行。

“导入旧版基础配置”由用户选择旧 `settings.json`。原生服务校验已知 PanelSettings 字段和原 Profile SHA，只在旧绝对路径不可用时尝试所选文件邻接的同名 Profile；旧文件保持只读。参数及基础编辑器需先完成或取消草稿。该操作随后走完整 Core 确认和当前槽保存流程，与只形成跟踪草稿的“导入跟踪配置”分开。“恢复已保存配置”仍明确应用已保存的完整配置。

跟踪参数“应用并保存”在按钮刷新和点击瞬间均核对当前实例的新鲜状态及启动/关闭意图；过期时拒绝发起事务，保留完整草稿、运行修订及已保存配置，并显示等待原因。恢复新鲜状态后才可进入原完整确认与保存事务。

兼容 dev Build 复用稳定数据域中的原 Settings 字节；已声明的契约迁移使用 DataMigration 和严格源/目标校验，未知契约保持暂停。正式发行的 catalog 只索引已提交配置，新 release 槽校验后复制 Settings/Profile；旧槽独立用于回退，Cache 与活动实例/会话不继承。继承失败进入恢复状态，不自动应用默认值或继续；无Core时可明确“启动”受管暂停实例，再在跟踪参数页选择“明确采用默认配置”，仅暂停且已认证、无编辑或测试保护时可选。选择后确认并保存完整跟踪及基础默认设置，Core仍暂停；准备、确认及写盘失败重试均校验暂停条件，原继承原因保留。损坏的当前槽不可通过该动作覆盖。索引写失败提示与 Settings 保存状态独立。

“诊断”页读取 Core 与 GUI 各自落盘的日志，以及当前已校验 Worker 会话的独立 `process.log`，每 200 ms 有界更新，显示最近 1000 条。默认显示信息及以上，调试日志需明确选择；全部/GUI/Core/Worker来源、最低级别和模块名称过滤共同作用于当前视图，不启动新的文件读取。“跟随最新”控制滚动，“暂停显示”暂停读取，各进程继续写盘；“复制所选”与主动导出只使用筛选结果中所选记录。轮转或长时间暂停后可能跳过历史。“技术详情”按需展开轮转、读取错误、界面淘汰及生产者丢弃/IO 错误计数；连接状态未知时，Core 日志健康状态明确显示未知。普通视图保留等待、暂停或更新摘要，发生读取/生产者诊断记录时明确提示展开查看。

当前实例 UUID、数据位置和应用/Runtime/发行/构建/数据域身份集中在同一“技术详情”内，默认收起；底栏保留应用版本与诊断导出入口，运行页连接概要不重复 UUID。详情保持原始文本、鼠标与键盘选择及辅助描述，窄窗可滚动查看；展开不依赖 Core，不改变日志读取、身份校验或导出脱敏。

跟踪参数表中的实数以六位有效数字简洁显示，原精确值仍在工具提示及辅助说明中。F2 编辑与 Ctrl+C/“复制精确值或选中文字”保留 canonical 精度；整数不经浮点转换，开关复制为配置原文本，非法草稿复制原输入。复制沿当前筛选和排序后的选中单元格顺序生成制表符/换行文本，不改变草稿或运行值。

性能测试页分为“测试”和“报告”二级视图，可在标签栏用方向键切换。“开始测试”“停止测试”“保存配置草稿”位于测试视图固定操作栏，宽度不足时重排；会话、进度与配置在内部滚动，浏览和切换不丢失草稿。配置字段按当前字体限宽，低高度收起重复页标题保留侧栏页面标识。查看当前报告及会话报告就绪会打开报告视图，报告内容独立滚动；原会话归属、保存、租约和停止权限保持。

报告尚未打开时仅呈现用途和打开入口，不预先展示空指标、未确认版本及原始数据面板。读取时显示取消与进度；首次失败仍为空态，已经打开的报告读取失败则保留上次结果及来源并明确提示。成功读取后再展示版本、指标、来源与原判定及原始内容。

打开报告后默认先看“概要”：来源构建域、指标记录、原判定与原受测 Profile 的 X/Y 开关及需求比例。包内 Profile 先通过原身份校验，再供只读展示；历史 Profile 未记录独立轴参数时明确标注，不从转换后的默认值推断原策略。完整指标、版本定义、来源、原 Profile 与原始数据分别在详情标签中。可读取不等于可直接比较，不重分析或改写原判定。

活动性能测试的保护提示区分会话归属：面板受管测试退出时需选择结束测试或明确后台继续；面板没有停止权限的测试保持原会话管理。租约确认与等待状态分别呈现，不将关闭窗口描述为自动选择后台运行，停止权限和原关闭流程保持。

运行页主操作与次操作按当前字体和视口宽度重排为完整行、两列或单列；所有原按钮及控制权限保持。目标、游戏灵敏度和跟踪强度采用按字体度量的受限字段宽度，宽窗不拉伸整行，窄窗继续采用原生表单换行与页面滚动。

运行页将捕获无效/回退及 Core 错误保留在操作附近，并提示核对目标窗口、捕获输出或查看诊断。提示仅依据新鲜且类型有效的遥测；未返回有效捕获状态明确显示待确认，过期或断连不沿用旧告警。后端、采集原始原因、性能、GPU、跟踪及错误原文默认收起，可按 Space 或点击“运行环境与状态详情”展开，保留当前/历史来源，不把 Core 运行状态当作辅助输出许可。

选中参数后按 F1，或通过右键菜单选择“查看参数详情”，查看可选择/复制的完整说明、约束、精确当前值/草稿/默认值及状态。详情为打开时快照，保留运行来源或历史提示；修改、刷新或切换参数后重新打开即可更新。窗口只读，可用 Tab 和 Esc/关闭操作，无 Core 时仍能查看定义及未知值，每张表仅保留一个详情窗口。

跟踪参数页的“应用并保存”“重试保存”“恢复已保存配置”“取消草稿”位于固定操作栏，宽度不足时重排为两列。浏览参数表或向下滚动配置文件操作时，主操作保持可见；参数表独立浏览全部有效行，其余内容在页内滚动。低高度或放大字号下收起重复页标题与副标题，并压缩边距，保留侧栏页面标识及正文滚动空间。按钮沿用原协调器的新鲜状态、事务、保存和草稿门禁，不通过固定布局扩大操作权限。

GUI/Core 生产者默认 8192 项异步队列、10 MiB×5 文件（含活动文件），关键错误同步写入并保留健康摘要。Worker 沿用原有独立同步轮转日志（10 MiB×5 文件），读取器保留原本地时间与来源并再次脱敏；它不扫描其它会话日志。GUI 与 Core 的 stdout 管道不存在持续排空依赖。Core 首次认证后开始读取其独立日志，开发模式采用该 Core 实际 Build 身份。API 见 [RuntimeLog](../workspace/common/doc/RuntimeLog.md)、[LogService](../workspace/desktop/services/doc/LogService.md) 和 [LogModel](../workspace/desktop/models/doc/LogModel.md)。

出现错误后，诊断页提供本窗口最近 64 个错误的浏览入口。默认跟随最新；明确选择旧错误时保持选择，最旧记录淘汰后选中仍保留的记录。“复制错误代码”只复制当前选中的代码；“错误详情”按需展开原阶段、原因、下一步和实例/请求/事件标识，支持键盘选择文本。最新错误摘要仍保留阶段、代码、原因和下一步，关键启动或连接错误仍在公共动作附近提示。浏览、复制和展开不依赖 Core，也不改变错误导出或运行状态。

真实窗口关闭后 Core 持续写入验证复用控制器集成工具：

```powershell
& shared/runtime/r2/python/python.exe -I -B -X utf8 workspace/tests/desktop/AppControllerIntegrationChecks.py --logs-only
```

该检查创建独立 channel，关闭附着窗口后发送六次只读状态请求，检查同一 Core 身份仍存活、独立日志增长及实际 GUI 生产者日志存在，并扫描活动凭据。最后认证停止精确测试 Core。该场景保持暂停，不发送 resume；后台 Benchmark 的归属与生命周期由其工作流处理。

Benchmark页可独立“打开报告”，接受版本化/历史ZIP、JSON、CSV和Markdown。文件线程校验路径、大小、Hash、版本、定义与来源，支持取消并保留上次成功内容；界面用只读metric_id表格筛选，展示原数值、单位、数据状态、样本数和定义说明。缺值显示“—”，历史0与-1保留；来源/原判定和原始数据分列，定义未确认与未知主版本明确显示。CSV/Markdown仅显示有界历史内容预览，不解析Markdown重建指标。当前Core未连接也能查看历史报告。API见[BenchmarkResultsView](../workspace/desktop/ui/doc/BenchmarkResultsView.md)和[BenchmarkMetricModel](../workspace/desktop/models/doc/BenchmarkMetricModel.md)。

Benchmark 配置草稿保持原十字段，可独立保存；启动需要已保存 Profile、已确认运行状态、倍率 1.000 和 Trace 空闲。启动前核对 Core 五条采集流、四族定义/版本以及 producer/Qt reader 能力，冻结 dev 小型源码后使用私有 Python worker。暖机、采集、收尾和失败由权威会话驱动；活动期间保护运行、Profile、基础设置和热键，停止请求由 worker 完成收尾和解锁。

活动测试期间退出会明确提供结束测试并退出、后台继续或取消。结束并退出等待测试收尾和结果写入，再停止此面板管理的 Core；只有明确选择后台继续，关闭 GUI 后活动测试和 Core 才继续运行。重开检查 namespace、实例、producer、PID/创建时间和路径，只恢复同身份会话。外部会话保持只读，外部 Core 不由面板停止。完成后读取实际 run 目录的 analysis_package.zip，可查看报告或打开目录。草稿保存失败保留编辑并取消本次关闭，等待显式重试。API 见 [BenchmarkCoordinator](../workspace/desktop/services/doc/BenchmarkCoordinator.md) 与 [BenchmarkPage](../workspace/desktop/ui/doc/BenchmarkPage.md)。

真实流程验证命令：`shared/runtime/r2/python/python.exe -I -B -X utf8 workspace/tests/desktop/BenchmarkWorkflowIntegrationChecks.py`。工具在独立 dev channel 中验证正常/停止、关闭重开、原 79 指标与四族/source、租约释放及 Settings SHA 保持；使用自有 Core 并在结束后认证停止。该受控场景不代表实际游戏性能结论。

错误由 ErrorPresenter 统一显示实际操作阶段、稳定代码、原生状态、原因和下一动作。启动、协议请求、Profile 确认/保存、Benchmark/报告与日志读取失败进入最近 64 条有界记录；协议错误保留请求 UUID，会话错误保留 operation ID。Core 失败状态保留完整机器码或当前初始化阶段的固定回退码，供应商异常正文留在脱敏日志中。

底栏“诊断”导出版本、组件/依赖 SHA 和错误，默认日志集合为空。“诊断”页面的“导出诊断与所选日志”只包含主动选中的当前记录。异步服务写入当前数据目录 `diagnostics/<event_uuid>/diagnostic.json`，再次移除活动凭据、个人绝对路径和私钥；写入/提交/readback 失败明确反馈。无自动上传、截图、内存 dump 或第三方软件文件采集。API 见 [ErrorPresenter](../workspace/desktop/services/doc/ErrorPresenter.md) 和 [DiagnosticService](../workspace/desktop/services/doc/DiagnosticService.md)。

七页共享布局按实际字体度量调整顶部状态行；正常内容高度完整呈现，长错误仍保留有界滚动。低视口收起重复页标题及副标题，侧栏保留页面名称，操作和错误入口保持原有状态来源及权限。运行页根据新鲜的 Core 暂停状态突出继续或暂停，未确认时突出连接；视觉角色不改变按钮启用条件。分组采用标题和间距，输入、焦点与状态仍保留明确边界。预览叠加项根据可用宽度采用两列或单列，热键输入宽度随字体计算；文本值、参数精度和读屏信息不受布局限宽影响。

窄窗参数表优先同屏比较名称、当前运行值与本地草稿，其余列保留横向滚动及精确详情；宽窗的用户列宽在同一布局档位内保留。Core 实例标识可通过状态提示及参数详情复制查看。运行维护与退出单独标注，热键录制/清除及参数入口保持内容宽度。热键“未设置”在协议和持久化中仍规范化为 `none`；采集卡片“主屏中心”的原始模式标识保留在状态详情中。

普通已确认状态合并到全局状态行，操作失败、未确认、等待和错误仍独立可见；页头高度按实际可用宽度与字体换行计算。运行指标缺少数据时使用正文层级，来源和更新时间集中在指标下方，完整值及来源可通过提示和读屏说明获取。窄窗跟踪参数优先保留至少四行数据，“配置文件与维护”可用键盘展开导入、导出、默认恢复和刷新；操作结果及编辑错误始终在工作区呈现，宽窗直接展示这些工具。
