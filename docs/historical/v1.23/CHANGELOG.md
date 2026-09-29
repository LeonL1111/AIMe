# AIMe V1.23 变更记录

## 2026/08/09 · 头身自适应与交付收口

### 运行算法

- 以冻结 V1.22 源码为唯一基线，建立完全隔离的 V1.23 源码、构建、运行数据和 Benchmark 路径。
- 将固定模型的四个原目标映射为同阵营身体/头部类别；功能默认关闭，关闭时保持 V1.22 单类别行为。
- 新增确定性人物观察融合：严格几何门限、一对一最小成本配对、`0.08` 身份歧义门禁，以及
  High/Low/Shadow 权限分离。
- 新增 Body/HeadFallback 人级区域状态机。身体缺失连续两帧后切头、身体恢复连续两帧后切回；
  自动区域切换保持 Track ID，真实人物接管仍创建新 Track。
- 区域切换通过 `aim_anchor_revision` 清理旧区域 Kalman/OCM/ORU、观察器速度和控制器待执行历史，
  首帧仅使用受限位置伺服，不继承旧区域速度前馈。
- 身体瞄点高度范围为自上而下 10%～90%，默认 28%；参数继续使用完整 129 项 Tracking Profile 事务。

### 状态、控制面板与 Benchmark

- 修复 `LaunchAIMeControlPanel.cmd` 的纯 LF 换行导致 `cmd.exe` 在启动 Python 前报语法错误；启动器固定使用 CRLF，并加入回归检查。
- `get_status`、Tracking/Acquisition Trace、候选诊断和调试预览统一输出实际身体/头部区域、配对、
  切换原因、区域 revision 和固定算法修订号。
- 在既有五页控制面板的“运行与状态”页增加“其它功能”模块；保留四个原目标、热键、Benchmark、
  回滚和锁语义，不新增独立配置系统。
- Benchmark 四类 CSV、`run.json` 和报告保存完整 129 项参数快照、Profile SHA、配置 revision、
  身体/头部帧、区域切换及歧义配对；历史 Trace 明确标记 `LEGACY_NOT_REINTERPRETED`。

### 验收与交付

- 15 项功能矩阵、300 行候选性能门禁、clean-first Release x64 构建、CTest `17/17`、Python
  `py_compile 20/20`、CLI、固定模型 GPU、控制端口和实际后端 UI 主循环均通过。
- 双类别解码＋人物融合＋Tracker 相对关闭模式的 P95 增量为 `0.0102 ms`，低于 `0.5 ms` 门限；
  每帧一次解码，候选溢出为 0。
- 最终源码清单为实际可复现的 `115/115`。相对 V1.22 的 112 项，净增文件为
  `AimRegionPolicy.hpp/.cpp` 和 A1 已引入且测试依赖的 `AnalysisPackageFixtures.py`。
- 交付根未复制 V1.22 参数 ZIP、模型、DLL、Python 缓存、视频、CMake 产物或重解析点。
- 最终状态为 `release-candidate`、`implementation_complete=true`、`eligible=false`；
  `D:\almer\CURRENT_VERSION.txt` 保持不存在。

### 已知限制

- 头身配对基于模型框几何和短时身份，不包含 ReID。
- 完全重叠或完全不可观测遮挡不保证恢复原人物身份。
- 当前环境未提供真实 CS2 单目标、掩体遮挡/恢复和同阵营交叉场景，不宣称实战全局最优。
- V1.22 analysis ZIP 不直接导入 V1.23；首次启动只迁移当前活动 V1.22 JSON Profile。
