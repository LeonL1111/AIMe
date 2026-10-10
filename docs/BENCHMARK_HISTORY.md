# Benchmark 历史结果转换与重新分析

B04 提供私有 CLI 的两个明确操作。原结果和原始采集只读，输出在独立目录下以新 UUID `analysis_id` 发布。计算使用随 producer 冻结的第一方分析函数；输入中的定义和表达式仅作数据校验。

## 已实现的固定适配器

| 操作 | 输入 | 输出与语义 |
| --- | --- | --- |
| `migrate-results` | 四族均为已冻结 1.0.0 的终态 run 目录或 run.json | 保留全部 79 项值、状态、单位、样本数、判定、充分性、诊断、错误和评价配置；生成新的来源记录及 20 成员包 |
| `migrate-results` | 无版本且含 metrics 对象的 JSON，或 `aimer.v1.16.performance.v1` | 通用历史 run.json 数值视图及原字节 original_result.json；保留 0/null/-1/int64/uint64，source/target metrics 版本为 null |
| `reanalyze-results` | 上述当前终态目录 | 明确指定 metrics 1.0.0 和评价配置，按原采集生成新 79 项结构化结果 |
| `reanalyze-results` | 明确选择 `legacy-v1.23-a01` 的历史采集目录 | 另须完整来源 identity 和原 Profile/snapshot；来源标为 operator_supplied，缺必需 stream/列的指标为 unavailable |

输入 ZIP、未知版本或未支持的直接转换路径会拒绝。CLI 不从文件夹名、软件版本或相似列名推定 metrics 1.0.0。历史 JSON 的数字/缺值按点分 metric_id 展示；字符串、布尔和数组保留在 original_result.json，转换不会重算判定。重复点分 ID 拒绝，避免覆盖原值。已确认的 A01 精确摘要证据保留在 provenance 中，其原指标版本仍为 null。

## 调用

维护用私有解释器直接运行（项目根 `D:/AIMe2.0`）：

```powershell
& D:/AIMe2.0/shared/runtime/r2/python/python.exe -I -B -X utf8 `
  D:/AIMe2.0/workspace/benchmark/BenchmarkHistory.py migrate-results `
  --input D:/AIMe2.0/build/history-input/run.json `
  --output-root D:/AIMe2.0/build/history-output

& D:/AIMe2.0/shared/runtime/r2/python/python.exe -I -B -X utf8 `
  D:/AIMe2.0/workspace/benchmark/BenchmarkHistory.py reanalyze-results `
  --input D:/AIMe2.0/build/history-input `
  --output-root D:/AIMe2.0/build/history-output `
  --metrics-version 1.0.0 --evaluation-config D:/AIMe2.0/build/evaluation.json
```

历史原始采集另附 `--source-samples-contract legacy-v1.23-a01 --source-identity <JSON绝对路径>`。identity 必须满足 ResultWriter 的完整 source 契约，并与原 Profile 的文档、canonical 和 manifest 三类 SHA 一致。操作者负责准确提供实际 session/Core/GUI/模型来源，工具不会将该声明升级为认证的现场 Core 身份。

正式私有入口复用 WorkerRuntime.prepare_dev/候选的冻结启动命令，将 `--history migrate-results` 或 `--history reanalyze-results` 及后续 `--` 参数加入命令。Bootstrap 校验既有 RuntimeContext、载荷闭包和 producer，在 context 的 benchmark_root 内输出；历史操作不需要 worker-context，不连接 Core。与 `--run` 同时使用会拒绝。A26 的桌面会话工作流基于这两个已验证入口接入。

成功 stdout 为 JSON：operation、analysis_id、directory、result 和 result_sha256；显式输入/契约/I/O 错误以 stderr JSON 和退出码 2 返回。Bootstrap 自身的载荷/context 错误沿用退出码 1。参数错误由 argparse 处理。

## 评价配置与来源

重新分析要求评价 JSON 恰有 scenario 和 thresholds；scenario 是 1–256 字符，thresholds 必须完整列出 AIMeBenchmark.PASS_LIMITS 的 14 个键。每个值为有限非负数字；ratio 与 mailbox_overwrite_rate_max 不超过 1。可修改这些评价输入，使用的值、canonical JSON 和 SHA 完整冻结。原函数中的固定场景检查保持 metrics_spec 1.0.0 含义，未暴露的判定常量不可由该配置修改。

实现为三项可信第一方函数的独立全局环境副本，绑定本次阈值，不修改运行中 worker 的 PASS_LIMITS，不执行输入提供的代码。默认配置与三组 B01 黄金值完全一致；改变阈值可改变判定和评价 Hash，指标数值与 metrics_spec 保持。summary 从本次 typed 指标、判定和评价值生成。

analysis_provenance 记录操作、固定 adapter_id、analysis_id、adapter producer、源目录及所读文件 SHA/大小、source/target 四族引用、source session/state/evaluation、target evaluation、unavailable 列表和 conversion_losses。当前适配器通过原字节保留或完整的原数值投影避免信息损失；legacy JSON 的非数字内容在原文件副本。原结果始终保留在输入目录。

Core/desktop 组件身份保留为 source_report_recorded 或 operator_supplied；benchmark 组件指向本次 offline_analysis_producer。直接维护入口记录实际 28 文件 producer 闭包，冻结 Bootstrap 使用已校验的 producer_id。重新分析完成与原采集 complete/interrupted/failed 状态分开记录。

## 输入校验与验证

当前结果校验四族/SHA、终态、采集声明、17 产物、六 CSV sidecar 的单位/类型/时基/Hash、两份定义原字节、Profile 三类摘要；有 package.json 时额外核对 19 成员声明与实际文件。原参数 Profile/schema 格式不变。CSV 列必须属于固定契约，重复列、非法记录、非有限数或不合类型的值拒绝；空单元格保持缺样本语义。整数通过 Decimal 校验，允许历史整值文本如 1.0，避免 uint64 经过 double 丢精度。

每次操作所读文件总计最多 64 MiB，JSON/Markdown 各 1 MiB、JSON 深度 32，CSV 总计 100000 行、每单元格 4096 字节。拒绝链接/硬链接/保护目录写入与输出落入源目录。全部源输入和本次维护 producer 在发布前复核 Hash，新 UUID 目录由临时目录重命名发布，失败时不留下半成品结果。

缺 stream/列不会补造采集；新 CSV 只提供完整列头和原来实际可用的值。对应指标 value=null/status=unavailable，并将有关 PERFORMANCE_PASS/TRACKING_QUALITY_PASS/ACQUISITION_DIAGNOSTIC_ONLY 与 DATA_SUFFICIENT 标为 INCONCLUSIVE。CONFIG_VALID 仅反映原配置检查，不代表数据充分。

BenchmarkHistoryTests 覆盖两类黄金操作、阈值隔离、默认数值、来源与输入 SHA、缺值、失败/中断终态、单位/时基/版本/歧义/私有状态/资源拒绝及直接 CLI；可附 `--schema-tools D:/DevTools/Python/validation-packages` 进行离线 Draft2020-12 校验。WorkerRuntimeTests 验证冻结私有入口；BenchmarkHistoryFixtures 生成历史及当前双轴配置矩阵，AnalysisPackageReaderTests 验证 Qt 的原值、单位、状态、判定、analysis_id/操作、Profile 和原文件 SHA。

当前133项Profile的软件验证覆盖两轴四种开关组合、比例0.5/1.5、默认1.0及双精度往返值。Benchmark租约锁定、运行快照、Profile原始/canonical/manifest Hash、显式迁移/重新分析及Qt读取保持同源；未知manifest被拒绝并释放租约。样本流及四族1.0.0定义保持，轴配置不会将既有黄金指标或判定自动改为不可用或达标。这些合成验证不代表真实游戏轨迹或实机跟踪效果。
