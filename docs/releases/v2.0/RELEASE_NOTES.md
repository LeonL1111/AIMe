# AIMe v2.0.0

Windows x64 完整目录 ZIP，包含 Qt 6 Widgets + C++ 桌面控制面板、独立 C++/CUDA Core 和按需私有 Python Benchmark。完整解压后从 `AIMe.exe` 启动，保留整个程序目录。

此预发布归档已完成本机验收的 2.0 候选，状态为 `local-complete`。产品内部版本仍为 `v2.0`；外部分发验证尚未完成。

## 版本身份与下载

- candidate_id：`dd05-20261007-01`
- release_id：`v2.0-b6ba85bbd339d21a4`
- 产品源码提交：`cac922ebbad16dfd25994f4b52777198e6d07f82`
- 包外验收工具提交：`ad70a779ce91697d60121d22c5a065dc6e7ad257`
- ZIP：`AIMe-v2.0-win-x64-dd05-20261007-01.zip`
- 大小：`219185964` 字节
- SHA256：`31d0f93eaf65ae03ac2af52b931c886567cb4c2b1db5c32c2898c59090fdf790`

下载 Assets 中的完整 ZIP 与同名 `.sha256` 文件。GitHub 自动生成的 Source code 仅包含源码，运行所需的冻结资源和模型位于完整运行 ZIP 中。

## 验证范围

本机 Windows 11 x64 build 22621、RTX 4060 Laptop GPU、驱动 581.94。最终产品源码 55 项 CTest 与包外验收工具 39 项回归通过；Qt 内部 8 个条件 skip 的范围保留在版本资料中。

真实临时标准用户普通部署、三轮生命周期、Benchmark、错误恢复、资源复核、签名 T0/T1/T2、旧→新→旧版本回退及账户/Profile/Root/权限/进程恢复通过。本次上传重新核对既有 ZIP SHA256、3614 项载荷和 95 项封存材料，沿用原封存字节。

包使用开发 Authenticode 身份与 RFC3161 时间戳。独立 Windows、更多 GPU/driver、第三方环境、公众代码签名、SmartScreen/公共信誉及许可扩展验证仍待外部分发阶段完成；实际游戏效果和长期稳定性需要后续使用观察。

## 维护资料

- [版本资料与六份计划索引](https://github.com/LeonL1111/AIMe/blob/v2.0.0/docs/releases/v2.0/README.md)
- [版本维护规范](https://github.com/LeonL1111/AIMe/blob/v2.0.0/docs/MAINTENANCE.md)
- [版本记录](https://github.com/LeonL1111/AIMe/blob/v2.0.0/CHANGELOG.md)
- [签名与发布封装工作流](https://github.com/LeonL1111/AIMe/blob/v2.0.0/Plan/AIMe_Signing_Release_Workflow.md)
- [14 份精选诊断日志及来源/Hash 索引](https://github.com/LeonL1111/AIMe/tree/main/docs/releases/v2.0/logs)

Assets 中的 `AIMe-v2.0-validation-logs.zip` 和同名 `.sha256` 文件归档上述日志。副本统一换行并处理本机项目根路径；原始封存保持不变。日志作为本版补充验收资料单独提交，产品标签与运行包字节保持固定。

后续升级使用独立分支、升级 Issue、Pull Request、新候选和新版本标签；每版保留验证范围、Hash 和上一版回退入口。许可证按根、workspace 及第三方组件的各自范围适用。
