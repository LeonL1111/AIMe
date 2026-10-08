# AIMe 2.0 版本资料

此版本完成本机验收，状态为 `local-complete`。GitHub 标签为 `v2.0.0`，产品内部版本为 `v2.0`；Release 使用 Pre-release 表示外部分发验证尚未完成。

## 下载与启动

从 [GitHub Release](https://github.com/LeonL1111/AIMe/releases/tag/v2.0.0) 下载 `AIMe-v2.0-win-x64-dd05-20261007-01.zip` 和同名 `.sha256` 文件。完整解压到新目录，从包内 `AIMe.exe` 启动，保留整个程序目录。源码下载不包含运行所需的完整冻结依赖和模型。

```powershell
Get-FileHash -Algorithm SHA256 .\AIMe-v2.0-win-x64-dd05-20261007-01.zip
```

| 项目 | 值 |
| --- | --- |
| candidate_id | `dd05-20261007-01` |
| release_id | `v2.0-b6ba85bbd339d21a4` |
| 产品源码提交 | `cac922ebbad16dfd25994f4b52777198e6d07f82` |
| 包外验收工具提交 | `ad70a779ce91697d60121d22c5a065dc6e7ad257` |
| 运行资源 | `r2` |
| ZIP 大小 | `219185964` 字节 |
| ZIP SHA256 | `31d0f93eaf65ae03ac2af52b931c886567cb4c2b1db5c32c2898c59090fdf790` |
| 载荷清单 SHA256 | `a8fe8df7a2466c125128d4509b6e5711d670e610af47b332567e342cbdb14de5` |

版本标签包含产品源码、后续验收工具修复及文档归档；产品字节的来源以上表中的冻结源码提交为准。上传时复用既有 ZIP，包内身份保持原值。

## 已完成验证

- 本机：Windows 11 x64 build 22621、NVIDIA GeForce RTX 4060 Laptop GPU、驱动 581.94。
- 最终产品源码 55 项 CTest 通过；Qt 内部有 8 个条件 skip，CTest 总体通过不代表全部内部路径运行。
- 包外验收工具 39 项回归通过。
- 真实临时标准用户普通部署、三轮生命周期、Benchmark、错误恢复、一次资源复核通过。
- 签名 T0/T1/T2、旧→新→旧版本回退、临时账户/Profile/Root/权限/进程及宿主恢复通过。
- 资源复核：句柄增量 8、线程增量 -2、Private Bytes 增量 1667072 字节，满足既有预算。

本地 `LOCAL_ACCEPTANCE.json` 绑定 95 项材料的 Hash，`LOCAL_COMPLETE.json` 保存最终状态，完整原始证据保存在 `dist/local/dd05-20261007-01/`。Git 中的版本资料与精选日志用于维护和诊断；完整证据索引的机器路径指向当时的本机封存。

精选的 14 份 2.0 测试、签名与工具日志及原始/副本 Hash 见 [日志索引](logs/README.md)。GitHub Release 同时提供 `AIMe-v2.0-validation-logs.zip` 及其 SHA256 文件；副本处理了本机项目根路径，原始封存保持不变。

此包使用开发 Authenticode 身份与 RFC3161 时间戳。独立 Windows、更多 GPU/driver、第三方环境、公众代码签名、SmartScreen/公共信誉及许可扩展验证仍属于外部分发验证；实际游戏效果与长期业务稳定性需要后续观察。

## 计划与维护入口

- [用户需求](../../../Plan/V2_PLAN_Prompt.md)
- [详细技术设计](../../../Plan/AIMe_v2.0_Detailed_Design.md)
- [收尾方案](../../../Plan/AIMe_v2.0_RMission.md)
- [详细实施设计](../../../Plan/AIMe_v2.0_Detailed_Design_1.md)
- [签名封装工作流](../../../Plan/AIMe_Signing_Release_Workflow.md)
- [签名复用指南](../../../Plan/AIMe_Signing_Release_Reuse_Guide.md)
- [版本维护规范](../../MAINTENANCE.md)

计划文档保留各自编写时的状态和设计背景，本版最终完成状态以此版本资料和封存验收结果为准。下一升级从新分支开始，生成新候选并保留本版本供回退。
