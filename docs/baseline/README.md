# AIMe v1.23 保护基线

冻结日期：2026/10/01（Asia/Shanghai）。实施任务：A01。参考根：`D:/AIMe`；证据根：`D:/AIMe2.0/docs/baseline`。

本基线为 v2.0 迁移提供字节身份、功能对应和受控输入。技术主线为 [详细设计](../../Plan/AIMe_v2.0_Detailed_Design.md)，任务实时状态见根目录 MISSION_CONTROL.md。设计文档中的“未实施”描述保留其定稿时含义。

## 三种来源

| 来源 | 已核实身份 | 使用边界 |
| --- | --- | --- |
| Git HEAD / v1.23 tag | 均为 `2392cdce25fa78faecd411d6dcb012a54da9008e` | 保留历史；不能用提交号替代未提交文件的字节身份 |
| 当前工作区 | workspace 的123项全部与 VERSION.json 及发行源码快照一致；README.md、tools/AIMe.ps1、tools/aime.py 已有未提交修改 | A02采用已冻结的当前维护工具，保留本地更新与显式上传边界；tools/WorkflowChecks.py 为既有未跟踪工具 |
| 发行源码和二进制 | versions/v1.23/source 的123项 SHA 与 VERSION.json 一致；app/AIMe.exe 与 build/bin/Release/AIMe.exe 同字节 | 发行 EXE 的来源以旧版本元数据、匹配的源码快照和旧检查记录共同描述；本轮没有重新编译 |

所有既有 Git 状态、选定文件在 HEAD 中的 SHA、当前 SHA 和发行快照 SHA 均记录于 [baseline_manifest.json](baseline_manifest.json)。未跟踪设计报告/需求文件的名称也保留；不把它们当作新的业务源码改动。

## 保护输入

- 12,665个参考文件逐字节SHA-256冻结，覆盖源码、工具、CLI11、契约、模型、Runtime、发行载荷及必要历史证据。
- `shared/r1.json` 的12,129项与实际Runtime/模型集合及SHA全部一致。锁内还包含旧工具/legacy资源；这是完整来源盘点，A03仍须确定必要运行资源闭包，不能将全部盘点文件视为v2入包需求。
- 主EXE SHA-256：`67a00c7ebc89ed3b058ad2d3c5b8e9f73e825dd430ef929fe2bd75f0833a4618`。
- 固定模型 SHA-256：`7ffcbb6137ad9993832c58a58046ed32949ee3beb1e29f5d48ba8ced11d593ef`。
- 模型契约 SHA-256：`256b07b084cef4d56cc20e35624e4dddcca18f45176ca07bd7938a090b42299b`。
- 参数清单 SHA-256：`5f9dfc1fdae53f8da073ed9b4b7656ca457be9bcda08dd12bde97bec802794cc`。
- 默认参数规范SHA-256：`916FBB4BFEE8D67D4E8200EC69919D447938B25C344977B61C602A132DB7F65A`。

[build_identity.json](build_identity.json)保存旧工具路径/版本/SHA、编译器记录和选定CMake字段。已复用Git、现有Python3.14.3、CMake3.31.6-msvc6、Ninja1.12.1；旧编译器记录为MSVC19.44.35223.0与CUDA12.9.86。v2工具锁、Qt6.11.3准备分别属于A04，不在A01安装或升级工具。

## 验收输入

| 文件 | 内容与来源 |
| --- | --- |
| acceptance_inventory.json | 从原源码提取的129项/11模块/五页索引、PanelSettings默认值、热键映射、Benchmark草稿键、CSV顺序、阈值、包成员及JSON字面字段索引 |
| FEATURE_MATRIX.md | 24个可追踪验收项、输入/期望、原检查参考和v2接入任务 |
| fixtures/TRACKING_PARAMETERS.json、MODEL_CONTRACT.json | 原始字节副本；旧编码/换行随字节身份保留 |
| fixtures/default_profile.json、default_profile.canonical.txt | 原Profile codec从清单默认值生成；固定合成时间；完整129项参数及规范文本 |
| fixtures/profile_vectors.json | 浮点/规范SHA黄金向量及未知、缺项、类型、范围、int64越界拒绝向量；期望错误码来自原codec |
| fixtures/ui_vectors.json | 身体高度转换、热键规范化/拒绝、九个预览命令及默认Benchmark草稿；纯函数合成输入 |
| fixtures/benchmark_vectors.json | 原百分位插值、合成Raw Input左键边沿、合成性能采样的输入与完整期望；不声称为硬件测量 |
| fixtures/csv/*.csv | 六类原CSV字段顺序与原UTF-8 BOM编码的空数据黄金头 |
| fixtures/original_test_vectors.zip | 原顶层Python/C++测试源码及PolyForm许可的逐字节副本，用作已有受控输入/断言的迁移参考；其中历史路径须在对应任务适配后执行 |
| original_check_commands.json | CTest已注册17项原命令，以及原GPU smoke/构建命令；A01未执行这些业务检查 |

六类CSV列数依次为：metrics170、tracking_trace192、tracking_episodes32、selection_candidates73、acquisition_trace84、raw_input_trace25。全字段、顺序和包内成员可由JSON直接检索。run字面字段索引只列可静态识别的键；原完整writer源码SHA和测试源码共同保护其动态结构，不能把字面键索引冒充完整JSON Schema。

Benchmark旧格式仍保留 `aimer.v1.23.analysis-package.v1` 与 `aimer.v1.16.performance.v1` 的含义。旧结果的四族/指标版本为null；B01才冻结新四族1.0.0契约。合成黄金值的解释来源是本基线内的原worker SHA。

## 验证与历史记录

重新核对冻结来源、所有原SHA和受控向量：

```powershell
& 'D:\AIMe\shared\runtime\r1\python\python.exe' -I -B 'D:\AIMe2.0\docs\baseline\baseline.py' verify
```

验证器只读取旧根，并在原输入Hash一致之后加载原codec/纯函数作为oracle；禁用pyc写入。它检查Profile规范SHA、正反例错误码、五页/模块/参数计数、CSV集合和顺序、UI和Benchmark黄金值、原测试源码ZIP字节及交付文件封存Hash。旧根/fixture失配返回非零，不能自动重建或覆盖已冻结基线。

本轮验证原始结果位于 `D:/AIMe2.0/build/verification/A01/`；[A01.json](A01.json)记录完成条件、输入身份、交付SHA、验证方式和下一任务。该校验脚本只针对A01来源和格式一致性，复用标准Git/hashlib/zipfile；不启动GPU、Core、输入输出或GUI。

旧运行记录来自2026/09/29：两次GPU smoke分别记录320与149次推理，panel_connected、self_test、shutdown_ok、port_released为true，exit_code为0。旧测试目录仍有BenchmarkTests、ControlPanelTests、TrackingProfileTests三项失败记录；后续源码曾修订，但本轮未重新执行全部原测试，不能声明全套通过。

A01证明字节身份和迁移比较依据。v2功能、GPU、Qt、DPI、进程、长期运行和发行验证仍由其对应原子任务实际执行。原命令保留用于比较，其中GPU smoke可能写旧版配置/缓存；v2验证先适配独立context，不直接运行旧根维护入口。

## 文件与状态边界

根目录和两个参考根均未找到AGENTS.md文件；本轮遵循用户聊天提供的完整AGENTS指令。这不影响A01的哈希/向量完成条件。

证据只包含文件身份、公开契约、默认值、合成向量和测试源码。没有复制旧版data、活动Settings、维护者活动Profile、缓存、凭据、私钥或原始运行日志。Runtime锁中供应商自带的公开测试证书文件只记录路径和SHA，不提取证书/密钥内容。

本目录是直接相关的技术文档/正式测试夹具，未来可按单一目的纳入A02仓库；build/verification与MISSION_CONTROL属于本地状态，不提交。A01没有建立v2仓库、复制运行依赖或上传；下一项是A02。
