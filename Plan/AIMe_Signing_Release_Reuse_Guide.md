# AIMe 签名、发布完整性与 Windows 兼容机制复用指南

核实日期：2026/10/08；时区：Asia/Shanghai。适用于以后 AIMe v2.x / v3.x 对当前签名与封装机制的复用。

**推荐沿用“冻结完整输入 → 独立构建完整目录 → 第一方签名和时间戳 → 固定签后身份及元数据 → 全载荷清单 → 唯一 ZIP → 必要核验 → 包外证据封存”。** 每次交付绑定实际文件字节；稳定的输入身份、发布者身份与交付字节身份分别管理。

本指南提炼签名与封装方法。产品功能回归、GUI/Benchmark 全流程、多轮运行、长期稳定性和硬件矩阵属于各自的验收范围，不作为这里的重复施工清单。本轮仅研究和只读核对，未重新构建、签名或发布。

## 1. 如何使用证据

| 标记 | 含义 |
| --- | --- |
| 【已证实】 | 当前源码、实际产物、Hash、签名或原始验收结果直接支持；结论绑定注明的字节与环境。平台定义另附官方来源。 |
| 【合理推断】 | 实现与结果支持其可能性，当前材料未直接证明因果。 |
| 【待验证】 | 换版本、证书、依赖或环境后，需要重新取得相应证据。 |

**【已证实】** 两份设计的职责和实际落点如下；设计是索引，执行规则以工具实现和产物为准。

| 参考 | 本指南采用的部分 | 交叉核对依据 |
| --- | --- | --- |
| [原详细设计](AIMe_v2.0_Detailed_Design.md)第 4、9、11、12、13 节 | 身份字段、目录与依赖、签名先于交付 Hash、清单自排除、供应商原字节、信任范围 | CMake 组件元数据、RuntimeContext、发行工具、最终 ZIP |
| [收尾详细设计](AIMe_v2.0_Detailed_Design_1.md)第 4、6、9 节及 DD03/DD05/DD06/DD10 | 签后封存、包内静态元数据、包外验收状态、信任与恢复证据 | `check_signed_payload`、`signed_zip`、`local_candidate_transition`、最终索引 |
| [README](../README.md)、[发行入口说明](../docs/RELEASE_CANDIDATE.md)、MISSION_CONTROL | 当前主线、完成状态、证据位置 | 本轮重新读回实际文件及全部引用 Hash |

需要特别采用的实际实现细节：

1. R06 的未签 `release.json` 是阶段性文件；R08 在**独立签后副本**中更新两项 EXE 的 `artifact_sha256` 和 `distribution_status`。随后元数据固定。冻结输入和未签树保留原字节。
2. 最终 `release.json` 保持 `signed-development-candidate`；本地验收完成后，`local-complete` 写入包外状态。验收结束不会重新打开 ZIP 修改状态字段。
3. 当前 `release.json` 没有设计期提到的发行日期字段，也没有 ZIP SHA、验收索引 SHA 或时间戳动态结果字段；这些值在包外记录。
4. 设计中的旧候选和旧状态不是当前完成证据。当前核实对象是 `dd05-20261007-01`。

## 2. 当前真实基线与本轮只读核对

**【已证实】** 当前正式本地封存目录为 [dist/local/dd05-20261007-01](../dist/local/dd05-20261007-01/)。

| 身份 | 当前值 |
| --- | --- |
| 冻结产品源码提交 | `cac922ebbad16dfd25994f4b52777198e6d07f82` |
| 最终验收工具提交 | `ad70a779ce91697d60121d22c5a065dc6e7ad257` |
| 本轮开始时文档 HEAD | `c0d5ae07f9ad43eecc8a9b5155518428e6874d52` |
| candidate_id | `dd05-20261007-01` |
| build_id | `6ba85bbd339d21a4c0b977eb52ddd0746a018f0c6ebbf23801757d16a74ecf7a` |
| release_id | `v2.0-b6ba85bbd339d21a4` |
| ZIP | `AIMe-v2.0-win-x64-dd05-20261007-01.zip`；219185964 字节 |
| ZIP SHA-256 | `31d0f93eaf65ae03ac2af52b931c886567cb4c2b1db5c32c2898c59090fdf790` |

本轮重新执行了以下只读核对，结果均通过：

- R01 的 5890 项冻结输入逐文件 SHA 与冻结清单一致；清单规范化摘要与 seal 一致。
- ZIP 有且仅有一个包根；3614 项载荷加 `SHA256SUMS.json`，共 3615 项。全部成员 size/SHA 与清单一致，文件集合没有缺项或额外项。
- 使用现有 `internal_archive_members` 再次验证 ZIP 的路径、成员、清单和 Hash 规则。
- 签后 staging 的 3614 项字节与 ZIP 清单一致；provenance 中 3503 项供应商记录与实际文件 SHA 一致。
- 两项第一方 PE 的实际资源检查通过：AMD64/PE32+、版本 `2.0.0.0`、预期身份、图标、`asInvoker`、`uiAccess=false`。
- 两项签名的 SHA256、证书 DER/SPKI pin、RFC3161 imprint/时间/TSA 链通过；当前开发账户的 WinVerifyTrust 均返回准确的 `0x800B0109`。
- 现有 `SigningIdentity.ps1 -Action Check` 通过：`CurrentUser/My`、指定 CNG 提供程序、RSA3072、私钥可用且不可导出；此操作没有建立 Root 信任。
- `LOCAL_ACCEPTANCE.json` 的 95 项文件引用全部存在，size/SHA 一致；`LOCAL_COMPLETE.json` 绑定的验收索引 SHA 正确。长期封存的八份验证工具源码副本与当前对应文件一致。

T0/T1/T2、真实普通用户、程序目录只读与恢复结果是此前完成验收的原始证据，本轮核对其引用、内容与字节绑定，没有重做系统事务。其宿主范围是 Windows 11 x64 22H2/build 22621.1、RTX 4060 Laptop GPU、驱动 581.94。

## 3. 不同身份各自解决什么问题

**【已证实】** 身份计算见 [ComponentMetadata.cmake](../workspace/cmake/ComponentMetadata.cmake)、[WriteComponentMetadata.cmake](../workspace/cmake/WriteComponentMetadata.cmake)、[WorkerRuntime.py](../tools/WorkerRuntime.py) 的 `source_manifest` 和 [aime.py](../tools/aime.py) 的 `release_candidate`。

| 字段 | 实际含义 | 不能替代的内容 |
| --- | --- | --- |
| source_commit | R01 开始时的源码提交位置 | 冻结文件清单。工具也收集指定范围的未跟踪输入，Git 提交号本身不能证明工作树字节。 |
| input_manifest_sha256 | R01 相对路径→文件 SHA 映射的规范化 UTF-8 JSON 摘要 | component_id 或整个候选状态 JSON 的文件 SHA；三者计算对象不同。 |
| component_id | desktop/core 的实际输入文档摘要；benchmark 的 producer 文件清单摘要。包括相应源码、依赖、工具和选项 | 编译后 EXE SHA、签名结果、时间戳。 |
| build_id | 实际采用的组件 ID、契约 Hash、Runtime lock 和模型 Hash 所构成快照的规范化摘要 | 整个仓库内容、candidate_id、签名时间或最终 ZIP 字节。 |
| release_id | 当前实现为 `app_version + "-b" + build_id 前 16 位`；用于正式候选运行的数据槽 | 任意一次打包事务的唯一 ID；同一版本和 build_id 会得到同一 release_id。 |
| candidate_id | 一次冻结、构建、签名和封装事务的目录与证据归属 | 产品输入一致性和文件完整性；手工命名不会产生可信身份。 |
| artifact_sha256 | 某个实际交付产物的全文件 SHA。EXE 签名前后分别记录，正式元数据采用签后值 | component_id；同样输入再次编译或签名，不保证相同字节。 |
| signed_inventory_sha256 | 签后相对路径→全文件 SHA 映射的规范化摘要 | `SHA256SUMS.json` 文件 SHA。后者还包含 size、schema、状态与换行。 |
| ZIP SHA | 最终压缩包所有字节的 SHA，含清单和 ZIP 元数据 | 每个文件的签名或供应商来源。 |

每次重新计算身份，不等于每次值必然改变。只改包外文档，可能不改变组件/build 身份；只重签或重新压缩，可能保持 build_id/release_id 而改变 artifact/ZIP SHA。**禁止沿用旧 SHA 冒充新交付，也不要为了让 ID 看起来不同而把签名时间塞入 build_id。**

版本更新应在冻结前确定真实 `app_version`。改变版本通常影响组件输入和 PE 版本资源，应重新构建并签名两项第一方 EXE。同一版本同输入的重新封装不能被当成新的独立数据槽。

## 4. 完整身份链怎样避免循环

**【已证实】** 实际链条是：

**冻结源码/锁/输入清单 → 组件输入身份与 build/release 身份 → 未签产物 → 已签 PE 全文件 Hash → 固定 release.json → 全载荷清单 → 最终 ZIP SHA → SEALED_CANDIDATE → 包外验收索引及其 Hash → 完成记录。**

| 固定点 | 固定什么 | 后面的记录可以引用什么 |
| --- | --- | --- |
| R01/R02 | 输入映射、实际组件/build 快照、未签产物 SHA | 构建来源与未签字节 |
| R08 | 两项第一方签名及时间戳、实际签后 SHA；受控更新后的 release.json | 签名结果、签后 inventory、元数据 SHA |
| signed-zip | 全载荷路径/size/SHA；ZIP 内清单原字节；最终 ZIP | 清单 SHA、ZIP size/SHA、seal |
| 包外封存 | 验证记录、记录的文件 SHA、验收范围与结果 | 验收索引 SHA和包外完成状态 |

`release.json` 引用 EXE/producer，EXE 不回写该 JSON 的 Hash；`SHA256SUMS.json` 覆盖 PE、`release.json`、供应商文件、源码载荷、模型、许可等，**排除清单自身**。清单只在 ZIP 中作为新增成员写入，不要求先修改签后 staging。

ZIP 包外 SHA 覆盖整个 ZIP，也就覆盖了清单原字节。`SEALED_CANDIDATE.json` 在 ZIP 外记录 ZIP 和清单摘要；后续验收索引及完成记录也在 ZIP 外。ZIP 不装入自身 SHA、seal 或未来验收索引，因而没有自引用。

签后允许的最后一次元数据更新有严格边界：`check_signed_payload` 从未签元数据推导预期签后元数据，只允许两项第一方 artifact SHA 和发行状态改变，随后做完整相等比较。不是允许任意修改 JSON，更不是允许修改已签 PE。

### 为什么签名以后必须重算 Hash

**【已证实】** Authenticode 的 PE 摘要不是全文件摘要；签名算法排除某些 PE 字段及签名存储区域。签名和时间戳会写入文件字节。验证签名成功，不能替代最终 EXE 的全文件 SHA。此区别由 [Microsoft PE 签名说明](https://learn.microsoft.com/en-us/windows/win32/secbp/understanding-pe-signatures)明确解释。

因此：`component_id` 记录输入；Authenticode 关联签名所覆盖的内容与密钥；签后 `artifact_sha256` 记录交付的完整字节，包括签名块；清单和 ZIP SHA 再将整包固定。四者共同使用才不会把未签 Hash、另一轮时间戳或另一份压缩包混在一起。

重新时间戳、追加签名、改图标/版本资源、压缩或修补 PE，都需要重新处理字节身份。当前检查器要求单一 signer 和特定证书表结构，不支持把 `/as` 双签当作原流程的无损替换。

## 5. 签名身份、pin 与时间戳

### 5.1 开发身份怎样建立和继承

**【已证实】** [SigningIdentity.ps1](../tools/SigningIdentity.ps1)仅在显式 `Initialize` 且不存在可复用身份时创建证书；日常候选使用 `Check`。策略为 Code Signing EKU `1.3.6.1.5.5.7.3.3`、RSA3072、SHA256、`Microsoft Software Key Storage Provider`、两年有效期、`NonExportable`、开发用户 `CurrentUser/My`。实现使用 Windows [New-SelfSignedCertificate](https://learn.microsoft.com/en-us/powershell/module/pki/new-selfsignedcertificate?view=windowsserver2025-ps)。

公有材料为 `docs/signing/development-identity.json` 和 `development.cer`，封装到 `licenses/signing/`；本机选择记录位于 `build/local/signing-identity.json`。私钥留在 Windows 用户 CNG 密钥存储，不进入源码、Git、ZIP、日志或共享目录，不导出 PFX。初始化和签名都不会自动导入 Root/TrustedPublisher。

每个版本继承同一有效密钥及证书，先检查 pin、EKU、有效期和私钥策略。密钥丢失、泄露、证书到期或主动轮换是新的身份变更任务，不能通过删除 pin 或按同名证书随意选择来继续签名。

### 5.2 同样写着 SHA256，但计算对象不同

| 值 | 计算对象与作用 |
| --- | --- |
| `/fd SHA256` | Authenticode 所定义的文件内容摘要算法。 |
| 签后 artifact SHA256 | 实际完整 EXE 字节，包括签名/时间戳区域。 |
| 证书 DER SHA256 | 精确公开证书的 DER 编码；固定证书本身。 |
| SPKI SHA256 | `ExportSubjectPublicKeyInfo()` 的 DER 编码；固定公钥及算法信息。 |
| `/sha1 <thumbprint>` | SignTool 选择证书的 SHA1 thumbprint；不是要求使用 SHA1 文件签名。 |
| `/td SHA256` | RFC3161 时间戳请求的摘要算法。 |
| TSA 证书 SHA256 | 实际时间戳签发者证书的观察记录；不是第一方公钥 pin。 |

**【已证实】** 当前工具同时检查 thumbprint、subject、DER SHA、SPKI SHA、RSA 位数和 EKU。证书续签即使保留公钥，DER 和 thumbprint 也可能改变，严格检查仍会拒绝未经确认的新证书。

`previous_subject_public_key_info_sha256` 当前为空。它存在于公开身份格式，**当前检查器没有实现通过历史 SPKI 自动接受新证书的轮换规则**；以后不能只填这个数组就宣称轮换已经验证。

### 5.3 签名与 RFC3161 的必要检查

**【已证实】** 当前 SignTool 来自锁定 Windows SDK，以绝对路径及工具 SHA 选择。真实参数为 `sign /v /fd SHA256 /sha1 <已核对 thumbprint> /s My /tr http://timestamp.digicert.com /td SHA256 <第一方文件>`，含义与 [Microsoft SignTool 文档](https://learn.microsoft.com/en-us/windows/win32/seccrypto/signtool)一致。

每项最多三次尝试，每次 90 秒限时；每次都从原未签文件创建独立尝试副本，验证通过才替换签后树的对应项。失败保留包外证据，不能降级成缺时间戳的正式成功。

[SignatureChecks.ps1](../tools/SignatureChecks.ps1)实际检查 CMS 签名、第一方 pin、SHA256、RFC3161 token 签名、SHA256 imprint 与第一方签名字节的对应关系、时间戳时间、两类证书有效期和 TSA 链；TSA 链采用时间戳时间并执行在线吊销检查。时间戳时间、序列号、policy OID、TSA 身份按每项实际结果记录。

**【已证实：平台定义】** RFC3161 是对 message imprint 的签名时间证明；它不认证整个 ZIP，也不赋予自签名发布者公众信任。[RFC3161](https://www.rfc-editor.org/rfc/rfc3161.html)、[Microsoft Authenticode 时间戳](https://learn.microsoft.com/en-us/windows/win32/seccrypto/time-stamping-authenticode-signatures)。

**【待验证】** 有效时间戳可支持证书自然到期后的验证，但不等于永久免受吊销、算法策略、TSA 链或平台信任变化影响。以后仍需执行实际签名验证；网络/吊销检查失败应显式保留失败，不能改为关闭检查。

## 6. 哪些签名，哪些保持原字节

**【已证实】** 显式白名单来自 [shared/signing-policy.json](../shared/signing-policy.json)，[PeReleaseChecks.py](../tools/PeReleaseChecks.py)同时约束白名单和 PE 身份。

| 文件类别 | 复用规则 |
| --- | --- |
| `AIMe.exe`、`core/AIMeCore.exe` | 当前仅有的两项第一方签名对象；源码/资源/版本修改先构建，后以同一策略签名并记录实际签后 SHA。 |
| 将来确实新增的第一方 PE | 冻结前审查归属，明确加入策略和验证器；不是对整个目录递归补签。 |
| Qt、CRT、NVIDIA、OpenCV、ORT、Ib、Python 的 EXE/DLL/PYD/plugin | 保持锁定来源的原字节与原签名状态；即使供应商文件未签，也不替其补签。 |
| Python 第一方源码、JSON、模型、契约、模板、许可 | 用 producer/来源记录与全载荷 Hash 绑定，不当作第一方 PE 交给 SignTool。 |
| 公开 CER、身份与策略 JSON、README、qt.conf | 冻结的载荷成员，纳入全载荷清单；公开 CER 没有私钥。 |

保持供应商原字节的实质是保留来源对应关系、供应商签名和可核对性。**签名状态随证书链与宿主策略变化，嵌入的签名原字节不变与当前宿主显示 `Valid` 是两个不同判断。**

Qt 使用锁定 SDK 的 `windeployqt`，当前参数为 `--release --no-compiler-runtime --no-patchqt --translations zh_CN`；实际部署后核对供应商 Hash。`--no-patchqt` 很关键：部署工具不能为了便携路径而修补已锁定的 Qt DLL。路径由邻接 `qt.conf` 和程序的 plugin 路径设置解决。[Qt 6.11 部署](https://doc.qt.io/qt-6.11/windows-deployment.html)、[qt.conf](https://doc.qt.io/qt-6.11/qt-conf.html)。

`python314._pth` 是明确批准的 AIMe 隔离配置，内容为两行 `Lib`、`DLLs`，没有 `import site`。它按项目输入与 producer 核对，不是允许任意修改供应商 Python DLL/PYD 的例外。源目录中的合法生成 bytecode 可以报告并省略；冻结/发行库存仍严格拒绝未声明生成物。

签名前后除两项第一方 PE 和受控 `release.json` 更新外，所有载荷成员集合及字节必须保持。`signed_inventory` 对这个规则做直接比较，比“供应商签名仍然有效”更完整。

## 7. 与封装直接相关的 Windows 兼容机制

### 7.1 依赖来源与加载边界

**【已证实】** 当前组合使用静态来源、加载约束和实际观察三类证据：

| 层次 | 实现及证据 | 复用时保留的约束 |
| --- | --- | --- |
| 静态来源 | r2/toolchain/native locks、PE import/delay import、`licenses/provenance.json`、Qt deployment | 从批准源收集完整 app-local 依赖，逐项 Hash；系统/驱动依赖与包内依赖分开。 |
| Qt | [main.cpp](../workspace/desktop/app/main.cpp)在 QApplication 前限制 Qt 覆盖变量与 library paths；邻接 `qt.conf` | Qt/CRT 的早期导入要先在正确布局中满足，不能依赖 main 之后补路径。 |
| Core | [CoreRuntime.cpp](../workspace/src/CoreRuntime.cpp)核对采用的 DLL Hash；SetDefaultDllDirectories/AddDllDirectory；绝对路径 LoadLibraryExW；读回实际模块路径 | 保留 System32 与批准目录的有限搜索语义，显式依赖缺失即失败。 |
| Python | 私有 Python；`-I -B -X utf8`；批准 `_pth`；[WorkerBootstrap.py](../workspace/benchmark/WorkerBootstrap.py)检查版本、sys.path、producer 和实际路径 | 不使用系统 Python、用户 site 或开发源码替代包内 producer。 |
| 实际验收 | 原始 module/worker 观察与 Hash | 只证明已观察的加载路径；将系统、NVIDIA driver、注册宿主 Shell 扩展分别分类，不能纳入任意业务依赖。 |

Windows 的 DLL 搜索与早期加载行为见 [Microsoft DLL 搜索顺序](https://learn.microsoft.com/en-us/windows/win32/dlls/dynamic-link-library-search-order)；Python `_pth` 隔离语义见 [Python 官方说明](https://docs.python.org/3.14/library/sys_path_init.html)。上述官方文档解释机制，具体已用版本和字节由工程锁及本地证据决定。

构建机可以有 SDK 和维护 CLI；正式包必须从实际 EXE 所在目录解析自己的资源，不能依赖开发 PATH、固定 D 盘、CUDA SDK、Qt SDK 或系统 Python。Hash 验证应在执行之前进行，因为缺失的 Qt/CRT 可以让程序根本无法进入自己的错误处理代码。

清单并不是持续运行的安全监控器。当前启动代码检查组件身份与若干受控输入，外部完整性验证覆盖全部载荷；不能宣称程序每次运行都持续验证所有 Qt/PYD 文件。加载层改变时，只补相应最短加载探测及来源检查，不复制完整 Benchmark 场景。

### 7.2 程序目录、数据槽与回退

**【已证实】** [RuntimeContext.cpp](../workspace/common/RuntimeContext.cpp)通过真实 `FOLDERID_LocalAppData` 取得用户目录，release 数据根为 `AIMe2/releases/<release_id>`。`requireWritablePath` 限制写入数据域并排除包根。

Settings/Profile、日志、结果、state、temp 与 Cache 不写入程序目录。Cache 再受 Runtime/模型/推理输入/GPU/driver 等描述符约束。程序目录只读证明使用真实 DACL 和实际 Access Denied，不以文件 ReadOnly 属性代替权限验证。

更新时停止旧实例，将完整 ZIP 解压到新目录；旧目录保留。切换只选择对应版本入口和数据槽，不在运行中覆盖 EXE/DLL、不复制活动 Cache 冒充兼容、不通过永久 PATH 选择版本。旧验收已证明旧→新→旧的独立数据槽恢复；本指南不要求每次封装重跑完整回退业务。

**【待验证】** 改变 application_id、release_id 推导、Known Folder、Cache ABI 或数据迁移规则时，旧数据隔离/回退证据不再覆盖新规则，必须补对应验证。

### 7.3 普通用户、asInvoker 与 UAC

**【已证实】** 两项实际 PE 使用 `asInvoker`、`uiAccess=false`；当前程序在真实标准用户、开发根未信任的 T0 状态下曾正常运行。临时账户/权限准备与恢复需要管理员，是测试准备的权限，不能推导产品必须管理员运行。

`asInvoker` 继承调用者权限；从管理员进程启动仍可能是管理员。它不是强制降权。显式 execution level 禁用旧式文件/注册表虚拟化，因此独立用户数据域是实质设计，不应依赖 VirtualStore 掩盖程序目录写入。[Microsoft application manifest](https://learn.microsoft.com/en-us/windows/win32/sbscs/application-manifests)。

Root 导入可能要求系统确认，与产品普通启动、发布者签名、管理员 helper 的 UAC 提升分别处理。保留正式 UAC/确认流程，发布包不自动改用户信任库，不关闭系统或安全软件检查。

## 8. T0/T1/T2 真正证明了什么

**【已证实】** [最终 trust-result](../dist/local/dd05-20261007-01/evidence/local/trust-result.json)绑定同一标准用户、同一公开身份和两项相同 PE SHA；三个阶段的实际结果为：

| 阶段 | 状态及准确结果 | 能证明什么 |
| --- | --- | --- |
| T0 | 没有该测试根；两项 WinVerifyTrust=`0x800B0109`；CMS/pin/RFC3161/TSA 检查通过 | 已签文件结构与指定身份正确，当前发布者链终止于不可信根。不能把任意失败归为“自签名正常”。 |
| T1 | 只向测试用户 CurrentUser Root 导入公开 CER；两项返回 `0x00000000`；SignTool `/pa /all /v /tw` 通过 | 同一文件在明确受控发布者信任下通过 Windows Authenticode 策略。 |
| T2 | 删除本事务精确证书，使用新验证进程；两项又返回 `0x800B0109` | 临时信任已撤销，签名原字节仍存在；必须再结合恢复记录判断宿主恢复。 |

WinVerifyTrust 返回 `LONG`，成功必须严格等于零，不能用 `SUCCEEDED` 判断。[Microsoft WinVerifyTrust](https://learn.microsoft.com/en-us/windows/win32/api/wintrust/nf-wintrust-winverifytrust)。

T0/T1/T2 不证明公众 CA 信任、SmartScreen 信誉、所有 Windows 支持或安全软件放行。公开 CER 的 pin 校验、TSA 信任和发布者 Root 信任是分别报告的判断。

### 信任复用的最小边界

- 每次新 PE/新时间戳都要重新进行该文件的密码学、pin、时间戳/TSA 链与实际 Windows 返回码检查。旧 T1 不能填成新 PE 的 T1 结果。
- 同一证书、相同策略与未改变的信任/恢复机制，可保留旧三阶段作为**机制基线**；日常签名封装流程不需要为了取得绿色状态，重复导入 Root。
- 更换证书、公钥、验证/恢复代码、Windows 信任策略，或需要声明“新文件在受控 Windows 信任下通过”时，补信任三阶段的小闭环；范围只含签名和恢复。
- 当前 `SignatureTrustLab.ps1` 的普通分支提供干净/受控 SignTool 检查及恢复；严格 T0/T1/T2 JSON 接口在 `FullLocalAcceptance` 分支，且该分支绑定完整运行验收。当前没有把严格三阶段单独编排为缩减 CLI 的现成入口。不得虚构参数、把普通分支结果等同严格三阶段，或为本指南修改这一门禁。

需要建立临时信任的任务，应复用现有证书事务、观察器和恢复能力；若现成入口的范围不合适，先独立明确该任务的执行入口。本指南的默认版本封装流程采用只读验证，不把扩展运行验收作为签名条件。

### 发生临时信任操作时怎样关闭事务

**【已证实】** 当前恢复证据包含：Root 恢复、账户/Profile 移除、精确 owned processes 退出、程序/父目录/证据/桌面 DACL 恢复、宿主相关 stores 保持、开发 My 私钥保持、临时命令文件移除、载荷前后 Hash 不变，且清理错误为空。

未来操作只导入公开 CER；导入前核对 thumbprint 与 DER SHA，移除时只删除本事务引入的精确证书。保存操作前后状态，关闭验证器状态并用新进程复查。恢复失败保留事务记录并优先恢复，不能再开账户、忽略错误或封存为通过。T2 的预期错误码本身不能证明所有 ACL、Profile 和宿主状态已经恢复。

## 9. 对 Windows 兼容与误拦截的可支持结论

| 工程做法 | 证据等级与实际意义 |
| --- | --- |
| 标准 EXE、完整 PE 资源、asInvoker、单入口、正确 Qt/CRT 布局 | 【已证实】实际产物和普通用户验收支持当前运行形态；可以核对程序归属、版本和权限要求。 |
| 固定第一方身份、供应商原字节、签后全文件 Hash、明确依赖来源 | 【已证实】现有检查能够拒绝文件漂移、混包和未声明来源，并定位实际交付字节。 |
| 完整独立目录、私有 Runtime、用户数据分离、封存后字节保持 | 【已证实】当前加载和只读验收支持该机器上的闭包与可移动布局。 |
| 上述形态可能减少由脚本入口、依赖污染、身份不明、运行覆盖文件等因素造成的误判或兼容问题 | 【合理推断】工程因素更明确，但没有逐因素、逐安全产品的对照实验，不能证明减少误报的因果。 |
| 新 ZIP 的下载信誉、Mark of the Web 后的行为、SmartScreen/Smart App Control、第三方安全软件结论 | 【待验证】本机 T0/T1/T2 及本地 ZIP 验收没有覆盖这些公开分发情形。 |
| 屏幕捕获、输入后端等业务行为是否符合某个外部策略 | 【待验证】签名和封装不能替代外部策略/厂商兼容验证。 |

Microsoft 明确区分发布者信誉和文件 Hash 信誉；已签的新文件仍可能出现 SmartScreen 提示，自签名并不建立公众信誉。[SmartScreen 官方说明](https://learn.microsoft.com/en-us/windows/apps/package-and-deploy/smartscreen-reputation)。

本指南的“防误拦截”仅指正规身份、完整性和兼容性工程，不设计隐藏、欺骗、规避安全软件或反作弊机制，也不承诺安全软件放行。

## 10. 最终推荐的版本签名与封装流程

以下是一套流程，按改变的范围增加局部验证。核心理由是：复用已经实测的工具与文件格式，固定实际交付字节，并把可变验收状态留在包外；不为签名封装重新施工完整产品验收。

### 第 0 步：源码修改完成，先统一版本与发布参数

从 **准备交付的源码工作树** 开始；记录提交位置，并处理应纳入交付的未提交源码。检查改动是否涉及第一方 PE、供应商依赖、签名身份、元数据、加载路径或封装工具。业务回归结果在所属任务保存，本流程只引用相关结果。

当前版本字符串有明确固定点，不能只改 `AIMe.json`：

| 当前固定点 | 版本更新前必须同步检查 |
| --- | --- |
| `workspace/CMakeLists.txt` | `project(AIMe VERSION 2.0)`，以及 `v2.0/r2/AIMe2` 的严格身份门禁。 |
| `workspace/resources/{Desktop,Core}.manifest`、`cmake/PeResources.cmake` | assembly version 和 VERSIONINFO；当前生成器只生成 major/minor 加 `0.0`，补丁版本也需要对齐。 |
| `tools/aime.py` | 多处包根、ZIP 根及文件名固定为 `AIMe-v2.0-win-x64`；开发 metadata/context 也有版本固定值。 |
| Runtime/worker/验证器/文档 | 当前 r2、Python 3.14.3、schema、身份、路径和预期值；跨代修改按实际契约同步，不机械改所有 schema。 |

这些适配属于下一版本源码工作，必须在冻结之前完成。本轮没有修改它们。机制可继承，不代表当前工具已经支持任意版本参数。

读取并检查已有 toolchain、Runtime、native locks 和 signing policy；复用有效签名身份的 `Check`，不重新 `Initialize`。变更供应商依赖时先更新来源及锁，不能在 staging 临时替换 DLL。

### 第 1 步：冻结输入并生成身份，独立构建

使用现有 `tools/AIMe.ps1 -Action release-candidate -CandidateId <本次唯一ID>`；真实维护入口调用包内锁定 Python，以 `-I -B -X utf8` 执行 `tools/aime.py`。

工具检查新候选目录不存在，冻结指定源码/配置/工具/公开身份及锁定 Runtime 输入；源目录允许的生成 bytecode 不进入冻结库存。保存 R01 路径→SHA、规范化清单摘要、source_commit 与实际锁。

从冻结树配置 `full-release`，读取组件输入，生成 build_snapshot/build_id/release_id；在新的 `build/full-release/<id>` 构建 GUI/Core，以 CMake install 创建初始完整目录。禁止用活动 dev 树、旧候选、旧 build cache 替代。

按 import/delay import/显式加载与锁收集 Core 依赖，使用锁定 windeployqt 收集 Qt，以批准私有 Python/producer、模型、契约、模板和许可形成完整未签树。核对原始供应商 Hash、第一方安装前后 Hash和构建后的冻结输入。输出应为 `payload-ready`。

### 第 2 步：只签第一方文件

使用 `tools/AIMe.ps1 -Action sign-candidate -CandidateId <同一ID>`。工具检查未签 inventory、冻结输入、公有身份和本机密钥、SignTool Hash、PE 资源，复制独立签后树，然后按白名单签名及时间戳。

每项必须取得实际签后全文件 SHA、正确 signer pin、SHA256、完整 RFC3161/TSA 检查；错误、缺时间戳或来源变化均停止。供应商文件不进入签名白名单。工具自带的签前/签后探测继续按现有实现执行；本指南不额外要求完整业务验收，也没有为这些探测虚构跳过开关。

### 第 3 步：固定签后元数据和供应商字节

R08 更新签后 `release.json` 中两项 EXE 的实际 SHA 和 `signed-development-candidate` 状态，保留相同 component/build/release/candidate 和依赖快照。所有组件 path/SHA 要与实际文件一致。

确认未签树保持，签后成员集合保持，变化仅有允许的第一方 PE 和受控元数据。重新核对全部 provenance 供应商字节，保留原签名状态记录。输出 `signed-candidate-ready` 后，不再手工编辑 PE、元数据、README、许可或 Runtime。

### 第 4 步：生成全载荷清单，封唯一 ZIP

使用 `tools/AIMe.ps1 -Action signed-zip -CandidateId <同一ID>`。现有实现再次检查冻结输入、签名、实际 Hash、组件身份、供应商字节和静态元数据；生成 `SHA256SUMS.json` 的相对路径/size/SHA，排除清单自身。

沿用标准 ZIP_DEFLATED、ZIP64、排序成员、单根目录；拒绝绝对/越界/重复（含大小写冲突）路径、链接、加密成员和未声明文件。当前限额为 10000 成员、单文件 1 GiB、总展开量 4 GiB、清单 4 MiB；这些是当前实现参数，包增长时需重新评估，不能悄悄删保护。

读回全部 ZIP 成员 Hash和清单原字节，复查 staging 未漂移；计算 ZIP SHA。通过同卷临时目录复制、Hash 复核和 rename 形成新 `dist/local/<id>`，拒绝覆盖旧交付。保存 ZIP、`.zip.sha256`、`SEALED_CANDIDATE.json`；结果为 `sealed-zip-candidate`。

### 第 5 步：只做交付完整性所需的最终核验

| 每个新交付必须核验 | 最小检查 |
| --- | --- |
| ZIP 外层身份 | ZIP 文件名、size、SHA 与 sidecar/seal 一致；来源/input/build/release/candidate 绑定一致。 |
| ZIP 内层身份 | 完整成员集合、size/SHA、清单原字节及其 SHA、release.json SHA；不是只抽查 EXE。 |
| 解压后的文件 | 用现有安全解压能力在新的中文/空格目录展开，再核对完整清单；不运行未经验证的成员。 |
| 第一方 PE | 从该解压副本检查全文件 SHA、PE 身份/版本、CMS、DER/SPKI、SHA256、RFC3161、TSA 链和实际 Windows 返回码；与签名阶段一致。 |
| 供应商 | 解压字节与批准来源/provenance 一致；保持嵌入签名和原状态，不补签。 |
| 包内容 | 无私钥/PFX、凭据、维护本机配置、活动用户数据、日志、缓存、构建残留或开发目录依赖。 |

这些检查复用 `internal_archive_members`、`extract_internal_archive`、`signature_check`、`PeReleaseChecks.verify_package` 及现有证据格式。它们是工具中的函数，不是新增的独立 CLI action；需要编排时使用现有入口，不猜造命令名。

加载/布局/Runtime/Qt/plugin/Python 来源发生变化时，再加相应**最短就绪/加载探测和来源检查**，使用最终 ZIP 解压文件、无开发 SDK/PATH、普通用户和正确用户数据域；证明包未被写改。若相关机制及文件没有改变，可以引用旧机制覆盖并记录新包静态核对。无需为封装另跑完整 GUI/Benchmark 场景、资源趋势或硬件矩阵。

### 第 6 步：记录信任范围；有临时操作才做恢复事务

默认沿用当前开发自签名身份，只读检查新文件签名。没有该 Root 的环境中，只有密码学、pin、时间戳等检查全部通过，且准确返回 `0x800B0109`，才能记为“签名结构有效；发布者链未受信任”。不能写为 Windows 信任通过。

按第 8 节的触发条件补信任验证；凡建立过临时信任，必须同事务完成精确删除、新进程复查和完整恢复，最后再核对载荷/ZIP Hash。实际未操作信任库时，记录“本次未变更；沿用机制基线”，而不是伪造新 T1/T2。

### 第 7 步：形成最终交付和包外证据封存

保留唯一 ZIP、`.zip.sha256`、原 seal，以及足够复核的冻结输入映射、构建来源/工具锁、公有身份/策略、签名原始结果、供应商对照、元数据/清单摘要、ZIP/解压读回结果及适用的恢复结果。用现有包外交付说明记录每项结果、证据路径/size/SHA、适用范围与未验证事项；不新增发布脚本或另一套索引 schema。

复制到长期目录后再读回全部引用 Hash，证据索引不能只列“通过”而不绑定实际文件。输入清单 SHA按规范化映射计算；证据文件 SHA按其原始字节计算，不混用。发布/复制出去时必须复核最终 ZIP SHA，下载校验值应来自可信受控来源。

**签名封装完成条件：** 新身份与冻结输入可追踪；所有第一方签名和时间戳符合策略；供应商保持；签后 artifact 与固定元数据一致；完整清单/ZIP/解压文件一致；必要局部核验通过；发生过的系统事务全部恢复；交付与证据引用最终读回通过，且封存后未改字节。

该条件只关闭“新版签名与封装”范围。是否关闭整个新版产品任务，仍取决于该版本另行确定的业务门禁。

## 11. SEALED_CANDIDATE、LOCAL_ACCEPTANCE 与 LOCAL_COMPLETE 的边界

**【已证实】** 当前 v2.0 使用如下关系：

| 记录 | 位置及职责 |
| --- | --- |
| `release.json` | 包内静态运行身份，固定签后 artifact 与输入快照。 |
| `SHA256SUMS.json` | ZIP 内全载荷路径/size/SHA；排除自身。 |
| `.zip.sha256` | ZIP 外的整个压缩包摘要。 |
| `SEALED_CANDIDATE.json` | ZIP 外的封装身份、签名、清单 SHA、ZIP size/SHA。状态始终为封存候选。 |
| `LOCAL_ACCEPTANCE.json` | 当前 DD 主线的完整本地验收索引；绑定同一候选及 95 项证据，不放回 ZIP。 |
| `LOCAL_COMPLETE.json` | 现有 finalize-local 输出的候选终态保存，含验收索引路径/SHA；不是 ZIP 内新增元数据。 |

`finalize-local` 当前要求 DD01–DD09 全部 pass、必要恢复项为 true、每项引用 Hash 正确，并要求 DD07/DD08/DD09 的直接完成结果与身份一致。**只有签名封装检查，不能调用它生成当前 schema 下的 local-complete，更不能改 JSON 填满门禁。**

本指南推荐的缩减流程使用封存候选及包外交付完整性结果作为关闭证据。若某个新版另行完成原完整本地门禁，则再使用现有 `finalize-local`；其输入是真实全部证据，而不是本指南扩充出来的测试清单。当前 v2.0 已有的 LOCAL_ACCEPTANCE/LOCAL_COMPLETE 保留为完成历史，不复制状态给新 ZIP。

### 全链的真实性限度

**【已证实】** 第一方 Authenticode 签 PE，供应商签名覆盖各自文件；当前 `release.json`、Hash 清单、ZIP、seal 和验收索引**没有另外获得整包数字签名**。Hash 链证明引用字节相符，不能单独证明所有记录的发布者真实性。

如果不可信来源同时替换包和所有 Hash/公开 pin，内部一致性本身不解决真实性。因此必须从可信来源取得预期 ZIP SHA及发布者 pin，保护封存证据和分发位置。沿用当前机制即可表达这个边界，本轮不引入整包签名体系或新分发系统。

## 12. 什么可以继承，什么必须重新生成或局部重验

表中“失效”是**不能作为改变后对象的完成证据**，不删除旧版本的历史证明。

| 变化 | 保留/继承 | 重新生成或重新签名 | 最小重验与旧证据边界 |
| --- | --- | --- | --- |
| 正常源码/第一方资源更新 | 有效证书、策略、未变供应商锁、流程及机制测试基线 | 新 candidate；重算输入/component/build/release；构建并签相应 PE；新的实际 artifact/元数据/清单/ZIP/seal/封存引用 | 新字节全部核验；旧 PE/ZIP 结果不能填作新结果。版本变化通常两项 PE 都受影响。 |
| 只改变签名或时间戳 | 原冻结输入、component/build 身份可以保持 | 新签名后 artifact；相应元数据、清单、ZIP、seal 和结果；封存旧候选不原地重签 | 新签名/token/TSA 链必验；旧 T1 不是新签名字节的 T1。 |
| 只改变包内 README/许可/配置 | 未改变 PE 原字节及其签名可继续有效 | 新候选输入与包内文件 Hash、元数据适用项、清单/ZIP/seal/封存引用 | 核对全部成员；重验改变的配置/来源。当前工具没有提供封存后编辑或部分候选捷径，仍从新候选形成。 |
| 供应商 DLL/PYD/Qt/CRT/Python/模型升级 | 未变其他供应商的来源与原签名材料 | 新来源锁及 producer/组件等实际受影响身份；新包各 Hash；受影响第一方构建后重新签名 | 新供应商来源/字节/架构/依赖闭包，改动路径的短加载/导入探测；旧闭包证据不覆盖新依赖。 |
| 证书续签或公钥轮换 | 原流程、未变源码/供应商 | 新公有身份/pin/策略适用项，受新身份要求的第一方签名与整个封装结果 | 身份/私钥策略/签名/时间戳及受控信任与恢复重验；不假设旧 SPKI 数组支持自动轮换。旧包按自己的历史签名判断。 |
| 原始同字节 ZIP 复制或解压到新路径 | ZIP/载荷 SHA、签名、旧封装证据 | 不因单纯复制重新签名；记录新位置 | 复核复制后 SHA与新路径布局；旧机器运行结论不扩展到新宿主。维护 seal 含绝对路径，不能随便改写成已在新位置验收。 |
| 相同载荷重新压缩 | 全部不变的文件 Hash和嵌入签名 | 新 ZIP SHA、size、seal及读回/引用证据 | 全成员和清单原字节读回；旧 ZIP SHA/外层证据失效。当前工具禁止覆盖旧封存输出。 |
| 只改包外研究文档 | 原产品所有字节/签名/ZIP/验收证据 | 新文档自身；若纳入新证据索引，更新该索引引用 | 不为文档重新构建或签名；不改原 seal/index/完成记录。 |
| 只改验证器/恢复工具 | 原 ZIP 与产品签名 | 新工具身份及改变范围的验证记录 | 测受影响检查/拒绝规则；如果改变信任恢复，重验该事务。原结果仍证明旧工具当时的观察，不能当作新工具已验证。 |
| 更换 Windows、信任策略、TSA 可达性或吊销状态 | 固定 ZIP/签名原字节 | 不因环境变化重签原包；记录新环境结果 | 实际签名/链/返回码重验；来源/加载变化补局部探测。旧主机信任结果不保证新环境。 |
| 改 application_id、release/data/cache 规则 | 原签名封装算法、未变供应商 | 受影响身份、PE、元数据、Hash与新封装 | 数据隔离/写边界/回退规则局部重验；原槽恢复证据不覆盖新规则。 |

历史负向测试可作为未改变机制的基线，包括拒绝未签、坏摘要、错误证书、缺失/失败时间戳、供应商漂移、额外成员、非法 ZIP 路径和不完整验收状态。改变其实现或边界时运行受影响的现有测试；不因新 timestamp 数字不同就重跑整个产品支持集。

## 13. 版本更新复用检查表

### 固定继承的机制

- [ ] 第一方显式白名单、SHA256 Authenticode、有效 RFC3161、严格 pin、供应商原字节。
- [ ] 输入身份与实际产物 Hash 分离；来源提交与冻结映射同时记录。
- [ ] 独立候选输入/构建/未签/签后目录；拒绝旧目录覆盖。
- [ ] 签后元数据受控固定；清单自排除；ZIP/seal/验收状态留在合适层级。
- [ ] 完整 app-local 依赖、私有 Runtime、相对布局、用户数据隔离。
- [ ] 全成员核验、安全解压、最终读回、失败显式记录、发生系统事务后精确恢复。

### 本版具体参数，更新前确认是否继续使用

- [ ] application_id/workspace_id、app_version、runtime_id、package/schema、包根和 PE 资源预期一致。
- [ ] 当前证书仍有效、私钥可用、DER/SPKI/subject/EKU 与公开材料一致。
- [ ] Qt/Python/CRT/GPU Runtime、工具绝对路径及工具 Hash仍由锁确定。
- [ ] 当前 TSA URL 可用并返回合格 token；不把旧 TSA 证书/时间戳 serial 硬编码为新结果。
- [ ] ZIP 容量/成员边界适合新包；Windows/GPU/driver 参数只是原受测环境。

### 每次重新生成并按实际结果记录

- [ ] 新 candidate_id；冻结映射/摘要和源码位置。
- [ ] 重算实际组件/build/release 身份，允许未受影响的值保持，不人工伪造变化。
- [ ] 构建产物及其 SHA；新签名字节/时间戳和签后 artifact SHA。
- [ ] 固定 release.json 及其 SHA；全载荷清单原字节及其 SHA；signed inventory SHA。
- [ ] 最终 ZIP、ZIP SHA/size、seal和新版本对应的验证/封存引用。

### 必须重新签名的对象

- [ ] 内容、链接结果、版本资源或图标改变的第一方 PE。
- [ ] 本次明确要求采用新发布者身份或新签名/token 的第一方 PE。
- [ ] 供应商文件不补签；JSON/模型/源码变化不等于需要用 SignTool 签它们。

### 必须重新验证的证据

- [ ] 新 PE 的密码学、DER/SPKI、RFC3161、TSA 链和 Windows 实际返回码。
- [ ] 新文件的来源/供应商保持，所有载荷 size/SHA及元数据身份关系。
- [ ] 新 ZIP 全成员/清单/外层 SHA和最终解压副本。
- [ ] 改动的加载/隔离机制所需短探测；发生临时信任操作时的恢复。
- [ ] 封存位置全部引用存在且 Hash正确，交付范围没有超出证据。

### 旧证据的使用判断

- [ ] 保留未变证书/依赖/拒绝规则/恢复机制的历史基线并注明来源。
- [ ] 旧 EXE/时间戳/ZIP 的具体成功记录只用于旧字节，不作为新文件检查结果。
- [ ] 不将旧 T1、旧主机兼容、旧 LOCAL_ACCEPTANCE/LOCAL_COMPLETE 复制成新版本通过。
- [ ] 输入、PE、供应商、元数据、清单或 ZIP 字节变化后，相关旧完成绑定失效；重新生成相应下游证据。
- [ ] 新流程关闭范围写为“签名与封装完成”；只有真实满足相应完整产品门禁才关闭产品任务。

## 14. 实现与证据索引

下列路径相对于项目根；本指南位于 `Plan`，链接可在当前仓库直接打开。

| 内容 | 主要实现/证据 |
| --- | --- |
| 冻结、构建、签名、元数据、清单、ZIP、状态门禁 | [tools/aime.py](../tools/aime.py)：`candidate_inputs`、`release_candidate`、`sign_candidate`、`signed_inventory`、`check_signed_payload`、`signed_zip`、`internal_archive_members`、`extract_internal_archive`、`local_candidate_transition`；[AIMe.ps1](../tools/AIMe.ps1) |
| 证书与密码学检查 | [SigningIdentity.ps1](../tools/SigningIdentity.ps1)、[SignatureChecks.ps1](../tools/SignatureChecks.ps1)、[signing-policy.json](../shared/signing-policy.json)、[PeReleaseChecks.py](../tools/PeReleaseChecks.py) |
| 组件输入和真实构建产物 | [ComponentMetadata.cmake](../workspace/cmake/ComponentMetadata.cmake)、[WriteComponentMetadata.cmake](../workspace/cmake/WriteComponentMetadata.cmake)、[WorkerRuntime.py](../tools/WorkerRuntime.py) |
| 运行身份与来源 | [RuntimeContext.cpp](../workspace/common/RuntimeContext.cpp)、[CoreRuntime.cpp](../workspace/src/CoreRuntime.cpp)、[main.cpp](../workspace/desktop/app/main.cpp)、[WorkerBootstrap.py](../workspace/benchmark/WorkerBootstrap.py) |
| 信任/恢复 | [SignatureTrustLab.ps1](../tools/SignatureTrustLab.ps1)、[CandidateRuntimeChecks.py](../workspace/tests/CandidateRuntimeChecks.py) 的 trust 观察能力；[最终 trust-result](../dist/local/dd05-20261007-01/evidence/local/trust-result.json) |
| 拒绝规则与状态测试 | [SignatureTests.py](../workspace/tests/SignatureTests.py)、[InternalZipTests.py](../workspace/tests/InternalZipTests.py)；[DD03 结果](../dist/local/dd05-20261007-01/evidence/DD03/result.json)、[状态门禁结果](../dist/local/dd05-20261007-01/evidence/tool-verification/state-gate-tests.txt) |
| 来源及封装读回 | [冻结候选状态](../dist/local/dd05-20261007-01/evidence/source/candidate-state-before-finalization.json)、[DD05 traceability](../dist/local/dd05-20261007-01/evidence/DD05/traceability-audit.json)、[DD06 archive readback](../dist/local/dd05-20261007-01/evidence/DD06/archive-readback-audit.json)、[签名结果](../dist/local/dd05-20261007-01/evidence/signing/result.json) |
| 最终层级 | [SEALED_CANDIDATE](../dist/local/dd05-20261007-01/SEALED_CANDIDATE.json)、[LOCAL_ACCEPTANCE](../dist/local/dd05-20261007-01/LOCAL_ACCEPTANCE.json)、[LOCAL_COMPLETE](../dist/local/dd05-20261007-01/LOCAL_COMPLETE.json) |

**【已证实】** 当前封存关键摘要如下；它们是历史基线参数，新版本必须记录自己的实际值。

| 对象 | SHA-256 |
| --- | --- |
| R01 规范化文件映射 | `e214973e92bf1624bde40ef324ef9b3dc2b275022fb5be856567560dcc2bbb60` |
| 签后 AIMe.exe | `be0772478df4844b30890ada37bbd8b69a0d126c3f8a745ed0606d5eb4ec3c23` |
| 签后 core/AIMeCore.exe | `c408775060e084a5ee07a6ec1ee2442df69b118ea57f448760793999e00308bf` |
| release.json | `e339ac89d119f49d76ff19163ad720dfed51f5a6ffd0ea55274ff0e449a73d89` |
| signed inventory 映射 | `d57c4c40f9e0b5547e348c796b214404763e8bc60456cf4cfd7259a2a12dda09` |
| ZIP 内 SHA256SUMS.json 原字节 | `a8fe8df7a2466c125128d4509b6e5711d670e610af47b332567e342cbdb14de5` |
| SEALED_CANDIDATE.json | `eca73e7024cb4f97b966514c64ef137c4cb7cc6dea041daf380726e5f98b0ca9` |
| LOCAL_ACCEPTANCE.json | `6e05186c2bfd87cc988e234bd0f70c431fa50eb3f07e3523449443646f9dae28` |
| LOCAL_COMPLETE.json | `c3239865ea7f2cbb487253c8adc6be2eed698f5ffe3b0539264981a1133c37b5` |
| 公开证书 DER | `c247ae46d97b2b679cd712e1bfe3da17191e974ceb472e9aeeedf44f26434444` |
| 公钥 SPKI DER | `ce4391c11dac82e231983b95bed5d060c587c7a7e4f37199d44b5c49dbcdd0c4` |

当前 thumbprint 为 `269BD31FCFB22F8A5A5327A1F258F4E197289815`；subject 为 `CN=AIMe v2 Development Signing`；有效期为 `2026-10-06T10:16:05Z` 至 `2028-10-06T10:26:05Z`。两项时间戳分别为 `2026-10-06T23:47:10Z`、`2026-10-06T23:47:15Z`，来自当时实际 DigiCert responder；这些时间与 TSA 身份不能复制成以后版本的结果。
