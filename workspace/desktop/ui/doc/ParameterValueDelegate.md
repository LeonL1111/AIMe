# ParameterValueDelegate

该 QStyledItemDelegate 依赖 ParameterEditModel、ParameterTableModel 和 Qt Widgets，为草稿列提供二态 QComboBox 以及完整 int64/double 文本编辑器。

| API | 行为 |
| --- | --- |
| `ParameterValueDelegate(ParameterEditModel &, QObject *)` | 引用页面编辑服务，通常由表格持有；服务须在编辑器使用期间存活 |
| `createEditor(parent, option, index)` | 拒绝无效/只读索引，按name开始编辑保护并创建类型编辑器 |
| `setEditorData(editor, index)` | 只初始化新编辑器一次，刷新不覆盖输入/选区；再次编辑失败文本时保持原文 |
| `setModelData(editor, model, index)` | 交给模型严格解析和校验；失败文本保留，有效值不被错误输入替换 |
| `updateEditorGeometry(editor, option, index)` | 采用视图提供的单元格几何位置 |

全部操作在GUI线程。类不可复制/移动，无额外信号或网络/文件接口；Qt父对象管理编辑器与验证器，编辑器销毁结束参数编辑保护。bool仅关闭/启用两个类型化选项；int64避免32位SpinBox限制；double采用C locale小数点/科学计数法，保留原规范精度，文本最多128字符。Enter校验提交，Escape取消活动编辑器；整页取消由编辑模型处理。

## 使用示例

```cpp
#include "ParameterTableModel.hpp"
#include "ParameterValueDelegate.hpp"
#include <QApplication>
#include <QTableView>

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    aimer::TrackingConfig config;
    aime::desktop::ParameterEditModel edit(config);
    aime::desktop::ParameterTableModel model(edit);
    QTableView view;
    view.setModel(&model);
    view.setItemDelegateForColumn(aime::desktop::ParameterTableModel::DraftColumn,
        new aime::desktop::ParameterValueDelegate(edit, &view));
    view.show();
    return app.exec();
}
```
