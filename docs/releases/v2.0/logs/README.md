# AIMe 2.0 精选诊断日志

以下 14 份日志来自已完成的候选 `dd05-20261007-01`，用于正式验收资料与后续故障诊断。原始材料保存在本机封存目录；这里的副本统一为 UTF-8/LF，本机项目根替换为 `<项目根>`。原始与副本 SHA256、用途和来源映射见 [INDEX.json](INDEX.json)。路径替换后的副本不能代替原验收索引中绑定的原始字节。

| 仓库内准确路径 | 用途 |
| --- | --- |
| `docs/releases/v2.0/logs/DD02/candidate-tests.log` | 候选校验 11 项测试 |
| `docs/releases/v2.0/logs/DD02/compatibility-tests.log` | 兼容性 3 项测试 |
| `docs/releases/v2.0/logs/DD02/runtime-source.log` | r2 来源清单校验 |
| `docs/releases/v2.0/logs/DD03/signature-policy-tests.log` | 签名策略 6 项测试 |
| `docs/releases/v2.0/logs/DD03/zip-tests.log` | ZIP 与真实签名副本 8 项测试 |
| `docs/releases/v2.0/logs/DD04/signed-copy-checks.log` | 签名副本与恢复相关 8 项测试 |
| `docs/releases/v2.0/logs/DD05/ctest-preset.log` | 最终产品源码 55 项 CTest |
| `docs/releases/v2.0/logs/signing/R07-runtime.log` | 签名前运行核验 |
| `docs/releases/v2.0/logs/signing/signed-runtime.log` | 签后运行核验 |
| `docs/releases/v2.0/logs/signing/core-attempt-1.log` | Core 实际签名记录 |
| `docs/releases/v2.0/logs/signing/desktop-attempt-1.log` | 桌面实际签名记录 |
| `docs/releases/v2.0/logs/tool-verification/rollback-input-tests.txt` | 包外回退输入工具 39 项回归 |
| `docs/releases/v2.0/logs/tool-verification/root-registry-tests.txt` | Root 注册表恢复工具 37 项回归 |
| `docs/releases/v2.0/logs/tool-verification/state-gate-tests.txt` | 最终状态门禁回归 |

已对全部副本执行 Gitleaks 扫描，未发现凭据；逐文件检查未出现账户 SID、用户目录、邮箱、密码、令牌或私钥正文。签名日志中的证书名称及指纹属于公开验证信息。完整标准用户运行、信任恢复原始日志包含本机身份与路径，保留在本地封存。

记录反映当时实际执行结果。55 项 CTest 的总体通过包含 Qt 内部条件 skip，具体范围见 [版本验证说明](../README.md)。
