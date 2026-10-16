# BenchmarkPage

`aime::desktop::BenchmarkPage` 是 Benchmark 页的 Qt Widgets 配置与会话视图，嵌入 MainWindow 的滚动区域。复用 BenchmarkResultsView 读取当前和历史报告。

## 公开方法

| 方法 | 行为 |
| --- | --- |
| `explicit BenchmarkPage(QWidget *parent = nullptr)` | 创建十字段编辑器、操作按钮、会话/保护/进度、报告视图；采用父对象 ownership |
| `void bind(BenchmarkCoordinator &coordinator, ProfileCoordinator *profiles, ControlClient &client, std::function<QString()> startBlocker)` | 单次绑定 QPointer 服务引用和启动阻塞原因函数；空字符串表示宿主条件就绪，连接配置、状态、报告信号 |
| `bool hasUnsavedDraft() const noexcept` | 本地配置是否有未保存编辑 |
| `bool saveDraft()` | 异步请求 ProfileCoordinator 保存原草稿；返回接受结果，完成通过服务 changed 通知 |
| `void render()` | 根据实际会话、文件事务、Core 租约与启动阻塞原因更新控件和辅助说明 |

## 交互与依赖

开始按钮附近持续显示当前启动条件；连接、草稿、暂停、录制、比例、配置和会话文件状态均沿用实际服务门禁，不自动继续 Core。开始先校验完整配置；有本地修改时等待保存成功再请求启动，草稿失败保留编辑与错误。草稿可在 Core 离线时保存。开始/停止/保存动作在页面顶部，会话信息先于配置表单；小窗口通过滚动访问完整内容。

启动准备与活动会话禁用配置编辑；停止只在协调器确认归属后启用。页面显示权威 session/实例、PID、更新时间、输出和实际 Core 租约。匹配当前连接实例时显示当前 Core 版本与运行 Profile SHA。暖机/记录阶段使用真实进度和剩余时间，其余活动阶段使用忙碌状态。报告信号加载目录内 analysis_package.zip；“打开输出目录”交给 QDesktopServices，系统失败显示明确错误。历史报告入口保持独立可用。

目标显示为“CT 头部 / T 头部”，选择项数据保留原测试草稿值（`CT Head` / `T Head` 或旧技术 ID）；加载与保存不因中文显示转换原值，worker 参数仍由协调器按原映射生成。

控件有对象名、字段可访问名称、选择/复制与键盘焦点。QWidget 必须在 GUI 线程使用。借用服务采用 QPointer；父对象拥有控件。文件、网络和进程操作通过服务，报告读取由自身异步 Reader 执行。

## 使用示例

```cpp
#include "BenchmarkPage.hpp"

void bindBenchmarkPage(aime::desktop::BenchmarkPage &page,
                       aime::desktop::BenchmarkCoordinator &coordinator,
                       aime::desktop::ProfileCoordinator &profiles,
                       aime::desktop::ControlClient &client) {
    page.bind(coordinator, &profiles, client,
              [&profiles] { return profiles.canResume() ? QString{} : QStringLiteral("请先确认配置已保存。"); });
}
```
