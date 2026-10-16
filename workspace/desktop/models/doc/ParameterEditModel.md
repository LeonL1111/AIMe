# ParameterEditModel

`aime::desktop::ParameterEditModel` 是 GUI 线程上的 QObject 服务，保存完整参数基线、当前 Core 快照、类型化草稿和无效原始文本。所有状态以清单 `name` 作身份，排序和筛选不改变它。

## 依赖和生命周期

依赖 Qt Core、TrackingConfig、ProfileCodec 与公共严格 JSON 解析器。MainWindow 持有参数配置，模型由 QObject 父对象管理；配置必须在模型的全部调用期间存活。类不可复制/移动，所有公开状态操作检查线程归属。服务不写文件、不发送网络命令、不递增本地 Core revision。

## 公共接口

| API | 行为 |
| --- | --- |
| `ParameterEditModel(TrackingConfig &, QObject *)` | 从清单默认值建立本地基线；运行值和 revision 尚未知 |
| `definitions()` / `modules()` | 按清单顺序提供当前133参数与11模块的元数据 |
| `baseValue(name)` / `currentValue(name)` / `draftValue(name)` | 返回只读类型值指针，缺项或尚无快照为空。修改状态后须重新获取指针 |
| `baseRevision()` / `currentRevision()` | 可选 uint64 Core revision，整数不经 double |
| `baseInstanceId()` / `currentInstanceId()` | 区分草稿来源与最新观察实例 |
| `hasRuntimeSnapshot()` / `runtimeConnected()` / `setRuntimeConnected(bool)` | 历史快照与当前连接分开，断线保留草稿和历史值 |
| `runtimeLocked()` | 返回最近接受的参数响应中的Core锁状态 |
| `hasActiveEditor()` | 是否仍有打开的参数编辑器，供操作/安全启动检查 |
| `draftValues()` / `currentValues()` | 提供完整只读值集合；运行快照未知时返回空指针。异步任务必须复制集合，不保留跨修改借用 |
| `isDirty(name)` / `dirtyCount()` / `dirtyNames()` | 合并类型值差异、派生值差异和失败文本 |
| `isReadOnly(name)` | 清单规定的只读状态 |
| `isConflicted(name)` / `hasConflicts()` | 有待修改内容且基线实例/revision与当前快照不同，或尚无已确认基线 |
| `valueText(name, value)` | 复用原生 canonical 格式，默认文本保持清单，非默认浮点为17位规范精度 |
| `invalidText(name)` / `hasInvalidText(name)` / `setInvalidText(name, text)` | 按 name 保存最多128字符的失败输入，不改变有效类型值 |
| `beginEditing(name)` / `endEditing(name)` | 编辑器打开期间保护完整基线；结束且无待修改内容时采用当前快照 |
| `setDraftValue(name, value)` | 严格区分bool/int64/double，拒绝未知、只读、非有限和越界值，按原规则重算派生值；成功清除该字段失败文本 |
| `validateDraft()` | 返回完整类型值/约束/失败文本校验，未修正输入不能应用 |
| `updateRuntimeSnapshot(instance, revision, values)` | 校验完整快照，拒绝零revision、同实例倒退、同revision不同值；有草稿或打开编辑器时仅更新运行快照 |
| `acceptRuntimeResponse(response, expectedInstance)` | 检查严格JSON、协议/实例、revision类型、清单和canonical SHA、133参数完整性，失败保留状态 |
| `acknowledgeApplied(instance, revision, submittedValues)` | 调用方核对CAS ack后确认提交值并重设完整基线，保留请求期间产生的新草稿/失败文本/编辑器。拒绝断线、其他实例、旧revision或同revision不同值，不覆盖更高外部版本 |
| `hasDraft()` | 包含逐字段修改和明确加载的完整跟踪草稿；完整草稿与基线相同也必须由用户应用或取消，字段修改计数不虚增 |
| `loadSavedDraft(values, explicitDraft = false)` | 校验完整保存值并作为启动草稿载入；已有草稿、无效文本或活动编辑器时拒绝。明确导入/默认恢复传true，保护完整用户意图，首次连接及后续快照不得自动覆盖 |
| `discardDraft()` | 显式取消数值及失败文本草稿，采用当前完整快照或默认基线 |

逐字段编辑允许暂时不满足跨字段组合约束；`validateDraft()` 会失败，完整 Profile 不能使用该组合。派生参数不能直接编辑。刷新不会把多个 revision 的值混合成基线，不会自动确认草稿。

## 信号和交互

`changed()` 通知表格/页面刷新；`editRejected(parameter, reason)` 给出受控错误；`editAccepted()` 在成功修改、显式取消或确认后无剩余草稿时清除错误提示。存在新失败文本时，确认提交不会清除它。页面的 `refreshRequested()` 交给 MainWindow 和 ControlClient 调度只读快照。类没有文件、网络或子进程接口。

## 使用示例

```cpp
#include "ParameterEditModel.hpp"
#include <QCoreApplication>
#include <cstdint>

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    aimer::TrackingConfig config;
    aime::desktop::ParameterEditModel edit(config);
    const bool ok = edit.setDraftValue("gmc.grid_size", std::int64_t{5});
    return ok && edit.validateDraft().ok() ? 0 : 1;
}
```
