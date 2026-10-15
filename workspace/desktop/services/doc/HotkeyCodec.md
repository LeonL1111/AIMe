# HotkeyCodec

`hotkeyDisplayOrder` 仅定义热键页面的配对阅读顺序；字段数组和 `trackingTriggerIndex` 仍定义事务及持续触发身份。布局可换行，不能用显示位置推断执行动作或触发索引。

原生热键规范化接口，依赖Qt Core，复用v1.23前端按键、none及同主键冲突规则。SettingsStore校验保存格式，Core HotkeyManager负责全局检测。

| API / 类型 | 行为 |
| --- | --- |
| `HotkeyOption` | field、command、label为稳定字段、原命令、中文标签 |
| `hotkeyOptions` | 暂停、恢复、CT头部、T头部、切换头身自适应、切换按键跟踪、跟踪触发（按住）的固定映射 |
| `HotkeyValues` | 七个QString，顺序与hotkeyOptions一致；trackingTriggerIndex明确指定持续触发项 |
| `HotkeyTrigger` | Windows虚拟键码、规范名称和是否允许单独使用 |
| `hotkeyTriggers()` | 不可变按键集合的常量引用 |
| `hotkeyTriggerName(int)` | 规范主键名；未知键返回空字符串 |
| `normalizeHotkey(QString, bool allowPrimaryMouse = false)` | 最多64个UTF-8字节；空/none/未设置归一为none，按Ctrl、Alt、Shift、主键排序；只有跟踪触发开放Mouse1/Mouse2，非法输入抛std::invalid_argument并携带原因 |
| `normalizeHotkeySet(HotkeyValues)` | 规范化全部绑定，拒绝主键重复，包括修饰键不同的情况 |

Mouse3/4/5、F1–F24、Numpad数字和运算键可单独使用；跟踪触发还允许Mouse1/Mouse2裸键或修饰组合。其它动作拒绝鼠标左右键。字母、数字、导航键需要修饰键；Escape、Windows键、多主键、重复token及原Windows保留组合拒绝。Ctrl/Control保持原别名规则；LBUTTON/RBUTTON规范化为Mouse1/Mouse2。接口不发送TCP或写Settings。

“切换按键跟踪”是一次按下切换当前运行模式的离散动作；“跟踪触发（按住）”是在模式开启时持续按住的条件。切换动作不写盘，绑定与运行偏好由用户显式配置事务保存。无有效触发键时开启被拒绝，暂停及录制、配置、Benchmark保护条件保持。

## 使用示例

```cpp
#include "HotkeyCodec.hpp"
#include <stdexcept>

bool validateDraft() {
    try {
        const aime::desktop::HotkeyValues draft = {QStringLiteral("control+f9"), QStringLiteral("F10"), QStringLiteral("Mouse4"), QStringLiteral("none"), QStringLiteral("none")};
        return aime::desktop::normalizeHotkeySet(draft)[0] == QStringLiteral("Ctrl+F9");
    } catch (const std::invalid_argument &) { return false; }
}
```
