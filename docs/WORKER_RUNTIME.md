# Benchmark worker 隔离加载

A24 复用 r2 的 CPython 3.14.3、标准库和原 DLL/PYD。普通桌面启动、Profile 编解码及分析包检查继续使用原生代码。worker 的受控加载入口为 `workspace/benchmark/WorkerBootstrap.py`，准备入口为 `tools/WorkerRuntime.py`。

## 开发入口

先使用现有 `aime.py dev-build python` 生成 producer manifest，并对已准备的 channel 执行 `dev-sync`。然后运行：

```powershell
& D:\AIMe2.0\shared\runtime\r2\python\python.exe -I -B -X utf8 D:\AIMe2.0\tools\WorkerRuntime.py --channel default --probe
```

省略 `--probe` 返回供调用方使用的绝对路径命令、context、payload 和 producer_id。准备函数调用既有 `dev_context(..., 'benchmark')`；context 字段、build_snapshot 和跨语言规则保持 `aime.v2.runtime-context.v1`。

每个 instance 的源码冻结于 `temp_root/producer/<producer_id>`，只包含明确声明的 Python 模块、模型/参数契约及版本化定义，共 27 个文件。Python、GPU runtime、模型和 SDK 复用已有目录。已有 snapshot 必须完整校验后才能复用；source 与已经同步的 descriptor 不一致时显式报错，需要重新 build/sync。

producer_id 是文件路径到 SHA-256 映射的 canonical JSON SHA-256。闭包包含 AIMeBenchmark、BenchmarkSession、TrackingProfile、V123RuntimeContract、RuntimeContext、WorkerContext、WorkerControl、WorkerBootstrap、BenchmarkContracts、BenchmarkResult，以及维护用途的 AIMePaths。AST 检查拒绝闭包外的非标准库静态导入。

## 启动和校验顺序

1. `prepare_python()` 仅安装第一方 `python314._pth`（`Lib`、`DLLs`，不包含 `import site`），验证版本、搜索路径和 isolated 状态。供应商锁及 PE/PYD 字节保持原样；RuntimeChecks 在原锁集合之外精确核验这一个第一方配置文件。
2. 启动命令使用绝对 `python.exe`、`-I -B -X utf8`，以及 `-X pycache_prefix=<payload>/.bytecode`。该 prefix 必须不存在；`-B` 禁止写入，独立 prefix 避开现有标准库 pyc 缓存。开发调用使用 `CREATE_NO_WINDOW`。
3. bootstrap 使用标准库读取有界、拒绝重复键/非有限数/过深嵌套的 JSON。验证 descriptor 的 schema、字段、声明文件集合、producer_id 和 artifact SHA，再校验全部 payload 文件。
4. Windows 输入句柄拒绝并发写入和删除；路径拒绝重解析点、硬链接、设备路径、越界及受保护的 v1 根。context/manifest/descriptor 仅在读取期间锁定，允许运行期间后续 dev-sync；冻结源码和契约在 worker 生命周期内保持锁定。
5. 从已验证的内存源码安装受限 `importlib` loader，调用冻结的 RuntimeContext 执行完整 A08 校验。仅指定的模块名可由此 loader 加载，payload 不进入 `sys.path`，cwd/PYTHONPATH/user-site 不能提供模块。
6. WorkerContext 将已验证的 Core、模型、实例 state、benchmark、cache 和冻结契约路径适配到既有 AIMePaths 接口，再导入 Benchmark 业务模块。V123RuntimeContract 的维护入口保留原路径行为；受控 worker 使用明确的 context 模型和 cache 路径。

loader 保存全部源码字节，因此延迟导入也使用同一 producer。传入 `--worker-context` 后，probe 还核验实际 Core 身份、模型与参数契约和 D01 cache generation；`--run -- <Benchmark 参数>` 调用业务入口。

## 会话接入

调用方为每次会话生成规范 UUID，将 `aime.v2.worker-context.v1` 写入当前数据域的 `state/benchmarks/<UUID>/worker-context.json`。字段为 `schema`、`session_id`、`owner`、`namespace_id`、`instance_id`、`producer_id`、`core_identity`、`output_dir`。owner 沿用 `external`/`control_panel`；输出固定为当前 `benchmark_root/<UUID>`。Core credentials 从 RuntimeContext 指定的私有文件读取，worker-context 和诊断不复制 token。

worker 在加载业务模块前验证 namespace、producer、Core 组件/契约、实际 loopback 端口、PID/创建 FILETIME/镜像路径，再使用认证 `get_identity` 握手。dev 允许兼容的聚合 build 变化；冻结候选和 release 要求完整 build/component 一致。所有请求携带 v2 四个路由字段，响应验证三项关联字段后返回原扁平业务对象。请求 64 KiB、交互响应 1 MiB、三种 drain trace 响应 8 MiB，JSON 深度 32、严格 UTF-8、有限数和 int64/uint64 范围；超时由整个请求的截止时间约束。

CLI 强制 attach-only、实际端口、既定 UUID/owner/output 和附着后保留 Core。连接失败不会另启 Core。控制状态使用 `aime.v2.benchmark-session.v1`，私有 session 内保存 `benchmark-session.json`、`benchmark-panel-authorization.json`、`benchmark-command.json` 和独立 `process.log`。mutex 为 `Local\AIMe2.Benchmark.<SID SHA256 前32位>.<namespace SHA256 前32位>`，同 namespace 排他。面板会话先校验授权；停止校验 owner、UUID、namespace、instance、producer、worker PID/创建时间、活动状态和整数时间戳。终态 UUID 不可复用。外部会话沿用面板只读语义。

Core 资源采样在会话期间持有同一个 Win32 HANDLE，使用 GetProcessTimes/GetProcessMemoryInfo，保留原 CPU 差分及 WorkingSet MiB 算法。CS2 存活指示使用 Toolhelp 快照。可选 GPU 采样只执行 System32 的绝对 `nvidia-smi.exe`，持有只读文件句柄并校验 Windows Authenticode 与 NVIDIA Corporation 签名；支持系统工具与 DriverStore 的合法硬链接。环境只包含必要 Windows 变量，PATH 仅 System32。指标仍是设备级；失败使用空值和显式原因。

认证 status 的 cache ID 与当前 cache_root 下 descriptor SHA、runtime/model 和 generation 记录一致后，worker 使用 Core 实际 rtx 目录。Profile 和本轮持久结果继续沿用 v1.23 格式及数值计算；会话控制与应用身份独立记录。四族版本化持久结果由 B02 接续。

业务 stdout/stderr 进入 10 MiB × 5 文件的 session `process.log`，单条和缓冲区有界，token 跨 write/flush 仍脱敏；I/O 失败显式报错。Core/worker 日志独立于 GUI 管道。

## 冻结载荷

发行准备阶段使用 `freeze_payload(package/tools/benchmark/payload, descriptor)` 冻结小源码一次，并将 descriptor 安装到 `package/tools/benchmark/source-manifest.json`。发行 worker 从该固定位置加载，运行期间不读取 workspace 源码，也不按会话重复制 Python 或 payload。解释器位于 context 的 `runtime_root/python/python.exe`，第一方 `_pth` 同时随 runtime 安装。

release 使用 Windows Known Folder 和已有 release context 规则。隔离 test context 通过 `--developer-root` 显式提供 workspace 所有者；载荷位置按 artifact_origin 选择，数据位置按既有 context 模式校验。A24 测试使用冻结发行布局夹具：真实私有解释器、冻结模块和契约，合成模型及 executable 身份文件，验证 release 重复加载及 candidate test 加载；它验证加载，不替代 A28 的正式包构建或 GPU 推理验收。

## 版本化结果写入

会话打开前冻结四族版本、定义原字节、评价配置、实际 Core/producer 身份、模型及参数契约与 Profile。Core 的认证 `get_benchmark_capabilities` 返回 `aime.v2.benchmark-collection.v1`；字段来自编译的 status/Trace serializer，使用独立默认记录，不消费采集队列。worker 核对原六流列序、Core 必需字段和自身派生字段；无法满足时生成带准确来源的失败结果。`legacy_payload.collection_preflight` 保留实际应答，`component_provenance` 区分认证 Core、冻结 producer 与 context 声明的 desktop 组件。

`BenchmarkResult.ResultWriter` 在当前 Benchmark 数据域写入六 CSV sidecar、定义快照、typed run、派生 summary 和 20 成员包。数值来自原计算的一次调用，缺数据同时带 insufficient/unavailable 状态；有效样本数无法可靠推算时为 null。已保存列之外的新字段显式失败。tracking 嵌套候选进入 selection_candidates.csv；acquisition 原协议六项候选描述字段按明确适配保持原 84 列布局，原完整记录仍用于业务分析。Profile 原格式保持，锁定快照与冻结 revision/canonical SHA 不一致时失败。

终态顺序为关闭采集文件、写真实 CSV Hash/sidecar、最终 run、由同一分析 DTO 渲染 summary、计算成员 Hash、验证临时 ZIP 并原子发布。run 不引用自身或 summary/package Hash；summary 引用最终 run Hash，package 不包含自身 Hash。失败与取消沿用同一来源和定义，包内保持原严格 v1.23 Profile；凭据、源码与会话控制文件属于私有运行域。

## 验证

B04 私有历史入口复用同一冻结载荷，在已校验启动命令添加 `--history migrate-results` 或 `--history reanalyze-results`，后续 `--` 传入历史 CLI 参数。它在 context 的 benchmark_root 中输出，不需要活动 worker-context。用法和输入边界见[BENCHMARK_HISTORY.md](BENCHMARK_HISTORY.md)。WorkerRuntimeTests 同时验证该入口的冻结 producer 和原文件保留。

`WorkerRuntimeTests` 已接入 CTest：空 PATH 和污染 Python 环境/cwd、完整 Hash 和模块闭包、dev snapshot 不含 runtime/model、workspace 编辑与延迟导入、冻结契约并发写拒绝、篡改/额外文件/硬链接拒绝、发行载荷重复加载。测试编辑独立 workspace 夹具，保留真实源码。

`WorkerControlTests` 同样接入 CTest，覆盖真实进程 HANDLE、fake TCP 身份/整数/限额/异常 JSON、会话授权/停止/PID 复用、旧 mutex 共存、cache 记录、租约异常、CPU 固定样本及日志轮转/脱敏/I/O 失败。B01 BenchmarkContractsTests 校验 A01 和 79 项指标黄金值。

真实 GPU/Core 集成单独执行：`shared/runtime/r2/python/python.exe -I -B -X utf8 workspace/tests/WorkerControlIntegrationChecks.py`。它创建隔离 channel 和自有暂停 Core，验证冻结 bootstrap、当前133参数/lease 过期、短时业务采样/版本化报告、warmup 停止、Trace 忙碌失败、附着 Core 保留和 UUID 复用拒绝；全程不 resume，最后只关闭该自有实例。检查六 sidecar、run/summary/20 成员 ZIP 的版本、来源、Profile 及 Hash。暂停测试不替代真实场景性能验收。证据位于 `build/verification/A25-integration.json`。

A08 的 RuntimeContextTests/RuntimeContextPythonTests 继续验证四种模式的 C++/Python 一致性。RuntimeChecks 仍严格拒绝供应商集合之外的历史 75 个 pyc；A24 不删除这些文件，worker 的独立 bytecode prefix 避开它们。该已有 inventory 门禁需在发行任务中单独闭环。
