# AIMe v2 开发签名身份

签名政策 `aime.v2.development-authenticode.v1` 的第一方白名单为 `AIMe.exe` 和 `core/AIMeCore.exe`。两者采用一致的开发身份；供应商 EXE/DLL/PYD 保留原始字节和原始签名状态。

`development.cer` 只包含公开证书。`development-identity.json` 记录证书 DER 的 SHA-256、公钥 SubjectPublicKeyInfo DER 的 SHA-256、代码签名 EKU、期限与轮换历史。SHA-1 thumbprint 仅用作 Windows 证书库和 SignTool 的准确查找标识，文件完整性摘要使用 SHA-256。

开发密钥由 Windows CNG 的 Microsoft Software Key Storage Provider 保管，采用 RSA 3072、SHA-256、不可导出策略和两年期限，位于开发账户的 CurrentUser/My。维护脚本使用开发机已安装的 PowerShell 7.5 或更新版本；它不进入用户载荷。首次初始化必须显式执行维护入口：

```powershell
& D:/AIMe2.0/shared/runtime/r2/python/python.exe -I -B -X utf8 D:/AIMe2.0/tools/aime.py signing-identity --initialize-signing-identity
```

日常只读核对使用相同命令的 `signing-identity`，省略初始化参数。候选预检同样核对本地证书与公开 pin；普通构建、GUI 和解压包不会创建证书。初始化复用已记录的准确身份，拒绝同名多证书、pin 不一致、私钥不可用、导出策略或 EKU/期限不符合的情况。本地选择配置位于 `build/local/signing-identity.json`，不纳入版本控制或发行包。

账户或系统丢失可能使不可导出密钥无法恢复。到期、丢失或泄露须显式轮换，发布新 CER/pin、适用日期和上一公钥 pin，不能用新密钥冒充原身份。本版本使用首次身份，上一公钥记录为空。

发布资源包含第一方名称、产品/文件版本、x64 架构、图标与 `asInvoker` manifest。资源检查只针对白名单第一方 PE，逐项验证版本、子系统、manifest 和嵌入图标字节。载荷中公开政策、CER/pin 和本文位于 `licenses/signing`。

自签名与公众 CA 信任不同。公开 pin 能用于核对开发身份，不保证 SmartScreen、公众系统或第三方策略接受。解压包不要求用户导入 Root/TrustedPublisher，也不自动修改信任存储。受控验证环境的公开 CER 信任设置属于 A32，届时须记录导入范围与恢复；普通干净环境应准确记录自签名链不可信状态，同时独立验证文件摘要、pin 和 RFC3161 时间戳。

签名编排采用锁定 Windows SDK SignTool、SHA-256 文件摘要和 RFC3161 时间戳。A31 形成资源及身份正确的未签候选，实际签名和双环境验证在 A32 执行，正式 Hash 清单及最终 ZIP 在 A33 执行。未签内部候选的状态由 `release.json` 明确标记。
