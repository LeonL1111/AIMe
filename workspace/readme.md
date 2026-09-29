# AIMe - AI-Assisted Aiming Learning Project Based on Computer Vision Object Detection

## Disclaimer

- Educational Use Only: Do not use in online games to preserve fair play.
- Risk Warning: Using this in online games may result in account bans. Users assume full responsibility for any
  consequences.
- Commercial Use Prohibited: Please refer to the [LICENSE](LICENSE) for details.
- Fair Play: We urge players to uphold a fair competitive environment.

## Introduction

**_AIMe_** is an aim-assist project based on computer vision object detection.
The fixed V1.21 model and normal launcher support CS2 only; other games remain in isolated historical releases.

### Performance

#### V1.21 Fixed TensorRT RTX Mixed-Precision Path

- V1.21 requires an NVIDIA RTX GPU and uses one fixed v26m model with mixed FP16/FP32
  post-processing through the TensorRT RTX Execution Provider. Initialization, SHA-256,
  or contract validation failure is fatal.
- Input is native `1x3x320x320`; output is End-to-End `1x300x6`. External NMS and the
  legacy `[1,8,8400]` decoder are disabled. There is no model or CPU fallback.
- This build remains a `release-candidate`. Automated and GPU smoke tests passed, but the
  user asked to skip the current real CS2 same-scene A/B and the required 10-15 second
  target-visible Benchmark, so real tracking quality is unverified.

> **Note:** Maxing out inference FPS can backfire. If it's too fast
> for the recoil recovery, the script will over-correct and pull
> your crosshair down, causing you to whiff. To fix this,
> comment out the auto-fire code in `autoAim.cpp` and handle
> the shooting yourself. (auto-fire is disabled by default).

### Program Logic

- **Screen Capture**: Uses `DXGI` to capture a native 320x320 center crop without resize,
  padding, or letterboxing.

- **Object Detection**: Uses the fixed 320x320 v26m mixed-precision model and End-to-End
  TopK300 floating-point decoding.

- **Mouse Control**: Uses [IbInputSimulator](https://github.com/Chaoses-Ib/IbInputSimulator) to simulate mouse input.
  Applies an adsorption mode for fine-tuning when targets are near the crosshair, and directly computes mouse input for
  instant "one-frame flicks" at longer ranges.

### Control Panel and Benchmark

- The control panel has five tabs in this fixed order: Run and Status, Live Preview,
  Tracking Diagnostics, Benchmark, and Hotkeys and Logs. The Benchmark tab is a GUI
  frontend for the single `AIMeBenchmark.py` implementation; it does not duplicate
  collection or report logic.
- Benchmark is data-only. It records metrics, tracking/acquisition/Raw Input traces,
  `run.json`, the parameter snapshot, and `summary.md`. It contains no built-in screen
  recorder, video encoder, codec gate, video file, or frame-map CSV.
- Record visual evidence with an external screen recorder when needed. The Live Preview
  option `Show Benchmark timestamp` is off by default and is independent of performance
  telemetry. While a Trace session is active it displays `SID`, `SEQ`, `CAP`, and `PTS`;
  otherwise it displays `BENCH IDLE`.
- The overlay values map directly to Benchmark data: `SID=session_id`,
  `SEQ=sequence_id`, `CAP=capture_sequence`, and `PTS=presentation_time_ms`. It does not
  display `record_id`, which is assigned after the preview snapshot is produced.

### V1.21 Approved Minimal Fixes

- Benchmark launches PowerShell, `tasklist`, `nvidia-smi`, and `taskkill` helpers with the
  Windows hidden-process flags. A 15-second top-level-window check found no visible helper
  console windows.
- Live Preview uses persistent double-buffered DIBSections and an absolute-deadline 30 FPS
  scheduler. It is always topmost without activation and keeps the full window at least
  12 px outside the effective desktop capture rectangle while remaining externally recordable.
- Enabling preview reports `opening`, `waiting_frame`, `rendering`, or `error`. At startup it
  waits for the first effective capture rectangle before safely placing the window, avoiding
  a false failure when the capture thread is not ready yet. Closing the preview window does
  not stop capture, inference, tracking, or control.
- A `cs2-window` fallback to `primary-center` exposes requested/effective modes, window PID,
  output match, and reason, and sets `capture_config_valid=false`. A run without a valid CS2
  window cannot receive a tracking-quality PASS.
- Acquisition Trace preserves the real rejected candidate box, class, confidence, aim point,
  distance, gate, and reason, while a true no-candidate frame uses nulls. A fixed TopK300
  fixture covers the deterministic Detector-to-`MoveRelative` control chain.

### Compatibility

1. The target platform for this project is `Windows 11` with `NVIDIA` GPUs for accelerated inference. GPUs from other
   manufacturers are currently unsupported. Other Windows versions have not been tested.

2. V1.21 simulates a Logitech mouse and captures the center 320x320 region. Mouse mapping
   still uses the actual CS2 client size; 320 is not treated as the full field-of-view width.
    - Default sensitivity may vary depending on the simulated mouse driver
    - The FOV for screen capture may differ across resolutions

3. Currently supported games and recommended settings

   | Launch Name | Game           | Mouse Sensitivity            | V-Sync |
   |-------------|----------------|------------------------------|--------|
   | cs2         | CS2            | 1.0                          | Off    |
   > **Notes:**
   > - Different sensitivities may not scale ideally under the same simulated input.
       If performance doesn't meet expectations, try the settings above
   > - Different game engines handle mouse input differently.
       If the crosshair wobbles near the target, try enabling/disabling V-Sync

4. Currently supported detection classes

   | Launch Name | Game           | Class 0       | Class 1          | Class 2    | Class 3        |
   |-------------|----------------|---------------|------------------|------------|----------------|
   | cs2         | CS2            | ct            | ct_head          | t          | t_head         |

Other games and configurations have not been tested. For adaptation requests, please contact the author
at []().

## Usage

### Dependencies Installation

- You must install the [NVIDIA Graphics Driver](https://www.nvidia.cn/geforce/drivers/) to
  utilize [CUDA Toolkit](https://developer.nvidia.com/cuda/toolkit) and [CUDNN](https://developer.nvidia.com/cudnn) for
  inference acceleration.
- A mouse driver is required to simulate mouse input; otherwise, the program will fallback to `Send Input`, which is
  likely filtered out by most anti-cheat systems.
    - Simply
      install [Logitech Gaming Software v9.02.65](https://github.com/Chaoses-Ib/IbLogiSoftExt/releases/download/v0.1/LGS.v9.02.65_x64.exe).
    - If the driver fails to load, you may need
      to [disable Memory Integrity](https://support.microsoft.com/en-us/windows/a-driver-can-t-load-on-this-device-8eea34e5-ff4b-16ec-870d-61a4a43b3dd5).
    - For more driver options, see [IbInputSimulator](https://github.com/Chaoses-Ib/IbInputSimulator).

### Launching the Program

The launch command help is as follows:

```bash
Usage: AIMe.exe [OPTIONS]
Options:
  -h,--help                            Print this help message and exit
  -n,--name TEXT REQUIRED              Fixed V1.21 game name (cs2)
  -t,--target TEXT REQUIRED            Target name (e.g. head, enemy, ct, t)
  -s,--game-sensitivity FLOAT          Actual in-game sensitivity
  --tracking-strength FLOAT            Closed-loop strength (0.50-1.50)
  -m,--model TEXT:FILE                 Fixed V1.21 TensorRT RTX model path
```

- V1.23 release-candidate launch entry:
  `D:\AIMe\versions\v1.23\LaunchAIMe.cmd`.
- V1.23 Benchmark entry:
  `D:\AIMe\versions\v1.23\app\RunAIMeBenchmark.cmd`.
- For manual video review, enable `Show Benchmark timestamp` on the Live Preview tab and
  capture only the required segment with an external recorder. Use the four displayed
  fields to locate the corresponding rows in the Benchmark CSV files.
- Each test version has its own launcher and data directory.
- Console diagnostic example: `AIMe.exe -n cs2 -t ct_head -s 1.0`. `-m` may be omitted.
  If provided, it must equal the fixed model under `D:\AIMe\shared\models\tensorrt-rtx`.

## Build and Run (Optional)

If you want to modify the source code or compile it yourself:

Prerequisites: [CMake](https://cmake.org/download/), [Visual Studio](https://visualstudio.microsoft.com/vs/), [OpenCV](https://opencv.org/releases/), ONNX Runtime, TensorRT RTX EP, and CUDA 12.9.

```powershell
powershell -ExecutionPolicy Bypass -File D:\AIMe\tools\AIMe.ps1 -Action build
D:\AIMe\versions\v1.23\LaunchAIMe.cmd
```
