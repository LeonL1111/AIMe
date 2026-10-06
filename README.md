# AIMe v2.0

Windows x64 桌面项目，采用 Qt 6 Widgets + C++ 控制面板、独立 C++/CUDA Core 和按需私有 Python Benchmark，交付完整目录 ZIP。

## 源码与技术主线

唯一项目根为本目录，唯一 CMake 源根为 `workspace`。实施依据为 [详细技术设计](Plan/AIMe_v2.0_Detailed_Design.md)，保护基线为 [v1.23 基线资料](docs/baseline/README.md)，来源与仓库约定见 [SOURCE_BASELINE.md](docs/SOURCE_BASELINE.md)。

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

当前已建立独立源码根和 `codex/v2.0` 分支，保留 v1.23 Git 历史，冻结独立 r2 和固定模型副本，并锁定 Qt 6.11.3 及构建工具/官方 CRT。来源、许可及验证范围见 [RUNTIME_SOURCES.md](docs/RUNTIME_SOURCES.md) 和 [TOOLCHAIN_SOURCES.md](docs/TOOLCHAIN_SOURCES.md)。四个 preset 支持公共库、Qt 桌面和独立 Core 的选择构建，维护入口提供 dev-build、dev-prepare、dev-sync、dev-run，操作见 [BUILD.md](docs/BUILD.md)。桌面已提供五页导航、Disconnected、紧凑布局和禁用动作说明，使用方式见 [GUI_SHELL.md](docs/GUI_SHELL.md)。业务接入和正式发行按后续任务实现。

维护操作默认只在本地执行。GitHub 上传需要用户当次明确授权和专门的仓库配置；当前 `repository` 为 null，Git 没有配置远端。

显式 `release-candidate` 维护命令冻结独立输入并构建完整未签候选载荷，流程见 [RELEASE_CANDIDATE.md](docs/RELEASE_CANDIDATE.md)。用户普通入口为包内 `AIMe.exe`；ZIP、签名和正式发布门禁按设计继续实施。

## 许可证

根目录 [LICENSE](LICENSE) 为 MIT；迁入程序沿用 [workspace/LICENSE](workspace/LICENSE) 中的 PolyForm Noncommercial 1.0.0；CLI11 和其他第三方组件保留各自许可。各目录许可范围分别适用。
