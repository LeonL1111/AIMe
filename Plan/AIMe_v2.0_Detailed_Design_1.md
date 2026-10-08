# AIMe v2.0 当前剩余工作的最终详细实施设计

编制日期：2026/10/07；适用范围：当前 Windows 上的个人本地开发、使用与发行产物封存。

本文建立在 [剩余工作与收尾方案](AIMe_v2.0_RMission.md) 之上，给出剩余工作的唯一推荐施工路线。功能架构、GUI/Core 分进程、Profile/Settings、Benchmark 与 Runtime 的既有契约继续由 [原详细设计](AIMe_v2.0_Detailed_Design.md) 约束。当前任务状态以 [MISSION_CONTROL](../MISSION_CONTROL.md) 及实际证据为索引。

本文交付表示施工设计完成，下面的 DD01–DD10 均须后续逐项实施、验证和同步状态。本地正式完成是明确机器范围内的工程验收，不代表其他机器兼容性或公开分发授权。

## 1. 完成目标与验收分工

本轮收尾目标是：形成来源明确、第一方已签名、供应商字节保持、依赖闭合、版本隔离、可切换回退且有完整证据索引的 Windows ZIP，并在当前机器证明核心软件运行闭环可靠。

| 验收类别 | 当前要求 | 关闭责任与证据 |
| --- | --- | --- |
| 本地发行工程硬门禁 | 源码/冻结输入/构建/签名/元数据/全载荷清单/ZIP 一致；Authenticode、SHA-256、公开证书 pin、RFC3161；供应商原字节；依赖来源；只读程序目录；数据隔离；版本切换和回退；环境恢复 | DD01–DD10 的直接结果、Hash 与最终验收索引 |
| 当前机器自动运行验收 | 普通 GUI 入口、Core/worker、四族 Benchmark 入口、冷暖 Cache、启停/暂停/取消/恢复、短时资源趋势、典型错误路径；本机签名信任三阶段与解压包验证 | DD07–DD09；系统安全确认可能需要一次有人值守的操作，不能预先声称全程静默 |
| 用户后续真实使用验证 | 长时间游戏/Benchmark、控制效果、长期资源变化、真实业务稳定性 | 用户长期使用记录；不阻塞当前本地工程签收 |
| External Release Validation | 独立 Windows/真正干净机器/VM、其他 Windows 与 GPU/driver、SmartScreen/公开信誉、公众证书、第三方环境兼容、更广长期可靠性、商业及再分发许可扩展 | 实际准备向其他用户分发时单独建立发布门禁 |

RMission 中原 RM03 的固定 8h 要求、RM04 的独立系统前置条件，由本文的场景验收和本机可恢复验收替代。RMission 保留剩余问题及历史证据；本文负责当前任务拆分、顺序和完成定义。冲突时，当前验收定位与施工顺序采用本文；既有技术契约继续采用原详细设计，除非后续有明确、经验证的契约变更。

当前收尾不建设插件系统、Updater、安装器、主要框架替换、推理栈替换、商业证书方案、外部实验室或通用测试框架。已有 SDK、Ninja、CMake、私有 Python、签名工具与项目校验逻辑优先复用。

## 2. 当前真实施工起点

### 2.1 证据等级

- **【已证实】**：已有源码、原始测试结果、候选状态、Hash 或本轮少量只读核对支持；明确证据的产物与环境范围。
- **【合理推断】**：已有机制和证据能够支持判断，最终目标载荷尚未直接验证。
- **【待验证】**：缺少本轮收尾需要的直接证据；设计方案和预算不能作为实测结果。

下面引用 RMission 已充分核实且与剩余工作有关的事实。本轮没有全仓审查、历史测试全量重放或 v1.23 全量重验。

| 项目 | 当前状态及证据等级 | 对施工的影响 |
| --- | --- | --- |
| 项目根/Git | 【已证实】`D:\AIMe2.0`；`codex/v2.0`；HEAD `e82c9a8f5c909931b6b56e523222468a7760d9dd`；当前会话默认 cwd `D:\AIMe` 为受保护 v1.23 根 | 后续所有操作显式指定 v2 根；不把旧根纳入收尾写入范围 |
| A32 工作树 | 【已证实】仍有 7 项核心修改，逐文件 SHA 与 `build/verification/A32/result.json` 记录一致 | 先以单目的提交保存既有实现；提交不等于签名最终验收完成 |
| 当前签名候选 | 【已证实】`a32-20261006-05`；状态仍为 `signed-awaiting-dual-environment`，下一步 `R09` | 旧状态反映旧流程，不能直接改成已完成；新流程须由工具真实实现 |
| 候选输入/库存 | 【已证实，沿用 RMission】5,889 项冻结/当时当前输入一致；3,614 项签后载荷；3,503 项供应商文件保持；变化只涉及两项第一方 EXE 和 `release.json` | 当前候选是参考证据；新增工具与入口修改后必须重新判断来源输入是否相同 |
| 自动签名部分 | 【已证实】R01–R08、两项第一方 SHA256/RFC3161/TSA 检查及签后 GUI/Core/worker 探测通过；本机自签名根未信任准确报 `0x800B0109` | 保留并复用密码学检查；补当前最终 ZIP 的本机信任三阶段证据 |
| 最终 ZIP | 【待验证/尚未实现】当前 `internal-zip` 只接受未签 `payload-ready`；`dist` 只有 A30 未签内部包 | 补签后封存状态与 ZIP 验证，不能把内部包发布状态作为正式本地签收 |
| CTest | 【已证实】A34 原始 JUnit 54 项通过，A35 14 项受影响测试通过；当前注册 58 项，默认 preset 未统一四项退役排除 | 整理受支持测试注册与入口；54+14 不能计作 68 项独立覆盖 |
| Runtime | 【已证实，沿用 RMission】锁定 3,495 成员无 Hash/size 差异；源目录另有 75 项有效 pyc，使严格集合检查失败；冻结输入 3,496 文件/59 PE 严格检查通过 | 拆清源目录允许的生成物与冻结库存的严格语义，保持锁文件强度 |
| 当前本机 | 【已证实】Windows 11 家庭中文版 x64 22H2/build 22621；RTX 4060 Laptop/8,188 MiB；driver 581.94；锁定 Qt 6.11.3、私有 Python 3.14.3 等已有工具链 | 本地结论绑定该实际环境；24H2/25H2 与其他硬件进入外部阶段 |
| 证书状态 | 【已证实，本轮只读】开发证书 thumbprint `269BD31FCFB22F8A5A5327A1F258F4E197289815` 在开发账户 `CurrentUser\My`，私钥存在；开发用户/整机 Root、TrustedPublisher 均无匹配证书 | 私钥留在开发账户；只在专属测试用户 CurrentUser Root 临时导入公开 CER |
| 历史信任工具 | 【已证实】临时标准账户曾完成受控签名验证，但 Root 导入/删除有系统交互与首次清理超时；后续 cleanup 审计证明账户/Profile/证书恢复 | 复用能力并补事务式恢复；旧 probe/旧候选的结果不替代最终 ZIP 验收 |
| 普通数据域 | 【已证实】`RuntimeContext.cpp` 使用 `SHGetKnownFolderPath(FOLDERID_LocalAppData)`；release 数据位于 `AIMe2/releases/<release_id>`；test 数据使用明确 namespace | 不用伪造 LOCALAPPDATA 环境变量证明普通入口隔离；普通入口采用真实临时用户 Profile |
| 短时运行/回退 | 【部分证实】A34/A35 已有生命周期、事务、worker 恢复与真实冷暖 Cache；最终 ZIP 资源序列、普通入口依赖来源及完整版本回退尚缺直接证据 | 定向补 final ZIP 验收，不重写已通过模块 |

### 2.2 必须保持的已有边界

1. v1.23 根、冻结清单和用户数据保持保护；旧版保护只在本次版本切换的相关路径做局部核对。
2. Qt Widgets/原生 Core/独立 worker 架构保持；Benchmark 定义身份、历史结果、迁移与重新分析能力沿用已完成实现。
3. GUI 关闭后 Core 可以按既有设计继续运行；重新打开应准确识别并连接同一实例。它不构成孤儿进程。显式停止后的残留才属于失败。
4. 当前 Core 普通停止期限为 4,000ms，已有集成检查要求正常退出小于 4,500ms；启动期限为 120,000ms。这些源码机制作为新验证超时预算的依据。
5. Settings 历史超过 1,024 文件或 16MiB 时，当前机制会限制可返回的恢复列表，保留有效当前设置，不自动删除磁盘历史。该容量边界应明确记录，不把它误判为已发生的数据删除。

## 3. 唯一推荐施工路线

先保存 A32 既有实现，再统一受支持测试和 Runtime 语义；接着补签后封存与本机验收工具。完成所有会进入发行输入的代码、配置和载荷文档修改后，才冻结最终输入、构建、签名并固定 `release.json`。最后计算全载荷清单并封 ZIP，在该 ZIP 的新解压字节上完成本机验收与封存。

DD07–DD09 采用一次连续的受控标准用户验收事务：只创建一个临时用户/Profile，按 DD07 部署与初始未信任检查、DD08 最小运行场景、DD09 临时信任/回退/恢复顺序记录结果。DD07 首次冷启动和 DD08 的实际 worker 工作共同提供运行/来源证据，不重复启动同一场景来满足不同任务编号。验收数据位于该临时用户的真实 release 数据槽；既有 test namespace 仅用于复用的机制夹具，分别标明范围。

选择临时标准用户的原因是：已有项目工具可复用、真实 Known Folder 与标准权限可验证、开发用户信任存储和私钥可保持原状。CurrentUser 临时信任仍可能触发 Windows 安全确认；保留既有交互门禁，安排单次有人值守的受控操作，不以进程内自建可信根模拟结果替代真实 WinVerifyTrust。

```mermaid
flowchart TD
    BASE[已完成功能与 A32 自动实现] --> D1[DD01 A32 核心提交]
    D1 --> D2[DD02 测试与 Runtime 入口统一]
    D2 --> D3[DD03 签后封存工具]
    D3 --> D4[DD04 本机验收工具与恢复事务]
    D4 --> D5[DD05 最终冻结输入 构建 签名 元数据]
    D5 --> D6[DD06 全载荷 Hash 与 ZIP 封存]
    D6 --> D7[DD07 新解压 普通入口 来源 只读 数据域]
    D7 --> D8[DD08 短时生命周期 资源与异常恢复]
    D8 --> D9[DD09 本机信任三阶段 完整版本回退 恢复]
    D9 --> D10[DD10 验收索引 封存 本地正式完成]
    D10 --> USER[用户长期真实使用验证]
    D10 --> EXT[按分发计划开启 External Release Validation]
```

图中顺序保持。DD07–DD09 是同一次本机验收的三个逻辑阶段，阶段结果满足后续前置条件，三项任务在三阶段和统一恢复全部通过后关闭。物理事务在一次执行内完成并统一清理；中途失败、取消或需要结束会话时立即收尾。已产生的同字节静态证据可保留；若重建用户，绑定 SID/Profile 的部署、T0/T1/T2 和恢复结果须在新事务中取得，缺少的阶段仍标未验证。只有实际隔离条件发生冲突时才记录原因并另开事务。

| 阶段 | 身份与产物固定时点 | 后续可做的操作 |
| --- | --- | --- |
| DD01–DD04 | 保存源码提交、完成验证工具与发行文档；仍是开发阶段 | 修改相关实现并执行受影响检查 |
| DD05 | 冻结 source/input manifest；固定 component/build/release 身份；形成第一方签名；一次定稿 `release.json` | 校验签名与字节；不得再写入已固定载荷 |
| DD06 | 全载荷清单、清单自身 Hash、ZIP 字节与包外 ZIP SHA 固定 | 新解压、运行、只读/数据/信任/回退验收 |
| DD07–DD09 | 所有实际受测 EXE/worker/Runtime 都绑定 ZIP SHA 与载荷清单 | 在包外写验证证据；在隔离数据域写运行数据 |
| DD10 | 验收索引与证据封存，包外状态 `local-complete` | 本地使用；后续开发形成新候选而非改已封 ZIP |

## 4. 身份与全载荷完整性设计

### 4.1 不混淆的身份层级

| 字段 | 既有含义/本次要求 | 签名或验证后变化规则 |
| --- | --- | --- |
| `source_commit` | 已提交源码出处；与准确的冻结输入 manifest 并存 | 验证工具后来独立修复时另记 `evidence_tool_commit`，不重写产品出处 |
| 输入清单 Hash | 对真实冻结 source/input manifest 的 Hash，包含工具、锁文件等发行输入 | 与 Git commit 分别记录，不能用 HEAD 代替真实文件集合 |
| `component_id` | 既有组件输入/语义身份，由现有 ComponentMetadata/组件 manifest 算法产生 | Authenticode 附加签名不改变该语义身份 |
| `build_id` | `SHA256(canonical(build_snapshot))`，采用当前 canonical 规则 | 不用最终 EXE 或 ZIP Hash 反算；相同语义快照可以有不同签后字节 |
| `release_id` | 现有 `v2.0-b<build_id前16位>`；作为 release 数据域/版本隔离身份 | 不因验收状态、信任结果或 ZIP 重新压缩而修改 |
| `candidate_id` | 一次冻结/构建/签名/封存事务标识 | 新来源输入/签名事务建立新候选；保留旧候选原证据 |
| `artifact_sha256` | 对对应实际交付文件的完整字节 SHA256 | 两项 PE 使用签后 SHA；Benchmark manifest 使用其实际字节 SHA |
| Benchmark schema/definition/producer 身份 | 四族注册表及 producer component 身份 | 打包和签名不得改定义/历史结果的业务身份 |
| `runtime_id` 与 Runtime lock Hash | 当前 r2 及真实锁文件身份 | 供应商字节变更属于新输入，不能仍声称同一库存 |
| ZIP SHA | 对实际最终 ZIP 的完整字节 Hash | 包外记录；重新压缩即为新的 ZIP 字节及新的封存记录 |

冻结后禁止拿 staging 未签 EXE、其他候选或开发目录 EXE 替代受测文件。所有运行证据至少包含 candidate/build/release、全载荷清单 Hash、ZIP SHA、进程路径/PID/创建时间、两项第一方实际 SHA、Runtime lock、Benchmark registry/definition、实际环境和验证工具版本。

### 4.2 固定顺序与无循环依赖

采用下面的单向完整性关系：

```text
源码提交 + 冻结输入清单 + 工具/依赖锁
    → component_id / build_snapshot / build_id / release_id
    → 未签第一方 PE
    → Authenticode SHA256 + RFC3161 → 签后 PE / artifact_sha256
    → 定稿 release.json、README、公开 CER、许可证/来源及其他载荷
    → SHA256SUMS.json（包含所有载荷文件，排除清单自身）
    → 包外清单自身 SHA + 最终 ZIP
    → 包外 ZIP SHA
    → 包外验收索引与 local-complete 状态
```

`release.json` 包含实际签后组件 SHA 与静态签名策略/pin，不包含自己的 SHA、清单 Hash、ZIP SHA 或未来动态验收结果。`SHA256SUMS.json` 包含 `release.json`、全部供应商和第一方载荷的 path/size/SHA；只排除自己。包外封存记录补齐清单自身 SHA、ZIP SHA、来源和签名记录 Hash。因此不存在文件要求预先包含自身最终摘要的循环。

沿用 `aime.v2.hash-manifest.v1` 的已有字段与校验能力；对必要新增身份字段明确做兼容校验，不改变 Benchmark schema。静态载荷状态保持清楚的 `signed-development-candidate`；最终本地验收状态写在包外，不通过重写 `release.json` 把候选升级。最终交付索引明确它是已验收的本地自签名发行，外部默认信任与公开发行尚未验收。

### 4.3 封存集合规则

- 全载荷清单使用规范相对路径、确定排序、真实 size/SHA256；供货文件不重新签名、不去签、不改时间戳或内容。
- 复用现有 ZIP64、单根 `AIMe-v2.0-win-x64/`、成员上限、集合/size/Hash 检查；拒绝绝对路径、`..`、反斜线混淆、大小写冲突、重复成员、链接/reparse point、加密成员、异常展开尺寸及非批准文件。
- 清单自身也属于 ZIP 成员集合，包外记录其 size/SHA；解压后整体集合必须恰为清单成员加清单自身，不能只核对两个 EXE。
- 锁定成员保持：供应商文件直接比较 unsigned/signed/ZIP 新解压三处 Hash；存在供应商原签名的文件再核对原签名身份，缺签供应商不因本项目签名策略被擅自签名。
- 禁止交付 Qt Test、测试 harness、私钥/PFX、运行日志、开发路径配置、生成 bytecode、状态/缓存、SDK、构建产物杂项；复用既有 allowlist 与敏感扫描。
- ZIP 形成后执行完整性验证，发布到新的版本目录时采用写入临时文件、校验、同卷原子改名和禁止覆盖。任何中断只留下候选失败状态，不出现 `local-complete`。
- SignTool、SignatureChecks、观测工具放在包外并记录绝对路径/Hash；被测程序的干净环境不继承这些工具的 PATH。

## 5. 短时稳定性与错误路径验收

### 5.1 测试定位与用时预算

以最终 ZIP 的固定字节完成三个有不同目的的运行轮次，不设置最低时长。DD07 的首次冷启动直接计入第一轮，不另设暖机轮次。覆盖和收尾完成即停止；30 分钟只作整次运行检查的保护性上限，冷 Cache 的实际耗时与现有启动期限单独记录。不能靠等待达到时间数字判通过。

1. **第一轮：冷启动与 GUI 生命周期。** 完成 DD07 的普通 GUI/Core 冷启动与 self-test，暂停/恢复一次；关闭 GUI、确认同一 Core 保留，再重开并重连同 PID/创建时间/instance UUID 的 Core，正常停止。
2. **第二轮：暖 Cache 与 Benchmark。** 同一临时用户/数据槽暖启动，核对 Cache 身份/generation；实际 worker 工作中取消一次，再完成一次有限输入 Benchmark，检查结果、身份及 GUI 读回后正常停止。
3. **第三轮：典型失败与恢复。** 暖启动，在专属测试数据中验证一项代表性损坏输入、一次 ACL 写拒绝、一次文件共享冲突；解除故障后成功提交/读回有效数据，正常停止并核对残留进程与资源回落。

三个轮次使用同一最终解压树的实际签后 EXE、私有 Runtime 与 worker、该临时用户的真实 release 数据槽。第一轮重开的 GUI 保持到第三轮结束，在该 GUI 中启动/停止后两轮 Core；取完 B2 后正常关闭 GUI 并检查退出。所需协议与 self-test 复用真实实现；既有机制夹具若使用 test namespace，则与普通 release 路径结果分列。测试 harness 不替代最终 PE，也不装入交付载荷。

### 5.2 高信息量场景集

| 场景 | 次数/覆盖 | 必须证明 |
| --- | --- | --- |
| 正常连接与控制 | 三轮各一次启动/连接/正常停止；第一轮暂停/恢复一次 | 归属、请求/ack、self-test、终态和退出码正确 |
| GUI 关闭/重开与 Core 重连 | 第一轮一次；Core 按设计保留后重连 | 同 PID/创建时间/instance UUID，不误杀或产生重复实例 |
| Cache | 首轮冷建、后二轮暖复用；不复制真实用户 Cache | 冷建成功，暖复用身份/generation有效；不只比较耗时 |
| Benchmark/worker | 第二轮取消一次，然后成功完成一次有限输入工作单元 | lease/worker释放，失败不冒充成功，恢复后原子输出/GUI读回正确；工作期间补齐实际 worker 模块来源 |
| 典型损坏输入 | 第三轮一项非法或截断 Settings/Profile/结果 JSON 代表夹具 | 明确拒绝，保留旧有效值，恢复后可提交/读回 |
| 真实 I/O 失败 | 第三轮一次 ACL 写拒绝、一次共享冲突，随后解除 | 不破坏旧值/错误晋升状态、不阻塞退出；恢复后新事务成功 |
| 既有事务/中断/兼容机制 | 复用 A34/A35 与 DD05 最终支持集；仅缺直接证据或本次行为有变时补具体夹具 | 初始化取消、worker中断、损坏Cache、四族schema、历史读回/迁移/重新分析维持既有覆盖；DD08不逐项重复 |

普通控制动作使用既有可控运行/测试入口，不要求启动游戏或对真实游戏输入自动操控。控制算法效果属于用户真实使用阶段。真磁盘耗尽不在宿主盘制造；已有注入式空间不足测试继续作为机制证据，并准确标注它不证明宿主盘实际写满。真实权限/共享冲突负责本轮实际 I/O 失败门禁。

### 5.3 资源采样与失败阈值

复用 PowerShell/Windows 自带进程信息，运行期间每 2s 记录存活 GUI/Core/worker 的 PID、创建时间、Private Bytes、句柄和线程数。模块来源只在实际 ready/worker 工作阶段采集，与 DD07 共用；不另建 observer 服务。退出事件和异常捕获照常记录，Working Set/GPU总显存仅作必要诊断。

记录三个相同空闲状态快照：第一轮 GUI 重开、加载本轮会用的页面且 Core 正常停止后为 B0；第二轮结束为 B1；第三轮恢复并停止后为 B2。每次给最多 10s 收尾，进程归属稳定后取快照；只比较同一 GUI PID/创建时间。重新创建的 Core/worker核对正常退出及初始化后的合理水平，不把不同进程拼成一条泄漏曲线。

| 项目 | 关闭标准/失败处理 |
| --- | --- |
| 进程/实例 | 显式停止并回落后，自有 Core/worker 残留为 0；GUI 重开期间允许一个已登记的持续 Core；无重复 UUID、端口归属错误、失效 lease 或凭据被误用 |
| 正常 Core 停止 | shutdown ack 与退出 ≤5s，且未强制终止；对应当前 4s stop deadline 和既有 <4.5s 结果的观测余量；越界即失败 |
| GUI 关闭 | 第一轮关闭和第三轮 B2 后的最终关闭均 ≤5s；第一轮已连接 Core 按设计保留，整组结束后 GUI/Core/worker 均无自有残留；初始化取消复用既有支持集，只有具体缺口时补证 |
| worker 取消 | ≤10s 进入取消终态并退出，lease/临时输出恢复；故障场景允许既有所有权机制强制回收，但必须有原因与证据，≤15s 无残留 |
| Core 初始化 | 采用现有 120s 启动期限，外部观测上限 125s；暖启动另记延迟，不新增算法性能门禁；超时不能标为成功 |
| 句柄/线程 | 相对 B0 的检查预算为 +16 句柄、+2 线程；B1/B2持续增加且 B2 超过预算、收尾后不回落，触发失败复核；不只写 pass |
| Private Bytes | 相对 B0 的检查预算为 `max(64MiB, 基线20%)`；B1/B2持续增加且 B2 超过预算、收尾后不回落，触发失败复核；一次性初始化台阶与持续增长分开记录 |
| 资源观测完整性 | 无法读取存活进程、PID复用未区分或关键空闲快照缺失，不能判通过；退出前后竞争用已确认退出事件解释，不为统计形式延长运行 |
| 数据完整性 | 核心文件始终可解析且对应最后有效提交；历史夹具原件 SHA 保持；失败输出不被成功索引接纳；重试后一致性成立 |
| 载荷完整性 | 前后完整集合/size/Hash 与封存 ZIP 对应，生成文件只能位于测试数据域 |

上述数值是发现明显工程问题的设计预算，尚不是已测性能。越过预算但呈稳定台阶时，按资源序列/已有有界缓存机制判断；持续增长或无法解释的残留只允许一次短时同条件复核，仍异常即失败。不得为通过而上调预算或追加大量重复运行。三轮结果不证明长期无泄漏，长期资源变化由用户真实使用观察。

### 5.4 复用既有证据

A34 的 54 项支持集、事务/GUI 重开/Benchmark 集成和 A35 的 14 项受影响检查、冷暖 Cache/worker-Core 结果继续作为实现级背景。DD05 对最终源码执行统一支持集；DD08 补最终交付字节与资源/真实 I/O 场景。已有历史通过结果不被重新宣布为最终候选已通过，也不因为早期失败日志仍存在就认定为当前失败。

物理混合 DPI、长时间游戏与广泛硬件覆盖准确保留范围限制，不触发额外硬件建设。需要复测的缺口只按相关功能变更执行，不重新展开整个 UI 设计。

## 6. 当前 Windows 的签名、部署与恢复设计

### 6.1 本机隔离边界

DD07–DD09 共用一个由包外工具以管理权限准备的临时标准用户；AIMe/验证链子进程在其真实 Profile/HKCU 与 Known Folder 中以普通权限运行。账户使用唯一随机名称，记录准确 SID；凭据只在内存中，不进入日志、命令行、ZIP 或 Git。开发账户私钥始终保留在开发 `CurrentUser\My`。

复用 [SignatureTrustLab.ps1](../tools/SignatureTrustLab.ps1) 的账户/进程/`try/finally` 清理结构与现有 `trust-result.json`，补足实际缺失的干净环境、GUI桌面权限和必要恢复字段。当前脚本在 `-Directory` 下写结果/日志并临时授予 Modify；DD04 仅补包外证据目录与只读受测目录的必要区分，避免对封存载荷沿用写权限。`CreateProcessWithLogonW` 使用加载 Profile 的模式；Windows 文档明确指出继承 desktop/window station 需要相应权限，不能假设旧无窗口 certutil 探测已证明 GUI 可见。

若实际 GUI 需要 desktop/window-station ACE，准备器只为本事务的明确 logon SID 添加最低必要权限；保存原始安全描述符，事务结束精确移除本事务 ACE 并核对恢复。禁止给 Everyone/Users 宽泛授权，禁止修改全机长期安全策略。若并发外部变化使原 DACL 无法安全恢复，停止并保留诊断，不覆盖外部变更或继续宣称验收完成。

新解压目录采用中文/空格路径、没有 junction/symlink/hardlink 的新树；程序目录对测试用户只有 Read/Execute，父目录也禁止该用户创建/替换载荷。**文件 ReadOnly 属性不等于只读权限证明。**外部工具尝试创建包内文件应收到 Access Denied，AIMe 必须仍能正常使用其数据域。

子进程使用显式 SystemRoot/WINDIR、真实该用户 USERPROFILE/TEMP、必要系统 PATH；删除开发 Qt/CUDA/SDK/MSVC 路径、Python 环境/用户 site、额外 Qt plugin 搜索路径。设置无关工作目录，直接运行解压树 `AIMe.exe`。程序的 ordinary release 路径不能通过 `--context`、test namespace 或开发 `--workspace` 替代。

### 6.2 签名三阶段

DD07 开始同一临时用户事务时记录 T0；DD08 完成后，DD09 记录 T1/T2。三阶段对同一最终 ZIP 解压出的两项第一方 PE，复用同一来源/Hash记录并校验实际受测 SHA，TSA可信链与publisher根信任分别报告。先做未信任环境下的部署/短时运行，再导入临时 Root，避免信任变化污染前面的基线；DD09 不另建用户或重复 T0 场景。

| 阶段 | 受控操作 | 必须取得的结果 |
| --- | --- | --- |
| T0 初始 | 无测试根；记录临时用户/开发用户/整机 Root、TrustedPublisher 与开发 My 的有关状态；在新进程执行 SignatureChecks、SignTool/WinVerifyTrust | CMS/AuthentiCode 签名、SHA256、证书 DER/SPKI pin、RFC3161 与 TSA 链正确；系统 publisher 链准确报预期不可信根 `0x800B0109`；不能把所有失败都当作正常自签名 |
| T1 受控 | 只向测试用户 `CurrentUser\Root` 导入包内公开 CER；对 thumbprint+DER SHA 做双重核对；不导入私钥、TrustedPublisher 或 LocalMachine | 新进程 WinVerifyTrust 对两项返回严格 0，SignTool `/pa /all /v /tw` 通过；真实签名/时间戳关系保持；篡改副本、错误 pin 等既有负向检查继续拒绝 |
| T2 恢复 | 仅删除本事务引入的精确证书；关闭验证器状态/缓存并用新进程再检查 | 两项重新准确报不可信根；公开签名结构仍正确；测试用户 Root 恢复基线；开发用户/整机相关 stores 和开发 My/私钥保持原状态 |

`WinVerifyTrust` 成功仅指返回值等于 0，不能使用 `SUCCEEDED` 或把非零 warning 当作通过。RFC3161 有效不代表自签名发布者获得公众信任；受控 CurrentUser 信任也不等于 SmartScreen 信誉。

Root 导入/移除保留既有 `AllowInteractiveTrust` 保护。若 Windows 弹出安全确认，自动流程停在准确阶段并要求该受控 session 的一次系统确认；没有点击/确认就不产生 T1 或 T2 成功证据。旧 MC 的禁止循环尝试规则继续适用：只在当前任务明确开始、准备/恢复机制可用且平台工具允许时执行本次事务，不重复创建账户或换手段规避自动审批拒绝。本轮设计不执行此操作。

### 6.3 实际 DLL/PYD/Qt/Runtime 来源

静态与运行两类证据共同构成当前受测路径的依赖闭包：

1. 复用 PE import/delay import、Qt deployment、Runtime lock、依赖 provenance 检查，逐项解析批准依赖，不用开发 PATH 补缺。
2. 在 GUI ready、Core inference/self-test ready、worker 正在工作和恢复阶段，采集 x64 实际 loaded module 的绝对路径、文件 SHA、PID/创建时间与时间点。用既有 PowerShell Modules/PSAPI 能力，观测进程与目标位数一致；权限错误与采样不足显式失败。
3. 预期 Qt DLL/platform plugin、CRT 私有依赖、OpenCV/ORT/provider、Python DLL/PYD 必须来自批准的解压载荷；记录 worker 的可见 `sys.path`/已加载模块来源时沿用现有探测能力，不引入系统 Python 或 Qt Test 到受测进程。
4. Windows API-set/系统 DLL 与 NVIDIA driver API 等外部依赖使用有限 allowlist，绑定规范系统/DriverStore 路径、身份与当前 driver；不能把整个 C:/Windows、Program Files 或任意同名 DLL 一概视为可信。包内 provider 与宿主驱动组件分别归类。
5. 验证程序实际没有从开发源码树、SDK、工具目录、用户 Python site 或外部 Qt plugins 加载业务依赖。关键 module 没观察到时补该具体阶段，不以扫描磁盘发现同名文件代替加载证据。

纯 Python/数据文件来源通过既有 worker/bootstrap 身份、隔离导入路径与文件库存证据核对。进程模块采样和静态 import 不能证明所有未来功能路径都已执行；最终索引明确本轮覆盖路径。当前机器其他驱动/安全软件注入模块单独记录、核实并分类，不静默扩大业务依赖 allowlist。

### 6.4 程序目录与数据域

DD07 建立真实临时 Profile 的程序/数据基线，DD08–DD09共用：程序树前后不变；Settings/Profile/logs/Benchmark/Cache/state/temp 写入既有用户域。release 数据根为该用户 Known Folder 下 `AIMe2/releases/<release_id>`，Cache 依既有 release/Runtime/model/硬件描述符规则隔离。Settings 历史文件与当前 active 值、Benchmark producer/schema/definition 和 Core 实例身份应相互一致。

不对开发账户实际使用数据做清空或迁移。不把 PATH/LOCALAPPDATA 环境变量伪装成新的用户 Profile。已有机制夹具的test域与本次临时用户的普通release域分别报告；旧版数据、另一release槽、开发channel与其他namespace的数据都不得被新验收覆盖。

### 6.5 一次事务的恢复闭环

一次外层 `try/finally` 覆盖 DD07→DD08→DD09。恢复所需信息直接补在现有包外 `trust-result.json`：run/candidate/ZIP身份、准确SID/Profile/临时根、证书pin与原存储状态、实际改过的ACL及原值、自有PID/创建时间、当前阶段。只持久化恢复必需事实，每次实际系统变化后更新；不保存凭据/token/私钥。

正常、失败、取消、超时和中断后收尾使用同一套现有清理步骤：停止自有进程，删除本事务引入的公开 Root，恢复目录/桌面权限，按准确 SID 删除 Profile/hive和账户，再核对宿主状态。DD07阶段不删除账户，DD09或任一失败的外层finally统一收尾。若T1未执行，只能记录信任未变化/已清理，不能补造T1/T2通过结果。进程占用时先核对归属再处理专属helper，不按名称全局杀进程。

脚本被外部终止时，使用已保存的必要记录与同一清理步骤重试收尾；操作已完成时安全跳过，所有路径/SID/pin仍须验证。恢复依据缺失/矛盾时不凭相似名称批量删除。只清理本次专属临时根，保留正式ZIP/旧ZIP和批准的必要证据。

沿用 `root_restored`、`account_removed`、`profile_removed`、`directory_dacl_restored` 等已有结果字段，补实际桌面权限恢复、载荷保持、开发用户/整机 stores 保持的必要结果；每项均须取得直接证据，未改桌面 ACL 时记录原值保持。恢复失败先处理恢复层，DD10 被阻塞。

## 7. 剩余一致性问题的实施约束

### 7.1 受支持测试入口

默认 CTest 注册/`test-release` preset/CompatibilityChecks 必须表示同一支持集。四项退役 v1 实现测试 `BenchmarkTests`、`BenchmarkSessionTests`、`ControlPanelTests`、`ToolchainConsistencyTests` 从 v2 默认注册移出；相关源码可保留作历史参考，不能在默认入口继续注册然后依靠不同 CLI 各自排除。

现有 native Benchmark/GUI、Runtime/toolchain/开发工作流与集成检查继续作为替代覆盖。CompatibilityChecks 改为核对注册集合与必需替代项，不能仅检查一个固定总数或继续用四项排除掩盖入口不一致。新增测试后总数可变化，必须列清名字、结果与实际 skip。Qt 内部 QSKIP 不能因外层 JUnit success 被自动记为实际混合显示器验收成功。

构建树/preset 中的 SDK PATH 仅供开发测试；最终 ZIP 验收采用第 6 节干净子进程。开发测试环境正确不等于 release 依赖闭合，两者分别报告。

### 7.2 Runtime 源目录与冻结目录

统一 `RuntimeChecks` 与 `candidate_inputs` 的成员分类逻辑：

- **source 范围**：锁定供应商/model 成员仍逐文件校验 size/SHA 和路径；唯一批准的第一方 `_pth` 按原字节校验。仅允许私有 Python 的 `__pycache__/*.pyc` 作为不参与发行的生成物，校验该 Python magic、合法基本 header、父路径与链接边界，输出准确数量。它们不进入锁文件，不被执行来证明有效，也不自动删除。
- **frozen 范围**：集合必须恰等于供应商/model 锁与批准 `_pth`，任何 pyc 或未知新增成员都失败；候选冻结后使用该范围。
- 未知 DLL/PYD、供应商 Hash 漂移、损坏/伪装 pyc、错误 `_pth`、链接/路径逃逸在两个范围都应按规则拒绝；禁止把严格检查改成泛化忽略所有额外文件。

source/frozen 范围作为显式参数或明确 API 参数，不按“当前刚好失败”猜测模式。现有 `candidate_inputs` 的 pyc 检查合并到共享校验函数，避免两份规则继续漂移。Python/worker 保持 `-I -B` 和既有 `_pth` 隔离；无需重装 Runtime 或重建供应商锁。

### 7.3 Benchmark、Settings 与身份

保持四族 registry：`aime.benchmark.samples`、`aime.benchmark.result`、`aime.benchmark.metrics`、`aime.benchmark.analysis-package`，当前各为 `1.0.0`。发行流程只收集其已确定的 schema/definition/adapter 文件与 manifest；不能重新计算一个不对应实际文件的 producer，不能为本地完成而改 schema 或覆盖历史数据。

开发 namespace、候选 test namespace、普通 release data slot、Cache 身份各有独立职责。回退切换程序目录与其 release 数据槽，不能通过拷贝新 Cache/Settings 到旧槽来假装兼容。任何本次不得不修复的持久化行为都须同时维护模型、序列化、校验和对应测试，不引入另一个未闭环配置层。

## 8. 最终原子任务

每项开始先读取全局规则、最新 MC 与本文对应节，核对实际依赖；按内容选用相关 Skills。涉及 Qt CMake 时使用已装 `qt-cmake-project`；涉及 Qt C++ 行为时定向使用 `qt-cpp-review`，不展开全仓模板；UI 实际验收优先已装 screen-vision/UI Element Ops；大日志/JSON/状态分析使用 context-mode。每项实际修改后完成相应验证、单目的 Git 范围检查和 MC 日期戳同步，再进入下一项。

DD07–DD09 的执行边界合并为一个需要完整恢复的本机验收工作单元，内部仍按三个任务编号顺序记录。后续开始该组时需按整体事务执行；阶段通过只先记阶段结果，外层收尾通过后再关闭各任务。若只获准单独检查某阶段，则完成该阶段后也必须立即清理，不能自动进入其余阶段或留下账户跨会话等待。

### DD01：保存 A32 已形成的源码实现

1. **目标**：把已有自动签名实现保存为可追踪源码提交，结束“实现只存在于工作树”的状态。
2. **修改范围**：当前 7 项核心文件：`docs/RELEASE_CANDIDATE.md`、`docs/RELEASE_README.zh-CN.md`、`tools/aime.py`、`tools/SignatureChecks.ps1`、`tools/SignatureTrustLab.ps1`、`workspace/CMakeLists.txt`、`workspace/tests/SignatureTests.py`。本项主要审查、必要的最小整理和提交，不顺带实现封 ZIP 或新验收。
3. **前置依赖**：A32 R01–R08 自动实现与现有证据；本轮新设计已交付。
4. **一致性要求**：逐文件与 A32/current candidate 输入作定向对照；提交说明明确自动签名能力和剩余验收边界，不把 A32 标成最终完成。MC、build/verification、证书私钥、生成日志和与本项无关的计划文档不混入提交。
5. **完成条件**：七项对应变更有单目的本地提交，暂存区差异干净且无敏感内容；记录确切 commit。既有候选05的字节/状态保留。
6. **验证方式**：`git diff --check`、暂存区精确路径与差异检查、七项 SHA 对照、既有签名测试结果核对；仅当实际整理改变行为时重跑相应最小测试。无需重新签名、重建全部产品或重验 v1.23。
7. **后续能力**：DD02–DD04 可以基于明确源码父提交继续修改；发行输入出处可追踪。
8. **失败返回层**：Git/源码保存层。差异与记录不符则核对该文件出处，保留现有工作；不动旧候选或证书存储，不回滚整个 v2。

### DD02：统一受支持测试与 Runtime 检查语义

1. **目标**：开发验证入口与实际支持集一致；源 Runtime 的受控生成物不再与冻结发行库存混淆。
2. **修改范围**：`workspace/CMakeLists.txt`、`workspace/CMakePresets.json`（仅确有必要的入口调整）、`tools/CompatibilityChecks.py`、`tools/RuntimeChecks.py`、`tools/aime.py` 的候选输入校验及相应已有测试。复用 test registry 和 Runtime 校验，不新增通用测试层。
3. **前置依赖**：DD01；现有 native 替代覆盖、r2 lock 与批准 `_pth`。
4. **一致性要求**：按第 7 节停止默认注册四项退役测试，默认 preset 与 CompatibilityChecks 得到同一集合；source/frozen 校验调用同一成员规则，供应商 Hash 不降级；旧 Runtime lock 原字节保持。
5. **完成条件**：默认受支持 CTest 入口没有已退役测试；必需替代覆盖存在；source 模式报告合法 pyc、冻结模式仍严格拒绝额外成员；明确两个范围的入口和输出。
6. **验证方式**：configure 后 `ctest --preset test-release -N` 与工具集合比对；运行受影响测试；必要时执行一次支持集。最小库存夹具覆盖合法 pyc、损坏 pyc、未知 DLL、锁定 Hash 漂移、冻结额外文件和 `_pth` 变化；可以核对现有冻结库存而不重新构建候选。
7. **后续能力**：候选冻结的前置检查无歧义，后续测试总数/skip 可准确解释。
8. **失败返回层**：测试入口/库存校验层。若发现真实锁定成员变化，回到 Runtime 来源处理并保留证据；仅 pyc 不成为供应商升级理由。影响组件构建输入时交由 DD05 形成新身份。

### DD03：补齐签后封存与候选状态工具

1. **目标**：完整签后载荷能够封为候选 ZIP，并与本地验收状态分开。
2. **修改范围**：`tools/aime.py`、`tools/AIMe.ps1` 的维护入口、已有包/ZIP/签名相关测试、`docs/RELEASE_CANDIDATE.md` 与发行 README。复用 `candidate_members`、`signed_inventory`、`internal_archive_members`、`extract_internal_archive` 的共同校验；未签内部 ZIP 路径继续保留其用途。
3. **前置依赖**：DD02；既有签名策略、公开身份、RFC3161/TSA 与实际 supplier pin。
4. **一致性要求**：第 4 节单向身份/Hash 顺序；新的签后封存入口接受明确 signed payload 状态，不要求独立 Windows，不降低签名检查。旧 `signed-awaiting-dual-environment` 证据不被就地改写成已验收。
5. **完成条件**：实现拟定入口 `signed-zip --candidate-id ID`；明确 `signed-candidate-ready → sealed-zip-candidate → local-verifying → local-complete` 的包外状态校验。最终包内 metadata 静态不变，ZIP 失败/中断不会发布完成状态，不覆盖旧产物。
6. **验证方式**：现有 ZIP 小夹具与真实已签测试副本验证集合/size/Hash、清单自身 Hash、元数据/签名错误拒绝、重复/逃逸/链接/超尺寸成员拒绝、状态越级拒绝和原子发布失败保留。开发测试只生成隔离测试输出，不生成正式最终 ZIP。
7. **后续能力**：DD05 可形成新流程 signed candidate，DD06 可单命令封存，有确定的包外身份与可复用解压校验。
8. **失败返回层**：发行工具/状态层。密码学检查失败返回签名检查或来源层；ZIP 问题修复封存器，不重复构建无变化的组件；不得以 unsigned internal ZIP 替代关闭。

### DD04：补齐本机验收与恢复工具

1. **目标**：以现有工具补齐最终 ZIP 的最小充分本机验收与安全收尾。
2. **修改范围**：优先复用 `SignatureTrustLab.ps1`、`workspace/tests/CandidateRuntimeChecks.py`、`aime.py`、PowerShell和现有 verification/CTest/集成检查。单用户事务沿用现有PowerShell脚本的顺序调用和finally；只补实际缺失的包外证据/只读受测目录区分、干净用户启动、资源快照、来源核对或恢复字段。`CandidateRuntimeChecks.py` 当前使用 test context，仅复用其中库存、环境、协议与来源检查，普通 release 入口须取得直接结果。新增文件/入口必须有现有能力不能满足的具体原因，不预先安排专用验收模块或通用phase/recovery接口。
3. **前置依赖**：DD03；既有临时标准用户、Core协议、运行/Benchmark/Cache/库存与签名检查。
4. **一致性要求**：真实release路径与机制夹具分列；复用同一candidate/ZIP/用户结果，验证工具不入载荷。现有trust-result.json保存必要SID/路径/pin/原ACL/自有进程及实际变化；私钥/密码/token不记录，恢复失败阻断关闭。
5. **完成条件**：现有入口能够在一次try/finally内按DD07→DD08→DD09顺序完成规定场景、结果记录和恢复；最少采样可判明显异常；ZIP/受测字节与恢复边界可核对。单次受控验收够用、可验证、可恢复且维护入口清楚，不以工具数量或接口统一作为验收目标。
6. **验证方式**：复用既有签名负向副本/协议检查；对实际新增或修改的非系统副作用逻辑，验证路径/SID拒绝、失败/取消后清理选择、缺失采样拒绝、简单预算比较和payload漂移拒绝。DD04不新建真实用户、不导入Root、不重新签名；真实恢复在同一次DD07–DD09事务中验收。
7. **后续能力**：DD07–DD09可复用既有工具完成一次物理验收；最终源码收口后形成冻结候选。
8. **失败返回层**：修具体缺失或错误的脚本调用/观测/清理逻辑；未实测系统能力标待验证，保留必要桌面权限与系统确认边界，不扩成新测试体系。

### DD05：形成最终冻结输入、构建与签名载荷

1. **目标**：形成从已提交源码到签后第一方 PE/固定 release.json 的唯一可追踪候选。
2. **修改范围**：候选 build/release-inputs/staging/verification 产物与包外状态；原则上不再修改产品源码。固定发行 README、许可/provenance、公开 CER、锁文件和其他载荷文档应已在 DD01–DD04 完成。
3. **前置依赖**：DD01–DD04 完成；真实已装锁定工具链、Runtime lock 与签名身份检查通过；无未归属的发行输入修改。
4. **一致性要求**：准确 source_commit 与冻结 manifest；锁定组件输入决定 component/build/release；签后 artifact SHA 回写一次 `release.json`；Benchmark 定义/producer、Runtime 与 supplier 不漂移；只从冻结输入构建和收集，不从活动工作树临时补文件。
5. **完成条件**：新的 candidate ID 对应独立冻结输入与签后树；R01–R08 同等强度的自动前置、依赖/许可、签名/时间戳/pin、运行探测通过；metadata 定稿且状态 `signed-candidate-ready`。候选05及 A30 原树保持。只有全部输入与新流程要求真实一致时才允许复用旧字节，不预设旧候选自动成为最终候选。
6. **验证方式**：受支持 CTest 全集一次最终源码验证，检查内部 skip；冻结输入/source commit/锁/toolchain manifest；四树/BuildGraph 仅对相关构建配置变化执行；PE identity、unsigned→signed Hash、supplier 保持、RFC3161/TSA 与 GPU self-test；敏感成员扫描。既有 Ninja 增量机制可复用未受影响编译输出，不要求人为全量重编。
7. **后续能力**：DD06 可以对准确 signed tree 计算全载荷清单；后续验证无需改元数据或重新签名。
8. **失败返回层**：按实际失败分别回 DD02 入口、DD03 打包/签名或受影响产品模块。输入不稳定先收口输入；不在同一 candidate 中混入下一次构建/签名字节。涉及实际产品修复时形成新提交/候选，并仅重验受影响范围。

### DD06：全载荷 Hash 与最终 ZIP 封存

1. **目标**：把 DD05 的固定签后载荷变成不可混淆的候选 ZIP，并冻结封存记录。
2. **修改范围**：`SHA256SUMS.json`、新的 ZIP、包外 ZIP SHA/封存 JSON 与 candidate-state；通过 DD03 工具生成，无产品源码或已定稿载荷内容修改。
3. **前置依赖**：DD05 `signed-candidate-ready`；静态 release.json/README/公开身份/许可证与全部载荷固定。
4. **一致性要求**：按第 4 节计算顺序；清单覆盖所有载荷且只排除自己，包外补清单自身 Hash；ZIP 只包含批准单根成员；两项第一方及全部 supplier 字节与 DD05 相同。
5. **完成条件**：新的版本/candidate 目录中存在唯一封存 ZIP、明确 ZIP SHA 和来源记录；反读 ZIP 验证集合/size/Hash/签名与清单一致，状态为 `sealed-zip-candidate`，尚未签收。不覆盖 A30、候选05或用户旧版本。
6. **验证方式**：独立重新读取全 ZIP/清单/签后树，验证元数据和全库存；测试中断/篡改/多余成员拒绝证据沿用 DD03；重新读取写入后的正式候选副本核对 ZIP SHA。解压验证按 DD07 执行。
7. **后续能力**：后续所有运行验收使用这一个 ZIP 的明确解压字节，动态结果均放包外。
8. **失败返回层**：封存工具层。若仅 ZIP 写入/存储失败，保留签后树并修封存，不重复签名；若载荷 Hash 已漂移，先确定受影响文件并回 DD05，不更新旧清单掩盖差异。

### DD07：最终 ZIP 新解压、普通入口与只读依赖验证

1. **目标**：开始一次DD07–DD09共用用户的物理验收，证明普通入口、依赖来源与数据域基线。
2. **修改范围**：包外deploy/T0证据、专属新解压树、一个临时标准用户/Profile及最低ACL。此阶段不导入Root、不改源码/签名/ZIP；正常连续进入后续阶段，失败立即外层收尾。
3. **前置依赖**：DD06；DD04最少准备/清理能力；整体事务获准执行且实际桌面条件允许。
4. **一致性要求**：实际ZIP新解压、全库存/两项PE/pin与初始未信任T0对应；真实Known Folder、无参数GUI、干净环境和无关cwd；标准用户只读载荷；release身份与数据槽一致。
5. **完成条件**：部署阶段证实GUI/Core冷启动、自测、普通数据域及只读权限；其首次启动计入DD08第一轮。worker/Python/PYD来源使用DD08真实工作时的结果补齐，最终库存与统一清理报告通过后关闭DD07，不另跑worker或再创建用户。
6. **验证方式**：复用CandidateRuntimeChecks的库存/环境/来源能力与现有窗口/协议检查；普通实际EXE、Known Folder、写入位置、只读访问拒绝、GUI/Core模块来源及T0准确系统返回码。Qt harness只作机制证据；前后Hash和恢复结果与DD08/DD09共用。
7. **后续能力**：提供DD08正在运行的冷启动实例、同一用户/解压目录/数据槽，及DD09复用的T0/来源绑定证据。
8. **失败返回层**：先外层清理；漏依赖/误加载回收集或loader/DD05，纯用户/桌面观测错误修DD04。保留已证实结果，缺失阶段不标完成。

### DD08：最终字节的短时生命周期与资源验收

1. **目标**：以三个互补轮次发现明显生命周期、恢复和资源问题。
2. **修改范围**：同一临时用户的专属release数据/Cache/失败夹具和包外资源/运行结果；沿用DD07相同解压字节。机制夹具仍可使用已有test namespace，不写开发用户实际数据、不改源码或ZIP。
3. **前置依赖**：DD07普通启动与数据/只读基线阶段通过，用户事务仍在同一次执行中；DD06字节保持；DD04必要检查可用。
4. **一致性要求**：DD07冷启动计入第一轮，随后两轮暖启动；一次GUI重开/重连、一次暂停/恢复、worker取消后成功Benchmark、一项损坏输入和两类真实I/O失败；共用来源证据。已由A34/A35/DD05证实的中断/迁移等机制不重复回放；只比较同状态同GUI进程。
5. **完成条件**：三个轮次及其恢复有直接结果，普通停止无强杀/自有残留，无数据破坏或明显持续增长；ACL/占用解除。全组最终Hash/宿主恢复通过后关闭本项，不追加独立暖机或重复统计轮次。
6. **验证方式**：现有协议/Cache/worker能力；2s低频Private Bytes/句柄/线程采样、B0/B1/B2空闲快照、退出/取消期限、输出Hash/active值和lease/UUID/端口。超预算异常最多短时同条件复核一次；真实I/O证据与机制夹具分列。
7. **后续能力**：提供当前最小充分运行证据和已正常停止的同一用户环境，进入DD09；长期资源/业务效果交用户观察。
8. **失败返回层**：立即统一收尾，再区分脚本/夹具与产品缺陷；修具体检查或产品模块，按字节变化规则重验受影响场景，不增加统计平台或长跑。

### DD09：本机签名三阶段、完整版本回退与恢复

1. **目标**：在DD07已创建、DD08已使用的同一临时用户中，完成T1/T2、版本回退和整次事务的统一恢复。
2. **修改范围**：旧/新两个明确发行树及该用户release数据槽、CurrentUser Root中本事务公开CER、包外trust/rollback/cleanup结果。开发My/私钥、开发Root/整机Root保持；只在这里或任何中途失败的外层finally清理一次账户/Profile。
3. **前置依赖**：同次执行内DD07–DD08阶段通过，T0证据仍绑定当前ZIP/用户；DD04既有清理步骤与必要记录；A30完整ZIP/来源可用。
4. **一致性要求**：复用DD07的T0，对同一最终PE取得T1/T2；普通部署/短时运行在导入Root前完成。旧参照仍为 `dist/internal/a30-20261006-02` 中完整ZIP，`release_id=v2.0-bc14fa1eb92ecc20f`；保持原未签性质、不同数据槽，不能复制Cache/Settings伪造回退。
5. **完成条件**：T0/T1/T2直接结果齐备；旧→新→旧程序/数据槽切换成立；两个ZIP和载荷Hash保持，所有Root/账户/Profile/ACL/进程恢复通过；此时统一关闭DD07–DD09。新旧release_id须真实不同，不补造元数据。
6. **验证方式**：先按第6.2节取得T1/T2并关闭验证器、恢复Root，既有负向检查仅有缺口时补；沿用当前ZIP/模块来源结果，仅新核对旧ZIP/清单/身份。旧槽写代表性有效数据→正常停机切新槽读写不同值→正常停机回旧槽读回，记录程序/版本/数据/端口归属。外层finally用trust-result.json必要记录执行现有清理并核对终态，不重复部署/Benchmark场景。
7. **后续能力**：一次物理用户事务完成部署、运行、信任、回退和恢复，DD10可签收。
8. **失败返回层**：先完整恢复，信任不符修签名/检查，回退失败修版本/数据/所有权，清理失败优先修具体恢复步骤。真实隔离污染无法安全复位时才说明原因另开事务；审批拒绝须遵守，不能绕过。缺失阶段保持未完成。

### DD10：最终验收索引、封存与本地正式完成

1. **目标**：用可复核、长期可保存的证据说明当前本地 v2.0 已完成。
2. **修改范围**：新的本地交付目录、包外验收索引/证据摘要、必要公开证据副本和 MC/发行说明；不修改已 Hash 的载荷或重新签名。
3. **前置依赖**：DD01–DD09 均按完成条件关闭；所有本轮真实失败已有修复或明确归为不阻塞的外部/长期范围；宿主恢复通过。
4. **一致性要求**：唯一 ZIP SHA 与完整清单、source/input、component/build/release、签名/公开 pin/时间戳、Runtime/Benchmark 定义、运行路径/环境、所有原始结果准确连接；最终索引不能仅引用会被清理的 build 临时目录。
5. **完成条件**：第 11 节逐项满足；封存目录有 ZIP、包外 SHA、公开身份/policy、静态来源/封存记录、验收索引与足够复核的原始证据；外部阶段/用户长期观察明确；包外状态才升级 `local-complete`，MC 对应更新本地正式完成。
6. **验证方式**：从封存目录重新核对 ZIP SHA/清单/签名身份与证据摘要；索引路径存在、无悬空条目/敏感内容；状态转换拒绝缺失门禁；Git 核心提交边界与恢复报告复核。只有封存复制/索引发生变化时重验该层，不重新运行已经通过且字节未变的所有业务测试。
7. **后续能力**：可以高频本地使用与继续开发；新功能/算法/Benchmark 修改生成下一候选，已封版本可回退。
8. **失败返回层**：证据/封存层。缺哪一项回对应任务补证；复制失败不改原产物；若发现真实载荷漂移，回 DD05–DD06 而不是修改摘要“对齐”。

## 9. 工具入口、状态与证据格式

### 9.1 维护入口约定

以下为施工使用的维护入口。签后封存入口由DD03实现；本机验收优先沿用现有脚本及必要参数，DD04只补实际能力缺口。本轮没有执行这些验收操作。

| 入口（通过现有 aime.py/AIMe.ps1 维护调用） | 职责 | 必须拒绝 |
| --- | --- | --- |
| `release-candidate --candidate-id ID` | 从准确源码冻结、构建、收集未签载荷 | 来源不稳定、库存/锁/身份/路径错误、候选 ID 已使用 |
| `sign-candidate --candidate-id ID` | 独立签后副本、pin/RFC3161、supplier 原字节与元数据固定 | 缺签、错身份、错误时间戳、元数据/输入漂移 |
| `internal-zip --candidate-id ID` | 既有未签内部测试包 | 不得承担已签本地正式签收职责 |
| `signed-zip --candidate-id ID` | 对固定 signed tree 封全载荷清单与 ZIP | 非 signed-ready、清单/元数据循环、未知成员、覆盖旧产物 |
| `SignatureTrustLab.ps1` 现有PowerShell入口及必要包路径参数 | 一次创建用户，顺序调用DD07–DD09所需检查，以现有trust-result.json/finally记录和恢复 | ZIP/受测路径混用、SID/pin/目录所有权不明、观测或恢复依据不足 |
| `CandidateRuntimeChecks.py --package PATH` 的所需检查及现有运行/CTest能力 | 复用库存、运行/来源、协议和错误夹具；恢复按现有清理步骤与必要记录处理 | 重复跑已覆盖场景、把test结果冒充普通入口、越界清理、载荷漂移 |

`local-complete` 状态转换放在最终签收入口或现有维护工具的明确 finalize 子操作，须读完 DD07–DD09 的直接结果和恢复证据。不能因为 `sign-candidate` 返回成功或 ZIP 存在就自动完成。

每个流程入口保留现有 workspace 单写者锁；进程/证书变更另有专属 run 所有权。GPU 业务串行，包外采样脚本与程序进程环境分开。开发 GUI/Core/worker 的高频增量流程继续沿用 A35，不因本地验收工具引入全量构建或签名要求。

### 9.2 包外证据最小字段

采用一个项目专用 `aime.v2.local-acceptance.v1` 验收索引，将现有候选、签名、CTest 和运行 JSON 按路径/Hash 引用，避免复制出多份互相漂移的状态真相。索引字段至少包括：

| 字段组 | 必需内容 |
| --- | --- |
| 来源 | source_commit、输入 manifest 相对路径/Hash、验证工具 commit/文件 Hash、锁定 toolchain/Runtime/model/native dependencies 身份 |
| 产品 | app/candidate/build/release、各 component 与实际 artifact SHA、release.json Hash、Benchmark registry/四族 definition/producer |
| 封存 | ZIP 名称/size/SHA、payload manifest path/size/SHA、全成员检查结果、signed inventory、unsigned/signed/supplier 对照 |
| 本机 | 实际 Windows build、GPU/driver、用户类型、测试时间、受测目录及规范路径、namespace/Profile/数据域、PID/创建时间 |
| 运行 | 三轮场景与复用证据、2s资源采样路径/Hash、简单预算及B0/B1/B2快照、退出/取消时限、Cache/Benchmark结果、错误恢复、共用模块来源 |
| 信任 | T0/T1/T2 准确工具返回码、公开 DER/SPKI pin、TSA/RFC3161、期望/实际 signer、负向检查、签名工具 Hash |
| 恢复 | 现有trust-result.json必要恢复记录/Hash、同一用户SID/Profile/证书/权限/进程清理终态、宿主stores与My私钥保持结果 |
| 判定 | 每个门禁的 pass/fail/unverified、失败解释及修复证据、真实 skip/范围限制、最终 `local-complete` 判定 |
| 后续 | 用户长期使用观察项、External Release Validation 的触发条件和未声明支持范围 |

错误和未覆盖项不能使用空数组/缺字段隐去。日志可以脱敏形成正式验收材料，但 auth token、账户密码、完整请求凭据和私钥始终不能进入该材料。脱敏/转换证据记录来源与转换工具，不把处理后的日志冒充未经处理的原始结果。

### 9.3 封存位置与 Git 边界

候选与执行日志继续在 `build/verification/<candidate-or-run>`。最终本地交付放在 `dist/local/<candidate_id>/` 的新目录，包含 ZIP、ZIP SHA、公开身份引用/副本、封存记录、验收索引及必要可复核证据。封存前检查实际 Git ignore 策略，构建/运行/本地交付生成物不自动提交。

源码、锁文件、配置、验证工具、必要测试与正式施工文档按单目的提交；MC 是本地项目状态。若需要把运行日志/证据作为 Git 中的正式审计材料保存，应按全局规则另列准确文件、用途和敏感检查结果后取得具体文件授权。本地封存不等于上传或公开分发。

## 10. 失败返回与证据失效规则

| 发生的问题/变化 | 首先处理的层 | 必须重做的证据 | 保留有效的内容 |
| --- | --- | --- | --- |
| Git 提交范围或文件出处不明 | DD01/Git 来源 | 相应来源/暂存检查 | 旧候选及未受影响产品事实 |
| 退役注册、preset 或合法 pyc 语义错误 | DD02 | 入口/库存检查；若改变发行输入，DD05 重新冻结 | 锁定供应商无漂移的证据、未受影响模块验证 |
| 缺依赖、错误 loader 来源、静态载荷文档需改 | DD03/相关 loader 或数据路径模块 | 新冻结来源与载荷；受影响构建/签名/ZIP及部署 | 不受影响的算法/历史数据契约 |
| 运行检查/必要恢复记录/UI操作错误，产品字节不变 | DD04 具体脚本/检查 | 修复该处与受影响DD07–DD09证据；记录新evidence_tool_commit/Hash | 原product source_commit、signed bytes、ZIP Hash与独立有效测试 |
| frozen source/载荷/供应商字节被改变 | DD05 来源 | 新 candidate；相关组件及签名/封存/受影响最终运行证据 | 旧候选原样留存，禁止修旧清单吸收变化 |
| PE 签名或 RFC3161/pin 失败 | DD03 签名策略/工具或 DD05 签名阶段 | 真正改变签后字节时重算 artifact SHA、metadata、清单、ZIP及绑定证据 | component/build 语义身份是否变化仍按实际输入判断 |
| ZIP 写入/压缩/复制失败，signed tree 未变 | DD06 | 新 ZIP 字节 SHA、提取与封存校验 | 未变的 signed tree 与其签名检查；复制成功的相同 ZIP 不需新签名 |
| 资源持续增长/正常退出失败/错误恢复破坏数据 | 对应 lifecycle/事务/worker/Cache 模块 | 修复的回归与新载荷上受影响最终验收 | 独立、不受影响的模块结论，历史失败也保留修复对应关系 |
| Root/账户/Profile/桌面或目录恢复失败 | DD04/DD09 恢复 | 恢复审计及相应信任阶段 | 未变的产品字节；本地完成一直阻塞到恢复成功 |
| 证据复制、索引路径/Hash 或封存目录错误 | DD10 | 该层复制/索引复核 | 所有确切同字节、可复核的有效运行结果 |

发行后若只修包外验证工具，使用新的独立工具提交与 Hash 产证据，不把新的 HEAD 伪写为旧产品来源，也不修改已冻结输入。若工具本身是载荷成员或修改影响组件输入，则按产品变化处理。最终判定基于证据绑定关系，不通过“所有测试重新跑一次”代替影响分析。

SHA 清单证明相对可信预期摘要的完整性，Authenticode 证明被签 PE 的身份与内容；这两者不自动构成整个 ZIP 的公众发布者认证。当前预期摘要与公开 pin 由本地受控封存/验收记录保存。未来公开分发需另提供可靠的摘要/身份发布渠道，不能把同一可被替换目录中的 ZIP 与 SHA 两个文件当作外部信任锚。

## 11. 当前本地正式完成定义

只有以下项目全部有直接证据，才能在包外索引和 MC 标记 **AIMe v2.0 本地正式完成**：

1. **来源闭环**：A32 和本次相关实现有目的明确的提交；实际冻结输入 manifest/Hash 与 source_commit、组件/依赖/工具锁可对应；不依赖未记录活动文件。
2. **验证入口闭环**：默认 CTest/Compatibility 支持集一致；最终源码支持集通过，实际 skip 与未覆盖范围透明；Runtime source/frozen 语义正确且锁定供应商保持。
3. **签名闭环**：两项最终第一方 PE 有预期身份的 Authenticode SHA256 与 RFC3161；pin/TSA/时间关系、实际签后 SHA、元数据正确；供应商原字节/签名状态保持。
4. **Hash/ZIP 闭环**：静态载荷先定稿，清单/包外摘要单向；实际唯一 ZIP 和新解压树完整成员/size/Hash一致；最终验证过程中未修改载荷。
5. **普通部署闭环**：新目录、真实标准用户 Profile、干净环境、普通 GUI 入口可用；关键 GUI/Core/worker 业务依赖实际来自批准载荷/系统 driver；程序目录 ACL 只读、数据写入正确 release 槽。
6. **当前运行闭环**：规定的有限生命周期、Cache、Benchmark、典型错误恢复与资源检查通过，无明显持续增长、错误恢复、无法退出、数据损坏或残留自有进程。
7. **当前信任闭环**：T0/T1/T2 的准确系统结果与公开 pin/时间戳可复核；私钥没有离开开发账户；开发用户和整机 trust 状态保持。
8. **版本回退闭环**：两个真实完整版本/不同 release 数据槽正常停机切换并读回旧状态；旧树与当前 ZIP 不被修改；旧候选原未签性质准确披露；v1.23 保护边界保持。
9. **宿主恢复闭环**：临时账户/Profile/hive/Root/desktop/DACL/目录/进程均按所有权恢复；证据不是只写“finally 执行了”，而有状态核对结果。
10. **交付封存闭环**：长期保存的 ZIP、摘要、公开身份、来源、必要原始结果和验收索引完整；标明确切当前机器、用户长期观察事项、外部分发限制；不用修改包内 release.json 来标完成。

这一定义要求当前受测范围内的软件工程质量与正规 Windows 发行形态。它不声称没有任何 Bug，不承诺未测机器兼容性、SmartScreen 放行或算法长期效果。短时预算、实际标准用户与当前 GPU/driver 范围在最终索引中保留。

## 12. 原任务对应与后续维护

| 原追踪项 | 当前定位 |
| --- | --- |
| A32/R08/R09 | 自动实现提交归 DD01；真实签后载荷归 DD05；当前最终字节签名三阶段归 DD09；当前本地关闭不再等待外部系统 |
| A33/原 RM02 | 工具实现 DD03，真实全载荷清单/ZIP DD06，最终提取部署 DD07；避免构建、工具实现、封存和验收混为一项 |
| A34/A35 | 已完成功能/开发工作流证据保留；入口差异 DD02；最终输入支持集 DD05；最终字节运行补证 DD08 |
| 原 RM03/A36 | 有限场景、资源与典型故障收口 DD08；长期真实业务与算法效果交用户持续使用 |
| 原 RM04 | 当前标准用户/真实 Profile/依赖来源 DD07；本机真实信任与恢复 DD09；独立系统移入 External Release Validation |
| 原 RM05/A37 | 新解压/只读/数据隔离 DD07，版本回退 DD09；不重复 A34/A35 已证实机制 |
| 原 RM06/A38 | 可复核正式本地交付与状态签收 DD10；外部矩阵不作为本地签收前置 |

后续高频开发继续使用 A35 的开发 channel、增量构建/同步和独立数据域。修改 Core 算法、Benchmark 指标或功能时，按实际组件与契约变化更新相关 identity/test；开发运行不要求每次签名或封 ZIP。准备保存一个可回退版本时，再执行对应冻结/签名/封存与受影响验收。

新的 Benchmark 定义/schema 变更必须维护 producer/definition、读回、迁移和重新分析的关系，保留历史原件；不能通过覆盖 registry 让旧结果“变成”新定义。供应商 Runtime 更新建立明确新锁/来源/库存，不能在现有 r2 ZIP 中就地替换。已封 ZIP 永久按其原身份保留。

### External Release Validation

当实际准备把软件交给其他用户时，另立扩展发布阶段：独立 Windows/真正干净机器或可恢复 VM、目标 Windows 版本、更多 GPU/driver、第三方安全软件/游戏兼容、公众代码签名及 SmartScreen/信誉、可靠的外部摘要发布渠道、更广长期稳定性、商业和再分发许可适用性。

外部范围按当次目标用户/系统和分发方式设定，不回填成当前未完成任务。当前本地供应商来源/许可文件仍须完整；任何外部分发前确认实际适用的再分发权、第三方条款和 Benchmark 披露要求，不能以“本地已完成”取代这些条件。

## 13. 证据与参考索引

以下只列本次施工设计实际依赖的已有证据。未来 DD05–DD10 必须新增对应最终候选结果；旧记录不替代新候选验收。

| 编号 | 资料/证据 | 本文使用范围 |
| --- | --- | --- |
| E01 | [MISSION_CONTROL.md](../MISSION_CONTROL.md)、[RMission](AIMe_v2.0_RMission.md)、[原详细设计](AIMe_v2.0_Detailed_Design.md) | 主要状态/历史、剩余事项与架构契约；当前新验收定位由本文定义 |
| E02 | [A32 result](../build/verification/A32/result.json) | 七项核心源码 SHA、自动实现与原待完成状态 |
| E03 | [候选05状态](../build/verification/a32-20261006-05/candidate-state.json)、[签名结果](../build/verification/a32-20261006-05/signing/result.json)、[签后 release.json](../build/staging/a32-20261006-05/signed/AIMe-v2.0-win-x64/release.json) | 当前候选实际身份、签后 SHA/pin/库存、旧流程状态 |
| E04 | [A34 result](../build/verification/A34/run-20261006-2142-d99935a3/result.json)、[原始 JUnit](../build/verification/A34/run-20261006-2142-d99935a3/ctest.xml) | 54 项支持集、实际功能/页面集成背景 |
| E05 | [A35 result](../build/verification/A35/result.json)、[JUnit](../build/verification/A35/ctest.xml)、[真实 Cache](../build/verification/A35/a35-cache-71cdaead/result.json)、[worker-Core](../build/verification/A35/worker-core-integration.json) | 14 项受影响检查、冷暖缓存与开发闭环背景 |
| E06 | [aime.py](../tools/aime.py)、[SignatureChecks](../tools/SignatureChecks.ps1)、[SignatureTrustLab](../tools/SignatureTrustLab.ps1)、[RuntimeChecks](../tools/RuntimeChecks.py) | 冻结、签名、Hash/ZIP、标准账户及恢复、库存规则复用点 |
| E07 | [CMakePresets](../workspace/CMakePresets.json)、[CompatibilityChecks](../tools/CompatibilityChecks.py)、[RuntimeContext](../workspace/common/RuntimeContext.cpp)、[AppController](../workspace/desktop/app/AppController.cpp) | 测试入口差异、真实 Known Folder、数据域与停止/启动期限 |
| E08 | [CandidateRuntimeChecks](../workspace/tests/CandidateRuntimeChecks.py)、[AppControllerIntegrationChecks](../workspace/tests/desktop/AppControllerIntegrationChecks.py)、[BenchmarkWorkflowIntegrationChecks](../workspace/tests/desktop/BenchmarkWorkflowIntegrationChecks.py) | 已有干净环境/模块来源、GUI 关闭重开、worker 工作单元与恢复能力 |
| E09 | [A30 internal candidate](../dist/internal/a30-20261006-02/INTERNAL_CANDIDATE.json) | 旧完整本地回退参考与其准确未签性质 |

本轮少量补充只读核对：Git HEAD/七项文件 SHA 与 E02 一致；候选05静态 metadata 与 E03 一致；开发 My 私钥与四处 Root/TrustedPublisher 状态如第 2 节；运行会话具有管理权限，但产品验收将由标准测试用户执行。没有再次全量 Hash 工程、构建、签名、导入证书、创建账户或运行产品测试。

Windows/CMake 一手能力参考（本轮仅定向读取，与最终实现实测分开）：

- [Microsoft WinVerifyTrust](https://learn.microsoft.com/en-us/windows/win32/api/wintrust/nf-wintrust-winverifytrust)：系统验证成功严格返回 0；非零结果需保留准确状态。
- [Microsoft CreateProcessWithLogonW](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-createprocesswithlogonw)：加载真实 Profile、继承环境/desktop 的限制与 desktop/window-station 权限要求。
- [Microsoft CertOpenStore](https://learn.microsoft.com/en-us/windows/win32/api/wincrypt/nf-wincrypt-certopenstore)：显式 CurrentUser 系统证书存储边界；不把进程内 store 与真实用户 Root 混淆。
- [Microsoft certificate chain engine configuration](https://learn.microsoft.com/en-us/windows/win32/api/wincrypt/ns-wincrypt-cert_chain_engine_config)：自定义链引擎是另一种验证上下文；本文选用真实标准用户 CurrentUser 根，不以自建链引擎结果代替 T1/T2 系统信任。

推荐下一施工任务为 **DD01**。本轮以本文与 MC 同步交付结束，后续收到实施指令后按 DD01–DD10 逐项闭环。
