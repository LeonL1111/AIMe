# AIMe v2.0 构建工具基线

锁定日期：2026/10/01。配置与来源记录见 [toolchain.lock.json](../shared/toolchain.lock.json)，完整性入口为 [ToolchainChecks.py](../tools/ToolchainChecks.py)。本机 SDK 路径用于开发工具定位；发行载荷仍按设计独立收集，不把这些路径写成用户运行前置。

| 输入 | 采用版本及位置 |
| --- | --- |
| Qt Widgets SDK | Qt 6.11.3 msvc2022_64，D:/SDKs/Qt/6.11.3/msvc2022_64 |
| MSVC | toolset 14.44.35207；cl 19.44.35223.0、link 14.44.35223.0，D:/VSBuildTools |
| CMake / Ninja | Microsoft Build Tools 随包 3.31.6-msvc6 / 1.12.1 |
| Windows SDK / SignTool | 10.0.26100.0，C:/Program Files (x86)/Windows Kits/10 |
| CUDA | 原可迁移 CUDA 12.9，nvcc 12.9.86，D:/deps/TensorRT RTX/CUDA 12.9 |
| OpenCV SDK | 原 4.13.0，D:/deps/opencv/opencv/build |
| 官方 x64 CRT | 14.44.35211.0，D:/VSBuildTools/VC/Redist/MSVC/14.44.35112/x64/Microsoft.VC143.CRT |

Qt 输入为[官方架构仓库](https://download.qt.io/online/qtsdkrepository/windows_x86/desktop/qt6_6113/qt6_6113_msvc2022_64/)的 qtbase、qttools、qtsvg、qttranslations 四档案；每个官方 SHA-1 已核对，另记录 SHA-256。SDK 保留完整选中档案的开发资源，5,405 个供应商文件与重新展开的原包逐 SHA 一致；另有用于明确前缀的 bin/qt.conf。Qt PE 保持原字节及供应商签名。Qt 6.10.3 保留给既有项目，v2 工具锁采用 6.11.3。

相应四模块原源码档案同样从[官方源码仓库](https://download.qt.io/online/qtsdkrepository/all_os/qt/qt6_6113_unix_line_endings_src/)取得并核对，留存于 D:/DevTools/downloads/qt/6.11.3/sources。QtCore/Gui/Widgets/Network 等动态模块采用适用的 LGPLv3 路径；开发工具采用 GPLv3 与 Qt GPL exception。三份原许可保存于 shared/toolchain-licenses/qt。SDK 的原 SPDX/CycloneDX SBOM 及源码中的第三方许可用于后续正式发行 notices；不能把整个 Qt SDK 当作同一许可证或直接收录全部开发工具。

CRT 复用 Microsoft Visual Studio 2022 正式 REDIST 目录，原 DLL 和对应 vc_redist.x64.exe 保持；实际文件版本为14.44.35211.0，目录标签为14.44.35112。CRT/OpenMP 的11项 DLL及Qt/compiler/SignTool样本签名有效。[Microsoft REDIST 清单](https://learn.microsoft.com/en-us/visualstudio/releases/2022/redistribution)列明正式 VC/Redist 文件的分发范围，实际发行仍须满足适用的 Visual Studio 许可。Build Tools 与2015–2022 Runtime原许可正文保存在 shared/toolchain-licenses/msvc。仅实际所需的 release x64 文件用于后续邻接收集；不会把开发编译器目录、debug_nonredist或其他架构当作正式CRT来源。

完整树指纹覆盖 Qt、MSVC、Windows SDK Include/Lib/x64 工具、CUDA、OpenCV 和官方 CRT/OpenMP 共 15,805 个输入文件；另锁定关键维护工具及八个 Qt 档案。指纹算法是：对每个树按相对路径生成 `{size,sha256}` 映射，以 Python json.dumps 的 sort_keys=True、separators=(',', ':') 序列化为 UTF-8，再求 SHA-256。

## 验证范围

最小探测源码位于 tools/toolchain-probe，独立构建到 build/verification/A04/probe。使用 C++20、Qt Core/Gui/Widgets/Network/Test、AUTOMOC 与 Windows 平台插件；编译、链接、CTest 和实际邻接 Qt/CRT 加载通过。CUDA 探测只编译 sm_89/C++17 的目标文件，不执行 GPU 工作。

86 个原 r2、已部署 Qt/插件/CRT 和探测 PE 中，77 个涉及 CRT 导入，共 1,316 个命名导入符号均能在所选 CRT 导出中解析。正式 CRT/OpenMP 及签名样本共20个 PE均已检查为AMD64；正式应用新增产物仍需按实际导入重新收敛闭包。这不是目标机、业务或 GPU 验收。

Qt 6.11.3 实际工具帮助使用 `--no-patchqt`；设计三处部署参数拼写已按该二进制修正。最小部署使用 `--release --no-compiler-runtime --no-patchqt --translations zh_CN`，Qt/CRT 各自按来源收集，并核对 QtCore 等供应商原字节。

验证锁：

```powershell
& './shared/runtime/r2/python/python.exe' -I -B -X utf8 './tools/ToolchainChecks.py' --trees
& './shared/runtime/r2/python/python.exe' -I -B -X utf8 './tools/ToolchainChecks.py' --self-check
```

最小构建使用 `vcvars64.bat 10.0.26100.0 -vcvars_ver=14.44` 后的进程环境，以及已锁 Qt bin/qt-cmake.bat、Ninja 和 CMake。应用的四个正式 preset 和 target 接入由 A06 实施；不建立第二套应用源根或 qmake 构建。
