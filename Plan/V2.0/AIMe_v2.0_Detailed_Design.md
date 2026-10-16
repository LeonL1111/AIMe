# AIMe v2.0 详细技术设计与实施蓝图

设计日期：2026/10/01（Asia/Shanghai）  
稳定参考基线：`D:/AIMe`，AIMe v1.23。  
正式工作根：`D:/AIMe2.0`。  
已确定技术方向：Qt 6 Widgets + C++；完整目录 ZIP。  
当前状态：详细设计已定稿；源码建立、迁移、构建、运行、签名和发布均属于后续实施。

本文是后续 Codex 实施的唯一技术主线。既有 [v1.24 架构决策报告](D:/AIMe/AIMe_v1.24_Architecture_Proposal.md:1) 与 [运行架构审计](D:/AIMe/PROGRAM_ARCHITECTURE_REPORT.md:1) 作为研究依据，新的产品版本直接为 **v2.0**。

## 1. 最终设计与保护边界

### 1.1 最终采用的方案

| 项目 | 确定设计 |
| --- | --- |
| 普通入口 | ZIP 根目录 `AIMe.exe`，Qt Widgets GUI，Windows GUI 子系统，asInvoker |
| 核心 | `core/AIMeCore.exe`，独立原生 C++/CUDA 进程，保留现有计算和控制实现 |
| GUI/核心协作 | 环回 TCP、UTF-8 换行 JSON；保留现有命令语义，增加 v2 实例身份与访问凭据 |
| 进程生命周期 | 薄 Win32 进程封装保存真实 HANDLE；Qt事件通知退出；Benchmark期间允许面板退出后继续运行 |
| 参数域 | 直接复用现有 TrackingConfig；原129参数、类型、默认值、规范哈希及Profile格式保持 |
| 设置持久化 | v2 Settings新契约；不可变Profile文档＋原子Settings引用，明确运行已应用/尚未保存状态 |
| Benchmark | 私有Python保留既有算法；采集格式、结果格式、指标定义、分析包独立版本；显式实例与不可变结果来源 |
| UI | 深色、克制的专业控制面板；五个现有Tab和主要操作习惯保持 |
| 运行依赖 | GPU/Input供应商文件独立复制；GUI、Core和Python各自满足早期DLL依赖 |
| 发行 | 一个完整ZIP，包含全部用户态运行文件；标准用户数据写LocalAppData |
| 签名 | 第一方PE统一开发Authenticode自签名；SHA-256摘要与RFC3161时间戳；供应商二进制原样 |
| 开发迭代 | 稳定workspace开发数据域，按兼容性复用Settings/Cache/Runtime；按target增量编译，不自动发行 |
| 更新/回退 | 正式候选冻结独立输入；完整新ZIP、停机切换、发行独立设置槽与缓存；继承时复制与校验 |

GUI与Core保持分进程，预览继续由核心的Win32窗口承担。Qt仅进入桌面target，不进入CUDA、推理或控制线程。

```mermaid
flowchart TD
    BASE["D:/AIMe：v1.23保护基线"] -->|"复制、校验、独立历史"| ROOT["D:/AIMe2.0：唯一v2工作根"]
    ROOT --> GUI["AIMe.exe：Qt Widgets/C++"]
    ROOT --> CORE["AIMeCore.exe：既有核心＋部署接入"]
    GUI <-->|"动态环回端口、实例身份、JSON"| CORE
    GUI --> CFG["Settings、Profile、状态与日志服务"]
    GUI --> BENCH["按需私有Python Benchmark"]
    BENCH <-->|"指定同一Core实例"| CORE
    CORE --> GPU["原OpenCV/ORT/TensorRT RTX/CUDA/模型"]
    CORE --> INPUT["原输入控制及系统后端"]
    CORE --> PREVIEW["原生Win32预览"]
    CFG --> DATA["独立用户数据、状态、缓存和结果"]
    ROOT --> PIPE["构建、依赖收集、验证、签名、清单"]
    PIPE --> ZIP["完整ZIP"]
    ZIP --> ACCEPT["独立目标机及v2.0最终验收"]
```

### 1.2 保持不变的计算与数据基线

- C++跟踪、预测、坐标映射、控制算法和CUDA流程。
- OpenCV 4.13.0、ORT 1.25.1、TensorRT RTX EP ABI 0.3.0 cu12、现用TensorRT RTX/CUDA12.9配套。
- 固定模型字节、320×320输入、TopK300输出、混合FP16/FP32模式、类别映射及GPU自检含义。
- `TRACKING_PARAMETERS.json` 原始字节；129参数、11模块、范围、约束、重置/只读规则。
- `aimer.v1.23.tracking-profile.v1` 与分析包格式，参数规范化哈希。
- 初次v2迁移的Benchmark指标算法、合格阈值和既有字段含义；新结果增加独立格式/指标版本与来源元数据，旧结果通过只读适配兼容。
- 原输入后端初始化顺序、鼠标控制算法和原生预览渲染。

允许的Core接入改动只位于路径/Unicode、DLL定位、初始暂停、实例/端口/协议封装、元数据和日志基础设施。模型契约中的文件位置可以适配新布局，但张量、精度、类别和哈希语义不变。应用版本、数据格式版本和运行环境编号分别管理。

本节保护的是初次v2迁移的等价基线。后续用户明确授权的控制算法/参数/指标改动按开发工作流记录实际组件身份并执行相关验证；算法实现变化不自动改变Benchmark格式，指标含义变化则按第10.4节独立升级指标定义版本。

### 1.3 共存的实际边界

v1.23和v2.0的文件、配置、进程身份及控制通道必须隔离；编译、CPU单元测试、GUI和模拟协议测试可以并行。

**GPU、系统驱动和鼠标是共享物理资源。** 两个核心同时推理会竞争GPU/显存，同时输出会作用于同一输入系统。真实GPU/输入闭环验收采用分时方式：保持v1.23工程可用，但测试v2真实核心时先由用户正常停止v1.23核心。v2发现已知v1.23核心运行时不自动启动自己的GPU/输入链，不替用户结束旧版。此检查不能保证之后启动的旧版或未知程序没有资源竞争。

这是验收和启动策略，不把目录隔离宣传成系统资源虚拟化或性能零影响。

## 2. 唯一一轮补充审计的必要结论

本轮补充审计已完成，不安排新的项目审计轮次。下列事实决定具体接入设计：

| 现有事实 | v2接入决定 |
| --- | --- |
| Core默认47639；端口0可进入bind，但没有getsockname/实际端口发布 | 实现端口0绑定、实际端口回写及实例文件；保留47639给旧版 |
| 无Core命名单实例；RuntimeState初始paused=false | 增加v2互斥量和启动前暂停，在工作线程启动前生效 |
| TCP每连接只处理一条请求并关闭 | Qt客户端按单请求连接实现，不假设持续多请求通道 |
| Benchmark固定 `Local/AIMeV123BenchmarkSession` | 修改v2副本的会话namespace；不修改旧版名字 |
| Benchmark默认47639，可在无法附着时自动启动Core | GUI调用显式attach-only、实际非零端口；Core归属仍由GUI管理 |
| Benchmark有按“AIMe”进程名取首个PID的逻辑 | 改为经过实例校验的Core PID，资源采样使用Win32 API |
| Settings是PanelSettings字段字典，没有schema/version | v2定义新Settings契约及明确的v1导入适配 |
| Profile哈希有顺序、默认文本与17位浮点规则 | Native ProfileCodec必须通过跨语言测试向量 |
| 双文件替换只有进程内回退，未提供持久事务日志 | v2采用不可变Profile＋一个原子Settings提交点 |
| TrackingConfig不依赖Qt/OpenCV/CUDA/ORT | 提取构建为共享参数域静态target，不重写129规则 |

证据：[端口CLI](D:/AIMe/workspace/src/main.cpp:246)、[绑定](D:/AIMe/workspace/src/RuntimeControl.cpp:1741)、[原始端口日志](D:/AIMe/workspace/src/RuntimeControl.cpp:3005)、[初始暂停状态](D:/AIMe/workspace/include/RuntimeControl.hpp:702)、[单请求连接](D:/AIMe/workspace/src/RuntimeControl.cpp:3052)、[Benchmark会话](D:/AIMe/workspace/tools/BenchmarkSession.py:17)、[PID查询](D:/AIMe/workspace/tools/AIMeBenchmark.py:1092)、[Settings](D:/AIMe/workspace/tools/AIMeControlPanel.pyw:666)、[参数哈希](D:/AIMe/workspace/tools/TrackingProfile.py:337)、[参数域依赖](D:/AIMe/workspace/src/TrackingConfig.cpp:7)。

现有附着Benchmark在正常收尾时不会关闭非自有核心；`--leave-running`只影响worker自己启动的实例。v2不把这项保护机制误写为当前缺陷，而是保留归属约束并去掉GUI场景的自动创建回退。[现有收尾](D:/AIMe/workspace/tools/AIMeBenchmark.py:5370)。

## 3. 独立项目、源码和构建结构

### 3.1 建立v2工作根的方法

后续A02在已有 `D:/AIMe2.0` 中建立独立Git仓库与 `codex/v2.0` 分支，通过本地只读fetch保留v1仓库历史，再接入明确冻结的工作文件。以v1.23源码快照哈希和当前已验证工作区校验来源；原维护工具的本地授权规则一并保留。

实际文件采用独立复制。禁止复制旧CMakeCache、对象文件、staging、日志、GPU缓存、活动状态、私钥或整个旧 `.git` 配置。禁止将Runtime/模型以硬链接、目录联接、符号链接或可写共享目录指向D:/AIMe。v2不自动设置远端或上传。

当前新根仅有设计阶段文档/记录，不代表A02已完成。后续建档时保留这些文档，发现已有其他内容则先核对，不能覆盖。

### 3.2 采用的源码布局

```text
D:/AIMe2.0/
├─ AIMe.json                         v2项目身份、版本、r2与workspace UUID
├─ MISSION_CONTROL.md                本地状态
├─ AIMe_v2.0_Detailed_Design.md
├─ workspace/                        唯一CMake源根
│  ├─ CMakeLists.txt
│  ├─ CMakePresets.json
│  ├─ MODEL_CONTRACT.json             位置适配后的原模型契约
│  ├─ TRACKING_PARAMETERS.json        原字节保持
│  ├─ src/、include/、cmake/          既有Core路径与职责基本保留
│  ├─ common/
│  │  ├─ RuntimeContext.hpp/.cpp
│  │  └─ RuntimeLog.hpp/.cpp
│  ├─ desktop/
│  │  ├─ CMakeLists.txt
│  │  ├─ app/                        main、AppController、MainWindow
│  │  ├─ services/                   进程/通信/设置/Profile/Benchmark
│  │  ├─ models/                     遥测、参数编辑、日志模型
│  │  ├─ ui/                         5个页面、StatusCard、参数delegate
│  │  └─ resources/                  qrc、图标、深色tokens和QSS
│  ├─ tools/                         既有Benchmark与数据工具的v2副本
│  ├─ benchmark/contracts/           独立schema、指标定义、兼容矩阵及历史定义
│  └─ tests/                         保留并适配原测试，加入桌面/接入测试
├─ tools/                            维护入口AIMe.ps1、aime.py
├─ shared/
│  ├─ runtime/r2/                    独立冻结用户态运行资源
│  ├─ models/                        原固定模型的独立副本
│  ├─ third_party/                   CLI11、Archive、日志源码/许可
│  └─ r2.lock.json                   来源、原哈希、PE架构、签名/许可
├─ docs/                             契约、基线与验证说明
├─ build/                            按preset隔离；不提交
│  ├─ gui-dev/、dev/、full-release/、test-release/
│  ├─ run/                           开发运行载荷
│  ├─ dev-data/                      稳定workspace/channel开发数据
│  ├─ test-data/                     每次测试独立run ID
│  ├─ staging/                       ZIP候选载荷
│  └─ verification/                  验证/签名记录
└─ dist/                             最终ZIP及包外校验文件
```

保留 `workspace/src/include` 可减少无收益的文件搬迁。现有 `TrackingConfig.cpp` 在原路径构建为 `aime_config` 静态库，Core与GUI链接同一实现；算法源文件仍属于Core。旧面板源码仅作为迁移测试的参考资产，不纳入最终普通运行载荷。

### 3.3 CMake target和工具链

| target | 内容/依赖 | 边界 |
| --- | --- | --- |
| `aime_config` | TrackingConfig、生成参数头、C++标准库、BCrypt | 不链接Qt或GPU库；GUI本地revision不冒充Core revision |
| `aime_runtime` | RuntimeContext、Windows路径/身份、日志适配 | 不引入Qt/GPU；供Core与桌面薄适配复用 |
| `AIMeDesktop` | Qt Core/Gui/Widgets/Network、参数域、Archive、日志 | 输出AIMe.exe；WIN32；AUTOMOC/AUTORCC只作用于桌面target |
| `AIMeCore` | 原Core源文件、原OpenCV/ORT/CUDA/Win32库 | 输出AIMeCore.exe；CUI、隐藏启动；不链接Qt |
| 现有/新增测试target | 原算法/契约测试与QtTest | 测试二进制、QtTest DLL、PDB不进入用户ZIP |

源根为 `D:/AIMe2.0/workspace`。设置 `AIME_BUILD_DESKTOP`、`AIME_BUILD_CORE`、`BUILD_TESTING` 三个构建开关；只有Core开启时才启用CUDA并查找OpenCV/CUDA/ORT。GUI-only配置不依赖GPU SDK，也不执行模型文件/GPU检查；参数头生成仍在各preset自己的generated目录。

采用Ninja单配置、Release、MSVC14.44 x64、C++20、CUDA C++17/架构89，Core原优化参数保持。Qt正式基线选择 **Qt6.11.3 msvc2022_64**；当前已装6.10.3不直接作为v2正式发行SDK。后续A04从官方获取/核对6.11.3，安装于 `D:/SDKs/Qt/6.11.3`，不改旧SDK。社区维护与平台支持按官方政策记录，后续Qt补丁变更单独验证。[Qt版本](https://doc.qt.io/qt-6/qt-releases.html)、[Windows工具链](https://doc.qt.io/qt-6.11/windows.html)。

采用以下四个configure preset；日常开发在dev同一build tree中指定target，GUI-only引导使用gui-dev。Build type仍为Release，以保持既有Core优化/CUDA编译条件：

| preset | binaryDir | 用途 |
| --- | --- | --- |
| gui-dev | build/gui-dev | 首次GUI/纯桌面工作；Core关闭，不要求CUDA |
| dev | build/dev | 日常GUI＋Core target图；选择性增量构建，固定工具链 |
| full-release | build/full-release/<candidate_id> | 显式冻结候选的完整GUI＋Core构建；不使用dev对象文件 |
| test-release | build/test-release | 增量构建相关测试target；每次运行的数据域独立，GPU用例显式运行 |

各target对象、moc/rcc/autogen、生成头、测试夹具和输出都在该preset下。禁止同时为Widgets建立另一套qmake Build目录，禁止D1/D2或不同preset共用cache/generated。

编译器、Windows SDK、CUDA/OpenCV SDK等成熟工具可以只读复用系统/D盘工具目录；这是工具复用，不是运行库共享。工具锁记录完整版本和输入哈希，目标机运行不读取这些SDK。

### 3.4 标准问题使用成熟组件

- 参数校验：已有TrackingConfig＋现有nlohmann/json3.11.3。
- 文件提交：GUI使用QSaveFile；Core实例文件使用同目录临时文件、FlushFileBuffers与Windows替换API。
- ZIP/分析包：**minizip-ng4.0.10**静态链接；只接受现有格式及必要压缩方法，禁用加密/自动修复。保留ZIP64及限额校验。[库与配置](https://github.com/zlib-ng/minizip-ng/tree/4.0.10)。
- 为保持现有Python可读ZIP方法，锁定zlib1.3.2、bzip2 1.0.8、liblzma5.8.4、zstd1.5.7；全部仅编译库，不分发其CLI，不使用minizip自动在线拉取。版本、源档案哈希/签名和编译选项在A05写入锁；未知方法显式拒绝。[zlib](https://www.zlib.net/)、[bzip2](https://sourceware.org/bzip2/)、[XZ/liblzma](https://tukaani.org/xz/)、[zstd](https://github.com/facebook/zstd/releases/tag/v1.5.7)。
- C++有界/轮转日志：**spdlog1.17.0**静态库及其bundled fmt；Python使用logging标准库。[spdlog](https://github.com/gabime/spdlog/releases/tag/v1.17.0)。

新增库仅解决原生分析包读取及跨进程日志的标准问题，不能扩展为插件/压缩工具产品。库原许可和对应源码记录随发行保存；GPU/Input/Qt供应商二进制不因此重编或重签。Configure/Build阶段使用已冻结本地源码，在线获取仅发生在明确的依赖准备任务。

### 3.5 高频开发与候选发布的两条工作流

已发现可直接复用的现有能力：CMake指定target构建、Ninja依赖图、configure_file仅在内容变化时更新输出、custom command的OUTPUT/DEPENDS/BYPRODUCTS。采用这些能力与已有tools/aime.py，不引入另一套构建系统或专用开发Launcher。[指定target](https://cmake.org/cmake/help/latest/manual/cmake.1.html#build-a-project)、[生成文件](https://cmake.org/cmake/help/latest/command/configure_file.html)、[依赖与输出](https://cmake.org/cmake/help/latest/command/add_custom_command.html)。

**日常开发**：首次dev-prepare准备D2独立Runtime/模型、Qt插件、CRT和可运行目录；随后只构建受影响target、同步变化的第一方产物、运行相关检查。Runtime/Qt ABI/模型锁不变时不重新收集大量依赖，不迁移整个Settings，不签名、不生成ZIP，不执行全部发行门禁。

**候选发布**：维护者显式执行release-candidate，冻结输入和candidate_id/release_id，使用独立full-release build/staging与test context，完整执行第11节R01–R14。开发成功不等于候选合格；候选不得直接指向dev-data或可变开发源工具。

| 修改类型 | 构建/同步范围 | 必要相关验证 | 不应无依据触发 |
| --- | --- | --- | --- |
| Qt页面、QSS、资源 | AIMeDesktop及真实依赖；同步GUI/资源 | 桌面相关测试、UI运行检查 | CUDA/Core编译、GPU Cache重建 |
| 跟踪/输入控制算法 | AIMeCore及真实依赖 | 原相关算法用例/控制smoke；必要Benchmark | Qt GUI重编、Settings整体迁移 |
| 共享参数域/common头或实现 | Ninja判定实际依赖该文件的target，可能GUI/Core都受影响 | 参数/协议/相关调用方测试 | 清空全部build tree或GPU Cache |
| 仅修改参数值 | 持久化/运行CAS；不编译 | 类型/范围/修订/保存验证 | Runtime复制、推理Cache失效 |
| 参数清单/生成规则变化 | 仅重生成受影响输出，构建依赖target | 原参数/哈希与一次契约迁移检查 | 每次启动重新迁移所有设置 |
| Benchmark Python/分析逻辑 | 冻结新worker源码快照；无C++编译 | Python/指标/结果兼容测试与小会话 | GUI/Core全量编译 |
| schema/指标定义数据 | 对应版本/Hash/兼容测试；仅真实编译依赖才构建 | 当前/历史fixtures、writer-reader协商 | 全局build_id头文件令所有target重编 |
| 模型/推理Runtime/工具链 | 显式更新锁/开发布局与兼容性指纹 | 受影响构建、冷/暖缓存、推理验证 | 复用未知兼容Cache或覆盖运行中的DLL |

构建入口提供dev-build desktop/core/affected和dev-run的开发操作，另有显式release-candidate；这是现有维护CLI的子命令设计，不是用户普通启动链。CMake示意命令是cmake --build <dev-binaryDir> --target AIMeDesktop或AIMeCore；Python编辑只运行对应工具/测试，不调用CMake默认all。无变化的第二次构建应为no work to do；使用Ninja -d explain/命令记录证明重编范围。

禁止无条件clean-first、每次删除CMakeCache、每次遍历全部源码写全局Git/build_id头、写入当前时间导致所有对象重编。生成参数头、moc/rcc、资源和组件元数据声明准确依赖；输出内容相同不更新mtime。共同参数域确实变化时重编两个依赖target是正确行为。

dev-prepare的布局位于build/run/dev-default/AIMe，GUI/Core依赖仍满足EXE邻接规则。Qt/r2/CRT首次安装或其锁变化才部署；平时只同步变化的EXE/第一方资源，模型与Benchmark私有Python直接读取D2独立shared中的固定资源。准备锁记录组件来源/Hash，损坏则修复受影响项，不借用D1。第一次准备所需独立复制保留，避免以后每个Build再次复制。

Windows运行中的EXE/DLL不得被覆盖。编译输出在build tree，可与旧运行实例分开；同步阶段必须先停止受影响的自有GUI/Core/worker或明确报告“新产物已构建，运行实例仍为旧产物”。UI改动不要求重编Core，Core改动不要求重编GUI；双方保持运行时是否需要重启由依赖和实例归属决定，不能默默替换旧实例。dev-run显式支持仅重启GUI并保留经验证的Core；普通关窗口继续按第5.6节行为，开发重启是明确操作，不暗改日常关闭语义。

组件身份保存在产物旁的独立metadata中：desktop、core、benchmark各有component_id及实际文件Hash。stamp只依赖该组件及其真正共享输入；Python或UI变化不改Core编译输入。每次运行/会话冻结实际组件集合得到build_id快照，记录源码commit/dirty与必要内容Hash；build_id用于追踪，不能充当dev数据目录或Cache兼容性键。

component_id/build_id从采用的输入得出，artifact_sha256从实际生成/运行的文件得出，不能相互混用。候选R01先冻结输入，R02之后记录编译产物Hash，签名之后再记录最终PE Hash；因此候选身份不依赖尚未编译的EXE，也不会因签名变更循环重建。dev当前运行使用上次实际构建产物的metadata，不能用工作区已改但未编译的源码身份冒充运行身份。

## 4. 路径、数据命名空间与双版本隔离

### 4.1 身份字段

| 字段 | 确定含义 |
| --- | --- |
| application_id | `AIMe2`；旧版不使用此ID |
| app_version | `v2.0`；PE FileVersion/ProductVersion为2.0.0.0 |
| layout_schema | `aime.v2.package.v1` |
| protocol_schema | `aime.v2.control.v1` |
| settings_schema | `aime.v2.desktop-settings.v1` |
| Profile/参数格式 | 原 `aimer.v1.23.*`；与app_version独立 |
| runtime_id | `r2`；内容来源是原GPU/Input/Python字节及新桌面运行组件 |
| workspace_id | 在A02产生的UUID，只用于开发/测试归属 |
| component_id | desktop/core/benchmark实际构建/执行输入指纹；源、真实依赖、工具/选项，不含编译时间或签名字节 |
| artifact_sha256 | 实际EXE/源码快照等产物字节摘要；与component_id分开，编译/签名后记录实际值 |
| build_id | 实际采用的component输入指纹/契约/Runtime集合来源快照；候选R01可在编译前冻结，签名/时间戳不参与 |
| release_id | 仅冻结候选/正式发行使用：v2.0-b加build_id前16位；dev为null，不冒用正式发行槽 |
| instance_id | 每次Core启动产生新的UUID |
| namespace_id | 开发workspace或用户default数据域的稳定ID，独立于运行PID |

v2改动产生可追踪组件/build身份，但dev数据域不随build_id改变。正式候选/发行的release槽仍严格隔离，不能用“都是v2.0”覆盖候选数据。Benchmark四类版本在第10.4节独立管理，不从任何上述身份字段推导。

### 4.2 RuntimeContext契约

`RuntimeContext` 是GUI、Core、worker的统一**数据契约**，不是共同进程或全局状态服务。C++/Python各有薄解析适配，并使用同一schema和一致性测试。

必填内容：

| 字段组 | 内容与验证 |
| --- | --- |
| 来源 | mode=dev/test/release、artifact_origin=dev/candidate、application_id、workspace_id、dev_channel（开发）、release_id（仅候选/发行）、完整build快照/组件身份 |
| 程序 | package_root、core_exe、runtime_id、model_file、contracts_dir；从实际EXE和发行清单解析 |
| 数据 | data_root、state_root、logs_root、benchmark_root、cache_root、temp_root；cache_policy与Settings契约身份；Core校验硬件/推理输入后确定cache_compatibility_id，不要求GUI猜测未初始化GPU |
| 实例 | instance_id、namespace_id、控制凭据文件位置 |
| 启动 | start_paused=true、运行参数快照；保持原目标/灵敏度/映射/热键语义 |

GUI先建立当前用户私有实例目录，写不可变launch-context，再以绝对路径启动Core。Core通过显式 `--context` 获取上下文；Benchmark获得独立worker-context，引用同一Core实例。环境只传 `AIME2_CONTEXT_FILE` 等已声明非秘密字段；凭据不放命令行或普通日志。

发布GUI从自身EXE目录识别release.json；Core从自身core目录与context交叉核对package_root和身份。没有清单/上下文时明确失败，不向父目录搜索D1的AIMe.json，不回退旧build/dev/shared。

开发入口显式提供mode=dev和绑定workspace_id的dev-manifest/context，程序路径限定D2开发载荷，资源路径限定D2共享资源。发布缺release.json不能自动降级为dev。测试需显式test_run_id与输入artifact_origin；候选test仍校验冻结release/组件一致性，不能读取dev活动Settings。不同模式的数据根和路径规则在解析阶段确定。

路径以UTF-16 Windows API/std::filesystem或QString管理，向需要UTF-8的第三方接口显式转换。Core入口/CLI路径适配使用Unicode参数；避免旧narrow .string()依赖系统ANSI代码页。模型位置变化只更新位置字段与相应契约原始哈希，模型内容和张量语义保持。

### 4.3 数据路径定稿

```text
开发：
D:/AIMe2.0/build/run/dev-default/AIMe/    稳定开发载荷，运行期间只读
D:/AIMe2.0/build/dev-data/<workspace_id>/<dev_channel>/
  settings.json、profiles/、history/     兼容时稳定复用
  cache/<cache_compatibility_id>/        按推理兼容性复用
  runs/<dev_run_id>/                     实际组件/build快照
  logs/、benchmarks/<session_id>/        来源可追踪，不按Build换根
  state/instances/、state/benchmarks/    每实例/会话独立，不能复用旧lease
  temp/、diagnostics/

测试：
D:/AIMe2.0/build/test-data/<test_run_id>/  设置/状态默认全新
  input-manifest.json                    记录dev或冻结候选来源

用户发行：
%LOCALAPPDATA%/AIMe2/
├─ catalog.json                         配置继承索引；当前用户数据
└─ releases/<release_id>/
   ├─ settings.json
   ├─ profiles/<document_sha256>.json
   ├─ history/                          已提交旧Settings快照
   ├─ logs/desktop/、core/、benchmark/
   ├─ benchmarks/<session_id>/
   ├─ cache/r2/<model_sha256>/<cache_compatibility_id>/
   ├─ state/instances/<instance_id>/
   ├─ state/benchmarks/<session_id>/
   ├─ temp/<operation_id>/
   └─ diagnostics/<event_id>/
```

生产LocalAppData由Windows Known Folder解析；不使用固定C盘或用户名。开发/测试路径固定归v2工作根，开发载荷与dev-data不是同一目录。单元测试显式注入临时context，不能读取真实用户设置。

应用目录包含默认模板和只读契约；活动Settings、Profile、日志、缓存、会话、凭据、诊断均不进入ZIP。Profile文档SHA与参数规范SHA分别记录。正式每个release的Cache独立，槽内仍核对推理兼容性；dev按下文稳定兼容槽复用。v1缓存不导入，正式v2.x之间不自动共享。

各模式的catalog位于稳定namespace的数据父目录；release槽只保存该发行自己的配置。旧槽是回退依据，不能因当前发行保存设置而被重写。

#### 开发数据的复用判据

| 对象 | dev复用规则 | 失配时处理 |
| --- | --- | --- |
| Settings/Profile | workspace/channel固定；Settings schema、Profile/参数契约兼容就保留；UI/Core源码Build变化不是迁移条件 | 契约变化时备份已提交配置并只迁移受影响字段、重新验证Profile；每个实际契约迁移一次，失败暂停，不重置整套用户设置 |
| Runtime/模型 | D2独立冻结副本稳定使用；runtime_id标签之外核对实际锁摘要/模型Hash | 依赖变更显式prepare，只更新变化项，停止使用该文件的自有实例 |
| 推理Cache | cache_compatibility_id相同才复用；不包含GUI/worker源码、纯跟踪算法Build、灵敏度等控制值 | 指纹失配创建新Cache槽；身份未知/上次构建失败不能强制复用 |
| logs/结果 | 同一dev数据域持续累积，轮转/保留按原策略；每run/session记录实际build/组件/指标版本 | 不覆盖旧结果，不用新程序身份反向修改历史来源 |
| 实例/会话/临时状态 | 不以“开发复用”为由共享PID、token、端口、活动lease | 保持原instance/session命名与真实HANDLE校验，旧状态只用于校验恢复 |

cache_compatibility_id为明确描述符的SHA256：模型字节/张量语义、实际ORT/RTX EP/TensorRT/CUDA及相关推理库身份、GPU UUID/计算能力、驱动、影响推理的选项和inference_cache_abi。inference_cache_abi仅针对推理初始化/预处理/CUDA编译及缓存接口变化；跟踪算法或UI变更不自动递增。相关源码/选项变化但无法证明兼容时默认新槽，不能以“build_id没变”或手动跳过校验冒充安全复用。缓存描述符随Cache保存；应用设置/Profile原Hash检查仍独立执行，不把129参数整体Hash当推理缓存失效条件。

test默认每次独立Settings/状态/Cache；显式暖缓存测试可将已核对指纹的缓存复制为独立fixture后使用，不能与正在运行的dev/发行实例共享可写缓存。正式候选及发行Cache仍按release分槽，日常dev smoke可使用已验证dev Cache。开发配置进入正式候选只通过显式导入/模板流程，发行默认不嵌入开发者活动设置。

context给出受限Cache基目录和策略，Core校验硬件后选其下的兼容子目录，将cache_compatibility_id和实际路径发布到ready及运行来源。正式发行即使指纹相同也只能使用本release子目录，不跨入dev/其他发行；未成功初始化的Cache不能只凭目录存在标为可复用。

| Cache/临时类型 | 定位规则 | 隔离边界 |
| --- | --- | --- |
| TensorRT RTX/ORT模型运行缓存 | 将既有缓存路径接入cache_root下的rtx子目录，保留现有文件格式/缓存开关；记录GPU/driver/runtime/model身份 | 归本release，失配重新生成，不复用v1 |
| CUDA JIT缓存 | Core创建前将子进程CUDA_CACHE_PATH明确设为cache_root下的cuda-jit绝对目录 | 仅当前子进程环境，父/永久环境不改；实际CUDA12.9运行用例核实落点 |
| 本应用临时状态 | worker/Core的临时文件显式使用context temp目录；在确有标准库临时调用时设置本子进程TEMP/TMP | 不存业务EXE/DLL；不继承其他发行临时状态 |
| 驱动/系统内部缓存 | 不修改NVIDIA/Windows机器或账户公共缓存政策 | 供应商未暴露应用定位机制的缓存不承诺完全隔离 |

CUDA_CACHE_PATH是NVIDIA正式提供的JIT缓存目录参数，并非本项目自造环境约定；v2不通过关闭/强制JIT改变原计算模式。[CUDA环境变量](https://docs.nvidia.com/cuda/cuda-programming-guide/05-appendices/environment-variables.html#cuda-cache-path)。完整Cache分槽会增加新发行首次启动成本和磁盘占用，正式说明须告知；它不会消除GPU/驱动本身共享资源的竞争。

### 4.4 防污染规则

| 项目 | 强制规则 |
| --- | --- |
| 源码/Git | 独立工作树与.git；不通过旧worktree/联接写回D1 |
| Build/Qt | 各preset独立CMakeCache、generated、autogen；Qt只有CMake target |
| Runtime/模型 | 独立字节副本；Runtime来源锁不指向D1可写运行目录 |
| 环境 | 子进程移除继承的旧AIME_*、不可信Python/Qt路径覆盖；保留必需系统环境，父进程和永久环境不改 |
| DLL | 按实际进程EXE邻接和显式目录加载；不从data/temp/下载目录找业务库 |
| 配置/状态 | dev为workspace/channel稳定配置，release为发行槽；实例/会话始终独立；不能使用旧Profile绝对路径作为写入目标 |
| 端口 | OS动态端口且排除47639；无扫描旧端口/自动附着旧版 |
| PID | 精确HANDLE/PID/创建时间/EXE和build身份；不按进程名选第一个 |
| Benchmark | 独立mutex、state、授权、停止命令、result目录和实际Core端口 |
| 发布 | staging/dist仅在D2；原版本EXE、原r1和D1配置保持 |

显式导入v1配置可以读取D1，由用户选定并校验；导入、导出、日志和缓存写入均不能指向D1保护根。模式/namespace与边界检查失败必须退出当前操作，不使用默认旧路径继续。

### 4.5 文件分类、读写责任和保留边界

开发/构建/运行/测试/打包的项目自有产物全部归D:/AIMe2.0。用户取得正式ZIP后，程序根是其实际解压位置；用户数据按第4.3节进入Windows Known Folder解析的LocalAppData。这两类运行场景不能混用：维护者验收默认使用v2根内的独立test context，不拿生产用户数据当测试夹具。

| 文件/数据 | 性质和位置 | 写入责任 | 版本与保留规则 | 进入ZIP |
| --- | --- | --- | --- | --- |
| EXE/DLL/PYD、worker源码、Qt插件/翻译 | 发行载荷；第9节程序目录 | 仅构建/发布流水线写入；普通运行只读 | 同一候选签名/Hash后冻结，更新换完整目录 | 是 |
| 固定模型、contracts | 只读业务输入；models/contracts | 发布流程；运行只读取/校验 | 模型字节保持，位置与契约身份归当前发行 | 是 |
| defaults模板 | 首次初始化输入；defaults | 发布流程 | 原默认值，不含维护者活动参数/用户名/绝对路径 | 是 |
| settings、profiles、history | dev稳定域或用户release槽 | GUI的SettingsStore/ProfileService | dev兼容复用；正式只写当前槽，旧已提交槽供回退 | 否 |
| catalog | 用户配置继承索引；稳定namespace父目录 | GUI设置服务 | 指向已提交配置；不是跨版本共用活动Settings | 否 |
| logs | 运行日志；当前dev域或release/生产者 | GUI/Core/worker分别写自身日志；GUI展示读取 | 有界轮转并记录run/组件来源；不删除正式结果 | 否 |
| Benchmark CSV/JSON/Markdown、trace | 用户结果；dev域或release槽内的session/analysis | worker与版本化writer | 保留来源/独立版本，旧结果只读；不继承为活动状态 | 否 |
| GPU Cache | 可重建运行数据；dev兼容槽或release独立Cache | Core/RTX EP/CUDA，context给定策略/根 | dev指纹一致复用；正式不跨release共享；不导入v1 | 否 |
| launch-context、ready/endpoint、凭据 | 临时实例身份；state/instances | GUI写launch/凭据，Core发布自身阶段/endpoint | 绑定instance/PID/创建时间；敏感文件不能导出 | 否 |
| Benchmark状态/授权/停止命令 | 临时会话协调；state/benchmarks | GUI与worker按第10节角色操作 | session/namespace校验；不能跨发行复用lease | 否 |
| temp | 可丢弃的操作临时文件 | 当前操作及其子进程 | 只清理本域已结束操作；活动实例/任务不可误删 | 否 |
| diagnostics | 用户排障数据；diagnostics | ErrorPresenter/诊断导出服务 | 最小必要、脱敏；不默认生成全内存dump，不自动上传 | 否 |
| 许可/版本/Hash信息 | 发行说明；licenses/release.json/SHA256SUMS | 发布流程 | 同候选字节对应；原供应商来源/签名可追踪 | 是 |

用户显式选择的Profile/分析包导出和结果分享文件属于用户文档，读取时校验、写入时检查保护根。它们不能被应用的日志/temp清理策略删除，也不能成为自动寻找业务DLL的位置。

发行阶段的数据目录不由GUI与Core各自猜测。Core和worker只采用通过校验的context；设置服务只写当前用户数据槽，运行状态不写回Settings。日志/Cache/会话失败不能通过改写发行EXE/DLL或旧版设置“修复”。

## 5. 运行实例、控制协议和进程生命周期

### 5.1 动态端口与发现

Core采用 `--control-port 0`，绑定127.0.0.1并保持SO_EXCLUSIVEADDRUSE。绑定后调用getsockname，回写实际非零端口。若实际端口为47639，关闭并重试，最多8次；失败明确报告，不修改系统端口范围。[getsockname](https://learn.microsoft.com/en-us/windows/win32/api/winsock/nf-winsock-getsockname)。

GUI不解析人类日志猜端口。Core在验证路径后发布启动阶段，在模型自检、服务器和工作线程建立后原子写ready实例文件：

| 字段 | 类型/用途 |
| --- | --- |
| schema | `aime.v2.instance.v1` |
| application_id / mode / workspace或release身份 / component_ids | release/candidate核对完整冻结载荷；dev核对同workspace/channel、实际Core组件及兼容契约，不要求新GUI与旧Core有相同聚合build_id |
| instance_id / namespace_id | 必须与launch-context一致 |
| core_pid | 无符号整数；核对真实进程句柄 |
| process_creation_filetime | 十进制字符串，避免JSON double精度损失 |
| core_exe / package_root | 规范Windows路径；核对实际映像 |
| control_host / control_port | 127.0.0.1与实际1–65535，禁止47639 |
| stage / ready | initializing、self-test、ready、failed、exited等实际阶段 |
| model / parameter_manifest identity | 原模型和参数指纹，契约位置与发行一致 |

GUI监控实例目录并定时校验；QFileSystemWatcher通知丢失或原子替换时有短周期重查。文件不存在、过大、截断或身份错误不视为Ready。进程退出事件比文件/PID存在更权威。

### 5.2 JSON请求封装

保持每连接一条UTF-8 JSON＋LF，Core处理后关闭。v2请求新增外层路由字段：protocol_schema、instance_id、request_id、auth_token。服务器先校验路由/凭据，再移除这些字段交给原命令校验器，保留其参数/allowed-fields严格性。

auth_token是每次启动32字节CSPRNG凭据，Base64URL编码；保存在当前用户私有state文件中。目录使用当前用户/System允许的Windows DACL，Core、GUI、worker按需读取；API不返回token，日志/诊断/分析包不包含它。此机制防误接和未经凭据的调用，不把同一Windows用户内凭据保密称为强安全隔离。

新增只读 `get_identity` 返回上述实例信息。既有 `get_status`、pause/resume、参数、预览、热键和trace命令的业务payload保持；所有v2请求都必须通过身份校验。旧GUI/worker不自动获准控制v2，v2不向旧47639发送控制。

限制：总请求64KiB；交互响应1MiB、worker trace响应8MiB；UTF-8、JSON深度/类型、非有限数、整数范围和超时显式处理。使用已有nlohmann/json保留整数和浮点类型，不将64位revision经QJson double中转。revision与instance_id共同识别，Core重启后旧revision失效。

### 5.3 Qt客户端调度

`ControlClient` 使用QTcpSocket异步连接和QTimer截止时间，UI线程不waitForConnected/waitForFinished。常规交互初始350ms、启动握手/大响应独立有界超时；可调整预算必须进入测试基线。

GUI最多一条交互请求在途，队列上限64；状态刷新合并，只保留最新需求。关闭/暂停高于普通编辑，租约保活不能被低优先级遥测淹没。非幂等操作超时后先读取修订确认，不盲目重发。worker的trace和租约客户端独立，并沿用现有业务频率。

### 5.4 互斥量与单实例

Windows命名对象使用 `Local\AIMe2.<Role>.<SID摘要>.<namespace摘要>`。Local指当前登录会话，不是机器级Global；使用普通用户权限。[Windows对象命名空间](https://learn.microsoft.com/en-us/windows/win32/termserv/kernel-object-namespaces)。

- GUI：同一数据namespace只有一个可写面板；重复启动定位现有面板，发行根/版本冲突时显示现有实例信息。
- Core：同一用户会话的v2硬件Core互斥量限制一个真实GPU/输入核心；其作用不依赖端口。
- Benchmark：同一namespace一个活动会话；名字、状态和UUID由context指定，旧V123名字保持。
- Mutex已存在时不删除其状态文件，不把“mutex存在”单独当真实PID存活证据；结合HANDLE、创建时间和凭据握手。

Core硬件互斥量固定为Local\AIMe2.Core.<SID摘要>.hardware，不带release/context namespace，确保不同v2开发/测试/发行域也不能同时进入真实输入链。GUI/Benchmark仍使用各自数据namespace。此Local范围不宣称覆盖另一用户/登录会话的所有硬件使用。

### 5.5 进程监督定稿

使用 `WindowsChildProcess` 薄封装CreateProcessW：lpApplicationName是完整EXE路径，参数按Windows CRT引用规则编码，显式Unicode环境块和工作目录，保存返回的进程HANDLE与创建时间。控制台子进程使用CREATE_NO_WINDOW。仅继承白名单标准句柄，默认输入为NUL；不继承凭据、监听socket或GUI对象句柄。[CreateProcess](https://learn.microsoft.com/en-us/windows/win32/procthread/creating-processes)。

QObject facade以QWinEventNotifier监听进程HANDLE；退出后先禁用notifier，再读取退出码/关闭HANDLE，防止已触发句柄不断发事件。[QWinEventNotifier](https://doc.qt.io/qt-6.11/qwineventnotifier.html)。

选择此薄封装是因为Core和Benchmark需要独立于窗口生命周期存活、保留可验证句柄及退出码；QProcess对象析构会结束它管理的运行进程。短时维护工具可以使用QProcess，实际Core/worker统一使用本封装。[QProcess生命周期](https://doc.qt.io/qt-6.11/qprocess.html#dtor.QProcess)。

Core和worker自行写有界日志，GUI从日志服务读取，不以“面板必须持续排空匿名管道”作为后台存活前提。标准输出的既有第一方文本通过日志适配保留，原算法表达式不批量重写。关闭进程句柄不是终止进程；不设置统一kill-on-parent-close Job规则。

### 5.6 启动、关闭和恢复

```mermaid
stateDiagram-v2
    [*] --> Disconnected
    Disconnected --> Starting: 用户启动或既有自动启动规则
    Starting --> Initializing: 已创建精确进程句柄
    Initializing --> ConnectedPaused: ready身份握手、自检成功
    ConnectedPaused --> Running: 设置/Profile确认后resume
    Running --> ConnectedPaused: pause
    Running --> Stopping: 正常停止
    ConnectedPaused --> Stopping: 正常停止
    Stopping --> Disconnected: 进程退出确认
    Starting --> Failed: 装载失败
    Initializing --> Failed: 自检失败/取消/截止
    Running --> ConnectionLost: 控制连接失败
    ConnectedPaused --> ConnectionLost: 控制连接失败
    ConnectionLost --> ConnectedPaused: 同一实例校验且status确认paused
    ConnectionLost --> Running: 同一实例校验且status确认running
    Failed --> Disconnected: 用户确认并重试
```

Core必须在工作线程启动前paused=true；GUI在Ready后应用基本设置及完整有效Profile，确认哈希/revision后才按原自动启动习惯resume。用户正在编辑或存在恢复冲突时保持暂停。

普通启动截止先沿用45秒基线；需要首次GPU缓存生成的场景使用明确记录的较长上限，初始120秒，实测后冻结。阶段提示来自真实操作，不能编造百分比。初始化期间取消只作用于本次真实HANDLE，处理不完整实例/缓存标记。

| 场景 | 确定行为 |
| --- | --- |
| 无Benchmark，GUI拥有Core | 关闭发shutdown；3秒协议等待＋短进程退出宽限；超时仅处理已识别自有HANDLE并记录forced |
| 附着遗留的同一v2实例 | 路径/创建时间/凭据与模式身份匹配；dev允许兼容的新GUI连接原Core，但必须核对实际Core组件/协议/参数契约；release/candidate要求冻结身份一致；关窗口默认断连，明确“停止”才关Core |
| Benchmark活动 | 关面板保留Core与worker，会话授权和context保持；同一发行可再次连接查看/停止 |
| GUI异常退出 | Core/worker不因对象析构而被杀；下次按状态文件和进程身份恢复识别 |
| Core异常退出 | GUI显示退出码/阶段/日志；worker把会话标为失败/中断；不循环重启 |
| 连接丢失 | 显示运行未知，禁用写操作；不能仅因超时宣布Core已停止 |
| ZIP移动/另一发行启动 | 活动实例路径/冻结发行身份不匹配时不接管；dev仅聚合Build变化不触发此拒绝，实际Core改变仍须停止/重启 |

Benchmark完成后Core仍由用户面板生命周期管理。孤立Core、损坏/过期状态和失败启动均不得触发对旧版或同名其他进程的taskkill。

## 6. Qt桌面内部模块与功能迁移

### 6.1 模块/类职责

| 模块/类 | 文件归属 | 职责和禁止越界 |
| --- | --- | --- |
| AppController | desktop/app | 装配服务、生命周期/错误编排；无参数算法和控件绘制 |
| MainWindow | desktop/app | 顶部、Tab、状态栏、关闭流程；业务操作委托服务 |
| RuntimeContext / PathService | common、desktop/services | 一致路径/身份；无任意父目录回退 |
| WindowsChildProcess / CoreSupervisor | services | 精确启动、句柄、发现、归属、退出；不终止未识别进程 |
| ControlClient | services | 单请求JSON/TCP、超时、排队与身份；无UI控件 |
| RuntimeStateModel | models | 不可变遥测快照、连接/运行/数据新鲜度；不修改算法数据 |
| ParameterEditModel | models | runtime/base/draft、稳定参数name、dirty/conflict；不将本地revision当Core revision |
| ParameterTableModel/ValueDelegate | models、ui | QAbstractTableModel、QStyledItemDelegate；按类型编辑和只读 |
| ProfileService / ProfileCodec | services | 原Profile规范、参数校验、应用/导入导出及保存编排 |
| SettingsStore | services | 一个原子提交点、历史/继承索引；不持久化实时PID/租约 |
| AnalysisPackageReader | services | 成熟ZIP库＋既有安全规则；无任意文件释放 |
| BenchmarkCoordinator | services | worker、会话/lease、进度和结果；不重写指标 |
| LogService/LogModel | services、models | C++日志桥、轮转、展示和错误脱敏；无无限队列 |
| ErrorPresenter | services/app中的轻量类型 | 稳定错误码、用户文案、可恢复动作；无静默异常 |
| 5个页面＋StatusCard | ui | 标准Widgets布局；不直接操作TCP、路径或子进程 |

先按职责建这些模块，不为每个按钮创建Controller，不引入插件系统、全局事件总线或通用框架。小DTO、错误枚举和转换函数可放同一组件头/源文件。

```mermaid
flowchart LR
    VIEW["MainWindow和5页Widgets"] --> APP["AppController/页面操作"]
    APP --> PROC["CoreSupervisor"]
    APP --> PROFILE["ProfileService/SettingsStore"]
    APP --> BENCH["BenchmarkCoordinator"]
    APP --> CLIENT["ControlClient"]
    PROC --> CLIENT
    PROFILE --> CLIENT
    BENCH --> CLIENT
    CLIENT --> STATE["RuntimeStateModel"]
    PROFILE --> EDIT["ParameterEditModel"]
    STATE --> VIEW
    EDIT --> VIEW
    LOG["LogService/LogModel"] --> VIEW
```

### 6.2 现有Python职责映射

| v1.23职责 | v2实现 | 复用策略 |
| --- | --- | --- |
| build_ui/页面 | MainWindow、5页、StatusCard | 功能与顺序对照，控件迁移 |
| ControlClient | Qt ControlClient | 协议语义/限额保留，异步事件替代Python线程通信 |
| start/stop/attach worker | CoreSupervisor＋WindowsChildProcess | 参数/语义保留，精确身份与句柄 |
| NumericEditState、TrackingParameterEditModel | ParameterEditModel/Delegate | 原向量转为C++/QtTest，保护草稿 |
| TrackingProfile校验/哈希 | TrackingConfig＋Native ProfileCodec | 复用C++规则；Python作为对照oracle |
| settings和双文件事务 | SettingsStore＋不可变Profile | v2设置新契约，原数据显式适配 |
| 热键录制/校验 | HotkeyEditor页面服务 | 原词法/冲突语义，取消与focus行为保留 |
| 预览开关 | PreviewPage＋原API | 不搬迁渲染器，不嵌入跨进程HWND |
| Benchmark编排 | BenchmarkCoordinator | worker算法、session、结果保留，接入层隔离 |
| 日志队列 | LogService/LogModel | producer独立、有界/轮转；Qt事件批量显示 |

普通GUI运行、参数编辑、Profile/分析包导入导出均由C++完成，不调用Python。Python保留：Benchmark/离线报告、模型准备、维护构建和原数据格式对照测试。模型开发环境不进入普通ZIP；Benchmark私有Python进入ZIP并仅在用户请求测试时启动。

### 6.3 线程、状态和错误

主线程只处理Widgets、快速状态转换和异步网络事件。模型哈希、ZIP成员流式校验、文件复制/继承等任务在QThreadPool执行，取消标志和进度通过queued信号回传；worker不接触QWidget。每类写操作一次一个事务，关闭时明确等待/取消结果。

四类状态分别建模：连接、Core运行、参数/保存、Benchmark。Running不等于Connected，Pending不等于已应用，Core更新不等于已保存。

Error包含code、stage、instance/request/operation ID、Win32/NTSTATUS或库错误、可恢复动作；日志与用户文案分开。Loader失败、GPU失败、端口/身份冲突、Profile冲突、保存失败、会话锁定、凭据失败、数据损坏各有稳定错误码。错误不带auth_token/private key，也不自动上传诊断。

GUI缺自己的早期Qt/VC DLL时无法绘制错误页，由Windows装载器和发行验收处理；面板已启动后可诊断Core和按需运行组件的失败边界。

### 6.4 功能等价验收清单

本表把v1.23能力映射到v2职责和任务，作为A01冻结具体输入向量、A34逐项验证的索引。参数名/默认值/类型由原契约和TrackingConfig提供，不能另写一套UI默认值取代契约。状态是原遥测字段映射，未提供的值显示unknown及原因。

| 功能 | v2职责/页面 | 实施任务 | 等价验收依据 |
| --- | --- | --- | --- |
| 连接、附着、实例信息与自动启动习惯 | CoreSupervisor/ControlClient、顶部 | A10–A14、A18 | 已校验同一v2实例；初始暂停、设置确认、运行状态分别验证 |
| 启动/停止/暂停/继续/重启/刷新 | 运行页、AppController | A14 | 原动作语义、作用对象和确认结果；重复点击/超时不会控制其他实例 |
| 基础设置与恢复默认 | 运行页、SettingsStore | A14、A17、A18 | 原PanelSettings默认/范围/重置作用域；重启后保持已提交设置 |
| target、灵敏度、跟踪强度、头/身体控制 | 运行页＋原Core命令 | A14 | 相同输入对应相同业务参数；没有新转换/算法 |
| 连接/环境状态 | 顶部、详情 | A13 | 原字段、当前身份和更新时间；未连接不伪造运行结果 |
| 性能/跟踪状态 | 状态卡片、详情 | A13 | 原计数/统计窗口/单位；界面名称变化不改变指标含义 |
| 延迟/捕获状态 | 状态卡片、详情 | A13 | 按实际已有指标显示，缺测量不以0代替 |
| GPU优化/错误信息 | GPU卡片、错误摘要 | A13、A27 | Runtime/模型/错误阶段来自实际状态；不凭文件存在判定GPU可用 |
| 预览开关与选项 | 实时预览页＋Core原生窗口 | A21 | 原选项/渲染/窗口开关矩阵；未嵌入新渲染链 |
| 129参数/11模块 | ParameterEditModel/表格 | A15、A16 | 项目数、稳定name、顺序/模块元数据、类型/范围/只读/派生一致 |
| 草稿/取消/刷新/冲突 | 参数页、ControlClient | A16、A18 | dirty不丢失；base/runtime/revision分开；冲突不盲目覆盖 |
| Profile应用与保存 | ProfileService、SettingsStore | A17、A18 | 原canonical SHA与Core确认，磁盘提交独立；AppliedUnsaved可识别 |
| Profile导入/导出与分析包 | ProfileCodec、AnalysisPackageReader | A15、A19、A20 | 原schema/类型/Hash/成员安全规则，跨语言读回 |
| 参数锁定/心跳/解锁 | BenchmarkCoordinator/worker＋原Core API | A25、A26 | 保留原保护语义和有效期；持久结果版本与临时lease版本独立 |
| trace/跟踪诊断及其输出 | 参数/诊断操作＋原Core/worker | A20、A25、A26、A34 | 原采样/字段/格式/分析包关联，不因GUI迁移缩减诊断能力 |
| 热键录制、校验、取消、持久化 | 热键页/editor | A22 | 原按键/none语义；捕获焦点与取消明确；Core后端保持 |
| 日志展示、过滤、跟随、复制 | 日志页、LogService/Model | A23、A28 | 原第一方文本可追踪；界面有界与磁盘保留区分 |
| Benchmark配置/开始/停止 | Benchmark页/Coordinator | A24–A26 | 原草稿字段、执行条件、统计公式和合格阈值一致 |
| Benchmark保护与进行中反馈 | Benchmark页/worker | A25、A26 | session/lease/真实阶段；不可操作动作有原因 |
| Benchmark结果、报告、打开目录 | Benchmark页、版本化结果逻辑 | B01–B04、A26 | 原指标值/字段含义，四类独立版本、旧结果识别、无损迁移/显式重分析；session来源对应 |
| 关面板后Benchmark继续、重开恢复 | Win32进程监督、Coordinator | A11、A25、A26 | 真实Core/worker继续；同身份接管，未知实例拒绝 |
| 旧配置导入、v2.x继承、回退 | importer/catalog/SettingsStore | A19、A35、A38 | 旧槽和D1不写入；新槽校验/复制；活动状态不继承 |
| 模型/GPU/跟踪/输入能力 | 原Core | A09、A34 | 原模型/参数Hash、原self-test/业务向量；GUI不改变计算链 |

Python继续承担Benchmark/报告、维护构建、模型准备源工具及格式对照测试；普通Qt GUI承担原面板交互、参数/Profile/包处理。离线模型工具不成为最终ZIP的普通运行前置条件。UI迁移验收不以“界面已经有按钮”代替对应业务闭环。

## 7. 参数、Profile、Settings和版本继承

### 7.1 参数模型

ParameterEditModel保存Core instance_id、base_revision、runtime_values、draft_values和dirty集合。以参数name作key，不以排序/筛选后的行号作身份。

129项定义来自原参数域/清单；布尔、int64、double严格区分。默认文本沿用清单；非默认浮点与原17位规范结果一致，拒绝NaN/Infinity、类型混用、越界、未知/缺项、只读变更和约束冲突。原Derived参数按同一规则重算，不能开放编辑。

刷新只更新runtime快照；dirty草稿保留。冲突显示base/current revision并让用户刷新或重新编辑。应用使用原CAS revision机制，Core仍在帧/控制tick边界使用不可变快照。

### 7.2 不可变Profile＋原子Settings提交

采用下列保存模型：

- Profile内容保持旧schema/version及129参数；文档UTF-8原始字节SHA-256作为文件名。
- Settings记录relative_profile_path、document_sha256、原canonical profile_sha256和manifest_sha256。
- Profile写入后即不可变；同路径已存在时核对字节，不能覆写。
- Settings新schema同时保存target/灵敏度/强度/热键/Benchmark草稿及必要窗口偏好；不保存Core PID、端口、token、revision或租约。dev文件稳定复用，契约变化才校验迁移；release按发行槽保存。
- QSaveFile提交Settings，显式禁用direct-write fallback；一个可变提交点替代两个活动JSON同时替换。[QSaveFile](https://doc.qt.io/qt-6.11/qsavefile.html)。

应用/保存顺序：

1. 校验draft及规范哈希，生成完整Profile文档。
2. 原子写不可变Profile；读回核对document SHA。
3. 原CAS请求应用Core；核对返回revision和profile SHA。
4. 备份当前已提交Settings为history中的不可变旧快照。
5. 原子提交新的Settings引用；只有此时显示“已保存”。

第3步失败，活动Settings不变；孤立新Profile忽略。第5步失败，显示“已应用，未保存”，可重试保存或显式恢复保存值；不把运行时变化伪装成磁盘成功。Core发生外部新修订后不盲目回滚。

进程中断恢复以可校验的Settings引用为提交依据；验证Profile存在、raw/canonical/manifest哈希和完整约束。Settings损坏时恢复已提交旧快照，不选未提交临时文件。普通进程终止的恢复必须测试；突然断电/存储损坏不承诺绝对持久，校验失败保持暂停并显示恢复选择。

### 7.3 v1导入和v2.x继承

v1 Settings是无schema字段字典，importer只读取已知PanelSettings键。解析Profile时先核对旧settings中的SHA；绝对路径不可用时只在用户选定同版本data邻接位置找对应文件，仍必须匹配SHA。成功后写入v2不可变Profile和新Settings，旧文件保持。

首次运行的新用户模板由原129参数默认值和已知PanelSettings默认值生成；发行ZIP不嵌入维护者活动配置。

v2.x用新的release_id创建自己的设置槽；catalog指向可验证的上一已提交配置。继承先校验schema/类型/Profile/manifest兼容，再复制与重定位；新版本失败不改变旧Settings。回退启动旧ZIP后使用旧release槽。缓存、实例、lease和Benchmark活动状态不继承。

#### 完整ZIP升级与回退的操作顺序

1. 当前Benchmark先正常完成或显式停止，确认worker/session收尾；结果仍保留在原release槽。
2. 显式停止当前Core并确认进程退出，再关闭GUI。只关窗口且Benchmark活动时会继续运行，不能据此认定版本已停机。
3. 新ZIP解压到新的完整目录，核对ZIP/载荷SHA、版本和签名状态；保留旧目录，不向旧目录覆盖DLL/EXE。
4. 启动新AIMe.exe，按已校验的上一已提交设置建立新release槽，迁移失败保持暂停并显示原因；旧Settings不改。
5. 验证新实例身份、Profile哈希与基础设置后，再按既有运行习惯恢复；新日志/Cache/Benchmark分别归新槽。
6. 回退时先按同样顺序结束新会话/Core，再启动旧完整目录。旧发行读取旧槽，不把新schema强行写回旧版本。

首次v1→v2由显式导入执行第7.3节校验，不自动扫描/迁移旧活动状态。升级失败不调用旧版控制端口，不删除用户结果；缺少可兼容的已提交设置时使用原默认模板并保留导入失败说明，不猜测损坏Profile。

### 7.4 分析包原生读取

Profile保留现有schema与参数规范；旧分析包保留原schema/package.json/parameter_profile.json/成员校验分支。新Benchmark分析包采用第10.4节独立package schema和显式成员清单；两个版本化读取分支归同一AnalysisPackageReader，不放宽任何原安全限额，也不将整个包解压到程序目录。

既有限额：JSON1MiB；成员最多128；单成员2GiB、总展开4GiB；超过1MiB成员压缩比最大250。检查绝对/越界路径、大小写折叠重复、符号链接、加密、不支持方法、成员集合和哈希。流式读取64KiB量级缓冲并支持取消，不能按声明大小直接分配数GiB。损坏包不启用库的“修复后继续”功能。[原检查](D:/AIMe/workspace/tools/TrackingProfile.py:730)。

ZIP64、Store/Deflate及原Python可读压缩方法用锁定库和黄金夹具验证；不支持的非基线扩展方法给明确错误。普通参数操作不以Benchmark Python作为读取后端。

## 8. Qt Widgets UI详细规格

### 8.1 主窗口和信息层级

采用一个MainWindow、一个轻量顶部状态区、一个概要卡片区、五个QTabWidget页面。状态卡片显示已有遥测，不能为视觉完整度补造测量值。保留五页名称、主要操作顺序和原生实时预览窗口。

```text
┌ AIMe v2.0                         实例连接状态   Core运行状态   保存状态 ┐
│ 性能             延迟                 GPU/Runtime         捕获/跟踪    │
├ 运行与状态 │ 实时预览 │ 跟踪诊断 │ Benchmark │ 热键与日志 ──────────────┤
│ 当前页：分组表单 / 参数表 / 会话结果 / 日志                             │
│                                                                    │
│ 页面底部：操作结果、校验提示与下一步可执行动作                           │
└ 连接与实例摘要                         当前版本 / 数据位置 / 诊断入口 ┘
```

优先级为：能否安全操作 → Core运行与连接 → 当前任务/参数保存 → 性能与GPU → 详细诊断。顶部“已连接”“运行中”“有未保存修改”分别表达三个事实，不能合成一个绿色“正常”掩盖未保存状态。

初始尺寸1120×860逻辑像素，先裁定在availableGeometry内。宽度小于950时四卡变两列；可用高度小于600时概要收缩为紧凑文本。页面使用QScrollArea或可伸缩QSplitter；关键连接/暂停/停止动作在紧凑布局仍可见。紧凑设计基准约760×460，实际工作区更小时允许滚动，不强设超出屏幕的最小尺寸。窗口几何持久化恢复必须裁定在当前显示器工作区，不能将旧屏幕坐标直接恢复为不可见窗口。

默认深色主题使用Fusion样式、QPalette和范围受控的QSS；不自行绘制全部基础控件。高对比度环境切换系统样式/调色板，保持键盘和辅助技术行为。Qt高DPI支持是基础，仍须验证字体放大、混合DPI和焦点。[Qt高DPI](https://doc.qt.io/qt-6/highdpi.html)、[可访问性](https://doc.qt.io/qt-6/accessible.html)。

### 8.2 五页的实现映射

| 页面 | 主要内容 | Qt实现与行为 |
| --- | --- | --- |
| 运行与状态 | 启动、停止、暂停/继续、重启、刷新、恢复默认；target、灵敏度、跟踪强度、头/身体等基础控制；原8类状态详情 | QGroupBox/布局、QPushButton、QComboBox；灵敏度最小0.001、强度0.5–1.5按原范围；头/身体滑块保留原转换规则。主动作36px高，辅助动作32px，可换行。重启先完成旧实例停止再创建新实例 |
| 实时预览 | 原preview选项、开关、窗口与当前捕获状态 | Widgets控制原Core预览；不在本版嵌入GPU帧、不增加Qt渲染链。预览不可用时显示已知原因 |
| 跟踪诊断 | 11模块、129参数、搜索/过滤、导入导出、应用/取消、重置、只读/派生值、trace操作 | QTableView＋ParameterEditModel＋QSortFilterProxyModel；参数name为身份；分析包按独立版本分派；dirty和revision冲突显式可见 |
| Benchmark | 原配置草稿、开始/停止、会话阶段、进度、输出目录、结果与报告 | BenchmarkCoordinator；保护期间解释哪些动作被锁定；不修改阈值和统计公式；报告位置以session记录为准 |
| 热键与日志 | 原热键捕获/验证、严重性/模块过滤、跟随/暂停日志、诊断导出 | 热键Editor保留原格式，Escape取消；只在明确捕获期间接收；日志QAbstractListModel/QListView，有界显示、批量更新 |

129参数显示“名称/当前运行值/草稿/单位或说明/状态”。布尔使用明确二态编辑器；int64使用带校验的文本编辑器，避免QSpinBox的32位限制；double使用支持原17位规范精度的文本编辑器，避免固定小数位控件截断。参数元数据决定类型、范围、只读和说明；基础短表单可以使用QDoubleSpinBox，但不作为129参数的通用codec。只读值可选择/复制，有明确只读标识；Disabled控件仅用于暂时不可交互状态。

“恢复默认”作用范围沿用原行为，页面必须明确是基础设置还是129参数。会影响活动草稿的导入/重置先展示丢失草稿范围；一次确认覆盖当前操作，不制造重复确认链。应用成功保持输入焦点，不每次刷新重建整张参数表。

### 8.3 字体、间距和组件尺寸

| 项目 | 规格 |
| --- | --- |
| 字体 | Segoe UI Variable或Segoe UI；中文回退Microsoft YaHei UI；遵循系统字体与放大比例，不内置商业字体 |
| 主正文/输入 | 12pt基准（约16逻辑px）；不以固定像素锁死系统放大 |
| 次级文字 | 10.5pt；需要阅读的错误信息仍用正文尺寸 |
| 分组标题 | 14–16pt、500/600字重；无需全大写 |
| 关键指标 | 20pt、600字重；指标名称/单位/更新时间随值显示 |
| 间距 | 4/8/12/16/24px；窗口外边距20、卡片内边距16、分组间距24 |
| 圆角 | 控件6、卡片8px；不把表格每行做成独立大圆角卡片 |
| 输入与按钮 | 32–36px基准高度；标签与错误说明可增长；图标辅助，不代替文字 |
| 表格 | 行高约32px，可根据字体增长；列宽可调整，名称/状态保留可见 |
| 日志 | 可选择复制；显示最多1000条，磁盘完整日志与界面窗口分别管理 |

使用Qt布局、sizePolicy与stretch，不用绝对坐标摆放业务控件。QSS只控制颜色/边框/间距和必要动态状态；不把业务状态写入样式字符串。状态通过属性如severity、pending、dirty驱动，改变后更新对应控件。

#### 页面内部布局和操作反馈

| 区域 | 布局/控件 | 状态与操作反馈 |
| --- | --- | --- |
| 顶部 | 连接、Core运行、保存三个独立文本状态；实例摘要可展开 | Connecting显示真实阶段；ConnectionLost保留未知运行状态；错误有明确来源 |
| 概要卡片 | 性能、延迟、GPU/Runtime、捕获/跟踪四组 | 主值、单位、来源/更新时间；原8组详情在运行页展开；卡片不隐去错误 |
| 运行页 | 上部启停主操作；基础设置成组；右侧/下部原状态详情，窄窗自动纵排 | Pending只禁止冲突动作；当前运行值和本地保存状态分别显示 |
| 跟踪诊断 | 上部模块/搜索工具栏；中部参数表；所选参数说明；下部原应用/取消/导入导出/重置动作 | 筛选后仍以name标识；dirty/conflict/只读说明可见；字段错误就地显示 |
| 预览页 | 原选项分组、当前状态与窗口开关 | 修改结果来自Core确认；原生预览仍是独立窗口，不以页面黑框假装实时画面 |
| Benchmark页 | 上部原配置；中部会话阶段/进度/保护原因；下部结果摘要与报告/目录动作 | 真实进度无已知总量时使用忙碌状态，不编造百分比/ETA；结果文件可用后才开放对应动作 |
| 热键与日志页 | 热键表单与有界日志区通过可调QSplitter分配空间 | 捕获焦点、Esc取消、日志跟随/暂停独立；暂停展示不停止生产者落盘 |

Benchmark页显示当前session、Core实例/版本、Profile身份、输出目录和最近状态更新时间，防止用户把旧结果当本次结果。报告/目录打开使用已有系统关联能力，不新增脚本Launcher；目标来自已校验的当前session输出记录。表格与日志的滚动位置、选择和焦点不因遥测刷新无条件重置。

Benchmark结果额外显示采集/结果/指标/包版本与实际生成组件身份。新指标在已支持结果结构下按稳定metric_id、名称、单位、值和可用状态显示；缺项显示unavailable，不置0。未知指标定义显示“定义未确认”，未知格式major显示不支持，均不能借当前版本阈值给历史结果重新判定。

### 8.4 深色tokens与交互状态

| token | 色值 | 用途 |
| --- | --- | --- |
| window | #101214 | 主背景 |
| surface | #181B1F | 卡片/页面 |
| raised | #20242A | 输入/次级浮层 |
| hover | #252B33 | 悬停背景 |
| divider | #424854 | 非交互分隔线 |
| control-border | #697789 | 必须识别的输入边界 |
| text | #F2F4F7 | 主文字 |
| secondary | #ABB3BF | 次级文字 |
| disabled-text | #7A8492 | 不可操作控件文字；说明原因用正常文字 |
| accent | #91B5FF | 主操作/焦点；实色按钮文字用#101214 |
| success | #69D39B | 运行成功/已提交 |
| warning | #F5C16C | 警告/未保存/等待确认 |
| error | #FF9B92 | 失败/输入错误 |

文本、边界与焦点对比度按实际相邻颜色验证：正文/次级至少4.5:1，关键非文字边界/焦点至少3:1；divider只作装饰，不能代替控件边界。状态同时显示图标、文字和原因，颜色不是唯一表达方式。背景不使用发光、渐变、模糊或大阴影。设计强调信息层级和任务，而不是聊天流。[Fluent设计原则](https://fluent2.microsoft.design/design-principles)。

本轮静态计算核对上述text/secondary/accent/success/warning/error/control-border在window/surface/raised/hover上的28组对比：文字最低6.75:1、边界最低3.13:1。此结果仅验证选定色值，不替代实际Widgets高DPI/高对比度/辅助技术验收。

| 状态 | 视觉与行为 |
| --- | --- |
| Hover | 背景变hover，不移动/缩放控件，不改变文本布局 |
| Focus | accent的2px焦点边界，完整Tab顺序；焦点与选中分别表达 |
| Disabled | 保留可读标签，控件不可触发；邻接文字解释如“Benchmark保护期间不可修改” |
| Error | 错误图标＋短原因＋可执行修正；字段错误就地显示，关键实例失败另有横幅 |
| Warning | 黄色文字/图标；区分当前能继续操作与必须停止的错误 |
| Running | 成功色＋“运行中”；只有Core确认后进入，连接成功不等于运行 |
| Connecting | 小型忙碌指示＋当前真实启动阶段；允许取消自有启动，不显示假百分比 |
| Disconnected | 中性色＋“未连接”；保留本地草稿；阻止运行写操作 |
| ConnectionLost | 警告＋“连接中断，运行状态待确认”；不误写“Core已停止” |
| Pending | 动作旁显示等待确认；同类写操作暂禁，状态刷新继续；未确认不显示成功 |
| AppliedUnsaved | “已应用，未保存”＋重试保存/恢复保存值；不丢失运行值与草稿依据 |

Esc仅取消可取消的编辑/导入/启动；不能无条件停止Benchmark。Enter只触发当前明确默认动作，参数编辑中的Enter完成字段校验。按钮有accessibleName，状态摘要可被辅助技术读取；不因每秒遥测重复发出干扰性通知。

### 8.5 刷新与性能预算

遥测可见时1s轮询，最小化时5s，Benchmark保护期间降至10s；参数页可见时2s刷新运行快照，保护期间10s且不覆盖dirty；会话状态读取0.5s；现有lease心跳5s/有效30s。日志批量刷新50–250ms。通信队列受第5节限额约束，同类读请求合并。

本地键盘/点击反馈目标小于100ms；Core应用完成另按实际响应展示Pending。UI耗时、冷启动和缓存构建时限是后续测量/验收预算，本文不把设计目标写成实测成绩。

## 9. 完整ZIP的真实布局和依赖规则

### 9.1 用户解压后的结构

```text
AIMe-v2.0-win-x64/
├─ AIMe.exe                          唯一普通入口，第一方GUI
├─ Qt6Core.dll / Qt6Gui.dll / Qt6Widgets.dll / Qt6Network.dll
├─ 合法的app-local MSVC x64 CRT文件   按实际导入和许可收集
├─ qt.conf                           Prefix=.；Plugins=.；Translations=translations
├─ platforms/qwindows.dll
├─ styles/、imageformats/、tls/       仅实际依赖且通过部署验证的插件
├─ translations/                     需要的Qt中文翻译
├─ core/
│  ├─ AIMeCore.exe                   第一方Core
│  ├─ opencv_world4130.dll
│  ├─ onnxruntime.dll
│  ├─ onnxruntime_providers_shared.dll
│  ├─ onnxruntime_providers_nv_tensorrt_rtx.dll
│  ├─ tensorrt_rtx_1_5.dll
│  ├─ tensorrt_onnxparser_rtx_1_5.dll
│  ├─ tensorrt_plugins.dll
│  ├─ cudart64_12.dll
│  ├─ IbInputSimulator.dll
│  └─ 合法的app-local MSVC x64 CRT文件
├─ runtime/benchmark/python/          冻结的完整私有CPython3.14.3
├─ tools/benchmark/                   worker及实际本地依赖模块
├─ models/tensorrt-rtx/
│  └─ CS2_320_v26m_TensorRT_RTX_MIXED_FP16_FP32PP_IO32.onnx
├─ contracts/
│  ├─ MODEL_CONTRACT.json
│  ├─ TRACKING_PARAMETERS.json
│  └─ benchmark/                     支持的schema/指标定义/兼容清单
├─ defaults/
│  ├─ settings.template.json
│  └─ profile.template.json
├─ licenses/                         本项目、各供应商、静态库及对应源码信息
├─ release.json                      发行身份、路径/契约/依赖锁摘要
├─ SHA256SUMS.json                   载荷清单；不包含自身
└─ README.zh-CN.md                   单入口、条件、数据/回退/校验说明
```

上述已知Core DLL清单来自现有部署；后续以实际PE导入、延迟导入、EP加载和干净运行检查收敛闭包，缺依赖必须使打包失败。不能把“这9个文件”当作无需验证的永久闭包。供应商文件名保持，以便RTX EP的传递依赖正常解析。GUI和Core分别邻接所需CRT，重复字节允许，优先于隐式跨目录查找。

源码工程中的AIMe.json与发行release.json职责不同：前者服务维护工具，后者服务用户运行。ZIP不复制开发项目入口、CMakeCache、源码、QtTest、PDB、旧Tk面板、CMD/PS普通启动器、用户日志、活动配置、GPU缓存或私钥。

### 9.2 Windows/Qt加载设计

Windows导入表中的DLL在main之前即可加载，必须首先满足EXE邻接依赖；不能依靠main中的AddDllDirectory弥补缺失Qt/OpenCV/CRT。系统API-set、系统DLL、nvcuda/NVML等驱动组件来自Windows/NVIDIA驱动，不复制System32文件。[Windows DLL搜索规则](https://learn.microsoft.com/en-us/windows/win32/dlls/dynamic-link-library-search-order)。

GUI自身的Qt/CRT缺失可能在进入Qt代码前被Windows加载器拒绝，此时无法依赖本GUI的ErrorPresenter显示错误。通过完整载荷/Hash检查、Windows加载错误与README排查说明处理；不因此新增多层Launcher。Core的加载失败则由已经运行的GUI进程监督报告。

GUI在QApplication前清理本进程继承的QT_PLUGIN_PATH、QT_QPA_PLATFORM_PLUGIN_PATH等外部覆盖，使用邻接qt.conf。Core正常导入完成后设置安全默认搜索目录，延迟ORT、EP及IbInputSimulator用已验证的绝对路径和LoadLibraryExW加载语义；传递依赖优先当前DLL目录与System32。删除v2副本中的未知裸文件名回退，不改变输入业务算法。

发布子进程使用明确exe/context/工作目录；不依赖永久PATH、CUDA_PATH、PythonPATH、开发机Qt SDK或固定D盘。普通GUI/core路径由实际模块位置确定；发行包可以位于其他盘符、中文和空格目录。用户态运行文件不动态下载、解包至temp再执行或自更新覆盖。

Qt部署工具固定为已锁Qt SDK中的windeployqt，参数采用release、指定输出目录、中文翻译、禁用自动CRT收集，并使用 **--no-patchqt** 保持供应商Qt字节：

```text
windeployqt.exe --release --no-compiler-runtime --no-patchqt --translations zh_CN --dir <staging-root> <staging-root>/AIMe.exe
```

此处为发布步骤规格，不是本轮执行命令。Qt官方说明部署工具可能修补QtCore路径，且CRT的编译器目录回退文件未必可再分发；因此采用qt.conf定位、原字节核对和合法REDIST独立收集。[Qt Windows部署](https://doc.qt.io/qt-6.11/windows-deployment.html)、[Microsoft再分发](https://learn.microsoft.com/en-us/cpp/windows/redistributing-visual-cpp-files?view=msvc-170)。

MSVC14.44编译环境、现有REDIST补丁版和Qt6.11.3最低CRT要求不能只凭主版本相同判定。A04确认合法x64 REDIST版本满足全部PE与SDK要求，锁来源/版本/哈希；必要时从Microsoft正式渠道补齐到D盘工具目录，既不修改v1的CRT，也不让用户安装开发工具。

### 9.3 Runtime和许可

r2复制原GPU/Input/模型字节，重新记录来源与哈希；Qt/runtime更新不得顺带升级ORT、CUDA、OpenCV或模型。供应商加载链变化必须与算法升级分开验收。

Qt动态DLL、静态Archive/spdlog依赖、本项目各目录不同许可必须逐项记录。现有根MIT与workspace PolyForm Noncommercial不能合并宣传为整项目MIT。minizip-ng是zlib许可；bzip2、liblzma、zstd、spdlog各保留适用原文。Qt采用适用的开源模块/许可，提供Qt版本、来源、相应源码获取/留存信息、修改说明及允许用户替换动态库的安排；不设置不可解除的Hash启动封锁妨碍许可所需替换。Hash验证报告能区分“正式载荷”与“用户修改环境”，修改环境的兼容性不作为官方原包验收结论。[Qt许可](https://doc.qt.io/qt-6/licensing.html)、[LGPL义务](https://www.qt.io/development/open-source-lgpl-obligations)。

licenses内提供统一THIRD_PARTY_NOTICES.md索引，并保留各组件适用许可原文。索引逐项记录组件/版本、公开来源、入包文件范围、对应供应商Hash记录、原签名状态、许可及相应源码信息位置；不把本机SDK路径或私有仓库凭据写入用户包。静态编译组件的源码输入/选项可追溯至冻结依赖锁，预编译供应商文件可追溯至原始发行物。GUI/Core第一方归属与供应商组件在索引中区分。

包完整包含用户态依赖，不代表自带GPU/输入系统驱动。没有兼容硬件/驱动时GUI仍可启动并解释Core前置条件；不自动安装驱动、提升权限或绕过系统策略。

## 10. Benchmark、日志和诊断的接入设计

### 10.1 Python保留边界

Python仅保留在按需Benchmark与维护/验证工具中。Qt普通运行、参数管理、Profile/分析包处理不加载Python。第一版worker冻结现有完整CPython3.14.3及必要标准库/本地模块，采用私有隔离配置；不要求用户配环境，不在线pip安装。

现有Benchmark不需要Tk、NumPy或Python ORT，但裁剪标准库可能影响ctypes、zlib、编码、统计和报告。v2.0不以盲目删除runtime文件追求体积；完整供应商发行物即使带未调用的Tk资产，也不意味着普通启动依赖Tk。后续体积优化另立有验证依据的任务，不进入本版本。

tools/benchmark收集AIMeBenchmark、BenchmarkSession、TrackingProfile、V123DataContract及其实际本地依赖，新增RuntimeContext的Python薄适配；不复制无关旧面板/模型转换/开发SDK。实际模块闭包由A24确认并锁定。

worker由绝对python.exe以-I、-B、UTF-8模式启动，Win32隐藏控制台。第一方受控._pth仅列私有标准库路径；已有worker入口增加一个标准库bootstrap适配，先校验context内的生产者目录/文件Hash，再显式加入该目录导入本地worker模块。dev为会话冻结的小源码/契约快照，release为只读ZIP tools/benchmark目录。不能依赖-I移除的脚本目录、PYTHONPATH、用户site或cwd，也不能加载分析包中的代码。._pth/bootstrap属于第一方配置/工具，供应商PE/PYD原字节保持；普通GUI不执行Python。

dev启动会话前只复制必要.py及schema/指标定义到该session的producer快照，计算producer_id；整套私有Python、GPU库与模型不重复制。这样编辑workspace/tools或指标定义不会让进行中的worker混入新模块，后续会话才使用新源。release载荷已经冻结，无需再复制一整份worker；结果记录实际producer/Core/GUI身份，而不是仅记录软件版本号。

### 10.2 会话身份与精确PID

GUI为每次会话生成session UUID和私有worker-context，传入经过验证的Core instance_id、实际端口、PID/创建时间、凭据和输出路径。worker必须attach-only，连接错误不启动其他Core。所有业务请求使用第5节v2封装，原Benchmark采样/阈值保持。

会话mutex采用第5节v2 namespace；状态、授权、命令、process.log归当前dev数据域或release槽内的session。临时会话schema仍为aime.v2.benchmark-session.v1；持久结果独立采用第10.4节版本，与session控制、TCP及Settings版本无关。现有心跳/lease保持。停止命令校验session UUID、owner和活动状态，不用旧版文件或固定47639。

Core CPU/内存采样使用显式PID对应句柄及GetProcessTimes/GetProcessMemoryInfo，经Python标准库ctypes调用，保留指标字段和计算方法；不再通过PowerShell按“AIMe”名字选择第一项。正常流程不使用PowerShell、ExecutionPolicy Bypass或进程名批量taskkill。可选NVIDIA指标若需要nvidia-smi，从可信系统驱动安装位置解析绝对路径并校验来源，缺失时报告unknown与原因；不能依赖SDK/PATH或将缺失伪造为0。

GPU利用率等原设备级指标继续标为设备级测量，不能因Core PID已明确就改称该进程独占指标。用户同时运行其他GPU应用时保留采样条件说明。

GUI关闭且Benchmark继续时，Core和worker仍拥有独立日志/句柄，worker lease继续有效。重开GUI只接管同身份/同context的会话；PID复用、路径移动、旧instance或不同build一律拒绝盲目恢复。Benchmark附着的Core收尾不停止，用户之后可从同版本GUI正常停止。

### 10.3 日志、保留和诊断

Core第一方cout/cerr通过RuntimeLog兼容桥导向spdlog；保留原消息内容，补充release/instance、级别和时间字段。线程中不访问Qt。异步队列有界（起始8192项），出现overrun计数和关键错误须在状态/同步错误通道保留，不能静默把日志丢失表达为运行成功。供应商直接写原始stderr不保证被桥完整捕获；其加载/返回错误应由接入层记录。

每个生产者自己落盘，GUI按路径读取有界增量，避免依赖GUI一直排空匿名管道。Core/GUI日志以10MiB×5轮转为起始上限；Benchmark session日志独立轮转，正式CSV/报告/trace结果不按调试日志删除。自动清理只处理当前namespace内无活动句柄、超出保留策略的旧临时状态和诊断日志；不得跨release删除Profile、结果或缓存。磁盘不足必须反馈。

ErrorPresenter依据稳定错误码展示阶段、原因和动作：路径/权限、模型/契约、GPU/driver、DLL/EP、协议身份、revision冲突、保存失败、Benchmark lease、包校验。诊断导出只包含允许字段、版本/依赖哈希、错误与用户选择日志；去除token、个人路径中不必要信息及活动凭据。默认不采集截图、全内存dump或第三方软件数据。

### 10.4 Benchmark独立格式与指标版本体系

#### 10.4.1 现状与四个独立版本

当前writer产出run.json、metrics.csv/tracking_trace.csv/tracking_episodes.csv/selection_candidates.csv/acquisition_trace.csv/raw_input_trace.csv、performance_telemetry.json、summary.md，再写package.json和analysis_package.zip。run元数据已有algorithm_revision/Profile/revision等身份，但不能据此推导指标定义版本；performance schema还使用aimer.v1.16.performance.v1。[现有成员](D:/AIMe/workspace/tools/AIMeBenchmark.py:127)、[writer](D:/AIMe/workspace/tools/AIMeBenchmark.py:1739)、[包](D:/AIMe/workspace/tools/AIMeBenchmark.py:3018)。

采用四个版本族，初始均1.0.0；schema字段是稳定族名，schema_version是独立MAJOR.MINOR.PATCH。app_version、build/component身份、algorithm_revision、control/settings/session/Profile版本分别记录，不能互相代替：

| 版本族 | 稳定标识 | 管理内容 |
| --- | --- | --- |
| samples | aime.benchmark.samples | 六类CSV及性能采集的stream_id、字段类型/单位/时基/缺失策略、输入采集契约与编码 |
| result | aime.benchmark.result | run.json的来源、采样描述、结构化指标/判定、artifact目录和终态 |
| metrics_spec | aime.benchmark.metrics | 指标ID/定义、过滤/窗口/聚合/分位数算法、方向、数据充分性、分析/判定规则 |
| package | aime.benchmark.analysis-package | package.json、包内成员角色、路径/Hash/大小、版本引用和安全读取布局 |

samples是完整采集契约版本，内部为每个流独立stream_id/字段描述；v2.0不再为每个CSV建立一套版本号。控制协议仍负责命令和传输；采集字段变化由采集契约与Core能力清单确认，不能因TCP能连接就假定字段齐全。指标定义只决定解释/计算，不决定Core/GUI能否握手。

版本独立不等于忽略真实依赖：如果改变既有命令/封装/get_status等协议字段并破坏调用方，控制协议仍须相应演进；只修改离线指标公式或增加可协商的采集结果，不机械升级软件/Settings/TCP版本。

格式定义使用JSON Schema Draft2020-12的离线文档；$schema声明的是JSON Schema方言，不是AIMe应用数据版本。运行期用已有typed C++/Python校验和明确版本适配，不新增通用脚本/插件执行器或联网schema解析。[JSON Schema规范](https://json-schema.org/draft/2020-12/json-schema-core)。

#### 10.4.2 版本变更规则

按SemVer的兼容意图制定本项目具体规则；同一族/版本一旦用于结果即不可原地修改，内容SHA变更必须有新版本。开发中的试验定义使用明确预发布版本如1.1.0-dev.1，不把任意改动都写回1.0.0。[SemVer](https://semver.org/)。

| 变化 | 升级规则 |
| --- | --- |
| 格式增加可选字段/stream、保留旧类型/含义/缺失规则 | 相应samples/result/package MINOR；旧支持字段可读取，未知扩展不参与判定 |
| 删除/改名必需字段、单位/类型/时基或缺失含义变化、包成员规则破坏兼容 | 相应族MAJOR；通过显式适配/迁移处理 |
| 不改变接受数据/数值含义的描述/校验实现修正 | 相应族PATCH，仍保留新版本与新Hash |
| 新增指标且既有指标数值/定义不变 | metrics_spec MINOR |
| 既有指标公式、采样过滤/窗口、聚合、判定含义变化；修正导致同输入指标值改变的计算Bug | metrics_spec MAJOR；历史结果不能与修正结果无标签混用 |
| 指标说明/展示拼写修正，数值和判定不变 | metrics_spec PATCH；纯Markdown排版也可只记录renderer/producer变化，定义不改则不必升级定义 |
| Core控制算法变化但采集/指标格式和定义不变 | 不强制升级这四族；记录Core component_id/algorithm_revision/Profile与实际输入 |
| worker进程/路径/UI Bug修复，不影响格式/指标定义 | 不强制升级四族；producer/component身份变化可追踪 |

结果同时冻结evaluation_config：实际阈值、开关、场景和输入选择的值与Hash。阈值输入不同不等于指标公式变化；相同metrics_spec不保证不同评价配置的pass/fail可直接比较。指标定义版本＋定义SHA＋评价配置＋采集条件共同构成解释依据。

#### 10.4.3 定义目录和结果记录

workspace/benchmark/contracts保存离线schema、samples定义、metrics定义与支持清单；发行复制至contracts/benchmark。每个已发布版本文件保留，索引记录族/版本/内容SHA/适配器能力。结构化metrics定义包含metric_id、类型、单位、来源stream/字段、有效样本过滤、窗口/统计方法、缺失与不足规则、方向和判定规则说明；公式描述仅为数据，不执行来自导入结果的Python或表达式。

每个会话开始就冻结benchmark_versions（四族ID/version/定义SHA）、samples_spec.json、metrics_spec.json、实际producer_id/Core/GUI组件、app_version/build来源、mode/workspace或release、instance/session、algorithm_revision、模型/参数/Profile指纹、evaluation_config与采集能力。运行中源码/定义修改不会改变该会话版本。

| 结果载体 | 必须记录的信息 |
| --- | --- |
| run.json | 新result族/schema_version；benchmark_versions、来源/配置/能力、metric_id→值/状态/单位/样本数及原诊断/判定；原业务字段含义保留 |
| 六类CSV | 原列及编码规则保持初始基线；每个CSV邻接<文件名>.meta.json，记录samples/result/metrics版本、stream_id、字段描述、来源和最终CSV SHA；不在CSV首行插注释破坏DictReader |
| performance_telemetry.json | 保留旧payload schema与字段含义；追加独立benchmark版本/采集描述和来源，Reader不把旧payload schema当metrics版本 |
| parameter_profile.json/parameter_snapshot.json | 原参数契约与Hash保持；会话来源和Benchmark版本由run/package引用，不给严格Profile擅加未知字段 |
| summary.md | 文首可读版本/来源/评价配置摘要，说明派生于哪个run.json Hash与renderer/producer；不是机器读取指标的权威数据源 |
| package.json | 新package族/schema_version，benchmark_versions、来源、成员清单/角色/声明schema/大小/SHA；含CSV sidecar和两份定义快照 |
| analysis_package.zip | 完整收录上述清单；沿用所有原安全限额，不能写入代码、凭据或活动session状态 |

run.json仍作为权威结果JSON，结果适配层从既有分析函数获取结构化值和原诊断，Markdown由同一数据渲染；不通过解析Markdown反推指标。格式version字段不再承担app_version；若保留旧兼容字段，其意义明确标为legacy，不能用于新版本分派。

writer由已冻结stream定义选择实际输出列；新增需保存的采集字段必须进入定义/版本和测试，不能仅由当前DictWriter的extrasaction=ignore静默丢弃。包成员由已支持package版本的角色/清单产生，增加可选采集产物须更新对应合同；Reader仍验证声明成员与实际成员一致，不能为未来扩展接受任意额外文件。

采集中可发布带collecting/finalizing的run与元数据，文件Hash未完成就明确缺失/未最终化。终态先关闭数据文件，计算CSV Hash并写sidecar，写最终run，再生成summary及成员Hash，最后原子提交package；package不哈希自身，run不引用summary/package的内容Hash，避免循环。失败/取消也记录实际版本、可用数据和错误，不伪造complete。

#### 10.4.4 Qt/worker能力协商与旧结果

BenchmarkContracts采用同一离线定义与fixtures，Python writer/reader和Qt typed Reader各有薄适配。GUI启动会话前核对worker支持的write版本、Core采集能力和GUI最低可读结果；不兼容则给出缺失字段/版本原因，不自动替换Runtime或改当前协议。worker独立工具也执行相同校验。

Qt读取结果先校验大小/Hash/包路径，再按package/result/samples族与版本分派。已支持major的可选扩展字段保留，通用metric表按metric_id显示，新增指标不必为每个名称重编GUI；定义SHA未识别的指标可展示原始值与定义说明，但不授予“已确认可比较”结论。未知major不按最新schema硬读；仅显示安全的来源/不支持状态，原文件保留。临时session状态版本只控制当前会话，不替代历史结果版本。

旧aimer.v1.23.analysis-package.v1、旧CSV/JSON/Markdown继续只读识别，保留原字节/Hash与原Profile提取能力。来源足够且经A01冻结映射确认的结果可标记明确legacy契约；没有可靠指标来源时标记unversioned/definition_unverified，metrics版本为null，不凭文件夹名、app_version或列名补造1.0.0。不能将历史“0/空值/数据不足”按新缺失规则静默改义。

格式迁移与重新分析区分：

- **migrate-results**：私有Benchmark CLI的显式操作，校验输入、选固定source→target适配器，只转换结构/附来源映射；原指标值保留，输出新目录，记录源文件Hash、适配器producer、source/target版本及转换损失。不能把格式迁移标成使用新版指标重新计算。
- **reanalyze-results**：以明确新metrics_spec/evaluation_config解释历史原始采集，检查必需字段/单位/时基；缺数据则unavailable，不能补造新采集。输出新analysis_id并关联原session/输入Hash，保留原结果。v2先提供既有数据/定义的受控重分析路径，不建设动态插件平台。

支持清单只列真实实现/验证的直接适配器，v2初始覆盖原v1.23契约与新1.0.0；未来版本增加时再添加对应转换，不预建无限迁移框架。指标定义/输入兼容之外，控制算法、模型/Profile、场景和采样条件也须一致或显式解释；“格式可读取”不等于“结果可直接比较”。

## 11. 单一发布流水线

### 11.1 流水线步骤、输入和输出

维护入口复用v2副本tools/aime.py，提供一个编排入口；CMake install、windeployqt、SignTool和Python zipfile各完成自身标准工作。维护CLI可在开发机使用PowerShell/Python，但用户普通启动仅EXE。本轮只设计入口，不新增发布脚本。

| 步骤 | 输入 | 操作与前置条件 | 输出/失败判定 |
| --- | --- | --- | --- |
| R01冻结输入 | v2工作区、组件、工具/依赖锁、参数与Benchmark契约 | 显式候选操作；核对四类Benchmark版本/Hash，冻结producer及完整build_id/release_id/candidate_id；不读dev活动配置 | 冻结输入与独立候选构建根；输入不完整则失败 |
| R02编译 | R01；full-release候选preset | 指定MSVC/Ninja/Qt/CUDA；独立候选tree完整构建GUI/Core，不复制dev对象/活动载荷；验证纯CPU目标 | EXE/组件及完整构建记录；不得复用v1/dev build cache |
| R03初始安装树 | R02；CMake install规则 | 创建新的空候选staging，按布局收集第一方EXE/资源 | 唯一candidate目录；发现旧残留失败 |
| R04 Core依赖 | R03；r2.lock；合法CRT | 导入/延迟依赖与显式EP/Input闭包收集，原供应商字节核验 | core完整依赖；缺项/来源不明失败 |
| R05 Qt部署 | R03；锁定windeployqt/Qt/CRT | 按第9节部署；qt.conf；供应商逐文件原Hash核对 | GUI DLL/插件/翻译闭包；被修改/非发布DLL失败 |
| R06剩余载荷 | R04/R05；Python/worker/模型/参数和Benchmark契约/模板/许可 | 收集冻结worker/版本注册表/历史适配能力，release.json固定；不引用可变workspace或dev-data | 完整未签载荷；来源锁、版本和路径闭合 |
| R07未签运行验证 | R06；独立test context | GUI启动/连接/暂停安全状态、参数和Benchmark smoke；GPU用例分时 | 验证记录写build/verification；不写candidate用户数据 |
| R08第一方签名 | R07；已核对证书与SignTool | 只签白名单第一方PE，SHA256和RFC3161时间戳 | 已签GUI/Core；缺时间戳/证书不匹配失败 |
| R09签名验证 | R08；受控信任测试环境 | 签名、摘要、证书pin、时间戳、受控链校验；供应商保持原签名状态 | 包外签名记录；不将第三方Unsigned当异常补签 |
| R10 SHA清单 | R09；冻结载荷 | 为全部发行文件记录相对路径/字节数/SHA256；清单排除自身 | SHA256SUMS.json；后续载荷修改使候选作废 |
| R11最终ZIP | R10 | zipfile ZIP_DEFLATED/ZIP64、排序相对路径、单根目录；无联接/绝对/重复路径 | dist中候选ZIP；私钥/日志/缓存扫描失败则拒绝 |
| R12解压后验证 | R11；独立新测试目录 | 先验证成员及全Hash/签名，再运行解压副本；中文/空格路径、关闭SDK/PATH依赖、程序只读 | 最终运行与完整性记录；验证失败回到原因步骤重新形成候选 |
| R13 ZIP摘要 | 通过R12的ZIP | 计算最终ZIP SHA256，生成包外发布说明/校验文件 | ZIP＋包外SHA256及证据；不再修改ZIP |
| R14发布门禁 | 全部记录 | 通过A34–A38门禁并核对版本/许可/回退说明 | 本地正式可交付产物；外部上传另需用户授权 |

```mermaid
flowchart LR
    S["冻结源码与锁"] --> B["MSVC/Ninja构建"] --> I["CMake安装树"]
    I --> D["Core闭包＋Qt部署＋私有Runtime"] --> V["未签验证"]
    V --> SIG["第一方签名＋时间戳"] --> CHECK["签名验证"]
    CHECK --> H["载荷SHA清单"] --> Z["最终ZIP"]
    Z --> E["解压运行与校验"] --> HASH["ZIP包外SHA"] --> GATE["发布门禁"]
```

R07验证单独context，不在运行中修改EXE/DLL。R12使用封闭测试数据域；普通发布模式另在干净用户环境验证LocalAppData。签名必须在Hash之前，签名后的资源/版本编辑会破坏签名，因此PE元数据先完成。诊断、构建、证书指纹核对和签名验证日志放包外build/verification，不把本机路径/token带入ZIP。

build_id标识冻结输入；时间戳和ZIP元数据可能引入字节差异，不承诺签名ZIP逐字节可复现。要求的是输入、工具、步骤和实际产物均可追踪。二次打包须再次验证，不以旧校验记录替代。

### 11.2 Hash清单和发行元数据

release.json使用aime.v2.package.v1，记录app_version、完整build_id/release_id、runtime_id、PE架构、相对入口/Core/模型/契约/worker路径、工具/依赖锁摘要、原模型和参数哈希、签名策略ID。日期为冻结发行输入日期，签名动态结果不回写这个已冻结文件。

release.json也记录各component_id和所支持Benchmark版本/定义SHA，producer由候选源快照构建；不从dev聚合ID推定发行完全一致。dev-manifest是本地可变当前产物索引，每次运行复制为不可变来源快照，不能替代release.json或进入官方ZIP。只有显式候选执行本节全链；dev-build/dev-run不隐式调用R01–R14、签名或ZIP。

SHA256SUMS.json使用aime.v2.hash-manifest.v1，记录每个载荷成员相对路径、大小、SHA256，包括release.json、签名后PE及供应商文件；它不哈希自身，ZIP包外摘要覆盖整个ZIP。清单不替代真实可信下载来源：同一不可信渠道可同时替换载荷和Hash，需在受控发布位置核对ZIP摘要/证书指纹。

最终ZIP必须完整自足；不发布“只有EXE”的增量覆盖包，不在运行中补下载业务DLL。v2.x更新先结束当前Core/Benchmark，解压到新的目录，启动新入口；旧目录保持用于回退，不能边运行边覆盖。

## 12. 个人开发者Authenticode具体策略

### 12.1 签名对象和信任范围

采用一致的开发自签名策略签署第一方GUI/Core。未来实际存在并入包的第一方DLL/诊断EXE才加入白名单；不为签名形式额外制造诊断程序。签名不改变GPU/Input业务兼容性，不保证SmartScreen或第三方放行。[Microsoft代码签名](https://learn.microsoft.com/en-us/windows/apps/package-and-deploy/code-signing-options)、[SmartScreen信誉](https://learn.microsoft.com/en-us/windows/apps/package-and-deploy/smartscreen-reputation)。

| 类别 | 策略 |
| --- | --- |
| AIMe.exe、core/AIMeCore.exe | SHA256 Authenticode，自有证书、相同策略、RFC3161时间戳 |
| 实际新增第一方PE | 审查归属后加入显式签名白名单 |
| Microsoft/NVIDIA/Qt/OpenCV/ORT/Ib/Python及第三方PYD/DLL | 原始供应商字节、原签名状态、原Hash；不追加、不覆盖、不补签 |
| Python源码/JSON/模型/许可 | 载荷SHA清单验证，不用PE SignTool |

自签名能证明文件未在签名后改变、并与指定开发密钥关联；公众系统通常不信任此证书链。SHA验证/公钥pin与公众CA信任是不同层次。ZIP不要求用户导入根证书，不自动操作用户Root/TrustedPublisher存储。

### 12.2 证书与私钥管理

后续A31使用Windows PKI New-SelfSignedCertificate创建Type=CodeSigningCert、RSA3072、HashAlgorithm=SHA256、Microsoft Software Key Storage Provider、KeyExportPolicy=NonExportable，存CurrentUser/My，有效期策略为两年。证书生成仅实施时发生，本轮未操作证书库。[官方参数](https://learn.microsoft.com/en-us/powershell/module/pki/new-selfsignedcertificate?view=windowsserver2025-ps)。

私钥保存在Windows CNG提供程序和用户密钥保护范围，不落入项目、ZIP、共享盘或Git，不导出PFX。只导出公开CER供指纹/签名核对。开发机操作系统/账户丢失可能导致密钥无法恢复；采用新密钥轮换并发布新pin，不隐瞒身份变化。

本地签名策略记录证书存储、SHA1 thumbprint（SignTool查找标识）、证书DER SHA256、公钥SHA256、CodeSigning EKU、有效期、证书策略ID。**thumbprint是查找标识，文件摘要仍为SHA256。** 公开身份/轮换信息可进入正式文档；本机证书选择/存储配置是本地文件，私钥与本机工作记录不提交。

不得每次构建重新生成证书，避免每个版本换开发身份；到期/泄露时更新策略及上一公钥记录。开发自签名路线不包装为免费公众信任证书。

### 12.3 SignTool与时间戳

工具固定到已确认Windows SDK的SignTool.exe绝对路径。签名参数规格：sign、/fd SHA256、/sha1 <已核对thumbprint>、/s My、/tr http://timestamp.digicert.com、/td SHA256；不使用按证书名字自动选“第一个”的策略。SignTool在签名前验证选择证书的完整pin/EKU/有效期与白名单PE身份。[SignTool](https://learn.microsoft.com/en-us/windows/win32/seccrypto/signtool)。

DigiCert公开文档提供此RFC3161时间戳服务；本轮只确认文档，不声称实测可用。正式候选要求有效时间戳；网络失败有限重试并保留失败候选，不静默降级成“已完成正式签名”。HTTP时间戳响应仍需验证签名/时间戳证书链。[时间戳说明](https://knowledge.digicert.com/solution/troubleshooting-timestamping-problems)。

### 12.4 两类验证环境

1. **受控验证账户/VM**：后续明确设置测试信任时只导入公开开发CER至该隔离环境的CurrentUser Root，建立可验证链；这是测试环境准备，不是用户安装要求。SignTool verify /pa /all /v通过且pin、文件摘要、签名时间、RFC3161链与有效期符合策略。恢复/删除测试信任记录需可追踪。
2. **普通干净系统**：预期自签名可能UntrustedRoot；记录该结果，仍检查签名存在、指定公钥和文件摘要/时间戳。不能将BadDigest、缺签、错误证书或无效时间戳混为“自签名正常”。不通过关闭验证或修改用户安全配置将其宣称公众可信。

签名记录保存于包外，含每个第一方文件SHA和证书pin。供应商原状态逐项比较，Unsigned供应商文件不因统一策略被重签。发布完整性与“第三方策略兼容”分别验收。

## 13. 第三方防护环境的工程兼容边界

| 分类 | 当前因素/场景 | v2方案及验收结论 |
| --- | --- | --- |
| A：工程可以改善 | CMD/PowerShell/Bypass/Python普通入口、多层启动、旧路径、PATH依赖 | Qt标准GUI EXE直接启动Core；私有Benchmark按需；启动树/加载模块检查证明普通链无脚本解释器 |
| A：工程可以改善 | 供应商来源不明、DLL布局和传递依赖、开发机SDK泄漏 | 原字节r2锁、邻接依赖、windeployqt、合法CRT、干净机验证；不把“布局清晰”当实际加载成功 |
| A：工程可以改善 | 运行改程序目录、临时EXE、覆盖更新、版本混用 | 只读载荷＋独立数据、完整更新与回退、namespace/端口/PID识别、签名与Hash可追踪 |
| B：核心业务行为 | 屏幕捕获、热键、低延迟输入输出、第三方输入后端行为 | 原能力保持；如策略针对这些行为，Qt/ZIP不能消除；供应商内部行为未经本轮逆向，不推断其实现 |
| C：外部策略 | 第三方白名单、发布者/信誉判断、受控会话限制、指定GPU/输入/应用行为规则 | 只能通过正式说明、兼容验证或厂商支持确认；不能通过目录、改名、自签名保证放行 |

关于宙斯的结论限于已观测现象与工程因素；本轮未运行该环境、未验证其拦截规则。因此验收报告分别写“标准工程形态达标”和“指定版本环境实测结果”，不能把前者推导为后者。Qt入口、签名和Hash均不设计隐藏/伪装/绕过功能。

标准运行不永久改PATH、不自动添加安全排除项、不删除下载来源标记、不动态替换业务EXE/DLL、不请求常驻管理员权限。GPU/输入驱动前置条件在诊断中明示，供应商异常保留错误证据。工程兼容测试只检查正常启动、来源、加载、实例和业务结果。

## 14. 按依赖排序的实施原子任务

### 14.1 执行规则

以下任务是未来实施依据，**当前未实施**。所有修改范围默认位于D:/AIMe2.0；表内workspace、tools、shared、build、dist均为该根下路径。D:/AIMe只用于经过授权的只读基线/导入；开发工具安装按第3节D盘独立SDK规则。每项完成必须提供对应证据；任一完成条件不满足即保持未完成，不能凭“代码已写”进入依赖任务。

默认一次实施一个任务。每个任务完成后更新本地MISSION_CONTROL已完成/下一步；失败记录原因和证据，保持上一已验证快照。任务依赖可允许无共享变更的检查并行，但不改变单项提交目的和完成门槛。实际实施要在各任务开始时检查工作区，不覆盖用户新增内容。

### 14.2 基线、根目录和第一次GUI

| ID | 任务目标 | 修改范围 | 前置依赖 | 完成条件 | 验证方式 | 对后续提供的能力 |
| --- | --- | --- | --- | --- | --- | --- |
| A01 | 冻结v1.23保护基线与功能验收向量 | docs/baseline：源码/工具/契约/模型/Runtime哈希、原功能映射和受控测试输入；D1只读 | 无；取得实施授权后开始 | 能准确区分既有工作区改动、冻结快照和发行二进制；129参数/5页/Benchmark字段及原核心检查命令列明；不含维护者秘密/活动配置 | 核对基线Hash、旧版构建身份、原检查记录与功能矩阵；不得将旧记录冒充新测试 | 可追踪来源和保护边界；所有迁移的比较依据 |
| A02 | 建立独立v2源码根和仓库身份 | 根AIMe.json、独立.git、codex/v2.0、workspace/tools/docs；保留已存在设计/用户文件 | A01 | 明确冻结的必要源码/维护工具被独立复制；v2/r2/workspace UUID正确；无联接、硬链接、旧cache/日志/私钥/远端自动上传 | 文件Hash对照；路径/链接检查；Git状态/分支检查；旧根Hash保持 | 可独立修改、回滚、追踪的v2源码基线 |
| A03 | 冻结独立r2与模型副本 | shared/runtime/r2、shared/models、r2.lock.json、供应商许可来源 | A02 | 原GPU/Input/Python/模型必要字节为独立副本，文件来源/PE架构/原签名/许可/Hash齐全；没有引用D1可写Runtime | 全字节SHA对照、PE元数据、路径检查；断开旧目录仍能定位新副本 | Core和worker的可信运行依赖输入 |
| A04 | 锁定Qt/构建工具及合法CRT | 工具锁、preset工具来源；D盘Qt6.11.3和必要官方CRT工具目录 | A02 | Qt msvc2022_64、MSVC/Ninja/SDK/CUDA路径和版本可复用；合法x64 CRT满足实际要求；不改旧SDK/环境 | 官方来源/许可核对、版本和Hash检查、最小工具探测；无永久PATH修改 | 可确定配置的工具链及windeployqt/SignTool |
| A05 | 准备原生Archive和日志库冻结输入 | shared/third_party、源码档案/许可/版本Hash锁、静态编译选项 | A02 | 第3.4节库源码/版本冻结、自动下载关闭、压缩方法与安全选项明确、源Hash可追踪 | 来源/Hash核对；离线configure检查；只保留必要库，无新增CLI产品 | Native ZIP和有界日志的成熟基础组件 |
| A06 | 建立隔离CMake targets/presets | CMakeLists/CMakePresets/cmake、四个target与生成依赖 | A03、A04、A05 | gui-dev/dev/full-release/test-release build roots隔离；Core开关/原优化保持；组件stamp不成为全局重编输入 | 配置四个preset；编译参数域和空壳桌面/Core；检查link/import/cache路径和生成依赖 | 单根可选择target的v2 CMake体系 |
| A07 | 第一次启动Qt GUI骨架 | desktop/app、ui五页壳、resources/qrc、GUI入口 | A06 | GUI通过EXE显示五页与Disconnected；未接Core写动作禁用；无Python/Tk普通启动 | gui-dev运行、退出、键盘/尺寸smoke；进程树检查 | 可交互的桌面容器 |
| A08 | 完成统一RuntimeContext和路径/数据域 | common/RuntimeContext、desktop路径服务、契约/默认模板、context测试夹具 | A06 | dev/test/release路径、build/release/namespace/instance身份可解析；数据与载荷分离；边界/Unicode检查失败不回退D1 | 路径纯CPU测试：中文/空格、移动包、缺清单、非法越界、D1写入拒绝；无真实用户设置读写 | 所有进程一致的路径与实例契约 |
| B01 | 冻结Benchmark独立契约和历史映射 | workspace/benchmark/contracts、支持矩阵、v1结果/指标fixtures | A01、A02、A08 | samples/result/metrics/package四族1.0.0、字段/定义Hash/变更规则明确；旧可信/未知来源分开；原指标数值向量冻结 | 契约/注册表唯一性、版本/Hash/黄金值检查；旧schema不能推定新指标版本 | worker/Qt共同的持久结果合同 |
| D01 | 建立开发数据/Cache兼容复用策略 | RuntimeContext/路径、dev-data、Cache描述符和迁移测试 | A03、A06、A08 | 固定workspace/channel Settings；兼容Build不迁移；Cache按推理描述符复用；test/release分离，实例状态不复用 | UI/跟踪/worker变化不换数据根/Cache；model/driver/ABI变化失配；契约变更仅迁移一次；旧根无写入 | 稳定且可追踪的高频开发数据域 |

### 14.3 Core部署接入、通信和控制

| ID | 任务目标 | 修改范围 | 前置依赖 | 完成条件 | 验证方式 | 对后续提供的能力 |
| --- | --- | --- | --- | --- | --- | --- |
| A09 | Core适配独立路径/Unicode/DLL/Cache | src/main、加载/模型位置、Cache描述符接入 | A03、A06、A08、D01 | Core读取context策略并发布实际Cache身份；dev安全复用、candidate/test隔离；原计算链保持 | 原Hash/self-test/推理smoke；中文路径；相同指纹暖缓存及失配新槽验证 | 独立运行并支持开发Cache复用的Core |
| A10 | Core提供安全启动与模式化实例协议 | RuntimeControl/main/实例文件/互斥/采集能力 | A09、B01 | 初始暂停/动态端口/凭据有效；发布实际Core组件与采集能力；dev允许兼容GUI，候选严格冻结；单实例有效 | fake/实Core身份/能力/错误凭据/端口/重复实例；不同dev聚合ID不能误判Core改变，候选失配拒绝 | 安全且不阻碍增量GUI迭代的Core身份 |
| A11 | 完成原生进程监督 | desktop/WindowsChildProcess、CoreSupervisor、QWinEventNotifier | A07、A08、A10 | CreateProcessW绝对路径/环境/参数/handle名单正确；保留真实句柄/创建时间；退出通知关闭安全；不按名杀进程；GUI析构不误杀需继续的子进程 | 受控测试子进程：启动失败/退出/取消/超时/PID复用/GUI退出；句柄泄漏检查；非自有实例不能force-stop | 归属明确、可继续后台会话的进程生命周期 |
| D02 | 实现target增量构建及开发产物同步 | tools/aime.py、CMake生成/stamp、dev-prepare/build/run、dev-manifest | A06、A11、D01 | UI只构建desktop、Core只构建core、Python不调用CMake；Runtime首次/锁变才prepare；准确记录运行组件；运行文件不能覆盖；显式GUI重启可保留Core | Ninja explain/两次无变化构建；修改UI/core/py/shared头依赖矩阵；Runtime复制次数/Cache复用；停止/同步失败与旧运行身份提示 | 可高频使用且不自动打包/签名的开发闭环 |
| A12 | 第一次Qt连接v2 Core并只读验证 | ControlClient、mode/组件/identity/ready、TCP封装 | A10、A11、D02 | 异步握手与状态可读；dev重编GUI不要求重建Core；真实Core/协议/契约不兼容拒绝；限额有界 | TCP异常与实际Core握手；保留Core更新GUI再附着；冻结候选不同身份拒绝 | 可验证的Qt→Core只读通道 |
| A13 | 完成只读状态模型和概要 | RuntimeStateModel、顶部/状态卡片、运行状态详情 | A12 | 原8组状态按真实字段映射；未知值可见；连接与运行分离；刷新不覆盖草稿、不无界堆积请求 | 冻结状态fixtures＋实际遥测；断线/陈旧状态/最小化轮询；CPU/UI反馈测量 | GUI功能等价的状态基础与独立状态机 |
| A14 | 迁移基础启停/参数控制 | AppController、运行页、原命令映射/ack、CoreSupervisor停止流程 | A11、A12、A13 | 启停/暂停继续/重启/target/灵敏度/强度等基础命令语义一致；请求未确认保持Pending；尚未完成完整Profile启动接入前不得自动恢复运行 | 原GUI输入向量与新请求/响应比较；超时后重读状态；停止仅当前实例；敏感输入范围测试 | 基础可控Qt面板，保留默认暂停保护 |

### 14.4 129参数、Profile和持久化

| ID | 任务目标 | 修改范围 | 前置依赖 | 完成条件 | 验证方式 | 对后续提供的能力 |
| --- | --- | --- | --- | --- | --- | --- |
| A15 | 完成原生ProfileCodec与129参数复用 | aime_config接入、ProfileService codec、数据格式fixtures | A01、A06、A08 | 类型/默认文本/派生/范围/17位浮点/顺序和canonical SHA全部沿用；业务schema/version保持 | 与现Python/C++对同黄金向量逐字段/逐Hash一致；2.0浮点、int64边界、NaN/未知/只读等拒绝例 | 原生参数/文档校验基础，普通GUI无需Python |
| A16 | 迁移参数草稿与表格编辑 | ParameterEditModel/TableModel、delegate、11模块过滤和搜索 | A13、A15 | 129项全部显示/按类型编辑；name身份稳定；dirty/base/current/revision准确；只读可复制；筛选刷新不丢草稿 | QtTest：编辑刷新冲突、排序筛选、int64/精度边界、派生规则；129项映射覆盖率100% | 完整本地参数编辑界面 |
| A17 | 实现不可变Profile和原子Settings提交 | SettingsStore/ProfileService文件层、history、新Settings契约 | A08、A15 | raw/canonical/manifest SHA区分；不可变文件核对；QSaveFile无直接写fallback；只恢复已提交引用/旧快照 | 文件故障注入：每个写入点终止、磁盘/权限失败、损坏引用/哈希、旧history；不选孤立未提交Profile | 可恢复、单提交点的配置保存体系 |
| A18 | 联结CAS应用/保存和安全启动 | 参数操作协调、控制ack、AppliedUnsaved、启动配置序列 | A14、A16、A17 | CAS确认后才更新runtime；保存失败明确可重试；外部revision不盲目回滚；启动参数全确认后才按用户习惯resume | fake/真实Core revision竞争、应用成功保存失败、确认超时重读、重启配置恢复；第一帧前配置/暂停验证 | 129参数与Profile运行/磁盘一致的操作闭环 |
| A19 | 完成配置兼容迁移和正式继承/回退 | importer、Settings迁移、dev稳定域/catalog/release槽 | A17、A18、D01 | dev仅契约变化迁移一次、Build变化继续用当前配置；v1显式导入只读；正式新槽复制校验，活动状态/cache不继承 | 同dev多Build不重置/迁移；契约变化与失败恢复；旧目录/正式槽无写入 | 高频开发和正式回退兼容的Settings |
| A20 | 完成Native分析包安全读取和旧Profile兼容 | AnalysisPackageReader、ProfileService包适配、Archive测试 | A05、A15、A17、B01 | 原包分支/参数规范保持；版本分派入口明确；所有安全限额/流式取消有效，普通GUI不调用Python读包 | 原包及压缩方法fixtures；ZIP64/路径/重复/超限/损坏/Hash；原Profile跨语言读回 | B03复用的安全包与Profile基础 |

### 14.5 预览、热键、日志和Benchmark

| ID | 任务目标 | 修改范围 | 前置依赖 | 完成条件 | 验证方式 | 对后续提供的能力 |
| --- | --- | --- | --- | --- | --- | --- |
| A21 | 迁移预览控制 | 实时预览页、原preview命令与状态适配 | A14 | 原开关/预览参数和Win32窗口行为等价；不引入Qt GPU帧链；不可用状态解释清楚 | 原预览操作矩阵、启动关闭/分辨率/窗口/DPI、运行保护期间可用性 | 原预览习惯在Qt保留 |
| A22 | 迁移热键编辑与验证 | 热键页/editor、基本设置codec与运行更新 | A14、A17 | 原按键/none语义、错误拒绝、保存和应用明确；焦点捕获/Escape不误触发运行命令 | 旧验证向量、捕获取消、冲突提示、重启恢复、Tab/Enter操作 | 热键完整迁移及输入可访问性 |
| A23 | 建立独立生产者日志和GUI日志模型 | common/RuntimeLog、Core cout/cerr桥、GUI LogService/Model | A05、A08、A11 | 有界异步/轮转和overrun信息；Core在GUI关闭后继续独立落盘；GUI只读增量，1000条上限；token不落日志 | 日志压力/轮转/磁盘满/GUI退出持续写/断行编码/权限测试；查敏感字段 | 无管道依赖的后台生命周期与诊断证据 |
| A24 | 准备可复用Python及受控worker源码加载 | 私有runtime/_pth、bootstrap/context、模块闭包/producer快照 | A03、A08、D02 | dev复用Python只冻结必要小源码/契约；release加载冻结载荷；不加载任意包内代码；普通GUI无Python | -I/-B启动、关闭系统Python/PATH、快照Hash；运行中编辑workspace不改变本会话模块；context跨语言一致 | 不重复制Runtime的隔离worker环境 |
| A25 | 改造worker实例/会话接入 | v2 AIMeBenchmark/BenchmarkSession CLI、TCP封装、mutex/lease、明确PID资源采样 | A10、A12、A24 | attach-only且非0真实端口；会话namespace/UUID/授权/停止精确；Win32采样指定PID，不经过PS按名查找；业务统计保持 | fake session/protocol、错误端口/旧instance/lease超时/PID复用；旧版mutex/文件未触碰；固定采样输入比较 | 独立且业务等价的v2 Benchmark worker |
| B02 | worker输出独立版本化结果 | Benchmark分析结果DTO、run/CSV sidecar/定义快照/Markdown/package writer | A25、B01 | 四族版本在开会话时冻结；原数值保持；结构化结果为权威，Hash无循环；失败/取消也有准确版本和来源 | 原计算黄金值＋格式round-trip；六CSV/JSON/Markdown/包元数据一致；中断/后改源码不改既有结果 | 可长期解释的Benchmark产物 |
| B03 | Qt识别当前与历史结果/指标 | Benchmark结果typed Reader、AnalysisPackageReader新分支、页面版本/指标列表 | A13、A20、B02 | 新1.0.0和旧包分派；通用metric_id显示，缺值非0；未知major/定义不误读不重判；保留原文件 | 新/旧/无版本/新minor/未知major/同版本错误SHA fixtures；旧Profile可提取；无包内代码执行 | 可兼容历史而不绑定app版本的Qt结果视图 |
| B04 | 提供格式迁移与受控重分析 | 私有Benchmark CLI migrate-results/reanalyze-results、固定适配器/来源记录 | B02、B03 | 转格式不改指标；重分析明确新定义/评价配置；原始输入和结果只读，新analysis输出可追踪；缺采集字段unavailable | 两类操作黄金夹具、单位/时基/缺项拒绝、source/target和Hash验证；Qt重新读回；输入文件Hash保持 | 未来迭代可扩展的显式历史转换能力 |
| A26 | Qt接入完整Benchmark工作流 | Coordinator/页面、能力协商、保护/恢复/版本化结果 | A18、A23、A25、B03、B04 | 配置/启停/保护/恢复闭合；版本/采集能力启动前确认；原数值基线与新增来源正确；后台继续；dev复用配置环境 | 正常/停止/失败/关GUI重开；各版本结果和源身份、能力不符拒绝、持续dev会话数据不覆盖 | 长期可演进的桌面Benchmark闭环 |
| A27 | 完成统一错误与诊断导出 | ErrorPresenter、错误码映射、diagnostics最小导出 | A13、A18、A23、A26 | 各启动/协议/存储/Benchmark失败有准确阶段与动作；诊断脱敏，不默认收集大dump/第三方信息 | 故障矩阵、未知码、目录/磁盘失败、诊断内容和秘密扫描 | 可支持用户排障的错误体系 |
| A28 | 完成UI tokens与全页交互验收 | resources/QSS/icons、五页布局、Focus/Disabled/状态/尺寸/辅助技术 | A16、A21、A22、A26、A27 | 第8节视觉/字体/布局状态全部有映射；无绝对定位溢出；高对比度/Tab操作有效；原主要操作习惯保持 | 1920/1366/1280屏幕、100/150/200%DPI、混合屏、字体放大、键盘/辅助技术、对比度检查；实际截图评审 | 确定可发布的Qt UI实现和可访问性 |

### 14.6 ZIP、签名和最终验收

| ID | 任务目标 | 修改范围 | 前置依赖 | 完成条件 | 验证方式 | 对后续提供的能力 |
| --- | --- | --- | --- | --- | --- | --- |
| A29 | 实现显式候选和完整依赖收集 | tools/aime.py release-candidate、候选preset/CMake install、Qt/r2/worker/Benchmark契约/许可 | A03、A04、A06、A09、A23、A24、A26、A28、D02 | 仅候选进入R01–R14；冻结独立载荷/组件/schema，无dev-data/源目录引用；普通GUI链为EXE；供应商原字节 | 完整闭包/Qt --no-patchqt/干净加载检查；dev-build不触发install/sign/zip；不复制开发者配置和对象文件 | 与日常开发边界明确的完整候选载荷 |
| A30 | 形成首个完整未签内部ZIP | tools/aime.py ZIP编排、build/staging、dist内部候选 | A19、A26、A28、A29 | 一个完整解压目录，GUI/配置/预览/Benchmark基本smoke通过；源码/缓存/用户数据/私钥不入包；未签候选有明确内部状态 | 新目录解压运行、只读程序目录/中文空格路径、停掉维护环境变量；全成员扫描；数据路径独立 | 可评审/测试的第一个完整ZIP，不作为最终签名发行 |
| A31 | 完成PE发布元数据和开发签名身份 | 第一方VERSIONINFO/asInvoker/icon、签名白名单/本地证书策略、公开pin说明 | A04、A29 | 第一方PE名称/版本/架构正确；只在实施时创建或复用指定非导出开发密钥；指纹/EKU/期限管理可追踪；私钥不入源码/ZIP；资源改动后重新执行R01–R07形成新候选 | PE资源检查；证书库/pin/EKU检查；敏感文件扫描；受控验证环境设置记录；新候选输入/运行记录 | 一致的第一方发行身份与签名输入 |
| A32 | 实现签名和双环境验证 | tools/aime.py SignTool编排、包外签名验证记录 | A30、A31 | 第一方SHA256签名及RFC3161时间戳有效；受控链通过，干净系统自签名不信任结果准确解释；供应商原字节/签名不变 | SignTool/文件摘要/pin/时间戳检查；缺签/BadDigest/错误证书/时间戳故障拒绝；第三方Hash比较 | 可验证的第一方签名载荷 |
| A33 | 实现Hash清单/最终ZIP/ZIP摘要 | release.json冻结、SHA256SUMS、最终ZIP编排、包外摘要 | A32 | 签名后Hash覆盖全部载荷且无循环；ZIP单根/相对成员；ZIP摘要包外；签后不修改任何已Hash文件 | 成员集合/大小/SHA逐项比对；改任意字节导致失败；解压全Hash；工具输入/产物来源可追踪 | 完整可审计正式候选产物 |
| A34 | 完成功能/核心/Benchmark兼容回归 | 原测试、版本/迁移fixtures和候选验收 | A01、A18、A20、A21、A22、A26、A28、A30、B04 | 初次迁移原基线与129项保持；授权后算法改动有新来源/回归依据；四族版本/旧结果/迁移与重分析正确；五页闭合 | 原self-test/黄金向量、指标改变应升级版本、未知版本拒绝、旧结果不改、跨语言/候选测试 | 业务和独立Benchmark版本的正式门禁 |
| A35 | 完成模式/多版本/实例与复用门禁 | dev/test/release context、target/数据/Cache/进程测试 | A10、A11、A19、A25、A26、A30、A34、D02 | dev多Build配置/兼容Cache稳定；UI/worker改动不重编Core；正式槽不读dev；旧版/PID/lease/端口不污染，硬件分时 | 改UI/Core/py/共享头/驱动描述符矩阵、Ninja记录、复制计数、持久化迁移次数、旧文件/模式路径写入监测 | 高频开发与正式隔离的可核查证据 |
| A36 | 完成目标机/长期运行/资源验收 | 干净环境测试、性能/资源/冷暖缓存/DPI/Unicode记录 | A33、A34、A35 | 无SDK/系统Python/永久PATH也能运行；缺GPU/driver给准确错误；GUI/句柄/队列/磁盘有界；验收预算依据实测定稿 | 支持系统矩阵、冷暖缓存多次、至少一次持续Benchmark/运行8h、窗口反复开关、DPI/中文/路径移动、磁盘故障；硬件测试分时 | 稳定性与目标环境兼容证据 |
| A37 | 完成最终解压包验证 | dist正式候选、干净解压目录、签名/Hash/许可/用户数据检查记录 | A33、A36 | 最终ZIP的全部Hash、签名状态、来源/许可和干净运行达标；没有程序目录写入、脚本普通入口、密钥或用户数据；外部策略结果单列 | 从最终ZIP新解压，不使用staging替代；全文件校验/模块/进程/写入位置检查；指定第三方环境仅正式授权验证 | 最终产物可交付证据 |
| A38 | v2.0最终验收和交付封存 | 发布说明、兼容条件/数据/导入/回退/自签名说明、验收矩阵、dist标记 | A34、A35、A36、A37 | 所有P0门禁通过，P1风险有准确说明；ZIP/包外SHA/公开pin/证据齐全；旧版基线保持；无自动上传或覆盖更新 | 对照第15节逐项签收；重新核对最终ZIP摘要和版本；一次旧版回退流程 | 本地正式v2.0交付，后续维护的可恢复基线 |

### 14.7 关键里程碑

| 达成点 | 最早任务 | 解释 |
| --- | --- | --- |
| 独立v2根可开发 | A02 | 当前已有设计文档不等于源码基线已建立 |
| Qt CMake target可构建 | A06 | 先建立隔离targets，再接UI功能 |
| 首次GUI启动 | A07 | 不需要GPU业务就可验证窗口 |
| 统一路径/数据契约完成 | A08 | Core接入与worker改造的前提，不推迟到打包时 |
| 独立Benchmark版本合同 | B01 | 与app/control/Settings分开；先冻结原指标与格式 |
| 稳定开发数据与兼容Cache | D01 | 不按Build建立设置槽；真实契约变化才迁移 |
| 日常增量开发闭环 | D02 | 指定target、组件来源、按需同步；不自动签名/ZIP |
| 首次Qt连接Core | A12 | 连接v2副本，不写稳定v1.23 |
| 完整只读状态 | A13 | 写控制迁移前确认身份/状态可靠 |
| 基础控制完成 | A14 | 仍保持初始暂停，未自动运行未迁移Profile |
| 129参数和Profile闭环 | A15–A18 | 哈希/草稿/保存/CAS/启动按依赖分别验证 |
| 完整Benchmark | A26 | 私有Python、实例、后台继续与结果全部闭合 |
| 历史结果兼容与显式转换 | B02–B04 | 版本化writer、Qt Reader、格式迁移/重新分析独立验证 |
| 普通启动彻底脱离Tk链 | A29 | 全页迁移后发行树只提供GUI EXE入口 |
| 第一个完整可运行ZIP | A30 | 未签内部包，便于早期整包验证 |
| 第一方签名载荷 | A32 | 签名和验证已完成，不包含公众信任承诺 |
| 最终验收 | A38 | 已对最终ZIP实际解压副本验收 |

### 14.8 单项完成证据和依赖有效性

每项任务的完成记录至少包含：task_id、输入源码/build及工具/依赖身份、准确修改文件、完成条件逐项结果、验证命令/环境/输出位置、通过或失败结论、下一依赖可用能力。记录不得包含凭据/私钥。构建与运行验证原始日志归build/verification；正式测试夹具/契约说明归workspace/tests/docs，按仓库提交规则管理。

只有该任务全部完成条件有证据时才标记完成；部分成功或检查无法执行明确记录为未完成/未验证。失败候选不得进入正式dist交付状态。先前任务的验证只证明其当时输入，后续源码/资源/依赖改变后，由受影响检查及最终A34–A37重新证明当前候选，不能引用旧build记录替代新包验收。

本轮是设计交付，不生成这些未来任务的“通过”记录。源码模块/类/target/发行字段在全文采用同一名称；AnalysisPackageReader是原生分析包组件，数据模型目录desktop/models与发行模型目录models职责不同。

### 14.9 需求、设计和任务对应索引

| 需求范围 | 定稿位置 | 实施/验证任务 | 对应交付判据 |
| --- | --- | --- | --- |
| 一：v2独立项目边界 | 1.3、3、4 | A01–A10、A19、A35 | 独立源码/build/r2/数据/日志/Cache/实例；D1保持 |
| 二：Qt Widgets架构 | 1.1、3.2–3.3、6.1–6.4 | A06–A07、A12–A26 | GUI/Core/worker职责明确、功能等价；Python普通入口退出 |
| 三：GUI内部模块 | 5、6、7、10 | A08、A11–A27 | 进程/通信/状态/编辑/Profile/设置/日志/错误可分别验证 |
| 四：UI详细设计 | 8 | A07、A13、A16、A21–A22、A26、A28 | 五页、顶部/卡片/表格/日志/Benchmark布局及所有指定状态 |
| 五：ZIP发布结构 | 9 | A03–A06、A24、A29–A30、A37 | EXE/DLL/插件/Runtime/模型/contracts/licenses/版本明确 |
| 六：完整发布流水线 | 11 | A29–A33、A37–A38 | 每步输入/输出/依赖明确，最终解压副本及SHA验证 |
| 七：用户与运行数据 | 4.3–4.5、7、10.2–10.3 | A08、A17–A19、A23–A26、A35 | 发行/用户/临时状态分类、LocalAppData、版本继承和回退 |
| 八：工程兼容方向 | 9.2、13、15.1 | A09–A12、A25、A29、A35–A37 | 标准EXE链、来源/路径明确；工程/业务/外部策略分开 |
| 九：个人签名路线 | 12、11.2 | A31–A33、A37 | 第一方统一签名；供应商原样；pin/时间戳/Hash可核对 |
| 十：原子实施任务 | 14.1–14.8 | A01–A38、B01–B04、D01–D02 | 共44项，按表中实际顺序拓扑排列，六类必填信息和证据 |
| 十一：单一推荐方案 | 1.1与各定稿章节 | 全部任务 | 使用同一Qt/C++＋完整ZIP设计，不保留平行实施路线 |
| 十二：本轮设计边界 | 2、14.1、15.4 | 后续获实施指令才执行A01 | 一轮既有审计作为事实基础，当前只交付设计 |
| 十三：最终文档和主线 | 本文、15.4 | 第14节44项任务 | v1基线→独立v2根→增量开发/功能迁移→独立数据/版本→候选ZIP→签名→验收 |
| 补充：Benchmark长期演进 | 10.4、7.4、8、9、11 | B01–B04、A25–A26、A34 | 四类独立版本、来源/定义快照、历史兼容、格式迁移与受控重分析 |
| 补充：高频本地开发 | 3.5、4、5.1/5.6、10.1、11 | D01–D02、A06、A09–A12、A19、A24、A29、A35 | 稳定数据域、兼容Cache/Runtime、target增量；候选显式全流程 |

## 15. 验收门槛、成本与交付边界

### 15.1 P0：任一失败不得发布

1. 初次迁移保护v1.23原模型/参数/计算基线；后续明确授权的算法改动冻结实际来源与回归期望，无依据的业务差异不得混入。
2. 原五页功能矩阵与129参数全部覆盖；原Profile/分析包规范哈希、类型/约束、Benchmark结果合同一致。
3. 普通入口是标准GUI EXE，Qt/Core运行无需CMD/PowerShell/Python环境/SDK/永久PATH；Benchmark仅按需私有Python。
4. 状态/参数/CAS/保存错误有准确结果；坏配置不恢复运行；启动Profile未确认前Core暂停。
5. v1/v2路径、Runtime、数据、端口、会话和PID归属隔离；关闭/取消不杀其他实例；Benchmark后台继续可恢复。
6. 最终ZIP解压副本完整运行且载荷只读；所有供应商字节/来源/许可可核对；第一方签名/时间戳符合政策，全部SHA正确。
7. 目标机缺驱动/硬件/依赖时可理解失败，不偷偷下载、改安全策略或恢复旧固定路径。
8. 诊断/日志不泄露凭据；打包无私钥、用户配置/缓存/日志、开发环境产物或自动上传。
9. Benchmark采集/结果/指标/包版本和定义SHA/producer来源一致；旧结果不被静默重判，迁移与重分析可区分，未知格式/定义明确处理。
10. dev构建不隐式发行；固定开发配置/兼容Cache复用经验证，test/release不读活动dev数据；target增量范围有Ninja证据。

P1为启动/交互/长运行资源预算、DPI/辅助技术和兼容环境覆盖；不得以“P1”忽略会造成无法操作、泄漏或破坏数据的问题。未覆盖硬件、旧Windows版本和第三方策略明确写限制。

### 15.2 系统与测试矩阵

发行对象为Windows x64和当前固定NVIDIA模型/运行链支持的硬件。主要验证Windows11 24H2/25H2的受支持更新环境；Windows10 22H2仅在满足Qt/驱动要求的实际测试环境作为兼容结果记录，不把操作系统维护状态与Qt可运行性混为一谈。系统补丁、驱动/GPU、输入后端、SDK/Qt/CRT版本随证据记录，不能只写“Windows兼容”。实际系统可用性与Qt支持政策在A04/A36复核。

| 维度 | 必须覆盖的结果 |
| --- | --- |
| 配置/协议 | 正常、损坏、超限、未知字段/类型、版本/实例不符、超时、断线、并发revision |
| 进程 | 启动失败、正常结束、取消/超时、GUI退出、Benchmark继续/恢复、PID复用、移动包 |
| 文件 | 程序只读、中文/空格/不同盘符、数据权限/磁盘不足、配置原子提交中断、旧版保护 |
| GPU/输入 | 原self-test/推理/正常退出、冷/暖缓存、错误驱动/模型/EP、原预览和跟踪；真实输出分时 |
| UI | 五页/129项、100/150/200%DPI、混合屏、字体放大、小工作区、键盘焦点、高对比度 |
| 发布 | 实际最终ZIP全Hash、签名可信/不可信环境、完整依赖、无SDK、来源/许可、无运行写PE |
| 稳定性 | 持续至少8h一次；重复启停/页面切换；句柄/内存/队列/磁盘有界；失败日志可追踪 |
| 第三方环境 | 环境版本/测试条件/实际结果独立记录；未测明确标注，不由签名推断放行 |
| 开发迭代 | UI/Core/Python/共享域改动的实际编译范围；无变化no-work；Settings迁移/Runtime复制次数；暖Cache复用/失配新槽；运行文件不覆盖 |
| Benchmark演进 | 当前/legacy/未知/新minor/新major，版本相同Hash错误、指标意义变化、六CSV sidecar/定义快照、转换来源/重分析不足数据 |

高分辨率GPU性能比较使用相同硬件/驱动/模型/采样条件、多次样本与原业务容差。Qt刷新和日志引入的CPU开销单列，不能用GUI内显示值替代外部实际测量。原GPU结果存在非确定性时保留原容差规则，不为了新GUI把验收阈值放宽。

### 15.3 投入与风险的实际归属

主要投入是4790行Tk面板的功能等价迁移、129参数/跨语言哈希、Core部署身份接入、Benchmark生命周期和整包验证。Qt窗口搭建只是较早里程碑，不能用首个可显示窗口估算整版完成度。工期在A01逐功能矩阵和A07/A12小闭环完成后依据团队实际速度评估；本文不虚构固定人日。

最大技术风险集中在参数浮点/类型规范、Core首次运行暂停、旧路径遗漏、延迟DLL传递依赖、GUI退出后Benchmark与Core归属、供应商许可/CRT条件以及自签名的信任解释。对应A15–A18、A09–A12、A25–A26、A29–A33均设置可独立失败的门槛。

收益为单EXE普通入口、可追踪Runtime闭包、隔离数据/实例、稳定设置提交、清晰分进程职责和整包发布证据。升级不承诺提升推理速度、不升级模型、不改变输入算法，不扩展安装器/Updater/嵌入预览/驱动安装/公众签名服务。回滚依靠独立根/独立数据与完整旧包，源码任务保留单目的Git快照。

### 15.4 本轮设计交付与后续入口

本轮交付是本详细设计及本地项目记录；既有审计作为事实基础。未创建v2源码/Build/Runtime，未安装Qt/工具，未执行新业务测试、证书生成、签名或发布。第14节44项任务描述未来实施状态。

后续获得开发指令后从 **A01** 开始，按第14节表中实际顺序执行44项任务（A01–A38、B01–B04、D01–D02）；编号稳定，新增任务已嵌入依赖位置，不是最后追加执行。先冻结再A02，不修改稳定目录。日常开发采用第3.5节选择性循环；只有明确形成候选才走正式主线：

```mermaid
flowchart TD
    A["v1.23冻结：D:/AIMe"] --> B["独立v2源码根：D:/AIMe2.0"]
    B --> C["Qt/C++桌面＋实例/路径契约"]
    C --> D["功能等价：参数/Profile/预览/Benchmark"]
    D --> E["独立Runtime与用户数据"]
    E --> F["完整ZIP"]
    F --> G["第一方签名＋完整性验证"]
    G --> H["最终ZIP验收与可回退交付"]
```
