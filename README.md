# AIMe v2.0

Windows x64 桌面项目，采用 Qt 6 Widgets + C++ 控制面板、独立 C++/CUDA Core 和按需私有 Python Benchmark，交付完整目录 ZIP。

## 源码与技术主线

唯一项目根为本目录，唯一 CMake 源根为 `workspace`。当前实施与本地验收依据为 [详细实施设计](Plan/AIMe_v2.0_Detailed_Design_1.md)，技术契约见 [详细技术设计](Plan/AIMe_v2.0_Detailed_Design.md)，保护基线为 [v1.23 基线资料](docs/baseline/README.md)，来源与仓库约定见 [SOURCE_BASELINE.md](docs/SOURCE_BASELINE.md)。

| 路径 | 用途 |
| --- | --- |
| AIMe.json | v2.0、r2、application_id 和稳定 workspace UUID |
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

当前已建立独立源码根和 `codex/v2.0` 分支，保留 v1.23 Git 历史，冻结独立 r2 和固定模型副本，并锁定 Qt 6.11.3 及构建工具/官方 CRT。来源、许可及验证范围见 [RUNTIME_SOURCES.md](docs/RUNTIME_SOURCES.md) 和 [TOOLCHAIN_SOURCES.md](docs/TOOLCHAIN_SOURCES.md)。四个 preset 支持公共库、Qt 桌面和独立 Core 的选择构建，维护入口提供 dev-build、dev-prepare、dev-sync、dev-run，操作见 [BUILD.md](docs/BUILD.md)。桌面提供五页导航、运行与停止、设置和 Profile、快捷键、Benchmark 及报告，使用方式见 [GUI_SHELL.md](docs/GUI_SHELL.md)。

维护操作默认只在本地执行。GitHub 上传需要用户当次明确授权和专门的仓库配置；当前 `repository` 为 null，Git 没有配置远端。

显式 `release-candidate` 维护命令冻结独立输入并构建完整候选载荷，签名、ZIP 封存与本地验收流程见 [RELEASE_CANDIDATE.md](docs/RELEASE_CANDIDATE.md)。用户普通入口为包内 `AIMe.exe`。

## 当前本地交付

候选 `dd05-20261007-01` 已完成 DD01–DD10，状态为 `local-complete`，release_id 为 `v2.0-b6ba85bbd339d21a4`。完整 ZIP、SHA256、公开签名身份、验收索引和原始证据保存于 `dist/local/dd05-20261007-01/`，操作与验证范围见该目录的 `交付说明.md`。最终源码 55 项 CTest、包外验收工具 39 项回归、真实标准用户三轮运行与资源复核、T0/T1/T2、完整版本回退和宿主恢复均通过；Qt 内部条件 skip 的具体范围保留在验收索引中。

本地验证范围为 Windows 11 x64 build 22621、RTX 4060 Laptop GPU 与驱动 581.94。后续实际游戏效果与长期稳定性由使用观察；外部分发前按设计补独立环境、GPU/driver、公众签名与信誉及许可范围验证。

## 许可证

根目录 [LICENSE](LICENSE) 为 MIT；迁入程序沿用 [workspace/LICENSE](workspace/LICENSE) 中的 PolyForm Noncommercial 1.0.0；CLI11 和其他第三方组件保留各自许可。各目录许可范围分别适用。
