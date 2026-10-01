# AIMe v2.0 源码基线与仓库

建立日期：2026/10/01。项目根：`D:/AIMe2.0`。分支：`codex/v2.0`。

通过 Git 对 `D:/AIMe` 的 v1.23 标签进行本地 fetch，继承提交 `2392cdce25fa78faecd411d6dcb012a54da9008e` 及其祖先历史；新 `.git` 保存自己的对象、索引和配置。只接入历史对象，没有复制旧仓库配置或设置远端。

源文件按 [A01冻结清单](baseline/baseline_manifest.json) 独立复制：workspace123项、当前维护工具3项、CLI11源码240项，以及原根LICENSE和.gitattributes，共368项。workspace内的AIMeTrackingProfile.json已核对为清单默认参数模板；旧版data、活动Settings/Profile和Runtime属于其他目录，不作为源码输入。

源码来源映射及本次维护工具适配的原/新SHA见 [SOURCE_BASELINE.json](SOURCE_BASELINE.json)。123项workspace和240项CLI11源码保持A01字节身份；工具采用冻结的当前工作区版本，保留本地build/version规则。aime.py增加未配置仓库的明确拒绝，WorkflowChecks.py覆盖拒绝发生在外部调用之前，测试临时目录归本根build。

v2项目身份为application_id=AIMe2、version=v2.0、runtime=r2，workspace_id在AIMe.json生成后稳定保留；业务Profile/参数schema仍沿用原v1.23契约。r2身份不表示Runtime已准备；独立Runtime/模型复制是A03。

根.gitattributes保留`* -text`，保护原参数/模型契约及源码SHA。原3个ONNX Runtime小型导入库属于已追踪源码输入，保留普通Git blob。新增Markdown/JSON使用UTF-8无BOM/LF；原契约与复制源码保留字节。

build、dist、Runtime/模型、日志、缓存、密钥及MISSION_CONTROL属于本地/生成状态，按.gitignore排除。A01.json是本地单项实施记录；正式基线契约、比较向量和测试源码ZIP可作为技术资料纳入版本控制。详细设计继续保存在现有Plan目录。

当前保留原CMake和参考Python工具源码，运行路径/实例/私有worker接入按后续原子任务实施；A02的验证范围是复制身份、路径/文件独立性、Git历史/分支、维护工具授权边界和旧根保护，不以此宣称Qt、GPU或业务构建已通过。
