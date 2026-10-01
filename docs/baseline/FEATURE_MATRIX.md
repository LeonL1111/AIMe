# v1.23 功能与受控验收矩阵

冻结日期：2026/10/01。来源：详细设计第6.4节、原面板/worker及冻结的原测试源码。第6.4节的23个功能组在此将“启停控制”和“刷新”分别列出，形成24项可执行验收索引；功能范围保持一致。

表中“期望”是迁移验收要求；A01只完成其来源与输入冻结。旧测试源码见fixtures/original_test_vectors.zip，具体状态/参数全部字段见acceptance_inventory.json及原契约，不以缩写表代替字段定义。

| ID | 原功能与输入 | 原期望/比较依据 | 冻结输入与原检查 | v2任务 |
| --- | --- | --- | --- | --- |
| F01 | 连接、附着、自动启动 | 原启动选项/连接状态语义；v2增加身份握手与初始暂停 | ControlPanelTests.py、RuntimeCliContractTests.py；原Core/CLI源码SHA | A10–A12、A18 |
| F02 | 启动、停止、暂停/继续、重启 | shutdown/pause/resume原payload；重启先退出；不控制其他实例 | ControlPanelTests.py、原17项检查命令；原协议源码SHA | A11、A14 |
| F03 | 刷新与连接中断 | get_status刷新；运行状态与连接状态分开；不丢草稿 | ControlPanelTests.py；原状态字段索引 | A12–A14 |
| F04 | 基础设置、恢复默认 | PanelSettings ct_head/1.0/1.0/none；灵敏度下限0.001、强度0.5–1.5；恢复作用域明确 | acceptance_inventory.json panel_defaults；ControlPanelTests.py | A14、A17、A18 |
| F05 | ct/ct_head/t/t_head、灵敏度、强度、头身高度 | 原业务值；高度10/28/90映射0.4/0.22/-0.4；9与28.5拒绝 | ui_vectors.json；AimRuntimeTests.cpp | A14 |
| F06 | 连接/运行环境详情 | 原连接、运行环境字段及含义 | 原面板八组状态源码；ControlPanelTests.py | A13 |
| F07 | 性能/跟踪状态 | 原统计窗口/单位/计数；原字段顺序与含义 | benchmark_vectors.json performance；BenchmarkTests.py、AimRuntimeTests.cpp | A13 |
| F08 | 时延/采集状态 | 原模型/采集坐标及状态；不能以0代缺失值 | MODEL_CONTRACT.json、CoordinateTransformTests.cpp、BenchmarkTests.py | A13 |
| F09 | GPU优化/错误状态 | 实际GPU自检/错误字段；320输入/TopK300/FP16-FP32原含义 | build_identity.json旧smoke；ModelContractTests.cpp | A09、A13、A27 |
| F10 | 原生预览九项开关 | enabled及检测/轨迹/瞄点/获取范围/性能/时间戳命令保持 | ui_vectors.json九命令；DebugPreviewTests.cpp、ControlPanelTests.py | A21 |
| F11 | 129参数/11模块 | 稳定name、顺序、类型、默认、范围、派生/只读及重置规则 | TRACKING_PARAMETERS.json全条目；TrackingConfigTests.cpp、TrackingParameterManifestTests.py | A15、A16 |
| F12 | 编辑、暂存、取消、刷新、冲突 | dirty/base/runtime/revision分离；筛选不改变身份 | ControlPanelTests.py参数编辑与冲突断言 | A16、A18 |
| F13 | Profile应用与保存 | canonical SHA及CAS确认；运行应用与磁盘保存分开 | default_profile.canonical.txt、profile_vectors.json；TrackingProfileTests.py | A15、A17、A18 |
| F14 | Profile/分析包导入导出 | 原schema、manifest与Profile SHA、完整成员/大小/安全限额 | TrackingProfileTests.py、AnalysisPackageFixtures.py；原包成员清单 | A19、A20 |
| F15 | 参数锁、心跳、解锁 | 原30s租约/5s心跳；会话身份与原保护范围 | BenchmarkTests.py、BenchmarkSessionTests.py、原worker SHA | A25、A26 |
| F16 | trace与跟踪诊断 | 六CSV原字段/编码/时基和包关联；不缩减采样能力 | fixtures/csv全字段头；BenchmarkTests.py、AimRuntimeTests.cpp | A20、A25、A26、A34 |
| F17 | 热键录制、校验、取消、持久化 | none、组合键规范；重复修饰键/无触发键拒绝；Esc取消 | ui_vectors.json；ControlPanelTests.py | A22 |
| F18 | 日志展示、过滤、跟随、复制 | 原文本语义；显示1000条上限；独立生产者磁盘落盘 | ControlPanelTests.py；原面板日志模型源码SHA | A23、A28 |
| F19 | Benchmark草稿/开始/停止 | 十草稿键；原目标/时长/场景校验与14个PASS_LIMITS保持 | ui_vectors.json默认草稿、acceptance_inventory.json阈值；BenchmarkTests.py | A24–A26 |
| F20 | Benchmark保护/阶段/进度 | starting/preflight/warmup/recording/finalizing及实际终态；保护原因明确 | acceptance_inventory.json phase/verdict；BenchmarkSessionTests.py | A25、A26 |
| F21 | Benchmark结果、报告、打开目录 | 原数值/判定/包成员；旧来源不补造指标版本；格式迁移不改指标 | benchmark_vectors.json黄金值；BenchmarkTests.py；包/JSON字段索引 | B01–B04、A26 |
| F22 | 关闭面板后继续/重开恢复 | 已附着Core不会被worker正常收尾结束；活动会话继续 | BenchmarkSessionTests.py、ControlPanelTests.py；原收尾源码SHA | A11、A25、A26 |
| F23 | 旧配置导入、继承、回退 | 旧文件只读；新槽原子提交；不继承活动状态/Cache | TrackingProfileTests.py迁移与事务断言；原v1.22fixture只记录SHA | A19、A35、A38 |
| F24 | 模型/GPU/跟踪/输入能力 | 模型、参数、坐标映射和控制算法字节保护；原容差与自检含义 | ModelContractTests.cpp、CoordinateTransformTests.cpp、AimRuntimeTests.cpp；旧smoke身份 | A09、A34 |

原八组状态为连接、运行环境、性能、跟踪、时延、采集、GPU优化、错误。F01–F24已覆盖五个原页面；A34按实际业务闭环验收，A01不将界面或历史日志作为新实现验证。

原始测试源码包含既有更多边界输入，包括只读/派生参数、跨字段约束、ZIP安全、保存事务、资源采样、会话和统计数据不足；迁移时按对应原子任务提取/适配，原源码字节由基线和夹具ZIP共同校验。
