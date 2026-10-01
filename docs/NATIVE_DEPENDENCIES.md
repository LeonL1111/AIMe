# AIMe v2.0 原生库冻结输入

冻结日期：2026/10/01。来源与源码指纹见 [native-dependencies.lock.json](../shared/native-dependencies.lock.json)，检查入口为 [DependencyChecks.py](../tools/DependencyChecks.py)。构建接口由 shared/third_party/CMakeLists.txt 提供，所有代码来自项目内的冻结目录。

| 库 | 版本 | 用途与适用许可原文 |
| --- | --- | --- |
| minizip-ng | 4.0.10 | 原生 ZIP 读取，zlib 许可，minizip-ng/LICENSE |
| zlib | 1.3.2 | Deflate，zlib/LICENSE |
| bzip2 | 1.0.8 | BZip2，bzip2/LICENSE |
| liblzma / XZ | 5.8.4 | ZIP LZMA，xz/COPYING.0BSD；COPYING说明各目录许可 |
| zstd | 1.5.7 | ZIP Zstandard，采用 zstd/LICENSE 的 BSD 条款；保留其双许可材料 |
| spdlog | 1.17.0 | 显式有界/轮转日志，spdlog/LICENSE 的 MIT 条款 |
| bundled fmt | 12.1.0 | 沿用 spdlog 原包，原许可在 fmt/bundled/format.h 中 |

五个 GitHub 项目从维护者仓库的固定 tag 获取，记录实际 commit、归档 SHA-256 和官方 URL；bzip2 采用 sourceware 官方 1.0.8 档案。源码副本合计1,768项，其中1,766项逐字节与归档匹配，另2项为记录在锁内的Git属性适配；无硬链接、符号链接或目录联接。GitHub API的tag验证状态作为来源证据记录，不冒充本机已建立GPG信任。归档存于本根build/dependency-downloads/A05，本地运行输出和缓存不提交。

本仓库设置core.autocrlf=false，并将spdlog/zstd的Git属性设为-text，保留原CRLF/LF文件字节；DependencyChecks在构建前可核对checkout指纹。原上游Markdown标题和空白由精确的Git属性规则处理，库代码保持。

按项目规则排除 minizip 测试中的公开私钥 test/test.pem，以及 zstd CLI 测试的两个符号链接；锁记录原路径、Hash和用途。它们不参与当前库构建，相关上游测试资源不完整，不能据此宣称已运行上游完整测试。原库/头文件/许可字节保持；bzip2的标准七文件静态目标由项目适配，因为上游1.0.8不提供CMake工程。

## 冻结构建接口

- 全部采用 Release 静态库，MSVC /MD，与当前Qt/Core动态CRT方式一致；外部fmt关闭。
- minizip自动获取、强制获取、兼容旧API层、PKWARE/AES/OpenSSL加密、32位文件API及上游测试CLI关闭；只建立读取所需的原生API。
- zlib/bzip2/liblzma/zstd来自本地target，通过项目生成的package配置连接，禁止从主机其他库或pkg-config回退；所有缺失压缩后端使configure失败。
- 保留ZIP64，消费端允许方法0/8/12/14/93；库后端还具有其他通用能力，正式Reader必须在A26执行方法白名单、成员/路径/大小/Hash/schema限额及拒绝策略。自动恢复由调用者明确设为0，探测已覆盖该调用。
- 库源码中附带的命令行工具、examples、上游测试和benchmark均不构建，不参与发行；依赖子目录的安装规则从应用安装中排除。
- spdlog采用bundled fmt、Windows宽字符文件名、禁止默认logger和子进程继承日志文件句柄；实际应用在后续任务设置size/count/队列等限额。

## 验证

在A04锁定MSVC/SDK/CMake/Ninja的子进程环境中，使用闭合本地代理地址执行离线configure。CMake展开trace没有执行下载/git/curl/wget动作，压缩后端与关闭项均检查；配置无警告。库及最小集成探测编译通过。

tools/dependency-probe使用私有Python标准zipfile生成的Store/Deflate/BZip2/LZMA/Zstandard五份ZIP读取夹具，全部解码为原字节；日志探测验证256字节上限、两份轮转文件。CTest通过。探测输出和日志位于build/verification/A05，不是新的用户CLI产品，也不替代A26的完整分析包安全验收。

```powershell
& './shared/runtime/r2/python/python.exe' -I -B -X utf8 './tools/DependencyChecks.py'
& './shared/runtime/r2/python/python.exe' -I -B -X utf8 './tools/DependencyChecks.py' --self-check
```

后续A06把同一本地target图接入四个应用preset；A26实现正式分析包Reader，A29收集实际第三方notices与静态库来源。原GPU/Input/模型、Qt和工具版本保持各自既有锁。
