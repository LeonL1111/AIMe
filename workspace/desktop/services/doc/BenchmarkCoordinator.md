# BenchmarkCoordinator

会话终态、worker 真实退出、退出后发起的参数读取确认 `locked=false` 三个条件共同解除保护并允许发出报告。恢复 terminal 会话时同样核对 worker PID、创建时间与映像路径；仍存活的 worker 保持保护。已退出但没有可信 terminal 记录的会话保留保护并显示错误，不能用旧参数快照宣布租约释放。

授权 stop 使用独立 60000 ms 收尾期限：覆盖当前 worker 的 30000 ms 参数租约与有界结果收尾。超时结束 pending 状态并保留保护和进程归属，允许重新核对；不强制终止 worker。Core 停止仍使用独立 4000 ms 期限。

`aime::desktop::BenchmarkCoordinator` 将原 Benchmark 配置、四族合同协商、私有 Python worker、Core 保护与恢复连接到 Qt Widgets。统计与结果写入由冻结的原 producer 执行，报告由 BenchmarkResultReader 读取。

## 依赖与生命周期

`workerLogReady(const QString &sessionId)` 向诊断读取器提供已成功启动或经会话与进程身份校验的会话；切换 RuntimeContext 时发送空 ID，暂停旧 Worker 日志读取。日志读取不授予停止 Worker 的权限。

QObject 父对象拥有协调器、计时器和单线程 QThreadPool。ControlClient 以 QPointer 借用；RuntimeContext 和 LoadOptions 按值保存。WindowsChildProcess 保留 PID、创建 FILETIME 和映像路径对应的进程句柄。销毁等待正在执行的文件任务并关闭句柄；活动 worker 与 Core 的生命周期由会话管理。

所有公开方法与信号在 GUI 线程使用。文件任务只捕获值，冻结、Hash、路径与会话读写在单线程池执行，结果通过 Qt::QueuedConnection 返回。context generation 阻止旧读取覆盖新实例。

候选的 test 模式启动 worker 时显式传递已经验证的 LoadOptions.developer_root，供私有 Python 验证工作区归属和独立 test-data 路径；缺失时拒绝启动。release 模式继续使用包内路径与 Windows LocalAppData，不传递开发工作根。开发模式由其锁定 runtime 路径确定工作根。

## BenchmarkConfiguration

| 成员 | 类型 | 含义 |
| --- | --- | --- |
| `draft` | `QByteArray` | 原十个用户字段的 UTF-8 JSON |
| `arguments` | `QStringList` | 原 producer 命令行参数，保持字段与默认语义 |
| `durationSeconds` | `int` | 1–30 分钟换算为秒 |

## 公开方法

| 方法 | 行为 |
| --- | --- |
| `explicit BenchmarkCoordinator(QObject *parent = nullptr)` | 创建文件线程池、轮询与启动期限计时器 |
| `~BenchmarkCoordinator() override` | 等待文件任务结束，释放 QObject 资源和进程句柄 |
| `void bind(ControlClient &client, const RuntimeContext &context, const QString &contextFile, const LoadOptions &options = {})` | 单次绑定已验证环境；接收独立能力响应和实例身份，开始恢复轮询 |
| `void setContext(const RuntimeContext &context)` | 活动保护期间拒绝切换；清空旧身份、会话、输出和观察句柄 |
| `bool start(const QByteArray &draft)` | 校验配置/状态/身份，启用保护并请求采集能力；接受启动准备返回 true |
| `bool stop()` | 仅当前已验证 control_panel 活动会话可写原子停止请求；完成由 worker 确认 |
| `void refresh()` | 合并为一个在途文件读取，发现或校验当前实例会话 |
| `bool protectedSession() const noexcept` | 启动准备或活动会话是否保护运行与配置操作 |
| `bool preparing() const noexcept` | 启动能力/源码冻结准备是否在途 |
| `bool panelOwnedSession() const noexcept` | 当前准备、尚在等待首条记录的自有worker或已验证control_panel会话，可用于显示退出选项；不替代stop的授权检查 |
| `bool canStop() const noexcept` | 当前会话归属、阶段、文件任务及停止请求状态是否允许停止 |
| `bool canStart() const` | 绑定环境/连接/输出 context 就绪、文件任务与活动进程结束后允许启动；页面与 start 使用相同条件 |
| `QString startBlocker() const` | 同一启动门禁的具体原因；空字符串表示可启动，不替代 start 的配置、状态与身份复核 |
| `QString stateText() const` | 阶段/错误码、会话身份及已协商版本说明 |
| `QString outputPath() const` | 会话输出根或已确认的实际 run 目录 |
| `QByteArray sessionJson() const` | 最近已验证的权威会话记录副本 |
| `static BenchmarkConfiguration configuration(const QByteArray &draft)` | 校验十字段；无效输入抛出稳定错误码异常 |
| `static void validateCapabilities(const QByteArray &capabilities, const QByteArray &samplesDefinition)` | 验证 Core 五条原始采集流与冻结 samples 定义匹配 |
| `static void validateRuntime(const QByteArray &status)` | 要求运行、未暂停、Trace 未占用且两项倍率接近 1.000 |

配置保留场景、目标、时长、地图、武器、距离、帧率上限、分辨率、MSAA、FSR。目标支持 CT Head/ct_head 与 T Head/t_head；MSAA 为关闭/disabled、2x、4x、8x；FSR 为关闭/disabled、超高质量/ultra_quality、质量/quality、平衡/balanced、性能/performance。文本长度、控制字符、有限数、范围和原 Unicode 数字/空白语义均在启动边界校验。

## 信号

| 信号 | 接收方职责 |
| --- | --- |
| `void changed()` | 刷新阶段、操作可用性、进度与输出 |
| `void protectionChanged(bool active)` | 更新运行、Profile、基础设置及热键保护 |
| `void reportReady(const QString &directory)` | 从已验证目录加载 analysis_package.zip；保留的 worker 句柄确认退出后，每会话报告一次 |

## 外部通信与恢复

ControlClient 通过认证 loopback JSON/LF 请求 get_benchmark_capabilities；能力响应独立于 status。冻结源描述符、28 个文件、定义束与四族 reader/writer 支持均在启动进程前核对。dev 只冻结小型 producer 文件到当前实例 temp_root，发行使用包内 payload。私有 Python 以 -I -B -X utf8 启动，stdout/stderr 直接落独立文件。

UUID worker-context 绑定 namespace、实际 Core 实例/进程身份、producer 和输出根。恢复检查会话 schema、Core 与 worker PID/创建时间/映像路径、来源和输出路径；外部会话只能观察。停止文件另外绑定同一身份与新命令 UUID/时间。当前会话解除保护后才允许发现后续会话；worker 已退出但终态未知、活动记录遗留或记录缺失时保持当前归属及保护。扫描最多 4096 目录、每文件 1 MiB、累计 16 MiB，超过边界显示稳定错误。

面板已请求停止后收到 interrupted 终态，其停止原因属于预期收尾；真正 failed、未请求停止的异常中断及报告错误仍通知失败。中断终态本身不解除保护，仍需确认 worker 退出与租约释放后读取结果。

## 使用示例

```cpp
#include "BenchmarkCoordinator.hpp"
#include <QDebug>

void observeBenchmark(aime::desktop::BenchmarkCoordinator &coordinator,
                      aime::desktop::ControlClient &client,
                      const aime::runtime::RuntimeContext &context,
                      const QString &contextFile,
                      const aime::runtime::LoadOptions &options) {
    QObject::connect(&coordinator, &aime::desktop::BenchmarkCoordinator::changed,
                     &coordinator, [&coordinator] { qInfo() << coordinator.stateText(); });
    coordinator.bind(client, context, contextFile, options);
}
```
