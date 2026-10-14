/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include <opencv2/opencv.hpp>
#include <onnxruntime_cxx_api.h>
#include <CLI/CLI.hpp>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <deque>
#include <iostream>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <thread>
#include <stop_token>
#include <vector>
#include <windows.h>
#include <mmsystem.h>
#include "AimRegionPolicy.hpp"
#include "AimRuntime.hpp"
#include "AutoAim.h"
#include "detector/OnnxDetector.hpp"
#include "DebugPreviewRenderer.hpp"
#include "FramePipeline.hpp"
#include "ScreenCapture.hpp"
#include "GameSettings.hpp"
#include "HotkeyManager.hpp"
#include "HotkeyVoice.hpp"
#include "MouseController.hpp"
#include "ModelContract.hpp"
#include "CoreRuntime.hpp"
#include "CoreInstance.hpp"
#include "RuntimeLog.hpp"
#include "ErrorCode.hpp"
#include "GeneratedCoreIdentity.hpp"
#include "JsonSupport.hpp"
#include "RawInputMonitor.hpp"
#include "RuntimeControl.hpp"

static constexpr unsigned short DEFAULT_CONTROL_PORT = 0;
static constexpr int DEFAULT_OUTPUT_INDEX = 0;
static constexpr int CONTROL_HZ = 500;

#ifndef DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
#define DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 (reinterpret_cast<DPI_AWARENESS_CONTEXT>(-4))
#endif

void enableDpiAwareness() {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        using SetProcessDpiAwarenessContextProc = BOOL(WINAPI *)(DPI_AWARENESS_CONTEXT);
        auto setProcessDpiAwarenessContext =
            reinterpret_cast<SetProcessDpiAwarenessContextProc>(
                GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
        if (setProcessDpiAwarenessContext &&
            setProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
            return;
        }
    }
    SetProcessDPIAware();
}

void configureSchedulingPriority() {
    SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
}

double elapsedMs(const std::chrono::steady_clock::time_point start,
                 const std::chrono::steady_clock::time_point end) {
    return std::chrono::duration<double, std::milli>(end - start).count();
}

class TimerResolutionGuard {
public:
    TimerResolutionGuard() {
        m_enabled = timeBeginPeriod(1) == TIMERR_NOERROR;
    }

    ~TimerResolutionGuard() {
        if (m_enabled) timeEndPeriod(1);
    }

private:
    bool m_enabled{false};
};

class RateTracker {
public:
    void tick(const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now()) {
        m_events.push_back(now);
        while (!m_events.empty() && now - m_events.front() > std::chrono::seconds(5)) {
            m_events.pop_front();
        }
    }

    [[nodiscard]] double rate(const std::chrono::steady_clock::duration window) const {
        const auto now = std::chrono::steady_clock::now();
        size_t count = 0;
        for (auto it = m_events.rbegin(); it != m_events.rend(); ++it) {
            if (now - *it > window) break;
            ++count;
        }
        return static_cast<double>(count) / std::chrono::duration<double>(window).count();
    }

private:
    std::deque<std::chrono::steady_clock::time_point> m_events;
};

struct Args {
    bool inferenceSmoke = false;
    bool controlSmoke = false;
    std::string gameName;
    std::string target;
    float gameSensitivity{1.0f};
    float trackingStrength{1.0f};
    std::string modelPath;
    std::string captureMode;
    std::string aimMapping;
    std::string settingsSource;
    std::string pauseHotkey{"none"};
    std::string resumeHotkey{"none"};
    std::string ctHeadHotkey{"none"};
    std::string tHeadHotkey{"none"};
    unsigned short controlPort{DEFAULT_CONTROL_PORT};
    int outputIndex{DEFAULT_OUTPUT_INDEX};
};

namespace {
[[nodiscard]] bool hasExtension(const std::string &path, const std::string &extension) {
    if (path.size() < extension.size()) return false;

    const auto pathExt = path.substr(path.size() - extension.size());
    return std::equal(pathExt.begin(), pathExt.end(),
                      extension.begin(), extension.end(),
                      [](const char left, const char right) {
                          return static_cast<char>(std::tolower(static_cast<unsigned char>(left))) ==
                                 static_cast<char>(std::tolower(static_cast<unsigned char>(right)));
                      });
}

[[nodiscard]] CaptureMode parseCaptureMode(const std::string &value) {
    if (value == "cs2-window") return CaptureMode::Cs2Window;
    if (value == "primary-center") return CaptureMode::PrimaryCenter;
    throw std::runtime_error("Capture mode must be cs2-window or primary-center.");
}

[[nodiscard]] AimMappingMode parseAimMappingMode(const std::string &value) {
    if (value == "adaptive_resolution") return AimMappingMode::AdaptiveResolution;
    throw std::runtime_error("V1.21 aim mapping must be adaptive_resolution.");
}
}

Args parse_args(const int argc, const wchar_t *const *argv, const aime::runtime::RuntimeContext *context) {
    CLI::App app{"AIMe - AI Aim Assistant"};
    Args args;
    args.modelPath = context ? aime::runtime::pathToUtf8(context->model_file) : std::string{};
    std::string contextFile, workspace;
    app.add_option("--context", contextFile, "Explicit AIMe v2 launch context");
    app.add_option("--workspace", workspace, "Explicit developer/test workspace");
    app.add_flag("--inference-smoke", args.inferenceSmoke, "Initialize and self-test inference, then exit");
    app.add_flag("--control-smoke", args.controlSmoke, "Test the Core protocol after self-test without initializing input");
    args.captureMode = "cs2-window";
    args.aimMapping = "adaptive_resolution";
    args.settingsSource = "startup_args";

    app.add_option("-n,--name", args.gameName, "Fixed V1.21 game name (cs2)")
            ->required()
            ->check([](const std::string &str) {
                if (str != "cs2") {
                    return "V1.21 fixed model only supports cs2";
                }
                return "";
            });
    app.add_option("-t,--target", args.target, "Target name (e.g. head, enemy, ct, t)")
            ->required();
    app.add_option("-s,--game-sensitivity", args.gameSensitivity,
                   "Actual in-game sensitivity")
            ->default_val(args.gameSensitivity)
            ->check(CLI::PositiveNumber);
    app.add_option("--tracking-strength", args.trackingStrength,
                   "Tracking closed-loop strength (0.50-1.50)")
            ->default_val(args.trackingStrength)
            ->check(CLI::Range(0.5f, 1.5f));
    app.add_option("-m,--model", args.modelPath, "Fixed v1.23 TensorRT RTX model path (.onnx)")
            ->default_val(args.modelPath)
            ->check([](const std::string &value) {
                try { aime::runtime::checkedAbsolutePath(aime::runtime::pathFromUtf8(value)); return std::string{}; }
                catch (const std::runtime_error &) { return std::string("Invalid absolute UTF-8 model path"); }
            });
    app.add_option("--control-port", args.controlPort, "Local control server port")
            ->default_val(DEFAULT_CONTROL_PORT);
    app.add_option("--output-index", args.outputIndex, "Fixed primary display output index; this build only accepts 0")
            ->default_val(DEFAULT_OUTPUT_INDEX)
            ->check(CLI::NonNegativeNumber);
    app.add_option("--capture-mode", args.captureMode, "Capture mode (cs2-window|primary-center)")
            ->default_val(args.captureMode)
            ->check([](const std::string &value) {
                if (value != "cs2-window" && value != "primary-center") {
                    return "Capture mode must be cs2-window or primary-center";
                }
                return "";
            });
    app.add_option("--aim-mapping", args.aimMapping,
                   "Fixed V1.21 aim mapping (adaptive_resolution)")
            ->default_val(args.aimMapping)
            ->check([](const std::string &value) {
                if (value != "adaptive_resolution") {
                    return "V1.21 aim mapping must be adaptive_resolution";
                }
                return "";
            });
    app.add_option("--settings-source", args.settingsSource, "Read-only status label for the setting source")
            ->default_val(args.settingsSource);
    app.add_option("--hotkey-pause", args.pauseHotkey,
                   "Global hotkey that pauses AIMe")
            ->default_val(args.pauseHotkey);
    app.add_option("--hotkey-resume", args.resumeHotkey,
                   "Global hotkey that resumes AIMe")
            ->default_val(args.resumeHotkey);
    app.add_option("--hotkey-ct-head", args.ctHeadHotkey,
                   "Global hotkey that directly selects ct_head")
            ->default_val(args.ctHeadHotkey);
    app.add_option("--hotkey-t-head", args.tHeadHotkey,
                   "Global hotkey that directly selects t_head")
            ->default_val(args.tHeadHotkey);

    try {
        app.parse(argc, argv);
    } catch (const CLI::CallForHelp &) {
        std::cout << app.help() << std::endl;
        std::exit(0);
    }

    if (!hasExtension(args.modelPath, ".onnx")) {
        throw std::runtime_error("v1.23 requires the fixed TensorRT RTX ONNX model.");
    }
    if (!context) throw std::runtime_error("CORE_CONTEXT_REQUIRED");
    aimer::model_contract::validateModelFile(aime::runtime::pathFromUtf8(args.modelPath), context->model_file);

    if (args.outputIndex != DEFAULT_OUTPUT_INDEX) {
        throw std::runtime_error("This build is fixed to the laptop primary display; --output-index must be 0.");
    }
    if (!args.inferenceSmoke && args.controlPort != 0)
        throw std::runtime_error("CORE_CONTROL_PORT_MUST_BE_DYNAMIC");
    if ((args.inferenceSmoke && args.controlSmoke) || (args.controlSmoke && context->mode == "release"))
        throw std::runtime_error("CORE_VALIDATION_MODE");

    return args;
}

std::unique_ptr<OnnxDetector> createDetector(aime::core::CoreRuntime &runtime) {
    return std::make_unique<OnnxDetector>(runtime.context(), runtime.takeCacheLease(),
                                          0.6f,
                                          0.0f);
}

void applyAimRegionPolicyTelemetry(
    AimSnapshot &snapshot,
    const aimer::AimRegionPolicy &policy,
    const aimer::TrackingConfigSnapshot &config) {
    snapshot.requestedTargetClassId = policy.requestedClassId;
    snapshot.effectiveTargetFamily = std::string(
        aimer::targetFamilyName(policy.family));
    snapshot.headBodyAdaptiveEnabled =
        policy.bodyFirstHeadFallbackEnabled;
    snapshot.bodyAimTopRatio = 0.5f - static_cast<float>(
        config.floating("control.body_anchor_offset_ratio"));
    snapshot.allowedClassMask = policy.allowedClassMask;
    snapshot.bodyClassId = policy.bodyClassId;
    snapshot.headClassId = policy.headClassId;
}

[[nodiscard]] AimRegionRuntimeStatus makeAimRegionStatus(
    const AimSnapshot &snapshot) {
    AimRegionRuntimeStatus status;
    status.targetName = snapshot.targetName;
    status.requestedTargetClassId = snapshot.requestedTargetClassId;
    status.effectiveTargetFamily = snapshot.effectiveTargetFamily;
    status.headBodyAdaptiveEnabled = snapshot.headBodyAdaptiveEnabled;
    status.bodyAimTopRatio = snapshot.bodyAimTopRatio;
    status.allowedClassMask = snapshot.allowedClassMask;
    status.bodyClassId = snapshot.bodyClassId;
    status.headClassId = snapshot.headClassId;
    status.selectedClassId = snapshot.hasTarget
        ? snapshot.selectedClassId
        : -1;
    status.activeAimRegion = snapshot.hasTarget
        ? snapshot.aimRegionState
        : AimRegionState::Searching;
    status.aimRegionSwitchReason = snapshot.aimRegionSwitchReason;
    status.aimAnchorRevision = snapshot.aimAnchorRevision;
    status.aimRegionSwitchCount = snapshot.aimRegionSwitchCount;
    status.bodyCandidateCount = snapshot.bodyCandidateCount;
    status.headCandidateCount = snapshot.headCandidateCount;
    status.pairedPersonCount = snapshot.pairedPersonCount;
    status.ambiguousPairCount = snapshot.ambiguousPairCount;
    return status;
}

void copyAimRegionTelemetry(
    TrackingTraceRecord &trace,
    const AimSnapshot &snapshot) {
    trace.requestedTargetClassId = snapshot.requestedTargetClassId;
    trace.effectiveTargetFamily = snapshot.effectiveTargetFamily;
    trace.headBodyAdaptiveEnabled = snapshot.headBodyAdaptiveEnabled;
    trace.bodyAimTopRatio = snapshot.bodyAimTopRatio;
    trace.allowedClassMask = snapshot.allowedClassMask;
    trace.bodyClassId = snapshot.bodyClassId;
    trace.headClassId = snapshot.headClassId;
    trace.activeAimRegion = snapshot.hasTarget
        ? snapshot.aimRegionState
        : AimRegionState::Searching;
    trace.aimRegionSwitchReason = snapshot.aimRegionSwitchReason;
    trace.aimAnchorRevision = snapshot.aimAnchorRevision;
    trace.aimRegionSwitchCount = snapshot.aimRegionSwitchCount;
    trace.bodyCandidateCount = snapshot.bodyCandidateCount;
    trace.headCandidateCount = snapshot.headCandidateCount;
    trace.pairedPersonCount = snapshot.pairedPersonCount;
    trace.ambiguousPairCount = snapshot.ambiguousPairCount;
}

void copyAimRegionTelemetry(
    AcquisitionTraceRecord &trace,
    const AimSnapshot &snapshot) {
    trace.requestedTargetClassId = snapshot.requestedTargetClassId;
    trace.effectiveTargetFamily = snapshot.effectiveTargetFamily;
    trace.headBodyAdaptiveEnabled = snapshot.headBodyAdaptiveEnabled;
    trace.bodyAimTopRatio = snapshot.bodyAimTopRatio;
    trace.allowedClassMask = snapshot.allowedClassMask;
    trace.bodyClassId = snapshot.bodyClassId;
    trace.headClassId = snapshot.headClassId;
    trace.activeAimRegion = snapshot.hasTarget
        ? snapshot.aimRegionState
        : AimRegionState::Searching;
    trace.aimRegionSwitchReason = snapshot.aimRegionSwitchReason;
    trace.aimAnchorRevision = snapshot.aimAnchorRevision;
    trace.aimRegionSwitchCount = snapshot.aimRegionSwitchCount;
    trace.bodyCandidateCount = snapshot.bodyCandidateCount;
    trace.headCandidateCount = snapshot.headCandidateCount;
    trace.pairedPersonCount = snapshot.pairedPersonCount;
    trace.ambiguousPairCount = snapshot.ambiguousPairCount;
}

void captureWorker(std::stop_token stopToken,
                   RuntimeState &runtimeState,
                   const int outputIndex,
                   const CaptureMode captureMode,
                   LatestFrameSlot &frameSlot) {
    try {
        ScreenCapture &capture = ScreenCapture::getInstance(
            outputIndex, captureMode);
        RateTracker captureRate;
        std::uint64_t nextCaptureSequence = 0;
        std::uint64_t dxgiAccumulatedDrops = 0;
        std::uint64_t dxgiTimestampErrors = 0;

        const auto publishCaptureStatus = [&] {
            const CaptureInfo captureInfo = capture.getCaptureInfo();
            runtimeState.setCaptureStatus(CaptureRuntimeStatus{
                captureInfo.requestedMode,
                captureInfo.effectiveMode,
                captureInfo.windowFound,
                captureInfo.windowPid,
                captureInfo.outputMatch,
                captureFallbackReasonName(captureInfo.fallbackReason),
                captureInfo.configValid,
                captureInfo.captureLeft,
                captureInfo.captureTop,
                captureInfo.captureWidth,
                captureInfo.captureHeight,
                captureInfo.regionWidth,
                captureInfo.regionHeight,
                captureInfo.desktopRegion(),
                captureInfo.windowHandle,
                captureInfo.outputDesktopRegion,
            });
        };
        publishCaptureStatus();

        while (!stopToken.stop_requested() && !runtimeState.isShutdownRequested()) {
            if (runtimeState.isPaused()) {
                frameSlot.clear();
                runtimeState.setCaptureFps(0.0);
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }

            CaptureResult captureResult = capture.captureFrame();
            publishCaptureStatus();
            if (captureResult.status == CaptureStatus::TimestampInvalid) {
                ++dxgiTimestampErrors;
            }
            if (captureResult.status != CaptureStatus::FrameReady) {
                runtimeState.setCaptureFps(
                    captureRate.rate(std::chrono::seconds(1)));
                runtimeState.setCapturePipelineCounters(
                    frameSlot.publishCount(),
                    frameSlot.overwriteCount(),
                    dxgiAccumulatedDrops,
                    dxgiTimestampErrors);
                continue;
            }

            if (captureResult.accumulatedFrames > 1) {
                dxgiAccumulatedDrops += captureResult.accumulatedFrames - 1;
            }

            std::optional<FramePacket> packet = makeFramePacket(
                std::move(captureResult), nextCaptureSequence);
            if (!packet.has_value()) continue;
            runtimeState.noteCapturedFrame(packet->captureSequence);
            if (!frameSlot.publish(std::move(*packet))) break;

            const auto now = std::chrono::steady_clock::now();
            captureRate.tick(now);
            runtimeState.setCaptureFps(captureRate.rate(std::chrono::seconds(1)));
            runtimeState.setCapturePipelineCounters(
                frameSlot.publishCount(),
                frameSlot.overwriteCount(),
                dxgiAccumulatedDrops,
                dxgiTimestampErrors);
        }
    } catch (const std::exception &ex) {
        frameSlot.close();
        runtimeState.reportRuntimeFailure(aime::runtime::exceptionEvent(ex,
            aime::runtime::ErrorModule::Capture, aime::runtime::ErrorStage::Capture, "CORE_CAPTURE_FAILED"));
        return;
    }
    frameSlot.close();
}

void inferenceTrackingWorker(std::stop_token stopToken,
                             RuntimeState &runtimeState,
                             Detector &detector,
                             const GameSettings &settings,
                             LatestFrameSlot &frameSlot,
                             LatestAimState &aimState,
                             LatestPreviewSlot &previewSlot) {
    try {
        const int detectorWidth = detector.getInputWidth();
        const int detectorHeight = detector.getInputHeight();
        if (detectorWidth != aimer::model_contract::inputWidth ||
            detectorHeight != aimer::model_contract::inputHeight) {
            throw std::runtime_error(
                "detector input must match the fixed native 320x320 contract");
        }

        const float modelWidth = static_cast<float>(detectorWidth);
        const float modelHeight = static_cast<float>(detectorHeight);
        const cv::Point2f modelCenter{modelWidth * 0.5f, modelHeight * 0.5f};
        TargetTracker tracker(modelCenter.x, modelCenter.y,
                              modelWidth, modelHeight);
        GlobalMotionWorker globalMotionWorker;
        GlobalMotionCompensatedObserver motionObserver;
        RateTracker inferRate;
        Detector::Detection detection;
        std::uint64_t activeGeneration = runtimeState.getResetToken();
        std::uint64_t activeConfigRevision = 0;
        std::string activeTarget = runtimeState.getTarget();
        aimer::AimRegionPolicy activeAimRegionPolicy =
            aimer::resolveAimRegionPolicy(
                activeTarget, *runtimeState.trackingConfig().snapshot());
        std::uint64_t sequenceId = 0;
        std::atomic<std::uint64_t> previewCloneCount{0};
        bool previewFramesWereNeeded = false;
        std::optional<std::chrono::steady_clock::time_point> lastCompletedPresentation;
        auto lastFreshFrameTime = std::chrono::steady_clock::now();
        bool inactivityResetPublished = false;
        bool generationResetPublished = false;
        int observerTrackId = 0;
        std::uint64_t observerAimAnchorRevision = 0;
        bool observerRequiresHighReset = true;
        AimRegionSwitchReason pendingExternalAimRegionReason{
            AimRegionSwitchReason::None};
        std::vector<cv::Rect2f> previousGlobalMotionExclusions;
        cv::Point2f previousGlobalMotionTarget{modelCenter};

        const auto publishSearching = [&] (
            const std::uint64_t generation,
            const AimRegionSwitchReason reason = AimRegionSwitchReason::None) {
            const aimer::TrackingConfigSnapshotPtr config =
                runtimeState.trackingConfig().snapshot();
            const std::string target = runtimeState.getTarget();
            const aimer::AimRegionPolicy policy =
                aimer::resolveAimRegionPolicy(target, *config);
            AimSnapshot searching;
            searching.sequenceId = ++sequenceId;
            searching.resetToken = generation;
            searching.configRevision = config->revision();
            searching.lockState = LockState::Searching;
            searching.targetName = target;
            searching.selectedClassId = -1;
            searching.selectedAimRegionClassId = -1;
            searching.aimRegionState = AimRegionState::Searching;
            searching.aimRegionSwitchReason = reason;
            applyAimRegionPolicyTelemetry(searching, policy, *config);
            searching.timestamp = std::chrono::steady_clock::now();
            searching.publishTime = searching.timestamp;
            runtimeState.setAimRegionStatus(makeAimRegionStatus(searching));
            aimState.publish(searching);
            pendingExternalAimRegionReason = AimRegionSwitchReason::None;
            runtimeState.setLockState(LockState::Searching, 0);
            runtimeState.setTrackStatus(0, 0);
            runtimeState.setCrowdMode(false);
        };

        const auto resetTracking = [&] {
            tracker.reset();
            motionObserver.reset();
            globalMotionWorker.reset();
            observerTrackId = 0;
            observerAimAnchorRevision = 0;
            observerRequiresHighReset = true;
            previousGlobalMotionExclusions.clear();
            previousGlobalMotionTarget = modelCenter;
            lastCompletedPresentation.reset();
        };

        const auto applyConfigResets = [&](
            const aimer::TrackingConfigSnapshotPtr &configSnapshot) {
            if (!configSnapshot ||
                configSnapshot->revision() == activeConfigRevision) {
                return;
            }
            const auto &pending = configSnapshot->pendingResetScopes();
            if (aimer::trackingResetScopeIncludes(
                    pending, aimer::TrackingResetScope::Tracker)) {
                tracker.reset();
                pendingExternalAimRegionReason =
                    AimRegionSwitchReason::ConfigChanged;
            }
            if (aimer::trackingResetScopeIncludes(
                    pending, aimer::TrackingResetScope::Observer)) {
                motionObserver.reset();
                observerTrackId = 0;
                observerAimAnchorRevision = 0;
                observerRequiresHighReset = true;
            }
            if (aimer::trackingResetScopeIncludes(
                    pending, aimer::TrackingResetScope::Gmc)) {
                globalMotionWorker.reset();
                previousGlobalMotionExclusions.clear();
                previousGlobalMotionTarget = modelCenter;
            }
            activeConfigRevision = configSnapshot->revision();
        };

        activeConfigRevision = runtimeState.trackingConfig().snapshot()->revision();

        const auto refreshActiveAimRegionPolicy = [&] {
            activeTarget = runtimeState.getTarget();
            activeAimRegionPolicy = aimer::resolveAimRegionPolicy(
                activeTarget, *runtimeState.trackingConfig().snapshot());
        };
        const auto consumeEquivalentTargetGeneration = [&] (
            const std::uint64_t generation) {
            const std::string currentTarget = runtimeState.getTarget();
            const aimer::TrackingConfigSnapshotPtr currentConfig =
                runtimeState.trackingConfig().snapshot();
            const aimer::AimRegionPolicy currentPolicy =
                aimer::resolveAimRegionPolicy(currentTarget, *currentConfig);
            if (currentTarget == activeTarget ||
                !activeAimRegionPolicy.bodyFirstHeadFallbackEnabled ||
                !currentPolicy.bodyFirstHeadFallbackEnabled ||
                !aimer::sameEffectiveTargetFamily(
                    activeAimRegionPolicy, currentPolicy)) {
                return false;
            }
            activeGeneration = generation;
            activeTarget = currentTarget;
            activeAimRegionPolicy = currentPolicy;
            pendingExternalAimRegionReason =
                AimRegionSwitchReason::TargetChanged;
            return true;
        };

        while (!stopToken.stop_requested() && !runtimeState.isShutdownRequested()) {
            const std::uint64_t currentGeneration = runtimeState.getResetToken();
            if (runtimeState.isPaused()) {
                if (currentGeneration != activeGeneration || !generationResetPublished) {
                    const bool targetChanged =
                        runtimeState.getTarget() != activeTarget;
                    resetTracking();
                    frameSlot.clear();
                    activeGeneration = currentGeneration;
                    refreshActiveAimRegionPolicy();
                    publishSearching(
                        activeGeneration,
                        targetChanged
                            ? AimRegionSwitchReason::TargetChanged
                            : AimRegionSwitchReason::None);
                    generationResetPublished = true;
                    lastFreshFrameTime = std::chrono::steady_clock::now();
                    inactivityResetPublished = false;
                }
                runtimeState.updateFps(0.0, 0.0);
                runtimeState.setInferFps(0.0);
                const auto waitResult = frameSlot.waitAndPop(
                    stopToken, std::chrono::milliseconds(20));
                if (waitResult.status == LatestFrameSlot::WaitStatus::Closed ||
                    waitResult.status == LatestFrameSlot::WaitStatus::Stopped) {
                    break;
                }
                continue;
            }

            if (currentGeneration != activeGeneration) {
                if (!consumeEquivalentTargetGeneration(currentGeneration)) {
                    const bool targetChanged =
                        runtimeState.getTarget() != activeTarget;
                    resetTracking();
                    frameSlot.clear();
                    activeGeneration = currentGeneration;
                    refreshActiveAimRegionPolicy();
                    publishSearching(
                        activeGeneration,
                        targetChanged
                            ? AimRegionSwitchReason::TargetChanged
                            : AimRegionSwitchReason::None);
                    lastFreshFrameTime = std::chrono::steady_clock::now();
                    inactivityResetPublished = false;
                }
            }
            generationResetPublished = false;

            LatestFrameSlot::WaitResult waitResult = frameSlot.waitAndPop(
                stopToken, std::chrono::milliseconds(20));
            if (waitResult.status == LatestFrameSlot::WaitStatus::Stopped ||
                waitResult.status == LatestFrameSlot::WaitStatus::Closed) {
                break;
            }
            if (waitResult.status == LatestFrameSlot::WaitStatus::Timeout) {
                const auto now = std::chrono::steady_clock::now();
                const double inferFps1s = inferRate.rate(std::chrono::seconds(1));
                runtimeState.updateFps(
                    inferFps1s, inferRate.rate(std::chrono::seconds(5)));
                runtimeState.setInferFps(inferFps1s);
                if (!inactivityResetPublished &&
                    now - lastFreshFrameTime >= std::chrono::milliseconds(200)) {
                    resetTracking();
                    publishSearching(activeGeneration);
                    inactivityResetPublished = true;
                }
                continue;
            }
            if (!waitResult.packet.has_value()) continue;

            FramePacket packet = std::move(*waitResult.packet);
            const aimer::TrackingConfigSnapshotPtr frameConfig =
                runtimeState.trackingConfig().snapshot();
            aimer::TrackingConfigScope frameConfigScope(frameConfig);
            applyConfigResets(frameConfig);
            const auto pipelineStart = std::chrono::steady_clock::now();
            lastFreshFrameTime = pipelineStart;
            inactivityResetPublished = false;
            if (lastCompletedPresentation.has_value() &&
                packet.presentationTime <= *lastCompletedPresentation) {
                continue;
            }

            const double dtSeconds = lastCompletedPresentation.has_value()
                ? std::chrono::duration<double>(
                      packet.presentationTime - *lastCompletedPresentation).count()
                : 1.0 / 80.0;

            const std::string currentTarget = runtimeState.getTarget();
            const int targetId = resolveTargetId(settings, currentTarget);
            if (targetId < 0) throw std::runtime_error("runtime target is not present in game settings");
            const aimer::AimRegionPolicy aimRegionPolicy =
                aimer::resolveAimRegionPolicy(currentTarget, *frameConfig);
            if (aimRegionPolicy.requestedClassId != targetId) {
                throw std::runtime_error(
                    "game target ordering differs from the V1.23 aim-region contract");
            }
            detector.setAllowedClassMask(aimRegionPolicy.allowedClassMask);

            const std::uint64_t inferenceGeneration = runtimeState.getResetToken();
            if (!isInferenceGenerationCurrent(
                    inferenceGeneration,
                    activeGeneration,
                    runtimeState.isPaused(),
                    runtimeState.isShutdownRequested())) {
                if (!consumeEquivalentTargetGeneration(inferenceGeneration)) {
                    const bool targetChanged = currentTarget != activeTarget;
                    resetTracking();
                    activeGeneration = inferenceGeneration;
                    refreshActiveAimRegionPolicy();
                    publishSearching(
                        activeGeneration,
                        targetChanged
                            ? AimRegionSwitchReason::TargetChanged
                            : AimRegionSwitchReason::None);
                    generationResetPublished = true;
                    continue;
                }
            }
            activeTarget = currentTarget;
            activeAimRegionPolicy = aimRegionPolicy;
            const GlobalMotionFrameSignature globalMotionSignature{
                packet.captureInfo.captureLeft,
                packet.captureInfo.captureTop,
                packet.captureInfo.captureWidth,
                packet.captureInfo.captureHeight,
                packet.captureInfo.regionLeft,
                packet.captureInfo.regionTop,
                packet.captureInfo.regionWidth,
                packet.captureInfo.regionHeight
            };
            globalMotionWorker.submit(
                packet.frame,
                packet.captureSequence,
                packet.presentationTime,
                globalMotionSignature,
                previousGlobalMotionExclusions,
                frameConfig);
            detector.setAcquisitionDiagnosticsEnabled(
                runtimeState.isTrackingTraceRecording());
            const auto inferStart = std::chrono::steady_clock::now();
            const Detector::InferenceStatus inferenceStatus =
                detector.infer(packet.frame, detection);
            const auto inferEnd = std::chrono::steady_clock::now();
            PreparedGlobalMotion preparedGlobalMotion =
                globalMotionWorker.wait(packet.captureSequence);
            const double inferTotalMs = elapsedMs(inferStart, inferEnd);
            runtimeState.recordInferenceDuration(inferTotalMs);
            if (inferenceStatus == Detector::InferenceStatus::BackendRecovered) {
                resetTracking();
                lastCompletedPresentation.reset();
                publishSearching(activeGeneration);
                generationResetPublished = true;
                continue;
            }
            if (!isInferenceGenerationCurrent(
                    inferenceGeneration,
                    runtimeState.getResetToken(),
                    runtimeState.isPaused(),
                    runtimeState.isShutdownRequested())) {
                const std::uint64_t latestGeneration =
                    runtimeState.getResetToken();
                if (!consumeEquivalentTargetGeneration(latestGeneration)) {
                    const bool targetChanged =
                        runtimeState.getTarget() != activeTarget;
                    resetTracking();
                    activeGeneration = latestGeneration;
                    refreshActiveAimRegionPolicy();
                    publishSearching(
                        activeGeneration,
                        targetChanged
                            ? AimRegionSwitchReason::TargetChanged
                            : AimRegionSwitchReason::None);
                    generationResetPublished = true;
                    continue;
                }
            }

            inferRate.tick(inferEnd);
            const double inferFps1s = inferRate.rate(std::chrono::seconds(1));
            runtimeState.updateFps(inferFps1s, inferRate.rate(std::chrono::seconds(5)));
            runtimeState.setInferFps(inferFps1s);

            if (dtSeconds > 0.075) {
                tracker.reset();
                motionObserver.reset();
                globalMotionWorker.reset();
                observerTrackId = 0;
                observerAimAnchorRevision = 0;
                observerRequiresHighReset = true;
            }
            lastCompletedPresentation = packet.presentationTime;

            const auto trackStart = inferEnd;
            const auto tracking = tracker.update(
                detection, aimRegionPolicy, *frameConfig, dtSeconds);
            const auto trackEnd = std::chrono::steady_clock::now();
            const AimRegionSwitchReason frameAimRegionReason =
                pendingExternalAimRegionReason != AimRegionSwitchReason::None
                    ? pendingExternalAimRegionReason
                    : tracking.aimRegionSwitchReason;
            pendingExternalAimRegionReason = AimRegionSwitchReason::None;
            const bool aimAnchorChanged = consumeAimAnchorRevision(
                tracking.aimAnchorRevision,
                observerAimAnchorRevision);
            if (aimAnchorChanged) {
                motionObserver.reset();
                observerTrackId = 0;
                observerRequiresHighReset = false;
            }

            std::vector<cv::Rect2f> currentGlobalMotionExclusions;
            currentGlobalMotionExclusions.reserve(detection.valid.size());
            for (const int index : detection.valid) {
                if (index < 0 || index >= static_cast<int>(detection.boxes.size())) continue;
                currentGlobalMotionExclusions.emplace_back(detection.boxes[index]);
            }
            GlobalMotionResult globalMotion = GlobalMotionEstimator::finalize(
                std::move(preparedGlobalMotion),
                currentGlobalMotionExclusions,
                previousGlobalMotionTarget);
            previousGlobalMotionExclusions = currentGlobalMotionExclusions;

            GlobalMotionCompensatedObserver::ObservationResult observation;
            if (tracking.hasTarget && tracking.observedThisFrame &&
                tracking.missedFrames == 0 && tracking.trackId > 0 &&
                tracking.measurementQuality == MeasurementQuality::High) {
                if (!aimAnchorChanged &&
                    (tracking.trackId != observerTrackId ||
                     observerRequiresHighReset)) {
                    motionObserver.reset();
                }
                observerTrackId = tracking.trackId;
                observerRequiresHighReset = false;
                const cv::Point2f rawError{
                    tracking.rawAimPoint.x - modelCenter.x,
                    tracking.rawAimPoint.y - modelCenter.y
                };
                observation = motionObserver.observe(
                    rawError,
                    packet.presentationTime,
                    tracking.box.width,
                    tracking.box.height,
                    tracking.associationScore,
                    globalMotion);
                if (aimAnchorChanged) {
                    observation.predictedError = observation.estimatedError;
                    observation.innovation = {};
                    observation.localTargetVelocityPxS = {};
                    observation.mixedVelocityPxS = {};
                    observation.velocityConfidence = 0.0f;
                    observation.velocityConfidenceX = 0.0f;
                    observation.velocityConfidenceY = 0.0f;
                    observation.maneuvering = false;
                    observation.maneuverX = false;
                    observation.maneuverY = false;
                    observation.directionChangeX = false;
                    observation.directionChangeY = false;
                }
                previousGlobalMotionTarget = tracking.rawAimPoint;
            } else if (tracking.hasTarget && tracking.observedThisFrame &&
                       tracking.missedFrames == 0 && tracking.trackId > 0 &&
                       tracking.measurementQuality == MeasurementQuality::Low) {
                observerTrackId = tracking.trackId;
                observerRequiresHighReset = true;
                observation.initialized = true;
                observation.measurementAccepted = true;
                observation.status = ObserverMeasurementStatus::Accepted;
                observation.estimatedError = {
                    tracking.aimPoint.x - modelCenter.x,
                    tracking.aimPoint.y - modelCenter.y
                };
                observation.predictedError = observation.estimatedError;
                observation.innovation = {
                    tracking.rawAimPoint.x - tracking.aimPoint.x,
                    tracking.rawAimPoint.y - tracking.aimPoint.y
                };
                previousGlobalMotionTarget = tracking.rawAimPoint;
            } else if (tracking.hasTarget) {
                observerRequiresHighReset = true;
            } else if (!tracking.hasTarget || tracking.lockState == LockState::Lost) {
                motionObserver.reset();
                observerTrackId = 0;
                observerRequiresHighReset = true;
                previousGlobalMotionTarget = modelCenter;
            }

            runtimeState.setLockState(tracking.lockState, tracking.missedFrames);
            runtimeState.setTrackStatus(tracking.trackId, tracking.candidateCount);
            runtimeState.setCrowdMode(tracking.crowdMode);
            runtimeState.setTrackSwitchCount(tracking.trackSwitchCount);

            AimSnapshot snapshot;
            snapshot.hasTarget = tracking.hasTarget;
            snapshot.observedThisFrame = tracking.observedThisFrame;
            snapshot.lockState = tracking.lockState;
            snapshot.missedFrames = tracking.missedFrames;
            snapshot.trackId = tracking.trackId;
            snapshot.candidateCount = tracking.candidateCount;
            snapshot.highCandidateCount = tracking.highCandidateCount;
            snapshot.lowCandidateCount = tracking.lowCandidateCount;
            snapshot.shadowLowCandidateCount = tracking.shadowLowCandidateCount;
            snapshot.candidateOverflowCount = tracking.candidateOverflowCount;
            snapshot.crowdMode = tracking.crowdMode;
            snapshot.trackSwitchCount = tracking.trackSwitchCount;
            snapshot.aimRegionState = tracking.aimRegionState;
            snapshot.aimRegionSwitchCount = tracking.aimRegionSwitchCount;
            snapshot.aimAnchorRevision = tracking.aimAnchorRevision;
            snapshot.aimRegionSwitched = tracking.aimRegionSwitched;
            snapshot.aimRegionSwitchReason = frameAimRegionReason;
            snapshot.selectedAimRegionClassId =
                tracking.selectedAimRegionClassId;
            snapshot.bodyCandidateCount = tracking.bodyCandidateCount;
            snapshot.headCandidateCount = tracking.headCandidateCount;
            snapshot.pairedPersonCount = tracking.pairedPersonCount;
            snapshot.ambiguousPairCount = tracking.ambiguousPairCount;
            snapshot.selectedTrackletId = tracking.selectedTrackletId;
            snapshot.previousTrackletId = tracking.previousTrackletId;
            snapshot.selectionState = tracking.selectionState;
            snapshot.selectionReason = tracking.selectionReason;
            snapshot.selectedTargetVisible = tracking.selectedTargetVisible;
            snapshot.identityAmbiguous = tracking.identityAmbiguous;
            snapshot.occlusionDetected = tracking.occlusionDetected;
            snapshot.occluderTrackletId = tracking.occluderTrackletId;
            snapshot.successorAnchor = tracking.successorAnchor;
            snapshot.successorDistancePx = tracking.successorDistancePx;
            snapshot.visibleTrackletCount = tracking.visibleTrackletCount;
            snapshot.retainedTrackletCount = tracking.retainedTrackletCount;
            snapshot.candidateDiagnostics = tracking.candidateDiagnostics;
            snapshot.associationVisible = tracking.associationVisible;
            snapshot.selectionVisible = tracking.selectionVisible;
            snapshot.measurementQuality = tracking.measurementQuality;
            snapshot.associationStage = tracking.associationStage;
            snapshot.lowConfidenceMatch = tracking.lowConfidenceMatch;
            snapshot.associationCost = tracking.associationCost;
            snapshot.associationSecondBestMargin =
                tracking.associationSecondBestMargin;
            snapshot.lowMatchRejectReason = tracking.lowMatchRejectReason;
            snapshot.lastHighAgeMs = tracking.lastHighAgeMs;
            snapshot.trackAgeMs = tracking.trackAgeMs;
            snapshot.trackConfirmed = tracking.trackConfirmed;
            snapshot.trackMissedFrames = tracking.trackMissedFrames;
            snapshot.ocmVelocityPxS = tracking.ocmVelocityPxS;
            snapshot.ocmHorizonMs = tracking.ocmHorizonMs;
            snapshot.ocmActualDtMs = tracking.ocmActualDtMs;
            snapshot.ocmPredictionDtMs = tracking.ocmPredictionDtMs;
            snapshot.ocmVelocityTrusted = tracking.ocmVelocityTrusted;
            snapshot.oruApplied = tracking.oruApplied;
            snapshot.oruSteps = tracking.oruSteps;
            snapshot.oruGapMs = tracking.oruGapMs;
            snapshot.oruRejectReason = tracking.oruRejectReason;
            snapshot.associationScore = tracking.associationScore;
            snapshot.targetBoxWidth = tracking.box.width;
            snapshot.targetBoxHeight = tracking.box.height;
            snapshot.detectionConfidence = tracking.detectionConfidence;
            snapshot.selectedClassId = tracking.hasTarget
                ? tracking.selectedAimRegionClassId
                : -1;
            snapshot.rawTargetBox = tracking.rawBox;
            snapshot.filteredTargetBox = tracking.box;
            snapshot.rawAimPoint = tracking.rawAimPoint;
            snapshot.filteredAimPoint = tracking.aimPoint;
            snapshot.detectorRawCandidateCount = detection.rawCandidateCount;
            snapshot.preferredClassMaxRawConfidence =
                detection.preferredClassMaxRawConfidence;
            snapshot.preferredClassAboveThresholdCount =
                detection.preferredClassAboveThresholdCount;
            snapshot.detectorPreNmsCandidateCount =
                detection.preNmsCandidateCount;
            snapshot.detectorPostNmsCandidateCount =
                detection.postNmsCandidateCount;
            snapshot.initialLockRadiusRejected =
                tracking.initialLockRadiusRejected;
            snapshot.successorGateRejected = tracking.successorGateRejected;
            snapshot.innovationX = observation.innovation.x;
            snapshot.innovationY = observation.innovation.y;
            snapshot.positionNis = observation.positionNis;
            snapshot.nisX = observation.nisX;
            snapshot.nisY = observation.nisY;
            snapshot.velocityConfidence = observation.velocityConfidence;
            snapshot.velocityConfidenceX = observation.velocityConfidenceX;
            snapshot.velocityConfidenceY = observation.velocityConfidenceY;
            snapshot.maneuverX = observation.maneuverX;
            snapshot.maneuverY = observation.maneuverY;
            snapshot.directionChangeX = observation.directionChangeX;
            snapshot.directionChangeY = observation.directionChangeY;
            snapshot.observerMeasurementAccepted =
                observation.initialized && observation.measurementAccepted;
            snapshot.observerMeasurementStatus = observation.status;
            snapshot.captureSequence = packet.captureSequence;
            snapshot.globalMotionReferenceSequence =
                globalMotion.referenceSequence;
            snapshot.globalMotionValid = globalMotion.valid;
            snapshot.globalMotionMode = globalMotion.mode;
            snapshot.globalMotionX = globalMotion.motionAtReference.x;
            snapshot.globalMotionY = globalMotion.motionAtReference.y;
            snapshot.globalMotionRotationDegrees = globalMotion.rotationDegrees;
            snapshot.globalMotionScale = globalMotion.scale;
            snapshot.globalMotionInliers = globalMotion.inlierCount;
            snapshot.globalMotionInlierRatio = globalMotion.inlierRatio;
            snapshot.globalMotionCoveredCells = globalMotion.coveredGridCells;
            snapshot.globalMotionCoverageRatio = globalMotion.coverageRatio;
            snapshot.globalMotionResidualPx = globalMotion.medianResidualPx;
            snapshot.globalMotionP90ResidualPx = globalMotion.p90ResidualPx;
            snapshot.globalMotionVarianceX = globalMotion.motionVarianceX;
            snapshot.globalMotionVarianceY = globalMotion.motionVarianceY;
            snapshot.globalMotionMs = globalMotion.elapsedMs;
            snapshot.frameDtMs = dtSeconds * 1000.0;
            snapshot.trackObservations = tracking.trackObservations;
            snapshot.missedSeconds = tracking.missedSeconds;
            snapshot.targetName = currentTarget;
            applyAimRegionPolicyTelemetry(
                snapshot, aimRegionPolicy, *frameConfig);
            if (packet.captureInfo.captureWidth <= 0 ||
                packet.captureInfo.captureHeight <= 0) {
                throw std::runtime_error(
                    "aim mapping requires valid desktop client dimensions");
            }
            snapshot.sourceWidth = static_cast<float>(
                packet.captureInfo.captureWidth);
            snapshot.sourceHeight = static_cast<float>(
                packet.captureInfo.captureHeight);
            snapshot.sequenceId = ++sequenceId;
            snapshot.resetToken = activeGeneration;
            snapshot.configRevision = frameConfig->revision();
            snapshot.timestamp = packet.presentationTime;
            snapshot.inferenceStartTime = inferStart;
            snapshot.inferenceCompletedTime = inferEnd;
            snapshot.trackingCompletedTime = trackEnd;
            if (observation.initialized) {
                snapshot.predictedPixelDx = observation.predictedError.x;
                snapshot.predictedPixelDy = observation.predictedError.y;
            } else if (tracking.trackId != 0) {
                snapshot.predictedPixelDx =
                    tracking.predictedAimPoint.x - modelCenter.x;
                snapshot.predictedPixelDy =
                    tracking.predictedAimPoint.y - modelCenter.y;
            }

            if (tracking.hasTarget) {
                const cv::Point2f estimatedModelDelta{
                    tracking.aimPoint.x - modelCenter.x,
                    tracking.aimPoint.y - modelCenter.y
                };
                const cv::Point2f rawModelDelta{
                    tracking.rawAimPoint.x - modelCenter.x,
                    tracking.rawAimPoint.y - modelCenter.y
                };
                snapshot.pixelDx = observation.initialized
                    ? observation.estimatedError.x
                    : estimatedModelDelta.x;
                snapshot.pixelDy = observation.initialized
                    ? observation.estimatedError.y
                    : estimatedModelDelta.y;
                snapshot.rawPixelDx = rawModelDelta.x;
                snapshot.rawPixelDy = rawModelDelta.y;
                snapshot.pixelVx = observation.localTargetVelocityPxS.x;
                snapshot.pixelVy = observation.localTargetVelocityPxS.y;
                snapshot.mixedPixelVx = observation.mixedVelocityPxS.x;
                snapshot.mixedPixelVy = observation.mixedVelocityPxS.y;
                snapshot.targetSpeedPxS = std::hypot(snapshot.pixelVx, snapshot.pixelVy);
                snapshot.measurementResidualPx = std::hypot(
                    observation.innovation.x, observation.innovation.y);
            }

            snapshot.publishTime = std::chrono::steady_clock::now();
            runtimeState.setAimRegionStatus(makeAimRegionStatus(snapshot));
            aimState.publish(snapshot);
            const DebugPreviewSettings previewSettings =
                runtimeState.getDebugPreviewSettings();
            if (previewSettings.enabled) {
                previewFramesWereNeeded = true;
                const TrackingTraceSessionInfo traceSession =
                    runtimeState.getTrackingTraceSessionInfo();
                std::optional<DebugPreviewSnapshot> preview = makeDebugPreviewSnapshot(
                    true, packet.frame, detection, snapshot, settings.targets,
                    modelCenter, tracker.initialAcquisitionRadiusPx(),
                    runtimeState.getCaptureFps(), inferFps1s,
                    runtimeState.getControlHz(), false,
                    traceSession.recording, traceSession.sessionId,
                    &previewCloneCount);
                if (preview.has_value()) {
                    (void)previewSlot.publish(std::move(*preview));
                }
                runtimeState.setPreviewCounters(
                    previewSlot.publishCount(), previewSlot.overwriteCount(),
                    previewCloneCount.load(std::memory_order_relaxed));
            } else if (previewFramesWereNeeded) {
                previewSlot.clear();
                previewFramesWereNeeded = false;
            }
            const auto publishEnd = std::chrono::steady_clock::now();
            const Detector::PerformanceMetrics metrics = detector.getPerformanceMetrics();
            runtimeState.updatePerformanceTelemetry(
                inferFps1s,
                packet.captureMs,
                metrics.preprocessMs,
                metrics.ortRunMs,
                metrics.postprocessMs,
                metrics.h2dMs,
                metrics.cudaComputeMs,
                metrics.d2hMs,
                elapsedMs(trackStart, trackEnd),
                elapsedMs(pipelineStart, publishEnd),
                elapsedMs(packet.presentationTime, publishEnd),
                elapsedMs(pipelineStart, publishEnd),
                metrics.ioBindingEnabled,
                metrics.cudaGraphEnabled,
                metrics.cudaGraphFallbackReason,
                metrics.requestedGpuMode,
                metrics.activeGpuMode,
                metrics.gpuModeSelfTestPassed,
                metrics.gpuModeFallbackReason);
        }
    } catch (const std::exception &ex) {
        frameSlot.close();
        runtimeState.reportRuntimeFailure(aime::runtime::exceptionEvent(ex,
            aime::runtime::ErrorModule::Detection, aime::runtime::ErrorStage::Detect, "CORE_DETECTION_FAILED"));
    }
}

void controlWorker(std::stop_token stopToken,
                   RuntimeState &runtimeState,
                   Detector &detector,
                   const GameSettings &settings,
                   const AimMappingMode aimMappingMode,
                   LatestFrameSlot &frameSlot,
                   LatestAimState &aimState) {
    try {
        PendingCommandPredictor pendingCommandPredictor;
        ContinuousAimController controller;
        FireGainScheduler fireGainScheduler;
        RateTracker controlRate;
        const MouseController &mouseController = MouseController::getInstance();
        const auto tickPeriod = std::chrono::microseconds(1000000 / CONTROL_HZ);
        auto nextTick = std::chrono::steady_clock::now() + tickPeriod;
        auto previousTick = std::chrono::steady_clock::now();
        std::uint64_t activeGeneration = runtimeState.getResetToken();
        std::uint64_t activeConfigRevision =
            runtimeState.trackingConfig().snapshot()->revision();
        bool preserveSuccessfulCommands = false;
        std::uint64_t cachedSequence = 0;
        std::uint64_t activeOutputPermissionRevision = 0;
        std::uint64_t consumedAimAnchorRevision = 0;
        int cachedTrackId = 0;
        AssistDecision cachedDecision;
        cv::Point2f cachedEffectivePixelDelta{};
        double cachedTargetErrorPx = 0.0;
        float cachedPredictionLeadMs = 0.0f;
        float cachedVelocityConfidence = 0.0f;
        float cachedObservedTargetSpeedPxS = 0.0f;
        bool cachedObserverMeasurementAccepted = false;
        GlobalMotionCompensatedObserver::ObservationResult cachedObservation;
        ContinuousAimController::BeginResult cachedControllerBegin;
        bool cachedNearTarget = false;
        bool cachedSignFlip = false;
        double previousMouseSpeed = 0.0;
        std::optional<float> previousPixelSignX;
        std::optional<float> previousPixelSignY;
        std::optional<TrackingTraceRecord> pendingTrace;
        std::uint64_t traceSessionId = 0;
        bool traceEpisodeActive = false;
        int traceEpisodeTrackId = 0;
        std::string traceEpisodeTarget;
        float lastControlRateX = 0.0f;
        float lastControlRateY = 0.0f;
        cv::Point2f cachedPendingCommandEffect{};
        bool previousFireDown = false;
        std::uint64_t fireBurstId = 0;

        const auto finalizePendingTrace = [&](const std::string &endReason = {}) {
            if (!pendingTrace.has_value()) return;
            if (!endReason.empty()) {
                pendingTrace->endReason = endReason;
            }
            runtimeState.pushTrackingTrace(std::move(*pendingTrace));
            pendingTrace.reset();
        };

        const auto endTraceEpisode = [&](const std::string &reason) {
            finalizePendingTrace(reason);
            traceEpisodeActive = false;
            traceEpisodeTrackId = 0;
            traceEpisodeTarget.clear();
        };

        const auto resetPendingCommands = [&] {
            if (!preserveSuccessfulCommands) pendingCommandPredictor.reset();
        };
        const auto resetControlState = [&](const std::string &traceEndReason) {
            endTraceEpisode(traceEndReason);
            if (traceEndReason != "config_reset") preserveSuccessfulCommands = false;
            resetPendingCommands();
            controller.reset();
            fireGainScheduler.reset();
            cachedSequence = 0;
            consumedAimAnchorRevision = 0;
            cachedTrackId = 0;
            cachedDecision = {};
            cachedEffectivePixelDelta = {};
            cachedTargetErrorPx = 0.0;
            cachedPredictionLeadMs = 0.0f;
            cachedVelocityConfidence = 0.0f;
            cachedObservedTargetSpeedPxS = 0.0f;
            cachedObserverMeasurementAccepted = false;
            cachedObservation = {};
            cachedControllerBegin = {};
            cachedPendingCommandEffect = {};
            cachedNearTarget = false;
            cachedSignFlip = false;
            previousMouseSpeed = 0.0;
            previousPixelSignX.reset();
            previousPixelSignY.reset();
            lastControlRateX = 0.0f;
            lastControlRateY = 0.0f;
        };

        while (!stopToken.stop_requested() && !runtimeState.isShutdownRequested()) {
            const auto now = std::chrono::steady_clock::now();
            const aimer::TrackingConfigSnapshotPtr tickConfig =
                runtimeState.trackingConfig().snapshot();
            const auto outputPermission = runtimeState.outputPermissionSnapshot();
            if (activeOutputPermissionRevision != 0 &&
                (activeOutputPermissionRevision != outputPermission.revision ||
                 !outputPermission.permitsTracking())) preserveSuccessfulCommands = true;
            if (synchronizeTrackingOutputDemand(
                    outputPermission, activeOutputPermissionRevision, controller)) {
                cachedSequence = 0;
                cachedDecision = {};
                cachedControllerBegin = {};
                lastControlRateX = lastControlRateY = 0.0f;
                previousPixelSignX.reset();
                previousPixelSignY.reset();
            }
            if (!outputPermission.permitsTracking()) cachedDecision = {};
            aimer::TrackingConfigScope tickConfigScope(tickConfig);
            if (tickConfig->revision() != activeConfigRevision) {
                preserveSuccessfulCommands = true;
                if (aimer::trackingResetScopeIncludes(
                        tickConfig->pendingResetScopes(),
                        aimer::TrackingResetScope::Controller)) {
                    resetControlState("config_reset");
                }
                activeConfigRevision = tickConfig->revision();
            }
            const bool fireDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
            const bool firePressedEdge = fireDown && !previousFireDown;
            if (firePressedEdge) ++fireBurstId;
            previousFireDown = fireDown;
            const double dtSeconds = std::clamp(
                std::chrono::duration<double>(now - previousTick).count(), 0.001, 0.05);
            previousTick = now;

            if (runtimeState.isTrackingTraceStopRequested()) {
                endTraceEpisode("stop");
                runtimeState.completeTrackingTraceStop();
                traceSessionId = 0;
            }
            if (runtimeState.isTrackingTraceRecording()) {
                const std::uint64_t currentTraceSession =
                    runtimeState.getTrackingTraceSessionId();
                if (currentTraceSession != traceSessionId) {
                    pendingTrace.reset();
                    traceEpisodeActive = false;
                    traceEpisodeTrackId = 0;
                    traceEpisodeTarget.clear();
                    traceSessionId = currentTraceSession;
                }
            } else if (traceSessionId != 0) {
                pendingTrace.reset();
                traceEpisodeActive = false;
                traceEpisodeTrackId = 0;
                traceEpisodeTarget.clear();
                traceSessionId = 0;
            }

            if (runtimeState.isPaused()) {
                resetControlState("pause");
                activeGeneration = runtimeState.getResetToken();
                runtimeState.setControlHz(0.0);
                std::this_thread::sleep_until(nextTick);
                nextTick += tickPeriod;
                continue;
            }

            const std::uint64_t currentGeneration = runtimeState.getResetToken();
            if (currentGeneration != activeGeneration) {
                const std::string generationReason =
                    !traceEpisodeTarget.empty() &&
                    runtimeState.getTarget() != traceEpisodeTarget
                        ? "target_changed"
                        : "generation_reset";
                resetControlState(generationReason);
                activeGeneration = currentGeneration;
            }

            const AimSnapshot snapshot = aimState.snapshot();
            const bool snapshotFrameSafe = outputPermission.acceptsFrame(snapshot.captureSequence, snapshot.timestamp);
            bool snapshotCurrent = isAimSnapshotGenerationCurrent(
                snapshot, currentGeneration) &&
                snapshot.configRevision == tickConfig->revision();
            double targetAgeMs = 0.0;
            bool countStaleDrop = false;
            bool countUnstableSuppressed = false;
            bool countAssistSuppressed = false;
            bool countSignFlip = false;
            bool countOvershoot = false;
            std::optional<AcquisitionTraceRecord> acquisitionForCurrentTick;
            ContinuousAimController::Tuning tickTuning;
            FireGainScheduler::Output tickFireGain;
            bool tickTuningResolved = false;
            const auto resolveTickTuning = [&]() {
                if (tickTuningResolved) return tickTuning;
                tickTuningResolved = true;
                tickTuning.xEnabled = tickConfig->boolean("control.x_enabled");
                tickTuning.yEnabled = tickConfig->boolean("control.y_enabled");
                tickTuning.xTrackingRatio =
                    static_cast<float>(tickConfig->floating("control.x_tracking_ratio"));
                tickTuning.yTrackingRatio =
                    static_cast<float>(tickConfig->floating("control.y_tracking_ratio"));
                const ControllerGainDecision gainDecision =
                    resolveControllerGainDecision(
                        snapshotCurrent,
                        cachedDecision.allowMouse,
                        snapshot.hasTarget,
                        snapshot.associationVisible,
                        snapshot.selectionVisible,
                        snapshot.measurementQuality,
                        snapshot.identityAmbiguous,
                        snapshot.observerMeasurementAccepted,
                        cachedTargetErrorPx,
                        snapshot.trackAgeMs,
                        snapshot.globalMotionValid,
                        snapshot.globalMotionResidualPx);
                tickTuning.gmcVelocityWeight =
                    gainDecision.gmcVelocityWeight;
                tickTuning.reacquireGainEnabled =
                    gainDecision.reacquireGainEnabled;
                tickFireGain = fireGainScheduler.update(
                    now,
                    fireDown,
                    gainDecision.fireGainEligible);
                tickTuning.fireGainBlend = tickFireGain.blend;
                return tickTuning;
            };

            if (!snapshotCurrent) {
                if (snapshot.configRevision != tickConfig->revision()) {
                    if (aimer::trackingResetScopeIncludes(
                            tickConfig->pendingResetScopes(),
                            aimer::TrackingResetScope::Controller)) {
                        resetControlState("config_reset");
                    }
                } else {
                    resetControlState("generation_reset");
                }
            } else if (snapshot.sequenceId != cachedSequence) {
                const bool aimAnchorChanged = snapshot.hasTarget &&
                    consumeAimAnchorRevision(
                        snapshot.aimAnchorRevision,
                        consumedAimAnchorRevision);
                bool recordCurrentTrace = false;
                bool closeTraceEpisodeAfterStep = false;
                std::string currentTraceEvent;
                std::string currentTraceEndReason;
                if (runtimeState.isTrackingTraceRecording()) {
                    if (traceEpisodeActive) {
                        if (snapshot.hasTarget && snapshot.trackId > 0) {
                            if (snapshot.trackId != traceEpisodeTrackId) {
                                finalizePendingTrace("track_switch");
                                traceEpisodeTrackId = snapshot.trackId;
                                traceEpisodeTarget = snapshot.targetName;
                                currentTraceEvent = "acquired";
                            } else {
                                finalizePendingTrace();
                                currentTraceEvent = "sample";
                            }
                            recordCurrentTrace = true;
                        } else if (
                            snapshot.trackId == traceEpisodeTrackId &&
                            snapshot.lockState == LockState::Lost) {
                            finalizePendingTrace();
                            currentTraceEvent = "lost";
                            currentTraceEndReason = "lost";
                            recordCurrentTrace = true;
                            closeTraceEpisodeAfterStep = true;
                        } else {
                            endTraceEpisode(
                                snapshot.lockState == LockState::Lost
                                    ? "lost"
                                    : "searching");
                        }
                    } else {
                        finalizePendingTrace();
                        if (snapshot.hasTarget && snapshot.trackId > 0) {
                            traceEpisodeActive = true;
                            traceEpisodeTrackId = snapshot.trackId;
                            traceEpisodeTarget = snapshot.targetName;
                            currentTraceEvent = "acquired";
                            recordCurrentTrace = true;
                        }
                    }
                } else {
                    pendingTrace.reset();
                }
                cachedSequence = snapshot.sequenceId;
                cachedDecision = {};
                cachedEffectivePixelDelta = {};
                cachedTargetErrorPx = 0.0;
                cachedPredictionLeadMs = 0.0f;
                cachedVelocityConfidence = 0.0f;
                cachedObservedTargetSpeedPxS = 0.0f;
                cachedObserverMeasurementAccepted = false;
                cachedObservation = {};
                cachedControllerBegin = {};
                cachedPendingCommandEffect = {};
                cachedNearTarget = false;
                cachedSignFlip = false;

                if (!snapshot.hasTarget) {
                    resetPendingCommands();
                    controller.cancel();
                    cachedTrackId = 0;
                    previousPixelSignX.reset();
                    previousPixelSignY.reset();
                } else {
                    const bool trackChanged = shouldResetControlForTrack(
                        cachedTrackId, snapshot.trackId);
                    if (trackChanged || aimAnchorChanged) {
                        resetPendingCommands();
                        controller.reset();
                        previousPixelSignX.reset();
                        previousPixelSignY.reset();
                        previousMouseSpeed = 0.0;
                        lastControlRateX = 0.0f;
                        lastControlRateY = 0.0f;
                    }
                    cachedTrackId = snapshot.trackId;
                    targetAgeMs = std::chrono::duration<double, std::milli>(
                        now - snapshot.timestamp).count();
                    PendingCommandPredictor::PredictionResult prediction;
                    if (snapshot.observedThisFrame && snapshot.missedFrames == 0) {
                        cachedObservation.initialized = true;
                        cachedObservation.measurementAccepted =
                            snapshot.observerMeasurementAccepted;
                        cachedObservation.status =
                            snapshot.observerMeasurementStatus;
                        cachedObservation.maneuverX = snapshot.maneuverX;
                        cachedObservation.maneuverY = snapshot.maneuverY;
                        cachedObservation.directionChangeX =
                            snapshot.directionChangeX;
                        cachedObservation.directionChangeY =
                            snapshot.directionChangeY;
                        cachedObservation.maneuvering =
                            snapshot.maneuverX || snapshot.maneuverY;
                        cachedObservation.estimatedError =
                            {snapshot.pixelDx, snapshot.pixelDy};
                        cachedObservation.predictedError =
                            {snapshot.predictedPixelDx, snapshot.predictedPixelDy};
                        cachedObservation.innovation =
                            {snapshot.innovationX, snapshot.innovationY};
                        cachedObservation.localTargetVelocityPxS =
                            {snapshot.pixelVx, snapshot.pixelVy};
                        cachedObservation.mixedVelocityPxS =
                            {snapshot.mixedPixelVx, snapshot.mixedPixelVy};
                        cachedObservation.positionNis = snapshot.positionNis;
                        cachedObservation.nisX = snapshot.nisX;
                        cachedObservation.nisY = snapshot.nisY;
                        cachedObservation.velocityConfidence =
                            snapshot.velocityConfidence;
                        cachedObservation.velocityConfidenceX =
                            snapshot.velocityConfidenceX;
                        cachedObservation.velocityConfidenceY =
                            snapshot.velocityConfidenceY;
                        if (aimAnchorChanged) {
                            cachedObservation.predictedError =
                                cachedObservation.estimatedError;
                            cachedObservation.innovation = {};
                            cachedObservation.localTargetVelocityPxS = {};
                            cachedObservation.mixedVelocityPxS = {};
                            cachedObservation.velocityConfidence = 0.0f;
                            cachedObservation.velocityConfidenceX = 0.0f;
                            cachedObservation.velocityConfidenceY = 0.0f;
                            cachedObservation.maneuvering = false;
                            cachedObservation.maneuverX = false;
                            cachedObservation.maneuverY = false;
                            cachedObservation.directionChangeX = false;
                            cachedObservation.directionChangeY = false;
                        }
                        cachedObserverMeasurementAccepted =
                            snapshot.observerMeasurementAccepted;
                        cachedVelocityConfidence =
                            cachedObservation.velocityConfidence;
                        cachedObservedTargetSpeedPxS = std::hypot(
                            cachedObservation.localTargetVelocityPxS.x,
                            cachedObservation.localTargetVelocityPxS.y);
                        prediction = pendingCommandPredictor.predict(
                            cachedObservation.estimatedError,
                            cachedObservation.localTargetVelocityPxS,
                            cachedObservation.velocityConfidenceX,
                            cachedObservation.velocityConfidenceY,
                            computePredictionHorizonMs(targetAgeMs),
                            snapshot.timestamp,
                            settings,
                            runtimeState.getGameSensitivity(),
                            snapshot.sourceWidth,
                            snapshot.sourceHeight,
                            aimMappingMode);
                        cachedEffectivePixelDelta = prediction.error;
                        cachedPendingCommandEffect =
                            prediction.pendingCommandEffectPx;
                        cachedPredictionLeadMs = prediction.leadMs;
                    } else {
                        cachedEffectivePixelDelta = {
                            snapshot.pixelDx, snapshot.pixelDy};
                    }
                    cachedTargetErrorPx = std::hypot(
                        cachedEffectivePixelDelta.x,
                        cachedEffectivePixelDelta.y);
                    cachedNearTarget = cachedTargetErrorPx <= 20.0;

                    const auto signOf = [](const float value) -> std::optional<float> {
                        if (std::abs(value) < 1.0f) return std::nullopt;
                        return value < 0.0f ? -1.0f : 1.0f;
                    };
                    const auto currentX = signOf(cachedEffectivePixelDelta.x);
                    const auto currentY = signOf(cachedEffectivePixelDelta.y);
                    if (cachedNearTarget) {
                        cachedSignFlip =
                            (previousPixelSignX && currentX &&
                             *previousPixelSignX != *currentX) ||
                            (previousPixelSignY && currentY &&
                             *previousPixelSignY != *currentY);
                    }
                    countSignFlip = cachedSignFlip;
                    countOvershoot =
                        cachedSignFlip && cachedTargetErrorPx <= 12.0;
                    if (currentX) previousPixelSignX = currentX;
                    if (currentY) previousPixelSignY = currentY;

                    cachedDecision = decideAssist(
                        targetAgeMs,
                        cachedTargetErrorPx,
                        snapshot.hasTarget,
                        snapshot.observedThisFrame,
                        snapshot.missedFrames,
                        cachedObservedTargetSpeedPxS,
                        cachedObserverMeasurementAccepted,
                        cachedSignFlip,
                        runtimeState.getBackend());

                    countStaleDrop = cachedDecision.staleDrop;
                    countUnstableSuppressed = cachedDecision.unstableSuppressed;
                    countAssistSuppressed = !cachedDecision.allowMouse;
                    if (cachedDecision.allowMouse && outputPermission.permitsTracking() && snapshotFrameSafe) {
                        const cv::Point2f command =
                            mapPixelsToCalibratedMouseCounts(
                             cachedEffectivePixelDelta,
                             settings,
                            runtimeState.getGameSensitivity(),
                            snapshot.sourceWidth,
                             snapshot.sourceHeight,
                             aimMappingMode);
                        const cv::Point2f velocityRate =
                            mapPixelVelocityToCalibratedMouseRate(
                                 cachedEffectivePixelDelta,
                                 prediction.trustedVelocityPxS,
                                 settings,
                                runtimeState.getGameSensitivity(),
                                snapshot.sourceWidth,
                                 snapshot.sourceHeight,
                                 aimMappingMode);
                        cachedControllerBegin = controller.begin(
                            snapshot.sequenceId,
                            command,
                            velocityRate,
                            static_cast<float>(cachedTargetErrorPx),
                            runtimeState.getTrackingStrength(),
                            cachedVelocityConfidence,
                            cachedObservation.directionChangeX,
                            cachedObservation.directionChangeY,
                            cachedObserverMeasurementAccepted,
                            resolveTickTuning());
                    } else {
                        if (cachedDecision.state == AssistState::Stale ||
                            snapshot.lockState == LockState::Lost) {
                            resetPendingCommands();
                        }
                        controller.cancel();
                        previousPixelSignX.reset();
                        previousPixelSignY.reset();
                    }
                }

                if (recordCurrentTrace) {
                    TrackingTraceRecord trace;
                    trace.sequenceId = snapshot.sequenceId;
                    trace.generation = snapshot.resetToken;
                    trace.eventType = currentTraceEvent;
                    trace.endReason = currentTraceEndReason;
                    trace.targetName = snapshot.targetName;
                    copyAimRegionTelemetry(trace, snapshot);
                    trace.hasTarget = snapshot.hasTarget;
                    trace.lockState = snapshot.lockState;
                    trace.trackId = snapshot.trackId;
                    trace.trackObservations = snapshot.trackObservations;
                    trace.candidateCount = snapshot.candidateCount;
                    trace.highCandidateCount = snapshot.highCandidateCount;
                    trace.lowCandidateCount = snapshot.lowCandidateCount;
                    trace.shadowLowCandidateCount =
                        snapshot.shadowLowCandidateCount;
                    trace.candidateOverflowCount =
                        snapshot.candidateOverflowCount;
                    trace.observedThisFrame = snapshot.observedThisFrame;
                    trace.crowdMode = snapshot.crowdMode;
                    trace.selectedTrackletId = snapshot.selectedTrackletId;
                    trace.previousTrackletId = snapshot.previousTrackletId;
                    trace.selectionState = snapshot.selectionState;
                    trace.selectionReason = snapshot.selectionReason;
                    trace.selectedTargetVisible = snapshot.selectedTargetVisible;
                    trace.identityAmbiguous = snapshot.identityAmbiguous;
                    trace.occlusionDetected = snapshot.occlusionDetected;
                    trace.occluderTrackletId = snapshot.occluderTrackletId;
                    trace.successorAnchorX = snapshot.successorAnchor.x;
                    trace.successorAnchorY = snapshot.successorAnchor.y;
                    trace.successorDistancePx = snapshot.successorDistancePx;
                    trace.visibleTrackletCount = snapshot.visibleTrackletCount;
                    trace.retainedTrackletCount = snapshot.retainedTrackletCount;
                    trace.candidateDiagnostics = snapshot.candidateDiagnostics;
                    trace.associationVisible = snapshot.associationVisible;
                    trace.selectionVisible = snapshot.selectionVisible;
                    trace.measurementQuality = snapshot.measurementQuality;
                    trace.associationStage = snapshot.associationStage;
                    trace.lowConfidenceMatch = snapshot.lowConfidenceMatch;
                    trace.associationCost = snapshot.associationCost;
                    trace.associationSecondBestMargin =
                        snapshot.associationSecondBestMargin;
                    trace.lowMatchRejectReason = snapshot.lowMatchRejectReason;
                    trace.lastHighAgeMs = snapshot.lastHighAgeMs;
                    trace.trackAgeMs = snapshot.trackAgeMs;
                    trace.trackConfirmed = snapshot.trackConfirmed;
                    trace.trackMissedFrames = snapshot.trackMissedFrames;
                    trace.ocmHorizonMs = snapshot.ocmHorizonMs;
                    trace.ocmActualDtMs = snapshot.ocmActualDtMs;
                    trace.ocmVelocityX = snapshot.ocmVelocityPxS.x;
                    trace.ocmVelocityY = snapshot.ocmVelocityPxS.y;
                    trace.ocmPredictionDtMs = snapshot.ocmPredictionDtMs;
                    trace.ocmVelocityTrusted = snapshot.ocmVelocityTrusted;
                    trace.oruApplied = snapshot.oruApplied;
                    trace.oruSteps = snapshot.oruSteps;
                    trace.oruGapMs = snapshot.oruGapMs;
                    trace.oruRejectReason = snapshot.oruRejectReason;
                    trace.signFlip = cachedSignFlip;
                    trace.coasting = false;
                    trace.frameDtMs = snapshot.frameDtMs;
                    trace.presentationTimeMs =
                        std::chrono::duration<double, std::milli>(
                            snapshot.timestamp.time_since_epoch()).count();
                    trace.targetAgeMs = targetAgeMs;
                    trace.missedSeconds = snapshot.missedSeconds;
                    trace.rawErrorX = snapshot.rawPixelDx;
                    trace.rawErrorY = snapshot.rawPixelDy;
                    trace.estimatedErrorX = cachedObservation.initialized
                        ? cachedObservation.estimatedError.x
                        : snapshot.pixelDx;
                    trace.estimatedErrorY = cachedObservation.initialized
                        ? cachedObservation.estimatedError.y
                        : snapshot.pixelDy;
                    trace.predictedErrorX = cachedObservation.initialized
                        ? cachedObservation.predictedError.x
                        : snapshot.predictedPixelDx;
                    trace.predictedErrorY = cachedObservation.initialized
                        ? cachedObservation.predictedError.y
                        : snapshot.predictedPixelDy;
                    trace.effectiveErrorX = cachedEffectivePixelDelta.x;
                    trace.effectiveErrorY = cachedEffectivePixelDelta.y;
                    trace.targetVelocityX =
                        cachedObservation.localTargetVelocityPxS.x;
                    trace.targetVelocityY =
                        cachedObservation.localTargetVelocityPxS.y;
                    trace.mixedVelocityX =
                        cachedObservation.mixedVelocityPxS.x;
                    trace.mixedVelocityY =
                        cachedObservation.mixedVelocityPxS.y;
                    trace.localTargetVelocityX =
                        cachedObservation.localTargetVelocityPxS.x;
                    trace.localTargetVelocityY =
                        cachedObservation.localTargetVelocityPxS.y;
                    trace.captureSequence = snapshot.captureSequence;
                    trace.globalMotionReferenceSequence =
                        snapshot.globalMotionReferenceSequence;
                    trace.globalMotionValid = snapshot.globalMotionValid;
                    trace.globalMotionMode = toString(snapshot.globalMotionMode);
                    trace.globalMotionX = snapshot.globalMotionX;
                    trace.globalMotionY = snapshot.globalMotionY;
                    trace.globalMotionRotationDegrees =
                        snapshot.globalMotionRotationDegrees;
                    trace.globalMotionScale = snapshot.globalMotionScale;
                    trace.globalMotionInliers = snapshot.globalMotionInliers;
                    trace.globalMotionInlierRatio =
                        snapshot.globalMotionInlierRatio;
                    trace.globalMotionCoveredCells =
                        snapshot.globalMotionCoveredCells;
                    trace.globalMotionCoverageRatio =
                        snapshot.globalMotionCoverageRatio;
                    trace.globalMotionResidualPx =
                        snapshot.globalMotionResidualPx;
                    trace.globalMotionP90ResidualPx =
                        snapshot.globalMotionP90ResidualPx;
                    trace.globalMotionVarianceX =
                        snapshot.globalMotionVarianceX;
                    trace.globalMotionVarianceY =
                        snapshot.globalMotionVarianceY;
                    trace.globalMotionMs = snapshot.globalMotionMs;
                    trace.pendingCommandEffectX =
                        cachedPendingCommandEffect.x;
                    trace.pendingCommandEffectY =
                        cachedPendingCommandEffect.y;
                    trace.fireDown = fireDown;
                    trace.firePressedEdge = firePressedEdge;
                    trace.burstId = fireBurstId;
                    trace.boxWidth = snapshot.targetBoxWidth;
                    trace.boxHeight = snapshot.targetBoxHeight;
                    trace.detectionConfidence =
                        snapshot.detectionConfidence;
                    trace.selectedClassId = snapshot.selectedClassId;
                    trace.rawBoxCenterX = snapshot.rawTargetBox.x +
                        snapshot.rawTargetBox.width * 0.5f;
                    trace.rawBoxCenterY = snapshot.rawTargetBox.y +
                        snapshot.rawTargetBox.height * 0.5f;
                    trace.rawBoxWidth = snapshot.rawTargetBox.width;
                    trace.rawBoxHeight = snapshot.rawTargetBox.height;
                    trace.filteredBoxCenterX = snapshot.filteredTargetBox.x +
                        snapshot.filteredTargetBox.width * 0.5f;
                    trace.filteredBoxCenterY = snapshot.filteredTargetBox.y +
                        snapshot.filteredTargetBox.height * 0.5f;
                    trace.filteredBoxWidth = snapshot.filteredTargetBox.width;
                    trace.filteredBoxHeight = snapshot.filteredTargetBox.height;
                    trace.rawAimPointX = snapshot.rawAimPoint.x;
                    trace.rawAimPointY = snapshot.rawAimPoint.y;
                    trace.filteredAimPointX = snapshot.filteredAimPoint.x;
                    trace.filteredAimPointY = snapshot.filteredAimPoint.y;
                    trace.finalAimPointX =
                        aimer::model_contract::inputWidth * 0.5f +
                        cachedEffectivePixelDelta.x;
                    trace.finalAimPointY =
                        aimer::model_contract::inputHeight * 0.5f +
                        cachedEffectivePixelDelta.y;
                    trace.innovationX = cachedObservation.innovation.x;
                    trace.innovationY = cachedObservation.innovation.y;
                    trace.positionNis = cachedObservation.positionNis;
                    trace.nisX = cachedObservation.nisX;
                    trace.nisY = cachedObservation.nisY;
                    trace.maneuverX = cachedObservation.maneuverX;
                    trace.maneuverY = cachedObservation.maneuverY;
                    trace.directionChangeX = cachedControllerBegin.x.event;
                    trace.directionChangeY = cachedControllerBegin.y.event;
                    trace.directionBrakeTriggeredX =
                        cachedControllerBegin.x.brakeTriggered;
                    trace.directionBrakeTriggeredY =
                        cachedControllerBegin.y.brakeTriggered;
                    trace.directionOldRateX = cachedControllerBegin.x.oldRate;
                    trace.directionOldRateY = cachedControllerBegin.y.oldRate;
                    trace.directionNewDemandX =
                        cachedControllerBegin.x.newDemand;
                    trace.directionNewDemandY =
                        cachedControllerBegin.y.newDemand;
                    trace.directionResponseMsX =
                        cachedControllerBegin.x.responseMs;
                    trace.directionResponseMsY =
                        cachedControllerBegin.y.responseMs;
                    trace.observerMeasurementAccepted =
                        cachedObserverMeasurementAccepted;
                    trace.observerMeasurementStatus =
                        toString(cachedObservation.status);
                    trace.measurementResidualPx = std::hypot(
                        cachedObservation.innovation.x,
                        cachedObservation.innovation.y);
                    trace.associationScore = snapshot.associationScore;
                    trace.bandwidth = controller.bandwidth();
                    trace.dampingRatio = controller.dampingRatio();
                    trace.targetScale = controller.targetScale();
                    trace.velocityConfidence = cachedVelocityConfidence;
                    trace.velocityConfidenceX =
                        cachedObservation.velocityConfidenceX;
                    trace.velocityConfidenceY =
                        cachedObservation.velocityConfidenceY;
                    const auto traceTuning = resolveTickTuning();
                    trace.gmcVelocityWeight = traceTuning.gmcVelocityWeight;
                    trace.reacquireGainEnabled =
                        traceTuning.reacquireGainEnabled;
                    trace.fireGainEnabled = tickFireGain.enabled;
                    const cv::Point2f desiredRate = controller.desiredRate();
                    trace.desiredRateX = desiredRate.x;
                    trace.desiredRateY = desiredRate.y;
                    trace.controlRateStartX = lastControlRateX;
                    trace.controlRateStartY = lastControlRateY;
                    trace.controlRateEndX = lastControlRateX;
                    trace.controlRateEndY = lastControlRateY;
                    trace.gameSensitivity =
                        runtimeState.getGameSensitivity();
                    trace.trackingStrength =
                        runtimeState.getTrackingStrength();
                    trace.confThreshold = detector.getConfidenceThreshold();
                    trace.nmsThreshold = detector.getNmsThreshold();
                    trace.assistState = cachedDecision.state;
                    pendingTrace = std::move(trace);
                    if (closeTraceEpisodeAfterStep) {
                        finalizePendingTrace();
                        traceEpisodeActive = false;
                        traceEpisodeTrackId = 0;
                        traceEpisodeTarget.clear();
                    }
                }

                if (traceSessionId != 0 && snapshot.captureSequence != 0) {
                    const auto timePointMs = [](
                        const std::chrono::steady_clock::time_point value) {
                        if (value == std::chrono::steady_clock::time_point{}) {
                            return 0.0;
                        }
                        return std::chrono::duration<double, std::milli>(
                            value.time_since_epoch()).count();
                    };
                    const bool trackerAccepted =
                        snapshot.hasTarget && snapshot.observedThisFrame;
                    const bool newTrackAcquired = trackerAccepted &&
                        snapshot.selectionReason != TargetSelectionReason::None;
                    const bool controlPlanEligible =
                        snapshot.hasTarget && cachedDecision.allowMouse && outputPermission.permitsTracking() && snapshotFrameSafe;
                    const bool controllerStarted = controlPlanEligible;
                    const auto controlPlanTime = std::chrono::steady_clock::now();
                    const TargetCandidateDiagnostic *traceCandidate = nullptr;
                    for (const auto &candidate : snapshot.candidateDiagnostics) {
                        if (!candidate.candidateValid) continue;
                        if (!traceCandidate) {
                            traceCandidate = &candidate;
                            continue;
                        }
                        const bool candidateRejected =
                            !candidate.rejectionReason.empty() &&
                            candidate.rejectionReason != "none";
                        const bool currentRejected =
                            !traceCandidate->rejectionReason.empty() &&
                            traceCandidate->rejectionReason != "none";
                        if ((candidateRejected && !currentRejected) ||
                            (candidateRejected == currentRejected &&
                             candidate.selected && !traceCandidate->selected) ||
                            (candidateRejected == currentRejected &&
                             candidate.selected == traceCandidate->selected &&
                             candidate.confidence > traceCandidate->confidence)) {
                            traceCandidate = &candidate;
                        }
                    }

                    AcquisitionTraceRecord acquisition;
                    acquisition.sequenceId = snapshot.sequenceId;
                    acquisition.generation = snapshot.resetToken;
                    acquisition.captureSequence = snapshot.captureSequence;
                    acquisition.targetName = snapshot.targetName;
                    acquisition.selectedClassId = snapshot.selectedClassId;
                    copyAimRegionTelemetry(acquisition, snapshot);
                    acquisition.presentationTimeMs =
                        timePointMs(snapshot.timestamp);
                    acquisition.inferenceStartTimeMs =
                        timePointMs(snapshot.inferenceStartTime);
                    acquisition.inferenceCompletedTimeMs =
                        timePointMs(snapshot.inferenceCompletedTime);
                    acquisition.trackingCompletedTimeMs =
                        timePointMs(snapshot.trackingCompletedTime);
                    acquisition.snapshotPublishTimeMs =
                        timePointMs(snapshot.publishTime);
                    acquisition.controlPublishTimeMs = controllerStarted
                        ? timePointMs(controlPlanTime)
                        : -1.0;
                    acquisition.controlPlanEligibleTimeMs = controlPlanEligible
                        ? timePointMs(controlPlanTime)
                        : -1.0;
                    acquisition.controllerStartTimeMs = controllerStarted
                        ? timePointMs(controlPlanTime)
                        : -1.0;
                    acquisition.rawCandidateCount =
                        snapshot.detectorRawCandidateCount;
                    acquisition.preferredClassMaxRawConfidence =
                        snapshot.preferredClassMaxRawConfidence;
                    acquisition.preferredClassAboveThresholdCount =
                        snapshot.preferredClassAboveThresholdCount;
                    acquisition.preNmsCandidateCount =
                        snapshot.detectorPreNmsCandidateCount;
                    acquisition.postNmsCandidateCount =
                        snapshot.detectorPostNmsCandidateCount;
                    acquisition.trackerCandidateCount = snapshot.candidateCount;
                    acquisition.initialLockRadiusRejected =
                        snapshot.initialLockRadiusRejected;
                    acquisition.successorGateRejected =
                        snapshot.successorGateRejected;
                    acquisition.trackerAccepted = trackerAccepted;
                    acquisition.newTrackAcquired = newTrackAcquired;
                    acquisition.trackEstablished = snapshot.hasTarget;
                    acquisition.controlPublished = controlPlanEligible;
                    acquisition.controlPlanEligible = controlPlanEligible;
                    acquisition.controllerStarted = controllerStarted;
                    acquisition.trackId = snapshot.trackId;
                    acquisition.lockState = snapshot.lockState;
                    acquisition.confThreshold = detector.getConfidenceThreshold();
                    acquisition.nmsThreshold = detector.getNmsThreshold();
                    acquisition.rawBoxCenterX = snapshot.rawTargetBox.x +
                        snapshot.rawTargetBox.width * 0.5f;
                    acquisition.rawBoxCenterY = snapshot.rawTargetBox.y +
                        snapshot.rawTargetBox.height * 0.5f;
                    acquisition.rawBoxWidth = snapshot.rawTargetBox.width;
                    acquisition.rawBoxHeight = snapshot.rawTargetBox.height;
                    acquisition.filteredBoxCenterX =
                        snapshot.filteredTargetBox.x +
                        snapshot.filteredTargetBox.width * 0.5f;
                    acquisition.filteredBoxCenterY =
                        snapshot.filteredTargetBox.y +
                        snapshot.filteredTargetBox.height * 0.5f;
                    acquisition.filteredBoxWidth =
                        snapshot.filteredTargetBox.width;
                    acquisition.filteredBoxHeight =
                        snapshot.filteredTargetBox.height;
                    acquisition.rawAimPointX = snapshot.rawAimPoint.x;
                    acquisition.rawAimPointY = snapshot.rawAimPoint.y;
                    acquisition.filteredAimPointX =
                        snapshot.filteredAimPoint.x;
                    acquisition.filteredAimPointY =
                        snapshot.filteredAimPoint.y;
                    acquisition.finalAimPointX =
                        aimer::model_contract::inputWidth * 0.5f +
                        cachedEffectivePixelDelta.x;
                    acquisition.finalAimPointY =
                        aimer::model_contract::inputHeight * 0.5f +
                        cachedEffectivePixelDelta.y;
                    if (traceCandidate) {
                        acquisition.candidateValid = true;
                        acquisition.candidateClassId = traceCandidate->classId;
                        acquisition.candidateConfidence = traceCandidate->confidence;
                        acquisition.candidateBox = traceCandidate->box;
                        acquisition.candidateAimPoint = traceCandidate->aimPoint;
                        acquisition.candidateCenterDistancePx =
                            traceCandidate->centerDistancePx;
                        acquisition.candidateAppliedGatePx =
                            traceCandidate->appliedGatePx;
                        acquisition.candidateRejectionReason =
                            traceCandidate->rejectionReason;
                        acquisition.candidateDetectionRole =
                            traceCandidate->detectionRole;
                        acquisition.candidatePersonTrackletId =
                            traceCandidate->personTrackletId;
                        acquisition.candidatePaired = traceCandidate->paired;
                        acquisition.candidatePairCost = traceCandidate->pairCost;
                        acquisition.candidatePairAmbiguous =
                            traceCandidate->pairAmbiguous;
                        acquisition.candidateActiveRegion =
                            traceCandidate->activeRegionCandidate;
                        if (!snapshot.hasTarget) {
                            acquisition.rawBoxCenterX = traceCandidate->box.x +
                                traceCandidate->box.width * 0.5f;
                            acquisition.rawBoxCenterY = traceCandidate->box.y +
                                traceCandidate->box.height * 0.5f;
                            acquisition.rawBoxWidth = traceCandidate->box.width;
                            acquisition.rawBoxHeight = traceCandidate->box.height;
                            acquisition.filteredBoxCenterX =
                                acquisition.rawBoxCenterX;
                            acquisition.filteredBoxCenterY =
                                acquisition.rawBoxCenterY;
                            acquisition.filteredBoxWidth = traceCandidate->box.width;
                            acquisition.filteredBoxHeight = traceCandidate->box.height;
                            acquisition.rawAimPointX = traceCandidate->aimPoint.x;
                            acquisition.rawAimPointY = traceCandidate->aimPoint.y;
                            acquisition.filteredAimPointX = traceCandidate->aimPoint.x;
                            acquisition.filteredAimPointY = traceCandidate->aimPoint.y;
                        }
                    }

                    if (newTrackAcquired) {
                        acquisition.rejectionReason = "accepted_new_track";
                    } else if (trackerAccepted) {
                        acquisition.rejectionReason = "tracking_observed";
                    } else if (snapshot.hasTarget) {
                        acquisition.rejectionReason = "tracking_prediction";
                    } else if (
                        snapshot.preferredClassMaxRawConfidence < 0.0f ||
                        snapshot.preferredClassAboveThresholdCount == 0) {
                        acquisition.rejectionReason =
                            "no_target_score_above_threshold";
                    } else if (snapshot.detectorPreNmsCandidateCount == 0) {
                        acquisition.rejectionReason =
                            "decode_or_class_assignment_rejected";
                    } else if (snapshot.detectorPostNmsCandidateCount == 0) {
                        acquisition.rejectionReason = "nms_removed";
                    } else if (traceCandidate &&
                               !traceCandidate->rejectionReason.empty() &&
                               traceCandidate->rejectionReason != "none") {
                        acquisition.rejectionReason =
                            traceCandidate->rejectionReason;
                    } else if (snapshot.initialLockRadiusRejected) {
                        acquisition.rejectionReason = "initial_lock_radius";
                    } else if (snapshot.successorGateRejected) {
                        acquisition.rejectionReason = "successor_gate";
                    } else {
                        acquisition.rejectionReason = "tracker_not_accepted";
                    }
                    if (!controlPlanEligible) {
                        if (!outputPermission.permitsTracking()) {
                            acquisition.noOutputReason = outputPermission.blockReason();
                        } else if (!snapshotFrameSafe) {
                            acquisition.noOutputReason = "waiting_safe_frame";
                        } else if (!snapshot.observedThisFrame || snapshot.missedFrames > 0) {
                            acquisition.noOutputReason = "measurement_not_current";
                        } else if (!snapshot.observerMeasurementAccepted) {
                            acquisition.noOutputReason =
                                toString(snapshot.observerMeasurementStatus);
                        } else if (cachedDecision.state == AssistState::Stale) {
                            acquisition.noOutputReason = "stale_frame";
                        } else {
                            acquisition.noOutputReason = "control_not_eligible";
                        }
                    }
                    acquisitionForCurrentTick = std::move(acquisition);
                }
            } else if (snapshot.hasTarget) {
                targetAgeMs = std::chrono::duration<double, std::milli>(
                    now - snapshot.timestamp).count();
                if (cachedDecision.allowMouse) {
                    const AssistDecision currentAgeDecision = decideAssist(
                        targetAgeMs,
                        cachedTargetErrorPx,
                        snapshot.hasTarget,
                        snapshot.observedThisFrame,
                        snapshot.missedFrames,
                        cachedObservedTargetSpeedPxS,
                        cachedObserverMeasurementAccepted,
                        cachedSignFlip,
                        runtimeState.getBackend());
                    if (!currentAgeDecision.allowMouse) {
                        controller.cancel();
                        if (currentAgeDecision.state == AssistState::Stale) {
                            resetPendingCommands();
                            cachedObserverMeasurementAccepted = false;
                        }
                        cachedDecision = currentAgeDecision;
                        if (pendingTrace.has_value()) {
                            pendingTrace->assistState =
                                currentAgeDecision.state;
                        }
                        countStaleDrop = currentAgeDecision.staleDrop;
                        countUnstableSuppressed =
                            currentAgeDecision.unstableSuppressed;
                        countAssistSuppressed = true;
                        previousPixelSignX.reset();
                        previousPixelSignY.reset();
                    }
                }
            } else {
                controller.cancel();
                cachedTrackId = 0;
                previousPixelSignX.reset();
                previousPixelSignY.reset();
            }

            const auto resolvedTuning = resolveTickTuning();
            if (snapshotCurrent && snapshot.hasTarget &&
                cachedDecision.allowMouse && outputPermission.permitsTracking() && snapshotFrameSafe) {
                controller.updateTuning(resolvedTuning);
            }

            const auto stepPermission = runtimeState.outputPermissionSnapshot();
            const bool permissionChanged = synchronizeTrackingOutputDemand(
                stepPermission, activeOutputPermissionRevision, controller);
            if (permissionChanged) preserveSuccessfulCommands = true;
            if (permissionChanged || !stepPermission.permitsTracking()) {
                if (permissionChanged) cachedSequence = 0;
                cachedDecision = {};
                cachedControllerBegin = {};
                lastControlRateX = lastControlRateY = 0.0f;
                previousPixelSignX.reset();
                previousPixelSignY.reset();
            }

            if (runtimeState.getResetToken() != currentGeneration ||
                runtimeState.isPaused()) {
                resetControlState(
                    runtimeState.isPaused() ? "pause" : "generation_reset");
                snapshotCurrent = false;
            }

            const auto movement = snapshotCurrent && !permissionChanged && stepPermission.permitsTracking() && snapshotFrameSafe
                ? controller.step(dtSeconds)
                : ContinuousAimController::StepResult{};
            int emittedMouseX = 0;
            int emittedMouseY = 0;
            std::optional<std::chrono::steady_clock::time_point>
                successfulDispatchTimestamp;
            std::string tickNoOutputReason = permissionChanged
                ? "permission_revision_changed" : std::string(stepPermission.blockReason());
            if (tickNoOutputReason.empty() && !snapshotFrameSafe) tickNoOutputReason = "waiting_safe_frame";
            if (movement.dx != 0 || movement.dy != 0) {
                int dispatchedX = 0;
                int dispatchedY = 0;
                const auto dispatchResult = runtimeState.dispatchTrackingMovement(
                    tickConfig->revision(), currentGeneration, outputPermission.revision, movement.dx, movement.dy,
                    [&](const int dx, const int dy) {
                        const auto dispatchBegin = std::chrono::steady_clock::now();
                        const bool driverMoved = mouseController.MoveRelative(dx, dy);
                        const auto dispatchEnd = std::chrono::steady_clock::now();
                        if (!driverMoved) return false;
                        dispatchedX = dx;
                        dispatchedY = dy;
                        successfulDispatchTimestamp = dispatchBegin +
                            (dispatchEnd - dispatchBegin) / 2;
                        return true;
                    }, snapshot.captureSequence, snapshot.timestamp);
                if (dispatchResult.dispatched()) {
                    emittedMouseX = dispatchedX;
                    emittedMouseY = dispatchedY;
                    pendingCommandPredictor.recordSuccessfulCommand(
                        *successfulDispatchTimestamp, dispatchedX, dispatchedY);
                } else {
                    controller.cancel();
                    tickNoOutputReason = dispatchResult.reason;
                    cachedSequence = 0;
                    cachedDecision = {};
                    cachedControllerBegin = {};
                    previousPixelSignX.reset();
                    previousPixelSignY.reset();
                    if (dispatchResult.status == TrackingDispatchStatus::DriverRejected)
                    {
                        aime::runtime::ErrorEvent event;
                        event.module = aime::runtime::ErrorModule::Input;
                        event.stage = aime::runtime::ErrorStage::Dispatch;
                        event.code = std::string(dispatchResult.errorCode);
                        event.state = aime::runtime::ErrorState::Unavailable;
                        runtimeState.reportInputFailure(std::move(event));
                    }
                    if (acquisitionForCurrentTick.has_value() &&
                        acquisitionForCurrentTick->noOutputReason.empty()) {
                        acquisitionForCurrentTick->noOutputReason = dispatchResult.reason;
                    }
                }
            }
            if (acquisitionForCurrentTick.has_value()) {
                if (successfulDispatchTimestamp.has_value()) {
                    acquisitionForCurrentTick->nonzeroCommandEmitted = true;
                    acquisitionForCurrentTick->nonzeroCommandTimeMs =
                        std::chrono::duration<double, std::milli>(
                            successfulDispatchTimestamp->time_since_epoch())
                            .count();
                } else if (acquisitionForCurrentTick->noOutputReason.empty()) {
                    acquisitionForCurrentTick->noOutputReason =
                        "no_nonzero_command_this_control_tick";
                }
                runtimeState.pushAcquisitionTrace(
                    std::move(*acquisitionForCurrentTick));
            }
            if (pendingTrace.has_value()) {
                pendingTrace->outputPermissionRevision = stepPermission.revision;
                pendingTrace->keyTrackingEnabled = stepPermission.keyTrackingEnabled;
                pendingTrace->triggerHeld = stepPermission.triggerHeld;
                pendingTrace->outputAllowed = tickNoOutputReason.empty() && stepPermission.permitsTracking();
                pendingTrace->noOutputReason = tickNoOutputReason;
                if (successfulDispatchTimestamp.has_value() &&
                    pendingTrace->firstCommandDelayMs < 0.0) {
                    pendingTrace->firstCommandDelayMs =
                        std::chrono::duration<double, std::milli>(
                            *successfulDispatchTimestamp - snapshot.timestamp)
                            .count();
                }
                pendingTrace->emittedMouseX += emittedMouseX;
                pendingTrace->emittedMouseY += emittedMouseY;
                pendingTrace->rateLimited =
                    pendingTrace->rateLimited || movement.rateLimited;
                pendingTrace->accelerationLimited =
                    pendingTrace->accelerationLimited ||
                    movement.accelerationLimited;
                pendingTrace->coasting =
                    pendingTrace->coasting || movement.coasting;
                pendingTrace->fireDown = pendingTrace->fireDown || fireDown;
                pendingTrace->firePressedEdge =
                    pendingTrace->firePressedEdge || firePressedEdge;
                if (fireBurstId != 0) pendingTrace->burstId = fireBurstId;
                pendingTrace->positionServoTermX = movement.positionServoTermX;
                pendingTrace->positionServoTermY = movement.positionServoTermY;
                pendingTrace->velocityServoTermX = movement.velocityServoTermX;
                pendingTrace->velocityServoTermY = movement.velocityServoTermY;
                pendingTrace->gmcVelocityWeight =
                    resolvedTuning.gmcVelocityWeight;
                pendingTrace->reacquireGainEnabled =
                    resolvedTuning.reacquireGainEnabled;
                pendingTrace->fireGainEnabled = tickFireGain.enabled;
                pendingTrace->directionRateAfterX = movement.currentRateX;
                pendingTrace->directionRateAfterY = movement.currentRateY;
                pendingTrace->directionBrakeTicksX +=
                    movement.directionBrakeTickX ? 1 : 0;
                pendingTrace->directionBrakeTicksY +=
                    movement.directionBrakeTickY ? 1 : 0;
                pendingTrace->directionWrongWayTicksX +=
                    movement.directionWrongWayTickX ? 1 : 0;
                pendingTrace->directionWrongWayTicksY +=
                    movement.directionWrongWayTickY ? 1 : 0;
                pendingTrace->directionResidualClearedX =
                    pendingTrace->directionResidualClearedX ||
                    movement.directionResidualClearedX;
                pendingTrace->directionResidualClearedY =
                    pendingTrace->directionResidualClearedY ||
                    movement.directionResidualClearedY;
                if (movement.directionResponseMsX >= 0.0f) {
                    pendingTrace->directionResponseMsX =
                        movement.directionResponseMsX;
                }
                if (movement.directionResponseMsY >= 0.0f) {
                    pendingTrace->directionResponseMsY =
                        movement.directionResponseMsY;
                }
                pendingTrace->controlRateEndX =
                    (emittedMouseX != 0 || emittedMouseY != 0 ||
                     (movement.dx == 0 && movement.dy == 0))
                        ? movement.currentRateX
                        : 0.0f;
                pendingTrace->controlRateEndY =
                    (emittedMouseX != 0 || emittedMouseY != 0 ||
                     (movement.dx == 0 && movement.dy == 0))
                        ? movement.currentRateY
                        : 0.0f;
            }
            lastControlRateX =
                (emittedMouseX != 0 || emittedMouseY != 0 ||
                 (movement.dx == 0 && movement.dy == 0))
                    ? movement.currentRateX
                    : 0.0f;
            lastControlRateY =
                (emittedMouseX != 0 || emittedMouseY != 0 ||
                 (movement.dx == 0 && movement.dy == 0))
                    ? movement.currentRateY
                    : 0.0f;

            const double mouseSpeed = std::hypot(
                static_cast<double>(emittedMouseX),
                static_cast<double>(emittedMouseY)) / dtSeconds;
            const double mouseAccel = std::abs(mouseSpeed - previousMouseSpeed) / dtSeconds;
            previousMouseSpeed = mouseSpeed;

            runtimeState.updateBenchmarkTelemetry(
                snapshotCurrent ? cachedTargetErrorPx : 0.0,
                targetAgeMs,
                mouseSpeed,
                mouseAccel,
                snapshotCurrent && snapshot.hasTarget,
                snapshotCurrent && cachedNearTarget,
                snapshotCurrent && countSignFlip,
                snapshotCurrent && countOvershoot,
                snapshotCurrent ? cachedDecision.state : AssistState::Idle,
                snapshotCurrent ? cachedObservedTargetSpeedPxS : 0.0,
                snapshotCurrent ? cachedPredictionLeadMs : 0.0,
                countStaleDrop,
                countUnstableSuppressed,
                countAssistSuppressed);

            controlRate.tick(now);
            runtimeState.setControlHz(controlRate.rate(std::chrono::seconds(1)));

            const auto afterWork = std::chrono::steady_clock::now();
            if (nextTick <= afterWork) nextTick = afterWork + tickPeriod;
            std::this_thread::sleep_until(nextTick);
            nextTick += tickPeriod;
        }
        endTraceEpisode("shutdown");
        if (runtimeState.isTrackingTraceStopRequested()) {
            runtimeState.completeTrackingTraceStop();
        }
    } catch (const std::exception &ex) {
        frameSlot.close();
        runtimeState.reportRuntimeFailure(aime::runtime::exceptionEvent(ex,
            aime::runtime::ErrorModule::Control, aime::runtime::ErrorStage::Dispatch, "CORE_CONTROL_WORKER_FAILED"));
    }
}

int wmain(const int argc, const wchar_t *const *argv) {
    std::unique_ptr<aime::runtime::RuntimeLog> runtimeLog;
    std::unique_ptr<aime::runtime::ConsoleLogBridge> logBridge;
    std::unique_ptr<aime::runtime::CoreInstance> instance;
    MouseController *input = nullptr;
    std::string failureStage = "CORE_CONTEXT_FAILED";
    bool startupFailureLogged = false;
    try {
        for (int index = 1; index < argc; ++index)
            if (std::wstring_view(argv[index]) == L"--help" || std::wstring_view(argv[index]) == L"-h")
                parse_args(argc, argv, nullptr);
        CLI::App bootstrap = CLI::App("AIMe Core launch context");
        bootstrap.set_help_flag(); bootstrap.allow_extras();
        std::string contextFile, workspace;
        bootstrap.add_option("--context", contextFile)->required();
        bootstrap.add_option("--workspace", workspace);
        bootstrap.parse(argc, argv);
        aime::runtime::LoadOptions options;
        options.consumer = "core"; options.consumer_file = aime::runtime::currentExecutable();
        if (!workspace.empty()) options.developer_root = aime::runtime::pathFromUtf8(workspace);
        const auto context = aime::runtime::loadRuntimeContext(aime::runtime::pathFromUtf8(contextFile), options);
        const Args args = parse_args(argc, argv, &context);
        runtimeLog = std::make_unique<aime::runtime::RuntimeLog>(context, "core");
        auto capabilities = aime::runtime::detail::objectFromJson(aime::core::adopted::captureCapabilities);
        capabilities["execution_mode"] = args.controlSmoke ? "control-smoke" : args.inferenceSmoke ? "inference-smoke" : "normal";
        if (!args.controlSmoke && !args.inferenceSmoke)
            capabilities["features"] = nlohmann::json::array({"input_backend_choice.v1", "key_tracking_hold.v1", "key_tracking_toggle.v1", "hotkey_voice.v1"});
        instance = std::make_unique<aime::runtime::CoreInstance>(context, aime::core::adopted::componentId, capabilities.dump());
        if (!runtimeLog->refreshSecrets()) throw std::runtime_error("CORE_LOG_CREDENTIALS");
        logBridge = std::make_unique<aime::runtime::ConsoleLogBridge>(*runtimeLog, args.controlSmoke || args.inferenceSmoke);
        if (!runtimeLog->write(aime::runtime::LogLevel::Info, "lifecycle", "Core logger initialized"))
            throw std::runtime_error("CORE_LOG_INITIALIZATION");
        failureStage = "CORE_LOADER_FAILED";
        aime::core::CoreRuntime coreRuntime(context);
        instance->publish("self-test");
        failureStage = "CORE_INFERENCE_FAILED";
        auto detector = createDetector(coreRuntime);
        if (args.inferenceSmoke) {
            detector->finalizeCache();
            auto report = aime::runtime::detail::objectFromJson("{" + detector->runtimeIdentityJsonFields().substr(1) + "}");
            report["schema"] = "aime.v2.inference-smoke.v1";
            report["result"] = "passed"; report["instance_id"] = context.instance_id;
            report["descriptor"] = aime::runtime::detail::objectFromJson(coreRuntime.descriptorJson());
            std::cout << "CoreInferenceSmoke:" << report.dump() << std::endl;
            return 0;
        }
        if (args.controlSmoke) {
            const auto settings = GameSettings::getSettings(args.gameName);
            RuntimeState state(settings.targets, args.target, args.gameSensitivity, args.trackingStrength,
                               "gpu", args.outputIndex, args.settingsSource);
            state.setPaused(true);
            ControlServer server(state, *detector, *instance, detector->runtimeIdentityJsonFields(), runtimeLog.get());
            failureStage = "CORE_CONTROL_START_FAILED";
            server.start();
            instance->publish("ready", server.boundPort());
            while (!state.isShutdownRequested()) std::this_thread::sleep_for(std::chrono::milliseconds(50));
            server.stop(); detector->finalizeCache();
            return 0;
        }
        enableDpiAwareness();
        configureSchedulingPriority();
        TimerResolutionGuard timerResolutionGuard;

        const GameSettings settings = GameSettings::getSettings(args.gameName);
        RuntimeState runtimeState(settings.targets,
                                  args.target,
                                  args.gameSensitivity,
                                  args.trackingStrength,
                                  "gpu",
                                  args.outputIndex,
                                  args.settingsSource,
                                  HotkeyBindings{
                                      args.pauseHotkey,
                                      args.resumeHotkey,
                                      args.ctHeadHotkey,
                                      args.tHeadHotkey,
                                  });
        runtimeState.bindRuntimeLog(*runtimeLog);
        runtimeState.setPaused(context.start_paused);
        if (const auto desktop = context.components.find("desktop"); desktop != context.components.end())
            runtimeState.setKeyTrackingQueries(nativeKeyTrackingQueries(desktop->second.file.wstring()));
        LatestFrameSlot frameSlot;
        LatestAimState aimState;
        LatestPreviewSlot previewSlot;
        const CaptureMode captureMode = parseCaptureMode(args.captureMode);
        const AimMappingMode aimMappingMode = parseAimMappingMode(args.aimMapping);
        runtimeState.setCaptureStatus(CaptureRuntimeStatus{
            captureModeName(captureMode),
            "primary-center",
            false,
            0,
            captureMode == CaptureMode::PrimaryCenter,
            captureMode == CaptureMode::PrimaryCenter
                ? "none"
                : "cs2_window_not_found_or_invalid",
            captureMode == CaptureMode::PrimaryCenter,
            0,
            0,
            0,
            0,
            aimer::model_contract::inputWidth,
            aimer::model_contract::inputHeight,
            {},
        });

        if (detector->getInputWidth() != aimer::model_contract::inputWidth ||
            detector->getInputHeight() != aimer::model_contract::inputHeight) {
            throw std::runtime_error(
                "model input must match the fixed native 320x320 contract");
        }

        failureStage = "CORE_INPUT_INITIALIZATION_FAILED";
        const auto inputEvent = [&](const MouseInitializationResult &result,
                                    const std::string &operationId, const std::string &requestId,
                                    const aime::runtime::ErrorStage stage,
                                    const std::string_view effect = {}) {
            aime::runtime::ErrorEvent event;
            const auto status = runtimeState.inputBackendSnapshot();
            event.event_id = context.instance_id + ".input." + std::to_string(status.revision);
            event.module = aime::runtime::ErrorModule::Input;
            event.stage = stage;
            event.code = result.code.empty() ? "INPUT_BACKEND_READY" : result.code;
            event.native_domain = result.native_domain;
            event.native_value = result.native_value;
            event.state = result.ok ? aime::runtime::ErrorState::Ready : aime::runtime::ErrorState::Unavailable;
            event.result = result.ok ? aime::runtime::ErrorResult::Succeeded : aime::runtime::ErrorResult::Failed;
            if (stage == aime::runtime::ErrorStage::Verify)
                event.result = effect == "desktop_observed" ? aime::runtime::ErrorResult::Succeeded :
                    effect == "not_observed" || !result.ok ? aime::runtime::ErrorResult::Failed : aime::runtime::ErrorResult::Inconclusive;
            if (stage == aime::runtime::ErrorStage::Verify && result.code == "INPUT_EFFECT_INCONCLUSIVE"
                && !result.native_value && status.operation && status.operation->state == "cancelling")
                event.result = aime::runtime::ErrorResult::Cancelled;
            event.backend = result.backend;
            event.operation_id = operationId;
            event.request_id = requestId;
            (void)runtimeLog->writeEvent(event);
            return event;
        };
        try {
            input = &MouseController::getInstance(aime::runtime::coreRuntimeFile(context, "IbInputSimulator.dll"), aime::core::adopted::inputLibrarySha256);
        } catch (const MouseLibraryError &error) {
            (void)inputEvent({false, aime::runtime::InputBackend::Logitech, error.what(),
                error.native_domain, error.native_value}, context.instance_id + ".startup", {}, aime::runtime::ErrorStage::Load);
            startupFailureLogged = true;
            throw;
        }
        const auto initialInput = input->initialize(aime::runtime::InputBackend::Logitech);
        runtimeState.initializeInputBackendState(initialInput, input->getActiveDriverName(),
            inputEvent(initialInput, context.instance_id + ".startup", {}, aime::runtime::ErrorStage::Initialize));

        std::optional<DWORD> inputRestoreFailure;
        const auto verifyInput = [&](const InputBackendOperation &operation) {
            inputRestoreFailure.reset();
            MouseInitializationResult result{true, operation.backend, "INPUT_EFFECT_INCONCLUSIVE",
                aime::runtime::NativeErrorDomain::None, std::nullopt};
            std::string effect = "inconclusive";
            const auto nativeFailure = [&] {
                result.native_domain = aime::runtime::NativeErrorDomain::Win32;
                result.native_value = GetLastError();
            };
            const HWND window = reinterpret_cast<HWND>(operation.diagnosticWindow);
            const auto safe = [&] {
                DWORD pid = 0;
                wchar_t title[64]{};
                GetWindowThreadProcessId(window, &pid);
                GetWindowTextW(window, title, 64);
                if (!IsWindow(window) || !IsWindowVisible(window) || IsIconic(window) ||
                    GetForegroundWindow() != window || pid != operation.processId ||
                    std::wstring_view(title) != L"AIMe 输入诊断" ||
                    !runtimeState.isRawInputMonitorRegistered() || !runtimeState.isPaused() ||
                    runtimeState.isShutdownRequested() || runtimeState.isHotkeyRecording()) return false;
                for (const int key : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2})
                    if (GetAsyncKeyState(key) & 0x8000) return false;
                return true;
            };
            if (!safe()) return std::pair{result, effect};
            const auto desktop = context.components.find("desktop");
            if (desktop == context.components.end()) return std::pair{result, effect};
            const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, operation.processId);
            if (!process) { nativeFailure(); return std::pair{result, effect}; }
            std::wstring executable(32768, L'\0');
            DWORD count = static_cast<DWORD>(executable.size());
            const bool queried = QueryFullProcessImageNameW(process, 0, executable.data(), &count) != FALSE;
            if (!queried) nativeFailure();
            CloseHandle(process);
            if (!queried) return std::pair{result, effect};
            executable.resize(count);
            const std::filesystem::path file(executable);
            if (!aime::runtime::isWithin(file, desktop->second.file) ||
                !aime::runtime::isWithin(desktop->second.file, file)) return std::pair{result, effect};
            POINT original{};
            if (!GetCursorPos(&original)) { nativeFailure(); return std::pair{result, effect}; }
            const auto activity = runtimeState.getRawInputActivityRevision();
            bool restore = false, observed = true, ambiguous = false;
            const auto stillRunning = [&] {
                const auto status = runtimeState.inputBackendSnapshot();
                return safe() && status.operation && status.operation->id == operation.id &&
                    status.operation->state == "running" && !runtimeState.trackingParametersLockInfo().locked &&
                    runtimeState.trackingConfig().snapshot()->revision() == operation.trackingRevision;
            };
            for (const POINT delta : {POINT{32, 0}, POINT{0, 32}}) {
                POINT before{}, after{};
                if (!stillRunning()) { ambiguous = true; break; }
                if (!GetCursorPos(&before)) { nativeFailure(); ambiguous = true; break; }
                if (!restore && (before.x != original.x || before.y != original.y ||
                    runtimeState.getRawInputActivityRevision() != activity)) { ambiguous = true; break; }
                const auto dispatch = runtimeState.dispatchInputVerification(operation.id, safe,
                    [&] { return input->MoveRelative(delta.x, delta.y); });
                if (!dispatch.dispatched()) {
                    ambiguous = true;
                    if (dispatch.status == TrackingDispatchStatus::DriverRejected) {
                        result.ok = false; result.code = "INPUT_DISPATCH_FAILED";
                    }
                    break;
                }
                restore = true;
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(120);
                while (std::chrono::steady_clock::now() < deadline && stillRunning())
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                if (!stillRunning()) { ambiguous = true; break; }
                if (!GetCursorPos(&after)) { nativeFailure(); ambiguous = true; break; }
                const long along = delta.x ? after.x - before.x : after.y - before.y;
                const long across = delta.x ? after.y - before.y : after.x - before.x;
                if (along == 0 && across == 0) observed = false;
                else if (along <= 0 || along > 256 || std::abs(across) > 2) ambiguous = true;
                // Raw Input cannot attribute device movement to this frozen DLL.
                if (runtimeState.getRawInputActivityRevision() != activity) ambiguous = true;
                if (ambiguous) break;
            }
            if (restore && !SetCursorPos(original.x, original.y)) {
                const auto error = GetLastError();
                if (result.code == "INPUT_DISPATCH_FAILED" || result.native_value) inputRestoreFailure = error;
                else {
                    result.code = "INPUT_CURSOR_RESTORE_FAILED";
                    result.native_domain = aime::runtime::NativeErrorDomain::Win32;
                    result.native_value = error;
                }
                ambiguous = true;
            }
            if (!ambiguous && result.ok) {
                effect = observed ? "desktop_observed" : "not_observed";
                result.code = observed ? "INPUT_DESKTOP_OBSERVED" : "INPUT_EFFECT_NOT_OBSERVED";
            }
            return std::pair{result, effect};
        };

        HotkeyVoice hotkeyVoice([&runtimeLog](aime::runtime::ErrorEvent &event) {
            (void)runtimeLog->writeEvent(event);
        });
        runtimeState.bindHotkeyVoice(hotkeyVoice);
        RawInputMonitor rawInputMonitor(runtimeState);
        rawInputMonitor.start();

        ControlServer controlServer(runtimeState, *detector, *instance, detector->runtimeIdentityJsonFields(), runtimeLog.get());
        failureStage = "CORE_CONTROL_START_FAILED";
        controlServer.start();

        DebugPreviewRenderer previewRenderer(
            previewSlot,
            DebugPreviewRendererHooks{
                [&runtimeState] { return runtimeState.getDebugPreviewSettings(); },
                [&runtimeState] { return runtimeState.getDesktopCaptureRegion(); },
                [&runtimeState](const double fps) { runtimeState.setPreviewFps(fps); },
                [&runtimeState] { runtimeState.setPreviewEnabled(false); },
                [&runtimeState](const std::string &error) {
                    runtimeState.setLastError("debug preview: " + error);
                },
                [&runtimeState](const DebugPreviewLifecycleState state,
                                const std::string &error) {
                    if (state == DebugPreviewLifecycleState::Error) {
                        runtimeState.setPreviewFailure(error);
                    } else {
                        runtimeState.setPreviewLifecycleState(state);
                    }
                },
                {},
                [&runtimeState](const PreviewOutputSafety &safety) {
                    runtimeState.setPreviewOutputGeometry(safety);
                }});
        std::jthread previewThread(
            [&previewRenderer](const std::stop_token stopToken) {
                previewRenderer.run(stopToken);
            });

        HotkeyManager hotkeyManager(runtimeState);
        std::jthread hotkeyThread([&hotkeyManager](const std::stop_token stopToken) {
            hotkeyManager.run(stopToken);
        });

        std::jthread captureThread(captureWorker,
                                   std::ref(runtimeState),
                                   args.outputIndex,
                                   captureMode,
                                   std::ref(frameSlot));
        std::jthread inferenceThread(inferenceTrackingWorker,
                                     std::ref(runtimeState),
                                     std::ref(*detector),
                                     std::cref(settings),
                                     std::ref(frameSlot),
                                     std::ref(aimState),
                                     std::ref(previewSlot));
        std::jthread controlThread(controlWorker,
                                   std::ref(runtimeState),
                                   std::ref(*detector),
                                   std::cref(settings),
                                   aimMappingMode,
                                   std::ref(frameSlot),
                                   std::ref(aimState));

        SetThreadPriority(captureThread.native_handle(), THREAD_PRIORITY_ABOVE_NORMAL);
        SetThreadPriority(inferenceThread.native_handle(), THREAD_PRIORITY_ABOVE_NORMAL);
        SetThreadPriority(controlThread.native_handle(), THREAD_PRIORITY_HIGHEST);
        SetThreadPriority(previewThread.native_handle(), THREAD_PRIORITY_BELOW_NORMAL);
        instance->publish("ready", controlServer.boundPort());
        failureStage = "CORE_RUNTIME_FAILED";

        while (!runtimeState.isShutdownRequested()) {
            if (const auto operation = runtimeState.takeInputBackendOperation()) {
                if (operation->verification) {
                    const auto [result, effect] = verifyInput(*operation);
                    if (runtimeState.isShutdownRequested()) continue;
                    const auto event = inputEvent(result, operation->id, operation->requestId,
                        aime::runtime::ErrorStage::Verify, effect);
                    if (inputRestoreFailure) {
                        auto recovery = event;
                        recovery.event_id += ".restore";
                        recovery.parent_event_id = event.event_id;
                        recovery.code = "INPUT_CURSOR_RESTORE_FAILED";
                        recovery.native_domain = aime::runtime::NativeErrorDomain::Win32;
                        recovery.native_value = *inputRestoreFailure;
                        recovery.state = aime::runtime::ErrorState::Degraded;
                        recovery.result = aime::runtime::ErrorResult::Failed;
                        (void)runtimeLog->writeEvent(recovery);
                    }
                    (void)runtimeState.completeInputBackendOperation(operation->id, result,
                        input->getActiveDriverName(), event, effect);
                    continue;
                }
                const auto result = input->initialize(operation->backend);
                const auto driver = input->getActiveDriverName();
                if (runtimeState.isShutdownRequested()) continue;
                const auto event = inputEvent(result, operation->id, operation->requestId,
                    aime::runtime::ErrorStage::SwitchBackend);
                (void)runtimeState.completeInputBackendOperation(operation->id, result, driver, event);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }

        runtimeState.setPreviewEnabled(false);
        previewSlot.close();
        previewThread.request_stop();
        if (previewThread.joinable()) previewThread.join();

        captureThread.request_stop();
        inferenceThread.request_stop();
        controlThread.request_stop();
        hotkeyThread.request_stop();
        frameSlot.close();
        if (captureThread.joinable()) captureThread.join();
        if (inferenceThread.joinable()) inferenceThread.join();
        if (controlThread.joinable()) controlThread.join();
        if (hotkeyThread.joinable()) hotkeyThread.join();
        rawInputMonitor.stop();

        runtimeState.updateFps(0.0, 0.0);
        runtimeState.setCaptureFps(0.0);
        runtimeState.setInferFps(0.0);
        runtimeState.setControlHz(0.0);
        controlServer.stop();
        hotkeyVoice.shutdown();
        input->close();
        if (const auto failure = runtimeState.runtimeFailure()) {
            instance->publish("failed", 0, failure->code);
            return 1;
        }
        return 0;
    } catch (const std::exception &ex) {
        if (input) input->close();
        if (runtimeLog && !startupFailureLogged) {
            auto event = aime::runtime::exceptionEvent(ex, aime::runtime::ErrorModule::Core,
                aime::runtime::ErrorStage::Launch, failureStage);
            event.event_id = "core-launch-failure";
            (void)runtimeLog->writeEvent(event);
        }
        if (instance) {
            try { instance->publish("failed", 0, aime::runtime::stableErrorCode(ex.what(), failureStage)); }
            catch (const std::exception &) { std::cerr << "CORE_FAILURE_STATE_WRITE_FAILED" << std::endl; }
        }
        std::cerr << ex.what() << std::endl;
        return 1;
    }
}
