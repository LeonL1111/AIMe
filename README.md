# AIMe v2.0

Windows x64 桌面项目，采用 Qt 6 Widgets + C++ 控制面板、独立 C++/CUDA Core 和按需私有 Python Benchmark，交付完整目录 ZIP。

## 源码与技术主线

唯一项目根为本目录，唯一 CMake 源根为 `workspace`。实施依据为 [详细技术设计](Plan/AIMe_v2.0_Detailed_Design.md)，保护基线为 [v1.23 基线资料](docs/baseline/README.md)，来源与仓库约定见 [SOURCE_BASELINE.md](docs/SOURCE_BASELINE.md)。

| 路径 | 用途 |
| --- | --- |
| AIMe.json | v2.0、r2、application_id 和稳定 workspace UUID |
| workspace | 冻结复制的 Core、参数、模型契约、Python 参考工具和原测试源码 |
| tools | 维护入口 AIMe.ps1、aime.py、WorkflowChecks.py 和 RuntimeChecks.py |
| shared/runtime/r2、shared/models | 独立冻结的 GPU/Input/Python 运行资源与固定模型 |
| shared/r2.lock.json | 运行资源 SHA、来源、原 PE/签名及许可索引 |
| shared/toolchain.lock.json | Qt 6.11.3、MSVC/Ninja/SDK/CUDA 与官方 CRT 输入指纹 |
| shared/native-dependencies.lock.json | 原生 ZIP/压缩/spdlog/bundled fmt 源码与静态构建选项 |
| shared/third_party/CLI11 | 原已冻结 CLI11 2.4.2 源码和许可 |
| docs/baseline | 保护输入、原功能矩阵和受控比较向量 |
| Plan | 详细设计和用户需求 |
| build | 当前任务的本地验证输出；后续按 preset 隔离构建与数据 |

当前已建立独立源码根和 `codex/v2.0` 分支，保留 v1.23 Git 历史，冻结独立 r2 和固定模型副本，并锁定 Qt 6.11.3 及构建工具/官方 CRT。来源、许可及验证范围见 [RUNTIME_SOURCES.md](docs/RUNTIME_SOURCES.md) 和 [TOOLCHAIN_SOURCES.md](docs/TOOLCHAIN_SOURCES.md)。隔离 CMake targets 由 A06 实现；目前还没有可运行的 v2.0 GUI 或发行包。维护入口的后续开发构建工作流按 D02 接入。

维护操作默认只在本地执行。GitHub 上传需要用户当次明确授权和专门的仓库配置；当前 `repository` 为 null，Git 没有配置远端。

## 许可证

根目录 [LICENSE](LICENSE) 为 MIT；迁入程序沿用 [workspace/LICENSE](workspace/LICENSE) 中的 PolyForm Noncommercial 1.0.0；CLI11 和其他第三方组件保留各自许可。各目录许可范围分别适用。
