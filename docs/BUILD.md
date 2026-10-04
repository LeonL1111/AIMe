# AIMe v2.0 构建

应用的唯一 CMake 源根为 `workspace`。SDK 和编译器路径来自 `shared/toolchain.lock.json`；原生库采用 `shared/native-dependencies.lock.json` 中冻结的本地源码，不在线获取依赖。

| preset | 构建目录 | 默认目标 |
| --- | --- | --- |
| gui-dev | build/gui-dev | aime_config、aime_runtime、AIMeDesktop |
| dev | build/dev | 公共库、桌面和 AIMeCore |
| full-release | build/full-release/<candidate_id> | 公共库、桌面和 Core |
| test-release | build/test-release | 公共库、桌面、Core 和原测试 |

每个目录独立保存 CMakeCache、对象、generated、autogen、第三方静态库和组件记录。桌面产物为 `bin/desktop/AIMe.exe`，Core 为 `bin/core/AIMeCore.exe`。Core 为控制台进程，保留原 C++20、CUDA C++17/sm_89、Release 优化和模型契约；普通桌面配置不查找 GPU SDK 或 Python，也不读取模型文件。

在项目根的 PowerShell 中执行：

```powershell
$env:Path = 'D:/VSBuildTools/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin;' + $env:Path
Set-Location workspace
& D:/SDKs/Qt/6.11.3/msvc2022_64/bin/qt-cmake.bat --preset gui-dev
cmake --build --preset gui-dev --target AIMeDesktop
```

其他构建可将 preset 替换为 `dev` 或 `test-release`。`full-release` 在配置前要求安全、非空的候选标识，例如 `$env:AIME_CANDIDATE_ID='candidate-001'`。该 preset 当前负责隔离编译；依赖收集、签名和 ZIP 流程由后续发布任务实现。

`tools/AIMe.ps1 -Action build` 根据已采用的输入摘要选择受影响组件。桌面使用 gui-dev，Core 使用 dev；首次使用对应目录时自动配置，后续保留对象和 Cache。单个 target 也可直接用 CMake 构建。

日常开发在项目根执行：

```powershell
./tools/AIMe.ps1 -Action dev-build -Target affected -Explain
./tools/AIMe.ps1 -Action dev-prepare -Channel default
./tools/AIMe.ps1 -Action dev-sync -Channel default
./tools/AIMe.ps1 -Action dev-run -Channel default -Component desktop
```

`dev-build -Target desktop/core/python` 分别选择桌面、Core 或 Python 生产者。Python 只更新必要源码与 Benchmark 契约的摘要，不调用 CMake；可运行 worker 的源码冻结和加载由 A24 接入。`affected` 比较各组件已采用的文件/工具配置、项目身份和新增 Core 头文件；仅构建变化的组件。Ninja explain 日志分别保存在 build/verification/dev-build-affected-gui-dev.log 与 dev-build-affected-dev.log。

`dev-prepare` 在 build/run/dev-<channel>/AIMe 准备 Qt/正式 CRT；r2、模型与私有 Python 复用本根 shared 中的冻结资源。首次使用某个工具/runtime 锁时核对 SDK 树，调用官方 windeployqt，并保存供应商来源与固定 SHA。多个 channel 共用 build/prepare-cache/<lock_id>；不因新增 channel 重新收集 SDK。损坏或缺失的缓存只从匹配固定 SHA 的供应商源修复；损坏的合并翻译文件通过官方工具重新生成并核对。准备清单变更需要显式核对；其他文件不因单项修复重新复制。

`dev-sync` 先检查全部变化目标是否允许替换，再同步实际构建产物和生产者摘要；全部成功后发布 dev-manifest。dev-sync-status 记录进行中、失败或成功。同步中断后不发布新 manifest，保留准确的实际文件 Hash，开发入口拒绝启动，修复原因后重试 dev-sync。运行中的 EXE/DLL 或受保护文件不能覆盖，失败信息明确保留运行实例的原组件身份。

`dev-run` 使用显式 context、独立实例状态/临时目录和精简子进程环境。已有实例按 PID、创建 FILETIME、映像路径和产物 SHA 验证；若新产物已构建，返回旧运行组件及更新提示。`-RestartGui` 仅用于 desktop，显式停止本 channel 登记且核验通过的自有 GUI，再同步/启动，保留已核验 Core。该开发重启操作强制结束 GUI；日常窗口关闭行为由对应业务任务实现。Core 改动需要结束受影响的 Core 后再同步，不自动终止其他实例。启动 Core 用 `-Component core`，初始暂停；`-Smoke` 执行桌面或推理自检后退出。

稳定开发数据位于 build/dev-data/<workspace_id>/<channel>，build_id 只记录本次实际组件快照。上述命令保持本地开发边界，候选依赖收集、签名和 ZIP 使用后续显式发布入口。

组件链接成功后生成 `AIMeDesktop.build.json` 或 `AIMeCore.build.json`，分别记录组件输入摘要和实际 EXE 摘要。输入明细保存在构建目录的 `metadata`；组件记录不参与源码编译，没有共用 build_id 头。配置后的源码发生变化时，Ninja 重新配置并只重建实际依赖；链接后记录再次核对所采用源码，避免把构建中途变更误记为已采用输入。

锁定 MSVC 只安装简体中文资源包；当前 CMake 的自动检测会误解码其包含文件提示。项目在这个资源组合下设置正确的提示前缀，保留 Ninja 的头文件依赖解析。升级工具链后需重新运行构建图检查。

构建产物还需运行依赖。Qt 使用锁定 SDK 的 `windeployqt --release --no-patchqt --no-compiler-runtime`，开发目录的邻接插件采用 Qt 默认 EXE 搜索位置，并单独收集锁定、适用的正式 x64 CRT。开发验证不改供应商文件或永久 PATH。Core 通过 A08/A09 的显式 context 使用本根 r2、模型及兼容 Cache；GUI 与 Core 的首次只读连接由 A12 接入。

构建图检查：

```powershell
Set-Location ..
& shared/runtime/r2/python/python.exe -I -B -X utf8 tools/BuildGraphChecks.py --candidate-id candidate-001
```

该检查要求四个目录均已构建，核对路径隔离、编译选项、组件输入与产物摘要、PE 子系统和实际头文件依赖。原 CTest 注册保留；其中部分测试使用旧版数据或资源路径，需要在对应 v2 功能任务中适配，不能由构建图检查推定业务验收通过。

维护入口与开发运行检查：

```powershell
& shared/runtime/r2/python/python.exe -I -B -X utf8 tools/WorkflowChecks.py
& shared/runtime/r2/python/python.exe -I -B -X utf8 tools/DevWorkflowChecks.py
```

后者要求已有桌面和 Core 产物；在本根 build 下创建独立临时目录，验证缓存复用/单项修复、来源失配、Windows 文件锁、同步中断及重试，结束后删除测试目录。

Benchmark 的私有 Python 准备、源码冻结及 probe 入口见 [WORKER_RUNTIME.md](WORKER_RUNTIME.md)。`WorkerRuntimeTests` 已注册到现有 CTest；它使用隔离 workspace 夹具验证 dev 源码编辑和冻结发行布局加载。
