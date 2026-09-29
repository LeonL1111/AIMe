# AIMe - 基于计算机视觉目标检测的辅助瞄准学习项目

## 声明

- 本项目一切源码仅供学习使用，可自由修改并应用于离线游戏，但不应用于在线游戏而破坏游戏公平性。

- 本项目的程序在线上游戏存在封号风险，因违规竞技造成的后果需要自行承担。

- 本项目禁止商用，详见[LICENSE](LICENSE)

- 希望各位玩家热爱游戏、尊重对手、珍视账号，共同维护游戏的公平竞技环境。

## 简介

**_AIMe_** 是一个基于计算机视觉目标检测的辅助瞄准项目。V1.21 的固定模型和日常运行入口仅支持 CS2；其他游戏只保留在历史独立版本中。

### 关于性能

#### V1.21 TensorRT RTX 混合精度固定推理链路

- V1.21 只支持 NVIDIA RTX 显卡，通过 ONNX Runtime 的 TensorRT RTX Execution Provider
  使用固定 v26m 混合 FP16/FP32 后处理模型；初始化、SHA-256 或契约自检失败时直接退出。
- 模型输入固定为原生 `1×3×320×320`，输出固定为 End-to-End
  `1×300×6`；外部 NMS 和旧 `[1,8,8400]` 解码均关闭，不回退到其他模型或 CPU。
- 当前状态为 `release-candidate`。自动化测试和 GPU 冒烟已完成；用户已要求跳过本轮真实
  CS2 同场 A/B 和要求的 10～15 秒有目标短 Benchmark，因此远距召回、中心误差和快速目标
  效果仍未形成验收结论。

注意：推理帧数过高不总是好事，当推理比弹道回正速度快时，程序会自动压镜头，导致连续空枪。
您可以在`autoAim.cpp`中注释自动开火，自己把握射击的主动权（已经默认关闭自动开火）

### 程序逻辑

- 屏幕截取：使用 `DXGI` 原生抓取屏幕中间 `320×320` 区域，不做 resize、padding 或 letterbox

- 目标检测：使用固定 v26m `320×320` 混合精度模型和 End-to-End TopK300 浮点解码

- 鼠标控制：使用[IbInputSimulator](https://github.com/Chaoses-Ib/IbInputSimulator)模拟鼠标进行控制。
  在目标靠近准星时使用吸附模式进行微调，在远距离时直接计算鼠标输入实现“一帧拉”

### 控制面板与 Benchmark

- 控制面板固定为五页，顺序为“运行与状态、实时预览、跟踪诊断、Benchmark、热键与日志”。
  Benchmark 页只作为唯一 `AIMeBenchmark.py` 实现的图形前端，不复制采集、统计或报告逻辑。
- Benchmark 只记录数据：metrics、Tracking/Acquisition/Raw Input 三类 Trace、`run.json`、
  参数快照和 `summary.md`。程序不再包含内置录屏、视频编码器、编解码器门禁、视频文件或
  视频帧映射 CSV。
- 需要视频证据时使用外部录屏软件。实时预览中的“显示 Benchmark 时间戳”默认关闭，且独立于
  “显示性能遥测”；Trace 活动时显示 `SID`、`SEQ`、`CAP`、`PTS`，非活动时显示
  `BENCH IDLE`。
- 四个标识直接对应 Benchmark 原始数据：`SID=session_id`、`SEQ=sequence_id`、
  `CAP=capture_sequence`、`PTS=presentation_time_ms`。预览不显示在快照产生后才分配的
  `record_id`。

### V1.21 批准的最小修复

- Benchmark 的 PowerShell、`tasklist`、`nvidia-smi` 和 `taskkill` 辅助进程统一以 Windows
  隐藏子进程方式启动；15 秒窗口枚举验收未发现可见控制台闪窗。
- 实时预览使用持久化双缓冲 DIBSection 和 30 FPS 绝对截止时间调度；开启后固定置顶、无激活，
  整个窗口与实际桌面捕获矩形保持至少 12 px 间距。外部录屏仍可录到预览窗口。
- 预览开关公开 `opening`、`waiting_frame`、`rendering`、`error` 状态；启动时会先等待首个实际
  捕获矩形再安全定位窗口，避免早于捕获线程就绪时误报失败。关闭预览窗口不会停止捕获、推理、
  跟踪或控制。
- `cs2-window` 回退到 `primary-center` 时会公开请求/有效模式、窗口 PID、输出匹配和原因，并将
  `capture_config_valid` 设为 false；无有效 CS2 窗口的运行不得得到跟踪质量 PASS。
- Acquisition Trace 保存被拒绝候选的真实框、类别、置信度、瞄准点、距离、门限与拒绝原因；
  无候选时使用空值。固定 TopK300 夹具覆盖 Detector 到最终 `MoveRelative` 的确定性链路。

### 适配情况

1. 本项目的目标平台为`windows 11`，使用`NVIDIA`显卡加速推理。
   其他厂商的显卡尚不可用，其他`windows`版本未进行测试。

2. V1.21 模拟罗技鼠标（见[安装依赖](#安装依赖)），截取为屏幕中心 `320×320`；
   鼠标映射仍使用实际 CS2 客户区尺寸，不把 320 当作完整视场宽度。
    - 模拟不同鼠标驱动默认灵敏度可能会有所差异
    - 不同分辨率下截屏的视场角可能有所差异

3. 目前适配的游戏及推荐设置如下
 
   | 启动名称     | 游戏   | 鼠标灵敏度     | 垂直同步 |
   |----------|------|-----------|------|
   | cs2      | CS2  | 1.0       | 关    |

    - 不同灵敏度在相同的模拟输入下未必是理想的倍数关系，如果效果不符合预期，可尝试以上的设置
    - 不同游戏引擎对于鼠标输入的处理策略不同，如若准星在目标附近晃动，可尝试开启/关闭垂直同步

4. 目前支持的目标检测类别
 
   | 启动名称     | 游戏   | 类别 0      | 类别 1           | 类别 2    | 类别 3         |
   |----------|------|-----------|----------------|---------|--------------|
   | cs2      | CS2  | CT 全身(ct) | CT 头部(ct_head) | T 全身(t) | T 头部(t_head) |

其他游戏以及不同配置尚未进行测试，如有需要，可联系作者[]()进行适配。

## 开始游戏

### 安装依赖

- 您需要安装[NVIDIA显卡驱动程序](https://www.nvidia.cn/geforce/drivers/)，
  以便使用[CUDA Toolkit](https://developer.nvidia.com/cuda/toolkit)，[CUDNN](https://developer.nvidia.com/cudnn)进行推理加速
- 您需要鼠标驱动进行模拟鼠标，否则将退为Send Input，可能被大部分反作弊的游戏过滤掉
  - 简单地说，您可以直接安装[Logitech Gaming Software v9.02.65](https://github.com/Chaoses-Ib/IbLogiSoftExt/releases/download/v0.1/LGS.v9.02.65_x64.exe)
  - 如无法加载驱动程序，需[关闭内存完整性保护](https://support.microsoft.com/en-us/windows/a-driver-can-t-load-on-this-device-8eea34e5-ff4b-16ec-870d-61a4a43b3dd5)
  - 更多驱动，详见[IbInputSimulator](https://github.com/Chaoses-Ib/IbInputSimulator)。

### 启动程序

启动命令帮助如下
``` bash
Usage: AIMe.exe [OPTIONS]
Options:
  -h,--help                            Print this help message and exit
  -n,--name TEXT REQUIRED              V1.21 固定游戏名称（cs2）
  -t,--target TEXT REQUIRED            Target name (e.g. head, enemy, ct, t)
  -s,--game-sensitivity FLOAT          Actual in-game sensitivity
  --tracking-strength FLOAT            Closed-loop strength (0.50-1.50)
  -m,--model TEXT:FILE                 固定 V1.21 TensorRT RTX 模型路径
```

- V1.23 候选版启动入口为
  `D:\AIMe\versions\v1.23\LaunchAIMe.cmd`。
- V1.23 Benchmark 入口为
  `D:\AIMe\versions\v1.23\app\RunAIMeBenchmark.cmd`。
- 手动录制分析视频时，在“实时预览”页开启“显示 Benchmark 时间戳”，只录制需要分析的片段；
  使用画面中的四个标识定位 Benchmark CSV 对应行。
- 每个测试版本均使用自己的入口与数据目录；日常维护见根目录 README.md。
- 控制台排障示例：`AIMe.exe -n cs2 -t ct_head -s 1.0`。`-m` 可省略；如显式提供，
  必须等于 `D:\AIMe\shared\models\tensorrt-rtx\CS2_320_v26m_TensorRT_RTX_MIXED_FP16_FP32PP_IO32.onnx`。
- ~~以上参数适配原代码，大佬们尽可按需魔改~~

## 构建运行（可选）

如果您想要修改源码、或自行编译运行

准备工具：[CMake](https://cmake.org/download/)，
[Visual Studio](https://visualstudio.microsoft.com/zh-hans/downloads/)，
[OpenCV](https://opencv.org/releases/)，
[ONNX Runtime](https://onnxruntime.ai/) 和 TensorRT RTX Execution Provider

```powershell
powershell -ExecutionPolicy Bypass -File D:\AIMe\tools\AIMe.ps1 -Action build
D:\AIMe\versions\v1.23\LaunchAIMe.cmd
```
