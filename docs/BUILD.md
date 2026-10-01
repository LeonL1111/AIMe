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

`tools/AIMe.ps1 build` 配置 dev 并增量构建两个应用 target；不自动收集依赖、打包或上传。按单个 target 构建也可直接使用 CMake；完整的开发运行同步将在 D02 接入。

组件链接成功后生成 `AIMeDesktop.build.json` 或 `AIMeCore.build.json`，分别记录组件输入摘要和实际 EXE 摘要。输入明细保存在构建目录的 `metadata`；组件记录不参与源码编译，没有共用 build_id 头。配置后的源码发生变化时，Ninja 重新配置并只重建实际依赖；链接后记录再次核对所采用源码，避免把构建中途变更误记为已采用输入。

锁定 MSVC 只安装简体中文资源包；当前 CMake 的自动检测会误解码其包含文件提示。项目在这个资源组合下设置正确的提示前缀，保留 Ninja 的头文件依赖解析。升级工具链后需重新运行构建图检查。

构建产物还需运行依赖。Qt 使用锁定 SDK 的 `windeployqt --release --no-patchqt --no-compiler-runtime`，通过邻接 `qt.conf` 定位，并单独收集锁定、适用的正式 x64 CRT。开发验证不改供应商文件或永久 PATH。Core 运行路径适配属于 A09；当前阶段不启动真实推理或输入业务。

构建图检查：

```powershell
Set-Location ..
& shared/runtime/r2/python/python.exe -I -B -X utf8 tools/BuildGraphChecks.py --candidate-id candidate-001
```

该检查要求四个目录均已构建，核对路径隔离、编译选项、组件输入与产物摘要、PE 子系统和实际头文件依赖。原 CTest 注册保留；其中部分测试使用旧版数据或资源路径，需要在对应 v2 功能任务中适配，不能由构建图检查推定业务验收通过。
