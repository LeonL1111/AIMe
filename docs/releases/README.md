# AIMe 版本与下载

最新运行包为 [v2.1.2 本地签名交付](https://github.com/LeonL1111/AIMe/releases/tag/v2.1.2)。下载 Release 附件中的完整运行 ZIP 与同名 SHA256 校验文件，核对摘要后解压并保留完整目录结构，运行包内 `AIMe.exe`。GitHub 自动生成的 Source code 下载用于源码归档。

| 版本 | 运行交付 | 包构建源码 | 版本资料 |
| --- | --- | --- | --- |
| [v2.1.2](https://github.com/LeonL1111/AIMe/releases/tag/v2.1.2) | 开发 Authenticode 签名及 RFC3161 时间戳，Pre-release | [`8ab1036`](https://github.com/LeonL1111/AIMe/commit/8ab103610f43dc9f4e9e83a82922c1ea204784a3) | [身份、摘要与验证范围](v2.1.2/README.md) |
| [v2.1.1](https://github.com/LeonL1111/AIMe/releases/tag/v2.1.1) | 完整未签历史测试包，Pre-release | [`876caac`](https://github.com/LeonL1111/AIMe/commit/876caacd895bfca58936417b94dda504e7fdf8c8) | [身份、摘要与验证范围](v2.1.1/README.md) |
| [v2.1 / v2.1.0](https://github.com/LeonL1111/AIMe/releases/tag/v2.1.0) | 完整未签历史测试包，Pre-release | [`58bdf8f`](https://github.com/LeonL1111/AIMe/commit/58bdf8ffdeba40e701f98ccb7045d39976e1aee0) | [身份、摘要与验证范围](v2.1.0/README.md) |
| [v2.0 / v2.0.0](https://github.com/LeonL1111/AIMe/releases/tag/v2.0.0) | 已完成本地验收的签名候选，Pre-release | 本版资料中的冻结输入 | [v2.0 本地验收与下载](v2.0/README.md) |

## 源码迭代关系

v2.1 → v2.1.1 → v2.1.2 的原始提交依次继承，完整历史分别保存在 `codex/v2.1`、`codex/v2.1.1`、`codex/v2.1.2`。版本标签固定各自下载包所对应的源码或仅追加文档的归档提交；包构建源码另在版本资料中明确列出。

`v2.1.0` 标签绑定 `58bdf8f`，该版本分支继续保留至 `d68842e` 的后续迭代。`v2.1.1` 标签绑定 `d6aaae4`，相对包构建源码 `876caac` 只有三项文档差异。`v2.1.2` 标签绑定 `8ab1036`，与现有签名 ZIP 的冻结源码一致。

## 验证与兼容范围

每版附件提供独立 ZIP、SHA256 和 `BUILD_PROVENANCE.json`，记录实际候选、构建源码及包摘要。旧版归档保留原交付运行文件，v2.1 在 ZIP 中附加全文件清单；v2.1.1 保留原清单。v2.1.2 直接复用封存签名 ZIP。

各版验证结论以对应版本资料为准。开发签名结构和时间戳检查通过不代表发布者链受 Windows 信任，也不替代独立机器、GPU/驱动、游戏效果或长期稳定性验证。Pre-release 表示当前实际验证与交付范围。

运行资源、模型和第三方组件分别适用包内许可。历史技术材料及部分旧包说明保留当时的机器路径，完整运行、信任和恢复原始日志在本地封存。版本维护规则见 [MAINTENANCE.md](../MAINTENANCE.md)。
