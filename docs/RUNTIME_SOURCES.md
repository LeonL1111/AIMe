# AIMe v2.0 r2 运行依赖

冻结日期：2026/10/01。机器可核验清单为 [r2.lock.json](../shared/r2.lock.json)，检查入口为 [RuntimeChecks.py](../tools/RuntimeChecks.py)。r2 的活动文件全部位于本根 `shared/runtime/r2` 和 `shared/models`；锁内 D:/AIMe、SDK 或下载路径只说明只读来源，不参与运行搜索。

## 文件及许可来源

| 组件 | 冻结输入 | 许可材料 |
| --- | --- | --- |
| CPython 3.14.3 | 原解释器、标准库、DLL/PYD、Tcl/Tk | python/LICENSE.txt 和 Tcl/Tk 随包许可 |
| OpenCV 4.13.0 | opencv_world4130.dll | 原 OpenCV 与 FFmpeg notices |
| ONNX Runtime 1.25.1 | 两个用户态 DLL 与原版本/提交/说明 | LICENSE、ThirdPartyNotices.txt |
| TensorRT RTX EP ABI 0.3.0 cu12 | 原四 DLL bundle，RTX 1.5.0.114、plugins 0.5.800 | EP Apache 许可、第三方 notices、NVIDIA Acknowledgements 与随包 README 指定的在线 SLA |
| CUDA 12.9 | 原 cudart64_12.dll | 原 CUDA Toolkit LICENSE |
| IbInputSimulator 0.4.1.0 | 原 DLL | MIT、IbWinCpp、Detours、RapidJSON notices |
| 固定 CS2 v26m 320 模型 | 原契约唯一 ONNX，40,874,538 字节 | ONNX 内嵌 AGPL-3.0 声明与 GNU 官方许可参考文本 |

共 3,495 个文件、473,629,968 字节。每个文件记录大小和 SHA-256；59 个 PE 均为 AMD64/PE32+，记录普通/延迟导入、版本和 Authenticode 元数据。55 个原签名有效，4 个原文件未签名；签名状态只代表当前机器检查结果，供应商字节保持。

IbInputSimulator 的原构建 DLL 与冻结 DLL SHA 相同，原源码提交为 f162f9b53eeed44a7a5028b54dd40fec34e1535d，IbWinCpp 提交为 f630f0e3a2c757652298c626fcd52469e5d5bc81。锁记录本机源码、构建产物和各静态依赖许可位置，可追踪来源；这些开发路径不是目标机依赖。

模型 SHA 为 `7ffcbb6137ad9993832c58a58046ed32949ee3beb1e29f5d48ba8ced11d593ef`。锁保留原转换 metadata 的路径/SHA、原 FP32 模型 SHA、转换工具记录，以及从实际 ONNX 读取的 producer/author/version/license。转换记录是历史来源证据；本次没有重新转换、训练或推理。内嵌声明标示 AGPL-3.0，不能以根 MIT 或迁入源码 PolyForm 许可替代。训练数据权利和正式分发兼容性没有由本次复制检查确认，发布门禁需继续核对。

NVIDIA 库由专有许可覆盖，EP 的 Apache 许可不覆盖它们。`licenses/tensorrt-rtx/NVIDIA_SLA.md` 保存原 README 指定的[官方 SLA 页面](https://docs.nvidia.com/deeplearning/tensorrt-rtx/latest/reference/sla.html)当前公开文本，经 Jina 公共文本镜像取得；它不是已经核实的历史 1.5 协议修订。该页面第 2.13 条涉及向第三方披露性能或 Benchmark 结果前的书面许可要求，A29/A38 分享和发行验收应核对适用条件。AGPL 参考文本来自 [GNU](https://www.gnu.org/licenses/agpl-3.0.txt)，同样记录取得方式与 Hash。保留许可材料不表示已获额外授权。

## 必要资源边界

A24 的第一方隔离配置为 `workspace/benchmark/python314._pth`，准备工具安装到 `shared/runtime/r2/python/python314._pth`。它补充供应商文件集合，原 `r2.lock.json` 供应商记录保持；RuntimeChecks 精确校验该配置，worker 加载流程见 [WORKER_RUNTIME.md](WORKER_RUNTIME.md)。

保持 Python 解释器、标准库和 Tcl/Tk 资源；按全局禁止复制私钥规则，仅排除 14 个包含私钥块的公开 CPython SSL 测试夹具。锁逐项记录原路径/SHA；需要这些文件的 CPython SSL 夹具测试不能在此副本执行，普通 SSL 模块可正常导入。

未纳入历史模型、legacy GPU 库、转换专用 Python、驱动安装器、PDB、活动数据或缓存。SDK 头文件/导入库属于构建输入，Windows/NVIDIA 系统驱动属于平台前置；完整 CRT/Qt 部署由 A04 及发行任务处理。

## 验证

从本根执行：

```powershell
& './shared/runtime/r2/python/python.exe' -I -B -X utf8 './tools/RuntimeChecks.py' --scope source
& './shared/runtime/r2/python/python.exe' -I -B -X utf8 './tools/RuntimeChecks.py' --scope source --self-check
```

source 范围逐项校验锁定供应商/model 和批准的 `_pth`，仅允许私有 Python 的 `__pycache__` 中具有当前 Python cache tag、magic 和合法基本 header 的普通 pyc，报告 `generated_bytecode` 数量。这些生成物不执行、不删除、不进入发行。候选冻结复用同一规则并显式采用 frozen 范围，要求精确成员集合，拒绝任何 pyc 或未知新增文件。API 为 `verify(scope='source')` / `verify(scope='frozen')`；CLI 默认 source，API 默认 frozen。

两个范围均校验全字节 SHA、链接/联接/硬链接、模型契约及摘要；未知 DLL/PYD、损坏 pyc、锁定成员漂移和错误 `_pth` 都会失败。self-check 注入摘要损坏并验证拒绝，阻断旧根文件/DLL访问，使用新解释器检查标准库、SSL/SQLite、压缩、Tcl、原路径适配器和固定模型定位。审计钩子仅存在于检查进程，不更改或重命名旧目录。

A03 的证据是输入复制、许可来源记录与隔离定位；Core/Qt 构建、GPU 及输入设备运行仍由后续任务验证。每次运行检查只报告实际覆盖范围。本地单项记录保存于 build/verification/A03，运行依赖按仓库既有规则排除，锁和检查代码纳入源码版本控制。
