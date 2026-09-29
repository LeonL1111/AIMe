# v1.23 迁移记录

## 基线和迁入位置

| 原资源 | 当前归属 | 处理 |
| --- | --- | --- |
| v1.23/source/AImer 的 115 个清单文件 | workspace | 复制后按原清单核验，再执行改名、脱敏、路径调整 |
| 原 v1.23 程序、面板及运行入口 | versions/v1.23/app | 使用同算法、同工具链重新构建与整理 |
| 原 v1.23 settings 和活动 Profile | versions/v1.23/data | 保留有效参数，仅调整 Profile 文件路径 |
| 原共享 models | shared/models | 所有模型内容逐项哈希与原件一致，目录元数据更新路径与品牌 |
| 原 Python、ORT、TensorRT RTX、OpenCV、CUDA 运行库 | shared/runtime/r1 | 复制现有版本；Python 搜索路径调整为目录相对路径 |
| 原构建目录中的 CLI11 2.4.2 | shared/third_party/CLI11 | 固定本地源码依赖，构建不再访问旧版本目录 |
| 原驱动安装包、探测工具 | shared/runtime/r1/driver-tools | 保留安装包；探测工具重编译为从自身目录定位 DLL |
| v1.22 兼容性测试输入 | workspace/tests/fixtures/v1.22 | 仅保留测试所需 JSON，不建立可运行旧版本 |
| 原发布证据 | docs/historical | 标为历史资料；不得据此宣称新目录测试通过 |

原 `SOURCE_MANIFEST` 保存为 `docs/V123_ORIGINAL_SOURCE_MANIFEST.sha256`，用于核对迁移前基线。新快照的逐文件摘要在 `VERSION.json`。

## 依赖与调用关系

`AIMe.ps1 → aime.py → 原 MSVC/CMake/Ninja → build/bin/Release/AIMe.exe → 版本 app`。

`LaunchAIMe.cmd → app/RunAIMeTool.ps1 → shared/runtime/r1/python → 面板 → 同版本 AIMe.exe`。

Python 的 `AIMePaths.py` 和 C++ 的 `ProjectPaths.hpp` 从文件/程序所在位置查找根目录与版本；`MODEL_CONTRACT.json` 指向 shared/models，缓存写入同版本 data。共享环境由版本清单选择；内部参数格式不跟随测试版本号变化。

## 本次验证范围

- 新目录 MSVC/CUDA 构建成功；随后增量构建返回 `ninja: no work to do`。
- 两套内置 Python 可导入所需组件；面板使用 Python 3.14.3/Tk 8.6，模型工具使用 Python 3.11.9/ONNX 1.18.0/NumPy 1.26.4。
- 正常运行检查实际打开面板并连接独立本地端口，固定模型 GPU 自检通过，完成 320 次推理，关闭面板后程序退出码 0，端口释放。
- 所有原模型文件内容与基线相同；TRACKING_PARAMETERS.json 与基线逐字节相同。数据格式标识保留。
- 初次运行暴露的无旧 v1.22 配置弹窗已修正；打包继承原 v1.23 有效配置，缺少历史配置时直接建立默认参数。
- 按最新要求，本次未运行全量测试。此前 15 项测试中 12 项通过、3 项因旧测试目录/夹具假设失败；相关路径及夹具已调整，未宣称全量测试通过。
- 未进行游戏内精度、长时间性能、全部 UI 交互、驱动安装/修复验证。

## 旧目录清理边界（尚未删除）

以下目录等待单独确认。清理前应关闭旧程序并再次确认目录内容没有新增工作：

- `D:\almer`：旧共享模型与 DLL 已迁入；早期面板被 v1.23 面板替代。
- `D:\almer-versions`：只迁移并保留可运行的 v1.23；删除该目录会一并移除更早的旧版本，符合本次“初始只留 v1.23”的选择。
- `D:\almer-control-panel-data`：已继承 v1.23 有效配置；其他旧版配置、旧日志、缓存未作为新版本运行数据继承。
- `D:\almer-benchmark`：旧版原始测试会话未上传；v1.23 原目录为空。删除会丢弃旧版测试输出。
- `D:\almer-lgs-repair`：历史驱动修复日志，无新项目运行依赖。

`D:\build` 和 `D:\downloads` 是混合目录，不能整目录删除。项目旧构建或下载的具体子目录需要另列清单核验。`D:\deps`、`D:\VSBuildTools`、`D:\DevTools` 和系统驱动不属于项目清理范围。

原始运行日志、调试输出与 AI 状态不上传；第三方许可证及作者信息保留。现有远端历史继续保留，新提交使用 AIMe 与 GitHub noreply 身份。
