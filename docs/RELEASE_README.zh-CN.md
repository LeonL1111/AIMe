# AIMe v2.1.1 实机测试目录

本目录提供完整、可直接运行的实机测试载荷。实际版本、release_id、build_id、组件 SHA256 和依赖锁见 release.json；测试交付身份、源码提交与验证结果见随目录提供的《实机测试交付说明.md》。当 distribution_status 为 unsigned-internal-candidate 时，第一方程序尚未签名，阶段为 payload-ready/R07，等待用户完整实机验收。

licenses/signing 中的公开证书、身份和策略供后续授权签封使用；存在这些文件不表示当前程序已经签名。第一方实际签名状态以 PE 文件及 release.json 阶段为准。日常测试不需要导入开发根证书，也不修改系统安全配置；供应商 DLL/PYD 保持原字节和原签名状态。

软件验证、用户实机通过及正式签封是分别记录的状态。实际游戏输入、语音、跨屏和混合 DPI、长期运行及第三方环境需要用户按测试说明验证。本次目录不代表最终发行完成。实机通过并明确授权后，才进入指定基线回退适配、签名、时间戳和最终封装流程。

将整个目录保留在独立位置，启动唯一普通入口 AIMe.exe，无需命令行参数。保留 core、runtime、tools、models、contracts、defaults、licenses、Qt DLL 和插件目录的相对位置。支持中文和空格路径；程序目录可只读。不要只复制 EXE，也不要在程序、Core 或 Benchmark 仍运行时覆盖目录。

运行需要支持的 Windows x64、兼容 NVIDIA GPU 和驱动。私有 Python、Qt、推理库及合法 app-local MSVC CRT 已随包提供，普通启动无需开发 Qt SDK、系统 Python 或开发工具 PATH。系统 DLL、CUDA 驱动 nvcuda 和 NVML 由系统或驱动提供。首次启动处于暂停状态；加载并确认有效 Profile 后才可恢复运行。

设置、Profile、日志、Benchmark 和 GPU 缓存存储于 Windows LocalAppData 下 AIMe2/releases/<release_id>，独立于解压目录和开发数据。运行时实例凭据位于该数据域，勿向他人分享。GUI 关闭后的 Core 和 Benchmark 归属以界面当前说明为准；更新前先结束相关任务，解压到新目录，旧目录保留用于回退。

若 Windows 在界面出现前报告 Qt、OpenCV 或 CRT 缺失，请先对照交付完整性清单确认完整目录及文件摘要，并检查系统安全软件的隔离记录。不要从随机网站补 DLL 或复制 System32 文件。GUI 可运行而 Core 启动失败时，查看界面错误代码和独立日志。GPU 或驱动要求不满足时，应修复运行环境后重试。

未签目录的文件完整性清单随测试交付说明提供；SHA256SUMS.json 若存在，包含载荷相对路径、大小和 SHA-256，不包含自身。清单用于核对完整性，来源真实性通过受控交付渠道确认。最终 ZIP 摘要和封存记录仅在后续正式签封时生成。

v2.1.1 的主要改动包括：Logitech 默认检测与明确切换、稳定中文错误和源事件诊断、按住触发键才输出的可选跟踪模式、预览位置/DPI 与捕获重叠保护、中文热键语音提示。按键模式与语音默认关闭；暂停、捕获安全、后端可用性和配置事务保护独立生效。Windows 后端需要当次明确确认；输入效果未验证时仍显示待验证。

需要沿用旧设置时，在新版本中显式选择原 Settings 及其引用的唯一 Profile 导入，先检查草稿再应用。新 release_id 使用独立数据槽；保留原目录和旧槽，不直接覆盖旧文件。四种 X/Y 组合、原比例/校准、全部旧热键、自适应、录制和 Benchmark 应按实机说明逐项核对。

供应商许可、公开来源、对应 Qt 源码下载地址、原始签名状态及供应商 SHA-256 见 licenses。Qt 动态库允许依照其许可替换，替换后的运行环境需另行验证。应用采用 PolyForm Noncommercial 1.0.0，模型和 NVIDIA 组件受各自许可约束；任何对外分发或 Benchmark 外部披露须通过对应发布门禁。
