# AIMe v2.0 模式、实例与开发复用验收

A35 复用当前 CMake/Ninja、RuntimeContext、DataMigration、CoreInstance、WorkerControl 和开发同步工具。所有测试工作目录位于 v2 根目录的 `build` 下，v1.23 保持只读。

在项目根目录运行开发工作流检查：

```powershell
& .\shared\runtime\r2\python\python.exe -I -B -X utf8 .\tools\DevWorkflowChecks.py
& .\shared\runtime\r2\python\python.exe -I -B -X utf8 .\tools\DevWorkflowChecks.py --matrix
& .\shared\runtime\r2\python\python.exe -I -B -X utf8 .\tools\DevWorkflowChecks.py --core-cache
```

`--matrix` 要求四个受测源码文件没有已有修改，并拒绝解析到项目外的目标。它保存原字节，在 UI、Core、Python 和共享头中依次加入注释标记；每个案例验证真实 target 构建、组件/产物身份、Ninja explain、Runtime 与第一方复制计数，以及稳定的数据和 Cache 目录。每次恢复源码后重新构建，并确认组件来源身份恢复。每种 native target 连续两次无改动构建均须为零编译对象；Python 单独变化须不调用 CMake。源码并发改变会明确报错，保留原文件备份供恢复。

矩阵输出为 `build/verification/A35/incremental.json` 和独立 `matrix-*` 目录。UI/Core/Python 分别只同步一个对应产物，共享头只同步两个 native 产物；普通源文件修改不能重新收集或复制 Runtime。source-only Build 迭代保留已有持久字节，数据迁移规则通过独立 native 测试验证。

默认检查继续验证 Runtime 首次收集、再次复用、跨 channel 缓存、损坏/缺失供应商恢复、源摘要变化拒绝、单文件修复、Windows 锁文件、同步中断、重试、实际运行身份和不完整同步拒绝。它使用隔离目录，完整运行结束后回收本次临时目录。

`--core-cache` 在一个新 dev channel 中串行启动两次真实 Core，使用显式 context、私有 r2 依赖与最小进程 PATH。第一次须为冷缓存，第二次须复用同一 compatibility ID、generation/RTX 路径和实际 GPU/driver/库/推理描述符；两次都执行原 GPU correctness self-test。通过原生拥有的进程 HANDLE 等待退出，超时只结束本次创建的子进程。结果和错误留在独立 channel 目录及 `core-cache.json`；失败不会写成完成。

| 验收范围 | 当前测试和证据 |
| --- | --- |
| 四个实际 Build tree/target/组件来源 | BuildGraphChecks：gui-dev、dev、test-release、指定 full-release 候选 |
| UI/Core/worker 和共享依赖矩阵 | DevWorkflowChecks --matrix 的真实编译对象、Ninja explain、组件 ID 和复制次数 |
| dev 多个 Build 的稳定持久域 | RuntimeContext、DataMigration、矩阵数据/Cache 目录及持久字节 |
| dev/test/release 数据隔离 | RuntimeContext C++/Python、DataMigration、SettingsStore、ConfigurationService |
| 一次契约迁移、再次零迁移 | DataMigration 的原子迁移、备份、失败重试及重复调用断言 |
| 推理相同与不兼容 Cache | 两次真实 Core；CacheCompatibility 的输入、版本、库、driver、GPU、编译器与隔离根矩阵 |
| driver 描述符变化 | SHA、version 和 api_version 的受控 descriptor fixture 分别使 compatibility ID 改变；实际系统驱动保持原配置 |
| 旧版端口、身份和跨模式拒绝 | CoreInstance、ControlClient、CoreContextBoundary、RuntimeCliContract |
| PID/创建时间/EXE/HANDLE 与后台进程归属 | ProcessSupervision、WorkerControl、DevWorkflow 同步与查询失败测试 |
| lease、会话 UUID、输出域和活动实例 | WorkerControl；WorkerControlIntegrationChecks 的真实 Core/worker、过期 lease 和终态 UUID 重用拒绝 |
| GPU 硬件分时 | CoreInstance 的真实跨进程互斥检查；GPU 实机检查串行执行 |

CTest 从 `workspace` 使用 `ctest --preset test-release`；新增 driver fixture 后构建 `CacheCompatibilityTests`。硬件集成通过 `workspace/tests/WorkerControlIntegrationChecks.py` 运行，保留原附着 Core 并在测试结束后认证关闭精确自有实例。

验收以 `build/verification/A35/result.json` 的当前状态为准。A35 的模式/复用证据与签名双环境、最终 ZIP 和目标机长期运行证据分别保存；后续正式候选从最终当前输入重新形成。
