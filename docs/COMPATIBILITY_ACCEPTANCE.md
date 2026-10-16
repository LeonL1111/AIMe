# AIMe v2.0 功能与核心兼容回归

A34 使用 A01 冻结的 v1.23 契约、参数、黄金向量和原始源码作为兼容依据。当前设计的第 6.4 节和基线 `FEATURE_MATRIX.md` 中的 F01–F24 是验收索引。门禁复用 CTest、Qt 原生测试、真实 Core/worker 集成和候选加载检查。

在项目根目录执行：

```powershell
& .\shared\runtime\r2\python\python.exe -I -B -X utf8 .\tools\aime.py release-candidate --candidate-id compatibility-local
& .\shared\runtime\r2\python\python.exe -I -B -X utf8 .\tools\CompatibilityChecks.py --candidate-id compatibility-local
```

候选 ID 必须唯一；GPU 和桌面集成按顺序运行，受控 Benchmark 要求 CS2 关闭。结果写入 `build/verification/A34/result.json`，每次执行保留独立日志、JUnit 和结果快照。任何失败保持 `status: incomplete`。只有完整门禁通过才写入 `complete`。

门禁在执行前后检查 R01 的全部来源输入及冻结副本摘要；它要求 A01 纯计算源码与模型/参数契约保持原字节，并核对原 GPU correctness self-test 的函数体。v2 的 context、加载、实例、日志及参数发布适配文件由原 C++ 向量、模型输入检查及真实运行测试覆盖。后续授权的计算变化需要更新算法来源、对应黄金向量和回归依据；指标数值/定义变化遵循独立 metrics_spec 版本规则。

候选实际控制报告须包含当前全部 133 个稳定参数名、对应类型和默认值、当前 canonical Profile SHA，以及真实 GPU 自检通过、原模型 SHA、320 输入、TopK300 输出和类别映射。原129项默认值与规则保持，新四项默认双轴开启、比例1.0；参数范围、模块顺序、只读/派生规则、跨字段约束由当前 manifest、TrackingConfig 和 ParameterEditModel 测试验证。缺测量的状态语义由 RuntimeStateModel/Qt 测试验证。

| 基线能力 | 当前验收证据 |
| --- | --- |
| F01 连接、附着、实例与自动启动 | CoreInstance、ControlClient、controller 实机集成 |
| F02 启停、暂停、继续、重启 | controller、ProcessSupervision |
| F03 刷新、断连、草稿保护 | controller、RuntimeStateModel |
| F04 基础设置、恢复默认、重启保持 | SettingsStore、ConfigurationService、profile 集成 |
| F05 target、灵敏度、强度、头身高度 | AimRuntime、ConfigurationService、controller |
| F06 连接、运行环境与身份 | RuntimeStateModel、AIMeDesktop、真实候选 |
| F07 性能、跟踪计数和统计含义 | BenchmarkContracts 黄金向量、AimRuntime、RuntimeStateModel |
| F08 时延、采集和坐标 | CoordinateTransform、RuntimeStateModel |
| F09 GPU、模型、真实错误阶段 | ModelContract、DiagnosticService、真实候选自检 |
| F10 原生预览开关与选项 | DebugPreview、AIMeDesktop、preview 实机矩阵 |
| F11 133 参数与 11 模块 | TrackingConfig、manifest、ParameterEditModel、候选默认值 |
| F12 草稿、取消、刷新与冲突 | ParameterEditModel、ProfileCoordinator、profile 集成 |
| F13 Profile 应用与独立保存 | ProfileCodec、TrackingProfile、profile 集成 |
| F14 Profile、分析包导入导出 | AnalysisPackageReader 跨语言夹具、DataMigration、ProfileCodec |
| F15 锁定、心跳和解锁 | WorkerControl、BenchmarkWorkflow 实机集成 |
| F16 trace 与诊断采样 | AimRuntime、六 CSV/576 列、BenchmarkResult、BenchmarkWorkflow |
| F17 热键校验、取消和持久化 | HotkeyEditor、ConfigurationService、hotkeys 集成 |
| F18 日志显示、过滤、跟随和复制 | RuntimeLog、LogService、logs 实机集成 |
| F19 Benchmark 草稿和开始/停止 | 原阈值/黄金向量、BenchmarkWorkflow |
| F20 Benchmark 保护、阶段和终态 | WorkerControl、BenchmarkWorkflow |
| F21 结果、报告、历史与打开目录 | BenchmarkHistory、原生 ResultReader/ResultsView、AnalysisPackageReader |
| F22 关面板继续、重开恢复 | ProcessSupervision、真实 BenchmarkWorkflow stop/complete |
| F23 旧数据导入和新槽继承 | DataMigration、SettingsStore、TrackingProfile；多模式/最终回退由 A35/A38继续验收 |
| F24 模型、GPU、跟踪和输入算法 | 原 C++ 向量、CoreInferenceInputs、候选 GPU 自检、logs inference-smoke |

四个 Benchmark 版本族分别拒绝未知版本和定义摘要错配。注册表摘要检测原地更改定义；原计算函数摘要及 79 项指标黄金向量检测同输入的数值变化。BenchmarkHistory 验证格式迁移保留旧值、原输入字节保持、显式重分析新身份/阈值、未知版本/单位/时基拒绝；Python 生成夹具交由 C++ Reader 读取。五页 Qt 测试覆盖状态、布局、键盘、可访问性和 100%/150%/200% DPI。

原始 `BenchmarkTests`、`BenchmarkSessionTests`、`ControlPanelTests`、`ToolchainConsistencyTests` 保留作历史参考，已从 v2 默认 CTest 注册移出。`ctest --preset test-release` 和 CompatibilityChecks 使用同一受支持集合；门禁拒绝退役测试注册，强制必需替代项存在，并逐项核对注册名字与实际结果集合。其他原 C++、Profile、参数和契约测试继续直接运行。具体替代关系、测试名字和实际结果保存在门禁证据中；Qt 内部 QSKIP 单独记录，不作为真实混合显示器验证。

A34 的候选运行证据用于功能兼容。当前本地收尾按 `Plan/AIMe_v2.0_Detailed_Design_1.md` 的 DD01–DD10 执行，最终 ZIP、实际普通入口、本机信任及恢复以最终载荷的直接证据判定；外部机器和长期业务验证按该设计单列。
