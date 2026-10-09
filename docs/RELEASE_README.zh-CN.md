# AIMe v2.1 本地发行包

发行身份、固定载荷阶段及实际组件摘要见 release.json，全载荷校验清单见 SHA256SUMS.json。包外封存记录提供清单自身和最终 ZIP 的 SHA256；包外本地验收索引记录实际验证范围及 local-complete 状态。仅有候选或 ZIP 不表示本地验收已完成。

第一方 AIMe.exe 和 core/AIMeCore.exe 使用开发自签名证书及 RFC3161 时间戳。公开证书和公钥 pin 位于 licenses/signing；它们用于核对来源与完整性。普通 Windows 可能报告不受信任根或 SmartScreen 提示，不能把摘要损坏、缺签、错证书或无效时间戳视为正常自签名结果。日常使用不需要导入开发根证书，也不修改系统安全配置。供应商 DLL/PYD 保持原字节和原签名状态。

本地验收结论绑定验收索引中的 Windows、GPU/driver 和实际产物。其他机器、更多版本、公共信誉、第三方环境及公开再分发条件属于后续 External Release Validation。长期游戏运行、控制效果和业务稳定性由实际使用继续观察。

将整个目录解压到新位置，启动唯一普通入口 AIMe.exe。保留 core、runtime、tools、models、contracts、defaults、licenses、Qt DLL 和插件目录的相对位置。支持中文和空格路径；程序目录可只读。不要只复制 EXE，也不要在程序、Core 或 Benchmark 仍运行时覆盖目录。

运行需要支持的 Windows x64、兼容 NVIDIA GPU 和驱动。私有 Python、Qt、推理库及合法 app-local MSVC CRT 已随包提供，普通启动无需开发 Qt SDK、系统 Python 或开发工具 PATH。系统 DLL、CUDA 驱动 nvcuda 和 NVML 由系统或驱动提供。首次启动处于暂停状态；加载并确认有效 Profile 后才可恢复运行。

设置、Profile、日志、Benchmark 和 GPU 缓存存储于 Windows LocalAppData 下 AIMe2/releases/<release_id>，独立于解压目录和开发数据。运行时实例凭据位于该数据域，勿向他人分享。GUI 关闭后的 Core 和 Benchmark 归属以界面当前说明为准；更新前先结束相关任务，解压到新目录，旧目录保留用于回退。

若 Windows 在界面出现前报告 Qt、OpenCV 或 CRT 缺失，请先对照 SHA256SUMS.json 确认完整解压及文件摘要，并检查系统安全软件的隔离记录。不要从随机网站补 DLL 或复制 System32 文件。GUI 可运行而 Core 启动失败时，查看界面错误代码和独立日志。GPU 或驱动要求不满足时，应修复运行环境后重试。

SHA256SUMS.json 包含全部载荷的相对路径、大小和 SHA-256，不包含自身。ZIP 摘要和验证记录随包外交付材料提供；清单用于核对完整性，来源真实性须通过受控交付渠道确认。第一方签名状态以实际 PE、release.json 中的候选阶段和包外验证记录为准。开发签名使用自签名身份，普通系统可能报告不受信任根；公开证书和公钥摘要见 licenses/signing，安装不要求导入根证书。

供应商许可、公开来源、对应 Qt 源码下载地址、原始签名状态及供应商 SHA-256 见 licenses。Qt 动态库允许依照其许可替换，替换后的运行环境需另行验证。应用采用 PolyForm Noncommercial 1.0.0，模型和 NVIDIA 组件受各自许可约束；任何对外分发或 Benchmark 外部披露须通过对应发布门禁。
