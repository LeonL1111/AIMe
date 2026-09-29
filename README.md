# AIMe

以 v1.23 为基线迁移到单一项目目录。此次不升级算法、模型、参数或依赖。所有新版本均为测试版本，GitHub 使用私有仓库的 Pre-release 保存可恢复附件。

## 启动与更新

双击 `versions\v1.23\LaunchAIMe.cmd` 启动该版本。面板和程序使用该版本的 `data`，模型和 Python 使用 `shared`。第一次加载模型可能需要生成 GPU 缓存。

只编辑 `workspace`。在 PowerShell 中运行：

```powershell
# 只做增量编译，不重新安装环境
powershell -ExecutionPolicy Bypass -File D:\AIMe\tools\AIMe.ps1 -Action build

# 更新源码后：编译、正常运行检查、继承配置、创建版本、同步 GitHub
powershell -ExecutionPolicy Bypass -File D:\AIMe\tools\AIMe.ps1 -Version v1.24

# 网络失败后重试同一个版本，不重新打包或生成提交
powershell -ExecutionPolicy Bypass -File D:\AIMe\tools\AIMe.ps1 -Action sync -Version v1.24
```

`-LocalOnly` 生成本地版本但暂不上传；`-Inherit <已有版本的data目录>` 可明确指定配置来源。默认继承最近一次生成版本的有效配置。已有版本不会被覆盖。失败的临时目录保留在 `build\staging`，检查后改名再重试；已生成的版本使用 `sync` 重试。

正常检查会打开面板、连接独立控制端口、验证固定模型、实际推理、关闭面板及退出；不运行全量 CTest，不代表已完成实战精度或性能验收。不要在此检查过程中手工操作该面板。

## 文件与依赖

| 路径 | 用途 |
| --- | --- |
| `AIMe.json` | 当前测试版本与共享环境编号的单一来源 |
| `workspace` | 唯一日常编辑的 C++、CUDA、Python、测试与源码文档 |
| `build` | 固定 CMake/Ninja 增量构建、临时打包和同步缓存；不提交 |
| `shared/runtime/r1` | Python 3.14.3/Tk、模型工具 Python 3.11.9、推理运行库、驱动辅助工具 |
| `shared/models` | 原模型、转换来源与历史元数据 |
| `shared/third_party` | 固定 CLI11 2.4.2 与辅助探测工具源码 |
| `shared/r1.json` | 共享依赖逐文件 SHA-256 清单 |
| `versions/<版本>` | 不直接编辑的源码快照、程序、配置、运行数据与版本清单 |
| `tools`、`docs` | 统一维护入口、迁移与恢复说明 |

构建继续读取 `D:\deps` 的 CUDA 12.9、OpenCV 4.13.0、ONNX Runtime 1.25.1、TensorRT RTX EP，以及 `D:\VSBuildTools` 的 MSVC 14.44、CMake、Ninja。**维护脚本不安装、不修改公共编译环境。** NVIDIA 显卡驱动、Windows SDK、Logitech 系统驱动继续由系统提供。

内部 `aimer.*` 配置/协议标识及 v1.23 数据格式保留。新测试版本号不自动改变参数或配置格式。模型、运行库内容变更时使用新的环境编号，保留旧环境及其清单；旧版本仍引用旧编号。

## 同步和恢复

源码位于 `main` 和对应版本标签，重复源码快照不上传。每版上传程序 ZIP 与校验清单；共享依赖单独上传分卷 7z（每卷 900 MiB），未改变的共享依赖不重复打包上传。`VERSION.json` 记录源码提交、依赖附件名、SHA-256、模型与程序哈希。每次上传前检查仓库私有性；已有不匹配标签或附件会停止操作，不强推、不覆盖。

恢复步骤见 [docs/RESTORE.md](docs/RESTORE.md)，迁移范围、已验证内容与待清理目录见 [docs/MIGRATION.md](docs/MIGRATION.md)。`MISSION_CONTROL.md`、日志、缓存、凭据和原始测试数据不上传。

## 许可证范围

保留原仓库根目录 MIT LICENSE 及已有 Git 历史。迁入的程序源码沿用 `workspace/LICENSE` 中的 PolyForm Noncommercial 1.0.0；第三方组件沿用各自许可证。根目录许可证不改变迁入代码与第三方组件原有的许可条件。
