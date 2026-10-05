# Benchmark 契约

离线合同位于 `workspace/benchmark/contracts`，提供 samples/result/metrics_spec/package 四个独立1.0.0版本。每族包含 schema.json 与 definition.json，公共类型固定在 common/1.0.0.json。registry.json 记录族、版本、文件原字节 SHA、定义束 SHA 和实际适配能力；CMake 将这些文件原字节复制至各 preset 的 contracts/benchmark。

定义束 SHA 是对按相对 path 排序的 path/sha256 文件记录数组，用 UTF-8、键排序、无空白 JSON 编码后计算 SHA-256；公共 schema 也属于每族输入。导入数据只引用版本和摘要，不决定本地支持清单。文档/注册表的可变能力状态不参与已冻结的版本定义。使用过的族/版本文件不得原地改写，具体 MAJOR/MINOR/PATCH 规则见 version_policy.json；软件、算法、控制协议、Settings、Profile 和会话版本各自记录。

## 采集与指标

六CSV保留A01原列序：metrics 170列、tracking_trace 192列、tracking_episodes 32列、selection_candidates 73列、acquisition_trace 84列、raw_input_trace 25列，共576列项、444个不同字段。字段定义包含类型、单位、时基和缺失规则；原CSV使用UTF-8 BOM、逗号和CRLF，不插入注释行。新writer必须先拒绝未注册字段，不能依赖原extrasaction=ignore静默丢列。每CSV的.meta.json携带版本/来源、列序和字段描述；终态要求真实CSV摘要/大小，采集中明确null。

性能采集独立stream_id为performance_telemetry，保留原aimer.v1.16.performance.v1 payload及统计/健康字段，追加Benchmark来源与版本。旧payload schema不代表指标版本。CSV session_id是原数字型Core trace session，不是新Benchmark会话UUID；QPC ticks/frequency及offset用于映射Core steady clock，UTC展示时间不代替单调事件时间。

metrics_spec冻结原79个scalar metric_id、表达式/绑定、行过滤、窗口、单位、方向与数据充分性/判定规则。原代码函数SHA保留为审核证据；表达式仅是数据，不能执行导入定义中的代码。空分布的0、事件未完成的-1和缺失分别保留；新结构化值同时记录status与有效样本数，无法可靠获得N时用null，不造计数。运行中的滚动p95/p99末值与测量期间p99峰值保留，不能替换为跨窗口合并分位数。

原过滤/统计和情景判定保持：有限样本线性分位数rank=(N-1)p；性能仅使用可达、运行且未暂停的有效窗口；跟踪使用原目标/观察/active条件。实战观察结果仍不授予受控跟踪PASS。阈值、选项、场景及输入选择须由会话冻结evaluation_config；其canonical_json携带实际序列化字节，sha256校验该UTF-8文本，values用于结构化读取。跨语言Reader核对文本与值，不经重新序列化浮点数推算另一摘要。

## 结果与包

run.json是权威结果：四族引用、实际Core/GUI/worker组件、build/mode/workspace或release、instance/session、算法/模型/契约/Profile三类摘要、采集能力、评价配置、typed指标/判定/充分性、诊断、产物与终态。64位revision保留整数，不能通过QJson double中转。原业务字段在legacy_payload保留，原严格Profile内容不追加新未知字段。

package定义19个明确成员，含六CSV、六sidecar、run、原Profile/snapshot、两定义快照、性能与派生summary；加package.json后ZIP为20成员。path/role/声明schema必须配对且每个名称唯一，实际包与声明清单一致。延续原JSON1MiB、128成员、单成员2GiB、总计4GiB、压缩比250限额；拒绝路径穿越/别名/链接/加密/任意额外成员，排除代码、控制凭据和活动会话。摘要在数据文件关闭后计算；run不引用summary/package摘要，package不哈希自身，避免循环。summary说明其run SHA与renderer/producer，不能反向解析成权威指标。

## 历史来源与能力

BenchmarkContracts.py提供有界、重复键/深度/非有限数检查、定义束完整性、明确版本分派和只读legacy识别。仅精确本地可信artifact SHA映射能授予legacy定义身份；schema、软件版本、路径和列名均不能补造1.0.0。当前可信样例是A01合成性能黄金值，不是实机结果。其他结果标为unversioned/definition_unverified、metrics_version=null；原字节和原Profile提取格式保持。

support_matrix.json和registry列已实现能力：四束身份与离线schema校验、精确legacy摘要识别、B02四族版本化writer、B03原生typed Reader及B04固定格式转换/受控重新分析。A24/A25提供冻结源码与认证会话运行；完整桌面工作流按A26接入。格式迁移保留旧值；重新分析明确新定义/配置、检查原始数据、生成新analysis_id，二者使用独立入口。支持路径、CLI和来源解释见[BENCHMARK_HISTORY.md](BENCHMARK_HISTORY.md)。

Qt Reader复用原生ZIP安全限额，交叉验证成员角色、Hash、run产物引用、CSV sidecar、采集描述、来源及原Profile。相同已知版本的错误定义SHA拒绝；兼容minor的扩展字段、新指标和带定义/sidecar的可选CSV流只读保留，定义未识别明确标记。未知major只显示安全来源与不支持状态，不要求当前run/Profile布局。历史CSV/Markdown保持unversioned；旧结果解释失败不阻断已校验的v1.23 Profile提取。Reader不执行公式、不重算原判定，数值保留int64/uint64/double/缺值区别。API见[BenchmarkResultReader](../workspace/desktop/services/doc/BenchmarkResultReader.md)和[AnalysisPackageReader](../workspace/desktop/services/doc/AnalysisPackageReader.md)。

## 验证

test-release注册BenchmarkContractsTests。标准库检查原列序、唯一ID、文件/束摘要、源函数SHA、79指标×3组合成黄金值及拒绝用例；统计分位数、Raw Input时段、覆盖比例、内存端点差和滚动峰值另做独立核对。审计钩子拒绝子进程/联网及D1/真实用户数据访问。

在项目根运行私有Python，附 `workspace/tests/BenchmarkContractsTests.py --schema-tools D:/DevTools/Python/validation-packages` 可执行维护用Draft2020-12 meta-schema/完整正例/负例校验。jsonschema工具旁路安装，不属于产品依赖；所有URI在本地注册，不请求网络。fixture中的来源/包摘要用于schema形状验证，未生成完整ZIP，不能当成实际采集或包完整性证明。

BenchmarkResultTests生成并读回真实writer产物，核对79指标×3黄金组合、六sidecar、冻结定义/来源/评价配置、失败/取消、列错误、I/O失败及20成员ZIP完整性；同样可附--schema-tools执行离线完整schema校验。WorkerControlIntegrationChecks在自有暂停Core上验证实际采样、取消和失败产物，入口见WORKER_RUNTIME.md。
