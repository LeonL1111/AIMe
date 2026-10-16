# AIMe v2.1.2

Windows x64 桌面项目，采用 Qt 6 Widgets + C++ 控制面板、独立 C++/CUDA Core 和按需私有 Python Benchmark，交付完整目录 ZIP。

## 源码与技术主线

唯一项目根为本目录，唯一 CMake 源根为 `workspace`。最新本地签名交付见 [v2.1.2 版本资料](docs/releases/v2.1.2/README.md)，各版下载、源码与验证范围见 [版本索引](docs/releases/README.md)，保护基线为 [v1.23 基线资料](docs/baseline/README.md)，来源与仓库约定见 [SOURCE_BASELINE.md](docs/SOURCE_BASELINE.md)。

| 路径 | 用途 |
| --- | --- |
| AIMe.json | v2.1.2、r2、application_id 和稳定 workspace UUID |
| workspace | 隔离 CMake targets/presets、Qt 桌面入口、Core、参数及原测试源码 |
| tools | 维护入口 AIMe.ps1、aime.py、WorkflowChecks.py 和 RuntimeChecks.py |
| shared/runtime/r2、shared/models | 独立冻结的 GPU/Input/Python 运行资源与固定模型 |
| shared/r2.lock.json | 运行资源 SHA、来源、原 PE/签名及许可索引 |
| shared/toolchain.lock.json | Qt 6.11.3、MSVC/Ninja/SDK/CUDA 与官方 CRT 输入指纹 |
| shared/native-dependencies.lock.json | 原生 ZIP/压缩/spdlog/bundled fmt 源码与静态构建选项 |
| shared/third_party/CLI11 | 原已冻结 CLI11 2.4.2 源码和许可 |
| docs/baseline | 保护输入、原功能矩阵和受控比较向量 |
| Plan | 详细设计和用户需求 |
| build | 四个 preset 的隔离构建目录和本地验证输出 |

默认分支 `main` 保存维护基线，各版本源码保存在对应的 `codex/v2.1`、`codex/v2.1.1`、`codex/v2.1.2` 分支及版本标签中。项目保留 v1.23 Git 历史，沿用独立 r2、固定模型副本及 Qt 6.11.3 和构建工具/官方 CRT。来源、许可及验证范围见 [RUNTIME_SOURCES.md](docs/RUNTIME_SOURCES.md) 和 [TOOLCHAIN_SOURCES.md](docs/TOOLCHAIN_SOURCES.md)。四个 preset 支持公共库、Qt 桌面和独立 Core 的选择构建，维护入口提供 dev-build、dev-prepare、dev-sync、dev-run，操作见 [BUILD.md](docs/BUILD.md)。桌面提供七页界面、运行与停止、设置和 Profile、快捷键、Benchmark 及报告；各版功能与兼容变化见 [CHANGELOG.md](CHANGELOG.md)。

源码及版本资料维护于 [GitHub 仓库](https://github.com/LeonL1111/AIMe)。分支、版本标签、升级计划、验证与回退流程见 [版本维护规范](docs/MAINTENANCE.md)，各版变更见 [CHANGELOG.md](CHANGELOG.md)。产品构建与签名封装沿用本地维护入口。

显式 `release-candidate` 维护命令冻结独立输入并构建完整候选载荷，签名、ZIP 封存与本地验收流程见 [RELEASE_CANDIDATE.md](docs/RELEASE_CANDIDATE.md)。用户普通入口为包内 `AIMe.exe`。

## 下载与版本归档

最新运行包为 [AIMe v2.1.2 本地签名交付](https://github.com/LeonL1111/AIMe/releases/tag/v2.1.2)。下载完整运行 ZIP 及同名 SHA256 校验文件，解压后保留完整目录结构，双击包内 `AIMe.exe`；启动默认暂停。签名使用开发 Authenticode 身份和 RFC3161 时间戳，发布者链与独立外部分发验证范围见版本说明。

| 版本 | 下载 | 状态 |
| --- | --- | --- |
| v2.1.2 | [Release](https://github.com/LeonL1111/AIMe/releases/tag/v2.1.2) | 本地签名交付，Pre-release |
| v2.1.1 | [Release](https://github.com/LeonL1111/AIMe/releases/tag/v2.1.1) | 完整未签历史测试包，Pre-release |
| v2.1 / v2.1.0 | [Release](https://github.com/LeonL1111/AIMe/releases/tag/v2.1.0) | 完整未签历史测试包，Pre-release |
| v2.0 / v2.0.0 | [Release](https://github.com/LeonL1111/AIMe/releases/tag/v2.0.0) | 已完成本地验收的签名候选，Pre-release |

各版源码、候选和包摘要见 [版本索引](docs/releases/README.md)。GitHub 自动生成的 Source code 下载对应标签源码；可运行产品使用 Release 中的完整运行 ZIP。

候选 `dd05-20261007-01` 已完成 DD01–DD10，状态为 `local-complete`，release_id 为 `v2.0-b6ba85bbd339d21a4`。下载、固定 Hash、验证范围与计划索引见 [2.0 版本资料](docs/releases/v2.0/README.md)，完整 ZIP 保存于 [GitHub Release](https://github.com/LeonL1111/AIMe/releases/tag/v2.0.0)。本机完整证据继续保存于 `dist/local/dd05-20261007-01/`。最终源码 55 项 CTest、包外验收工具 39 项回归、真实标准用户三轮运行与资源复核、T0/T1/T2、完整版本回退和宿主恢复均通过；Qt 内部条件 skip 的具体范围保留在验收索引中。

本地验证范围为 Windows 11 x64 build 22621、RTX 4060 Laptop GPU 与驱动 581.94。后续实际游戏效果与长期稳定性由使用观察；外部分发前按设计补独立环境、GPU/driver、公众签名与信誉及许可范围验证。

## 许可证

根目录 [LICENSE](LICENSE) 为 MIT；迁入程序沿用 [workspace/LICENSE](workspace/LICENSE) 中的 PolyForm Noncommercial 1.0.0；CLI11 和其他第三方组件保留各自许可。各目录许可范围分别适用。
