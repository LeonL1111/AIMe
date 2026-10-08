# AIMe 版本记录

## 待发布

下一版本在此记录新增、修复、兼容变化和验证范围；发布时移动到对应版本条目。

## v2.0.0 — 2026/10/08

产品内部版本：`v2.0`；候选：`dd05-20261007-01`；release_id：`v2.0-b6ba85bbd339d21a4`。

- Qt 6 Widgets + C++ 桌面控制面板，独立 C++/CUDA Core 与按需私有 Python Benchmark。
- 独立项目身份、开发及发行数据域，保留 v1.23 功能和参数契约的保护基线。
- 冻结依赖、组件来源、开发 Authenticode 签名与 RFC3161 时间戳、载荷 Hash 清单和完整目录 ZIP。
- 完成本机 DD01–DD10 验收、标准用户运行、版本回退和系统恢复，状态 `local-complete`。
- 纳入 2.0 需求、详细设计与签名封装流程，建立分支、标签、升级计划及发布归档规范。

本版本以 GitHub Pre-release 归档本机完成的候选。验证环境、Qt 条件 skip 和外部分发验证范围见 [2.0 版本资料](docs/releases/v2.0/README.md)。

## v1.23

既有版本基线与 Git 历史保留在 `v1.23` 标签；功能与保护资料见 [基线说明](docs/baseline/README.md)。
