# ParameterTableModel 和 ParameterFilterProxyModel

源模型是 QAbstractTableModel，固定为清单顺序的129行；QSortFilterProxyModel 子类提供模块过滤、大小写不敏感搜索和排序。所有编辑通过稳定 name 进入 ParameterEditModel。

## 所有权和线程

两个类不可复制/移动，通常由 QTableView 父对象持有；编辑服务须覆盖视图的使用期。依赖 Qt Core/Gui 和原参数域，操作限于 GUI 线程。快照更新仅发出明确角色的 `dataChanged`，不会重置表格或关闭编辑器。

## 表格接口

`ParameterTableModel(ParameterEditModel &, QObject *)` 连接草稿更新。`rowCount` / `columnCount` 对有效父索引返回0，否则129/5。`data` 提供显示/编辑/辅助技术和元数据角色；`headerData` 提供水平标题；`flags` 只允许非只读草稿列编辑。`setData` 严格解析文本或类型 QVariant，失败返回false并保留文本，成功由原参数域校验。`editModel()` 返回服务引用；`editRejected(parameter, reason)` 报告解析错误。

| Column（底层int） | 内容 |
| --- | --- |
| `NameColumn` | 中文名称；完整 name 也在角色及工具提示中 |
| `CurrentColumn` | 运行快照值，尚无快照为“—” |
| `DraftColumn` | 有效草稿或失败原始文本 |
| `DetailsColumn` | 单位/坐标 |
| `StateColumn` | 输入错误、版本冲突、约束、只读/派生、草稿或未修改 |

`ColumnCount` 为5。

| Role（底层int） | 值 |
| --- | --- |
| `ParameterNameRole` | 稳定name QString |
| `SearchTextRole` | 名称、模块、单位、坐标、来源、说明与约束文本 |
| `ModuleRole` / `ModuleLabelRole` | 模块ID/中文名 |
| `TypeRole` | TrackingParameterType |
| `ReadOnlyRole` / `DirtyRole` / `ConflictRole` | bool |
| `CurrentValueRole` / `DraftValueRole` | bool、qlonglong或double；未读运行值为空 |
| `MinimumRole` / `MaximumRole` / `StepRole` | 可选清单数值界限 |
| `ValidationErrorRole` | 草稿约束/输入错误 |

Qt Display/Edit/Font/ToolTip 和 AccessibleText/Description 角色描述同一参数；辅助技术也能读取失败原文和输入错误。默认文本与其他17位浮点由原生 canonical 格式提供，int64不经double。字符解析拒绝双符号、尾随字符、分组符、整数溢出和非有限浮点。

## 代理接口

`ParameterFilterProxyModel(QObject *)` 使用动态排序/过滤。`setModuleId` / `moduleId` 设置/读取模块ID，空值表示全部；`setSearchText` / `searchText` 设置/读取大小写不敏感搜索。说明参加匹配，因此公式输入名称可能同时匹配派生参数。

`filterAcceptsRow` 使用源角色过滤；`lessThan` 按name排序，数值列先比较类型再按bool/int64/double比较，其他列按本地化文本比较。初始保持清单顺序，点击表头才排序。
