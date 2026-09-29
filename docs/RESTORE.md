# 从私有仓库恢复测试版本

需要已登录并有仓库权限的 GitHub CLI、Git 和支持分卷 7z 的解压工具。使用现有 `D:\DevTools\7-Zip\7zr.exe` 即可。不要把恢复操作覆盖到正在编辑的目录；先保存现有工作。

1. 在空的目标目录取得源码：`gh repo clone LeonL1111/AIMe D:\AIMe`，然后 `git -C D:\AIMe checkout v1.23`。其他版本替换标签即可。
2. 下载该标签的 Release 附件：`gh release download v1.23 --repo LeonL1111/AIMe --dir D:\AIMe\build\restore`。
3. 用 PowerShell `Get-FileHash -Algorithm SHA256` 检查 ZIP 与同目录 `SHA256SUMS.json` 中的摘要；不一致时停止。
4. 用 `Expand-Archive` 把 `AIMe-v1.23.zip` 解压到 `D:\AIMe`。版本文件应在 `versions\v1.23` 下。
5. 打开该版 `VERSION.json`，读取 `shared_release`；用 `gh release download <该标签> --repo LeonL1111/AIMe --dir D:\AIMe\build\restore\shared` 下载全部共享分卷。逐项对照 `shared_assets` 校验 SHA-256 与大小。
6. 执行 `7zr.exe x <AIMe-shared.7z.001的完整路径> -oD:\AIMe`。分卷必须同目录且齐全；运行时和模型应解压到 `shared` 下。逐文件清单为 Git 中的 `shared\r1.json`。
7. 双击 `versions\v1.23\LaunchAIMe.cmd`。GPU 缓存会在该版本 `data` 中重新生成；不会从旧项目读取缓存或配置。

运行要求：Windows x64、兼容的 NVIDIA 驱动、程序原先所用的 Logitech 系统驱动。系统驱动不属于可复制的用户态运行环境；本迁移不安装或改动它们。只运行已有版本无需公共编译工具；重新编译还需原有 `D:\deps`、MSVC 14.44、Windows SDK、CMake/Ninja。

本地 `source` 快照不进入程序 ZIP。需要该快照时，以该版本标签中的 `workspace` 为准复制到 `versions\<版本>\source`，逐项对照 `VERSION.json` 的 `source_sha256`。标签恢复出的 Git 工作区是该版本的准确源码。

版本数据中的配置路径按 `D:\AIMe` 布局保存。若改用其他盘符或根目录，应将 `data\settings.json` 的 `tracking_profile_path` 改为同版本 `data\AIMeTrackingProfile.json` 的实际路径；模型与运行库路径由根目录自动解析。
