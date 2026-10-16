/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include <WinSock2.h>
#include <WS2tcpip.h>
#include <Windows.h>
#include <winioctl.h>

#include "AimRuntime.hpp"
#include "AutoAim.h"
#include "DebugPreviewTypes.hpp"
#include "FramePipeline.hpp"
#include "GlobalMotionEstimator.hpp"
#include "HotkeyManager.hpp"
#include "RawInputMonitor.hpp"
#include "RuntimeControl.hpp"
#include "RuntimeLog.hpp"
#include "WindowsPath.hpp"
#include <fstream>
#include "Win32PreviewWindow.hpp"
#include "HotkeyVoice.hpp"
#include "RuntimeContext.hpp"
#include "MouseController.hpp"
#include "detector/EndToEndTopK300Adapter.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <iostream>
#include <limits>
#include <initializer_list>
#include <future>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include <opencv2/imgproc.hpp>

struct ControlServerTestAccess {
    static ControlServer make(RuntimeState &state, Detector &detector, unsigned short port,
                              aime::runtime::RuntimeLog *log = nullptr) {
        return ControlServer(state, detector, port, {}, nullptr, log);
    }
    static std::string request(ControlServer &server, const std::string &request) {
        return server.handleRequest(request);
    }
};

namespace {
constexpr int TARGET_CLASS = 1;
using TestJson = nlohmann::json;

class FakeDetector final : public Detector {
public:
    FakeDetector() : Detector(0.6f, 0.4f) {
        input_w = 640;
        input_h = 640;
        output_w = 1;
        output_h = 5;
    }

    InferenceStatus infer(const cv::Mat &, Detection &detection) override {
        detection = {};
        return InferenceStatus::Completed;
    }

};

void require(const bool condition, const std::string &message) {
    if (!condition) throw std::runtime_error(message);
}

template <typename Function>
void requireThrows(Function &&function, const std::string &message) {
    try {
        function();
    } catch (const std::exception &) {
        return;
    }
    throw std::runtime_error(message);
}

[[nodiscard]] TestJson controlJson(ControlServer &server,
                                   const std::string &request) {
    const std::string response = ControlServerTestAccess::request(server, request);
    try {
        return TestJson::parse(response);
    } catch (const std::exception &error) {
        throw std::runtime_error(
            "control response is not valid JSON: " + std::string(error.what()) +
            "; response=" + response);
    }
}

[[nodiscard]] TestJson controlJson(ControlServer &server,
                                   const TestJson &request) {
    return controlJson(server, request.dump());
}

[[nodiscard]] bool hasProtocolError(const TestJson &response,
                                    const std::string_view code) {
    if (!response.contains("errors") || !response["errors"].is_array()) {
        return false;
    }
    return std::any_of(
        response["errors"].begin(), response["errors"].end(),
        [code](const TestJson &error) {
            return error.is_object() && error.value("code", "") == code;
        });
}

using TrackingOverride =
    std::pair<std::string, aimer::TrackingParameterValue>;

[[nodiscard]] aimer::TrackingConfigSnapshotPtr makeTrackingSnapshot(
    const std::initializer_list<TrackingOverride> overrides) {
    aimer::TrackingConfig config;
    auto values = config.defaultValues();
    bool gmcCapacityChanged = false;
    for (const auto &[name, value] : overrides) {
        const auto found = values.find(name);
        require(found != values.end(),
                "tracking test override references an unknown parameter: " + name);
        found->second = value;
        gmcCapacityChanged = gmcCapacityChanged ||
            name == "gmc.grid_size" || name == "gmc.features_per_cell";
    }
    if (gmcCapacityChanged) {
        const std::int64_t grid =
            std::get<std::int64_t>(values.at("gmc.grid_size"));
        const std::int64_t perCell =
            std::get<std::int64_t>(values.at("gmc.features_per_cell"));
        values.at("gmc.max_features") = grid * grid * perCell;
    }

    const auto result = config.replaceAll(
        values, config.snapshot()->revision());
    require(result.ok() && result.snapshot,
            "tracking test profile must pass full validation" +
                (result.errors.empty()
                     ? std::string{}
                     : ": " + result.errors.front().message));
    return result.snapshot;
}

struct TopK300FixtureRow {
    float x1{0.0f};
    float y1{0.0f};
    float x2{1.0f};
    float y2{1.0f};
    float confidence{0.0f};
    int modelClassId{0};
};

[[nodiscard]] std::vector<float> makeTopK300Output(
    const std::initializer_list<TopK300FixtureRow> rows) {
    constexpr std::size_t candidateCount = 300;
    constexpr std::size_t attributeCount = 6;
    std::vector<float> output(candidateCount * attributeCount, 0.0f);
    for (std::size_t index = 0; index < candidateCount; ++index) {
        const std::size_t offset = index * attributeCount;
        output[offset + 2] = 1.0f;
        output[offset + 3] = 1.0f;
        output[offset + 5] = 0.0f;
    }
    std::size_t index = 0;
    for (const TopK300FixtureRow &row : rows) {
        if (index >= candidateCount) {
            throw std::runtime_error("TopK300 fixture contains more than 300 rows");
        }
        const std::size_t offset = index++ * attributeCount;
        output[offset] = row.x1;
        output[offset + 1] = row.y1;
        output[offset + 2] = row.x2;
        output[offset + 3] = row.y2;
        output[offset + 4] = row.confidence;
        output[offset + 5] = static_cast<float>(row.modelClassId);
    }
    return output;
}

class EndToEndTopK300DetectorFixture final : public Detector {
public:
    explicit EndToEndTopK300DetectorFixture(
        std::vector<std::vector<float>> frames)
        : Detector(0.25f, 0.0f), m_frames(std::move(frames)) {
        input_w = 320;
        input_h = 320;
        output_w = 300;
        output_h = 6;
        setAllowedClassMask(1U << static_cast<unsigned int>(TARGET_CLASS));
    }

    InferenceStatus infer(const cv::Mat &, Detection &detection) override {
        detection = {};
        if (m_nextFrame >= m_frames.size()) {
            return InferenceStatus::Completed;
        }
        const auto decoded = aimer::detector::EndToEndTopK300Adapter::decode(
            m_frames[m_nextFrame++], 0.25f, 0.60f,
            getAllowedClassMask(), true);
        detection.decodeConfidenceThreshold = 0.25f;
        detection.highConfidenceThreshold = 0.60f;
        detection.rawCandidateCount = decoded.diagnostics.rawCandidateCount;
        detection.allowedClassMask = decoded.diagnostics.allowedClassMask;
        detection.preferredClassId = decoded.diagnostics.preferredClassId;
        detection.bodyClassId = decoded.diagnostics.bodyClassId;
        detection.headClassId = decoded.diagnostics.headClassId;
        detection.preferredClassMaxRawConfidence =
            decoded.diagnostics.preferredClassMaxRawConfidence;
        detection.preferredClassAboveThresholdCount =
            decoded.diagnostics.preferredClassAboveThresholdCount;
        detection.bodyClassMaxRawConfidence =
            decoded.diagnostics.bodyClassMaxRawConfidence;
        detection.bodyClassAboveThresholdCount =
            decoded.diagnostics.bodyClassAboveThresholdCount;
        detection.headClassMaxRawConfidence =
            decoded.diagnostics.headClassMaxRawConfidence;
        detection.headClassAboveThresholdCount =
            decoded.diagnostics.headClassAboveThresholdCount;
        detection.preNmsCandidateCount =
            static_cast<int>(decoded.candidates.size());
        detection.postNmsCandidateCount =
            static_cast<int>(decoded.candidates.size());
        for (const auto &candidate : decoded.candidates) {
            detection.boxes.emplace_back(
                candidate.x1, candidate.y1,
                candidate.x2 - candidate.x1,
                candidate.y2 - candidate.y1);
            detection.label_id.push_back(candidate.classId);
            detection.confidences.push_back(candidate.confidence);
            detection.sourceIndices.push_back(candidate.sourceIndex);
            detection.valid.push_back(
                static_cast<int>(detection.valid.size()));
        }
        detection.highCandidateCount = static_cast<int>(std::count_if(
            detection.valid.begin(), detection.valid.end(), [&](const int index) {
                return detection.confidences[static_cast<std::size_t>(index)] >=
                    detection.highConfidenceThreshold;
            }));
        detection.lowCandidateCount = static_cast<int>(detection.valid.size()) -
                                      detection.highCandidateCount;
        return InferenceStatus::Completed;
    }

private:
    std::vector<std::vector<float>> m_frames;
    std::size_t m_nextFrame{0};
};

class FakeMoveRelativeBackend final {
public:
    struct Call {
        int dx{0};
        int dy{0};
        bool accepted{false};
        std::string failureReason;
    };

    bool moveRelative(const int dx, const int dy) {
        const bool accepted = m_nextResult;
        calls.push_back({dx, dy, accepted,
                         accepted ? std::string{} : "backend_rejected"});
        return accepted;
    }

    void setNextResult(const bool accepted) noexcept {
        m_nextResult = accepted;
    }

    std::vector<Call> calls;

private:
    bool m_nextResult{true};
};

void testEndToEndTopK300FixtureAndFakeMouseBackend() {
    EndToEndTopK300DetectorFixture detector({
        makeTopK300Output({
            {190.25f, 110.5f, 230.75f, 190.25f, 0.92f, 0},
            {10.0f, 10.0f, 20.0f, 20.0f, 0.95f, 1},
        })
    });
    require(detector.getInputWidth() == 320 && detector.getInputHeight() == 320 &&
                detector.getOutputWidth() == 300 && detector.getOutputHeight() == 6,
            "the deterministic detector fixture must expose the native 320/300 contract");
    requireThrows([&] { detector.setAllowedClassMask(0U); },
                  "the detector must reject an empty class mask");
    requireThrows([&] { detector.setAllowedClassMask(0x5U); },
                  "the detector must reject a cross-family class mask");
    detector.setAllowedClassMask(aimer::detector::kCtHeadClassMask);

    Detector::Detection detection;
    const auto status = detector.infer(cv::Mat(320, 320, CV_8UC3), detection);
    require(status == Detector::InferenceStatus::Completed &&
                detection.boxes.size() == 1 && detection.valid.size() == 1,
            "the TopK300 fixture must decode only the preferred-class candidate");
    require(detection.label_id.front() == TARGET_CLASS &&
                std::abs(detection.boxes.front().x - 190.25f) < 0.001f &&
                std::abs(detection.boxes.front().width - 40.5f) < 0.001f &&
                std::abs(detection.confidences.front() - 0.92f) < 0.001f &&
                detection.highCandidateCount == 1 &&
                detection.lowCandidateCount == 0 &&
                detection.allowedClassMask ==
                    aimer::detector::kCtHeadClassMask &&
                detection.preferredClassId == TARGET_CLASS &&
                detection.bodyClassId == 0 && detection.headClassId == 1 &&
                detection.preferredClassAboveThresholdCount == 1,
            "TopK300 output must preserve floating geometry, remapped class and confidence");

    FakeMoveRelativeBackend backend;
    require(backend.moveRelative(7, -3),
            "the fake MoveRelative backend must report successful calls");
    backend.setNextResult(false);
    require(!backend.moveRelative(-2, 4),
            "the fake MoveRelative backend must expose failed calls");
    require(backend.calls.size() == 2 && backend.calls[0].accepted &&
                !backend.calls[1].accepted && backend.calls[1].dx == -2 &&
                backend.calls[1].dy == 4 &&
                backend.calls[1].failureReason == "backend_rejected",
            "the fake backend must retain ordered success/failure command history");
}

struct DeterministicControlSubtick {
    int dx{0};
    int dy{0};
    bool attempted{false};
    bool accepted{false};
    std::string failureReason;
};

struct DeterministicControlFrame {
    int trackId{0};
    bool hasTarget{false};
    bool observedThisFrame{false};
    bool resetForTrackSwitch{false};
    bool controlAllowed{false};
    bool observerAccepted{false};
    MeasurementQuality measurementQuality{MeasurementQuality::Predicted};
    bool ocmVelocityTrusted{false};
    float ocmActualDtMs{0.0f};
    bool oruApplied{false};
    int oruSteps{0};
    float oruGapMs{0.0f};
    float positionNis{0.0f};
    float gmcVelocityWeight{0.0f};
    cv::Point2f pendingCommandEffect{};
    cv::Point2f desiredRate{};
    std::vector<DeterministicControlSubtick> subticks;
};

struct DeterministicControlRun {
    std::vector<DeterministicControlFrame> frames;
    std::vector<FakeMoveRelativeBackend::Call> calls;
    int successfulCommandCount{0};
};

[[nodiscard]] std::vector<std::vector<float>> makeDeterministicControlFrames() {
    const auto target = [](const float x, const float confidence) {
        return TopK300FixtureRow{
            x, 120.0f, x + 40.0f, 200.0f, confidence, 0};
    };
    return {
        makeTopK300Output({target(188.0f, 0.92f)}),
        makeTopK300Output({target(190.0f, 0.91f)}),
        makeTopK300Output({target(192.0f, 0.90f)}),
        makeTopK300Output({target(194.0f, 0.45f)}),
        makeTopK300Output({}),
        makeTopK300Output({target(196.0f, 0.93f)}),
        makeTopK300Output({target(198.0f, 0.94f)}),
        makeTopK300Output({target(104.0f, 0.95f)}),
    };
}

[[nodiscard]] GlobalMotionResult makeDeterministicGlobalMotion(
    const std::size_t frameIndex) {
    static constexpr std::array<float, 8> residuals{
        0.0f, 0.10f, 0.30f, 0.10f, 0.10f, 0.10f, 0.50f, 0.10f};
    GlobalMotionResult result;
    result.referenceSequence = frameIndex == 0 ? 0 : frameIndex;
    result.captureSequence = frameIndex + 1;
    if (frameIndex == 0) return result;
    result.valid = true;
    result.mode = GlobalMotionMode::MedianTranslation;
    result.motionAtReference = {1.0f, -0.5f};
    result.inlierCount = 48;
    result.inlierRatio = 0.96f;
    result.coveredGridCells = 12;
    result.coverageRatio = 0.75f;
    result.medianResidualPx = residuals[frameIndex];
    result.p90ResidualPx = residuals[frameIndex] + 0.10f;
    result.motionVarianceX = 0.04f;
    result.motionVarianceY = 0.04f;
    return result;
}

[[nodiscard]] DeterministicControlRun runDeterministicControlScenario(
    const bool failFirstNonzeroCommand) {
    EndToEndTopK300DetectorFixture detector(
        makeDeterministicControlFrames());
    TargetTracker tracker(160.0f, 160.0f, 320.0f, 320.0f);
    GlobalMotionCompensatedObserver observer;
    PendingCommandPredictor commandPredictor;
    ContinuousAimController controller;
    FakeMoveRelativeBackend mouseBackend;
    const GameSettings settings = GameSettings::getSettings("cs2");
    const cv::Mat frame(320, 320, CV_8UC3, cv::Scalar(0, 0, 0));
    const std::array<double, 8> frameIntervals{
        0.010, 0.010, 0.010, 0.010, 0.010, 0.010, 0.010, 0.080};
    const auto baseTime = std::chrono::steady_clock::time_point{} +
                          std::chrono::seconds(10);
    auto presentationTime = baseTime;
    int cachedTrackId = 0;
    int observerTrackId = 0;
    bool observerRequiresHighReset = true;
    std::uint64_t sequenceId = 0;
    DeterministicControlRun run;

    for (std::size_t frameIndex = 0; frameIndex < frameIntervals.size();
         ++frameIndex) {
        if (frameIndex > 0) {
            presentationTime +=
                std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                    std::chrono::duration<double>(frameIntervals[frameIndex]));
        }
        Detector::Detection detection;
        require(detector.infer(frame, detection) ==
                    Detector::InferenceStatus::Completed,
                "the deterministic detector must complete every fixture frame");
        const TargetTracker::UpdateResult tracking = tracker.update(
            detection, TARGET_CLASS, true, frameIntervals[frameIndex]);
        const GlobalMotionResult globalMotion =
            makeDeterministicGlobalMotion(frameIndex);

        DeterministicControlFrame frameTrace;
        frameTrace.trackId = tracking.trackId;
        frameTrace.hasTarget = tracking.hasTarget;
        frameTrace.observedThisFrame = tracking.observedThisFrame;
        frameTrace.measurementQuality = tracking.measurementQuality;
        frameTrace.ocmVelocityTrusted = tracking.ocmVelocityTrusted;
        frameTrace.ocmActualDtMs = tracking.ocmActualDtMs;
        frameTrace.oruApplied = tracking.oruApplied;
        frameTrace.oruSteps = tracking.oruSteps;
        frameTrace.oruGapMs = tracking.oruGapMs;
        frameTrace.resetForTrackSwitch = shouldResetControlForTrack(
            cachedTrackId, tracking.trackId);
        if (frameTrace.resetForTrackSwitch) {
            commandPredictor.reset();
            controller.reset();
        }

        GlobalMotionCompensatedObserver::ObservationResult observation;
        if (tracking.hasTarget && tracking.observedThisFrame &&
            tracking.missedFrames == 0 && tracking.trackId > 0 &&
            tracking.measurementQuality == MeasurementQuality::High) {
            if (tracking.trackId != observerTrackId ||
                observerRequiresHighReset) {
                observer.reset();
            }
            observerTrackId = tracking.trackId;
            observerRequiresHighReset = false;
            observation = observer.observe(
                {tracking.rawAimPoint.x - 160.0f,
                 tracking.rawAimPoint.y - 160.0f},
                presentationTime,
                tracking.box.width,
                tracking.box.height,
                tracking.associationScore,
                globalMotion);
        } else if (tracking.hasTarget && tracking.observedThisFrame &&
                   tracking.missedFrames == 0 && tracking.trackId > 0 &&
                   tracking.measurementQuality == MeasurementQuality::Low) {
            observerTrackId = tracking.trackId;
            observerRequiresHighReset = true;
            observation.initialized = true;
            observation.measurementAccepted = true;
            observation.status = ObserverMeasurementStatus::Accepted;
            observation.estimatedError = {
                tracking.aimPoint.x - 160.0f,
                tracking.aimPoint.y - 160.0f};
            observation.predictedError = observation.estimatedError;
            observation.innovation = {
                tracking.rawAimPoint.x - tracking.aimPoint.x,
                tracking.rawAimPoint.y - tracking.aimPoint.y};
        } else if (tracking.hasTarget) {
            observerRequiresHighReset = true;
        } else {
            observer.reset();
            observerTrackId = 0;
            observerRequiresHighReset = true;
            commandPredictor.reset();
            controller.reset();
        }

        frameTrace.observerAccepted =
            observation.initialized && observation.measurementAccepted;
        frameTrace.positionNis = observation.positionNis;
        const cv::Point2f estimatedError = observation.initialized
            ? observation.estimatedError
            : cv::Point2f{
                  tracking.aimPoint.x - 160.0f,
                  tracking.aimPoint.y - 160.0f};
        const double errorMagnitude = std::hypot(
            estimatedError.x, estimatedError.y);
        const AssistDecision decision = decideAssist(
            0.0,
            errorMagnitude,
            tracking.hasTarget,
            tracking.observedThisFrame,
            tracking.missedFrames,
            std::hypot(observation.localTargetVelocityPxS.x,
                       observation.localTargetVelocityPxS.y),
            frameTrace.observerAccepted,
            false,
            "gpu");
        frameTrace.controlAllowed = decision.allowMouse;
        const ControllerGainDecision gain = resolveControllerGainDecision(
            true,
            decision.allowMouse,
            tracking.hasTarget,
            tracking.associationVisible,
            tracking.selectionVisible,
            tracking.measurementQuality,
            tracking.identityAmbiguous,
            frameTrace.observerAccepted,
            errorMagnitude,
            tracking.trackAgeMs,
            globalMotion.valid,
            globalMotion.medianResidualPx);
        frameTrace.gmcVelocityWeight = gain.gmcVelocityWeight;

        PendingCommandPredictor::PredictionResult prediction;
        if (decision.allowMouse) {
            prediction = commandPredictor.predict(
                estimatedError,
                observation.localTargetVelocityPxS,
                observation.velocityConfidenceX,
                observation.velocityConfidenceY,
                16.0,
                presentationTime,
                settings,
                1.0f,
                2560.0f,
                1600.0f,
                AimMappingMode::AdaptiveResolution);
            const cv::Point2f positionCommand =
                mapPixelsToCalibratedMouseCounts(
                    prediction.error,
                    settings,
                    1.0f,
                    2560.0f,
                    1600.0f,
                    AimMappingMode::AdaptiveResolution);
            const cv::Point2f velocityCommand =
                mapPixelVelocityToCalibratedMouseRate(
                    prediction.error,
                    prediction.trustedVelocityPxS,
                    settings,
                    1.0f,
                    2560.0f,
                    1600.0f,
                    AimMappingMode::AdaptiveResolution);
            ContinuousAimController::Tuning tuning;
            tuning.gmcVelocityWeight = gain.gmcVelocityWeight;
            tuning.reacquireGainEnabled = gain.reacquireGainEnabled;
            controller.begin(
                ++sequenceId,
                positionCommand,
                velocityCommand,
                static_cast<float>(std::hypot(
                    prediction.error.x, prediction.error.y)),
                1.0f,
                observation.velocityConfidence,
                observation.directionChangeX,
                observation.directionChangeY,
                frameTrace.observerAccepted,
                tuning);
            frameTrace.pendingCommandEffect =
                prediction.pendingCommandEffectPx;
            frameTrace.desiredRate = controller.desiredRate();
        } else {
            controller.cancel();
            if (decision.state == AssistState::Stale ||
                tracking.lockState == LockState::Lost) {
                commandPredictor.reset();
            }
        }

        frameTrace.subticks.reserve(5);
        for (int subtick = 0; subtick < 5; ++subtick) {
            const ContinuousAimController::StepResult movement =
                controller.step(0.002);
            DeterministicControlSubtick subtickTrace;
            subtickTrace.dx = movement.dx;
            subtickTrace.dy = movement.dy;
            subtickTrace.attempted = movement.dx != 0 || movement.dy != 0;
            if (subtickTrace.attempted) {
                const bool failThisCall =
                    failFirstNonzeroCommand && mouseBackend.calls.empty();
                mouseBackend.setNextResult(!failThisCall);
                subtickTrace.accepted = mouseBackend.moveRelative(
                    movement.dx, movement.dy);
                subtickTrace.failureReason =
                    mouseBackend.calls.back().failureReason;
                mouseBackend.setNextResult(true);
                const auto dispatchTimestamp = presentationTime +
                    std::chrono::milliseconds((subtick + 1) * 2);
                if (subtickTrace.accepted) {
                    ++run.successfulCommandCount;
                    commandPredictor.recordSuccessfulCommand(
                        dispatchTimestamp, movement.dx, movement.dy);
                } else {
                    controller.cancel();
                }
            }
            frameTrace.subticks.push_back(std::move(subtickTrace));
        }

        cachedTrackId = tracking.hasTarget ? tracking.trackId : 0;
        run.frames.push_back(std::move(frameTrace));
    }
    run.calls = mouseBackend.calls;
    return run;
}

void requireResetClearsControllerAndPredictionHistory(
    const std::string &boundary) {
    ContinuousAimController controller;
    PendingCommandPredictor predictor;
    const GameSettings settings = GameSettings::getSettings("cs2");
    const auto baseTime = std::chrono::steady_clock::time_point{} +
                          std::chrono::seconds(20);
    controller.begin(1, {100.0f, 0.0f}, {}, 40.0f, 1.0f, 0.0f);
    predictor.recordSuccessfulCommand(
        baseTime + std::chrono::milliseconds(8), 8, 0);
    controller.reset();
    predictor.reset();
    const auto step = controller.step(0.002);
    const auto prediction = predictor.predict(
        {40.0f, 0.0f}, {}, 0.0f, 0.0f, 16.0,
        baseTime + std::chrono::milliseconds(10),
        settings, 1.0f, 2560.0f, 1600.0f,
        AimMappingMode::AdaptiveResolution);
    require(step.dx == 0 && step.dy == 0 &&
                std::abs(prediction.pendingCommandEffectPx.x) < 0.001f &&
                std::abs(prediction.pendingCommandEffectPx.y) < 0.001f,
            boundary + " must clear old servo output and successful-command history");
}

void testDeterministicTopK300ControlChain() {
    const DeterministicControlRun first =
        runDeterministicControlScenario(false);
    const DeterministicControlRun repeated =
        runDeterministicControlScenario(false);
    const DeterministicControlRun failed =
        runDeterministicControlScenario(true);
    require(first.frames.size() == 8 && repeated.frames.size() == 8 &&
                failed.frames.size() == 8,
            "the deterministic chain must consume every planned detector frame");

    const DeterministicControlFrame &initial = first.frames[0];
    require(initial.hasTarget && initial.observedThisFrame &&
                initial.measurementQuality == MeasurementQuality::High &&
                initial.observerAccepted && initial.controlAllowed &&
                std::any_of(initial.subticks.begin(), initial.subticks.end(),
                            [](const DeterministicControlSubtick &tick) {
                                return tick.attempted && tick.accepted;
                            }),
            "the first valid High TopK300 frame must reach a nonzero MoveRelative tick");

    const DeterministicControlFrame &ocm = first.frames[2];
    require(ocm.ocmVelocityTrusted &&
                std::abs(ocm.ocmActualDtMs - 20.0f) < 0.01f &&
                ocm.observerAccepted && std::isfinite(ocm.positionNis) &&
                ocm.positionNis >= 0.0f &&
                std::abs(ocm.gmcVelocityWeight - 0.5f) < 0.001f,
            "the integrated High path must retain 20 ms OCM, finite NIS and GMC weighting");

    const DeterministicControlFrame &low = first.frames[3];
    require(low.hasTarget && low.observedThisFrame &&
                low.measurementQuality == MeasurementQuality::Low &&
                low.trackId == initial.trackId && low.controlAllowed &&
                !low.oruApplied &&
                std::abs(low.desiredRate.x) < 0.001f &&
                std::abs(low.desiredRate.y) < 0.001f,
            "Low may continue position control but must not create velocity feedforward or ORU");

    const DeterministicControlFrame &missing = first.frames[4];
    require(missing.hasTarget && !missing.observedThisFrame &&
                !missing.controlAllowed &&
                std::none_of(missing.subticks.begin(), missing.subticks.end(),
                             [](const DeterministicControlSubtick &tick) {
                                 return tick.attempted;
                             }),
            "a predicted-only miss must not dispatch mouse commands");

    const DeterministicControlFrame &oru = first.frames[5];
    require(oru.hasTarget && oru.observedThisFrame && oru.oruApplied &&
                oru.oruSteps == 2 && std::abs(oru.oruGapMs - 20.0f) < 0.01f,
            "High reobservation after an explicit miss must apply real-time ORU");

    const DeterministicControlFrame &gmcSuppressed = first.frames[6];
    require(gmcSuppressed.controlAllowed &&
                gmcSuppressed.gmcVelocityWeight == 0.0f &&
                std::any_of(gmcSuppressed.subticks.begin(),
                            gmcSuppressed.subticks.end(),
                            [](const DeterministicControlSubtick &tick) {
                                return tick.attempted;
                            }),
            "high GMC residual must remove velocity feedforward without disabling position servo");

    const DeterministicControlFrame &switched = first.frames[7];
    require(switched.hasTarget && switched.trackId != initial.trackId &&
                switched.resetForTrackSwitch &&
                std::abs(switched.pendingCommandEffect.x) < 0.001f &&
                std::abs(switched.pendingCommandEffect.y) < 0.001f &&
                std::any_of(switched.subticks.begin(), switched.subticks.end(),
                            [](const DeterministicControlSubtick &tick) {
                                return tick.attempted && tick.dx < 0;
                            }),
            "a new Track must clear old prediction history and command toward its own side");

    require(!failed.calls.empty() && !failed.calls.front().accepted &&
                failed.calls.front().failureReason == "backend_rejected" &&
                failed.successfulCommandCount < first.successfulCommandCount &&
                std::hypot(first.frames[1].pendingCommandEffect.x,
                           first.frames[1].pendingCommandEffect.y) > 0.001f &&
                std::hypot(failed.frames[1].pendingCommandEffect.x,
                           failed.frames[1].pendingCommandEffect.y) < 0.001f,
            "only successful MoveRelative calls may enter pending-command prediction history");

    require(first.calls.size() == repeated.calls.size() &&
                first.frames.size() == repeated.frames.size(),
            "repeated fixed input must produce the same command counts");
    for (std::size_t index = 0; index < first.calls.size(); ++index) {
        require(first.calls[index].dx == repeated.calls[index].dx &&
                    first.calls[index].dy == repeated.calls[index].dy &&
                    first.calls[index].accepted == repeated.calls[index].accepted,
                "repeated fixed input must preserve every rounded MoveRelative call");
    }
    for (std::size_t frameIndex = 0; frameIndex < first.frames.size();
         ++frameIndex) {
        const auto &left = first.frames[frameIndex];
        const auto &right = repeated.frames[frameIndex];
        require(left.trackId == right.trackId &&
                    left.measurementQuality == right.measurementQuality &&
                    left.oruApplied == right.oruApplied &&
                    left.oruSteps == right.oruSteps &&
                    std::abs(left.positionNis - right.positionNis) < 1.0e-5f &&
                    std::abs(left.pendingCommandEffect.x -
                             right.pendingCommandEffect.x) < 1.0e-5f &&
                    std::abs(left.pendingCommandEffect.y -
                             right.pendingCommandEffect.y) < 1.0e-5f,
                "repeated fixed input must preserve tracker, GMC/NIS and predictor state");
    }

    const bool paused = true;
    require(paused, "pause fixture must be active");
    requireResetClearsControllerAndPredictionHistory("pause");
    AimSnapshot oldGeneration;
    oldGeneration.resetToken = 7;
    require(!isAimSnapshotGenerationCurrent(oldGeneration, 8),
            "generation fixture must reject an old snapshot");
    requireResetClearsControllerAndPredictionHistory("generation reset");
    const AssistDecision stale = decideAssist(
        56.0, 40.0, true, true, 0, 0.0f, true, false, "gpu");
    require(stale.state == AssistState::Stale && !stale.allowMouse,
            "stale fixture must cross the fixed GPU age boundary");
    requireResetClearsControllerAndPredictionHistory("stale suppression");
}

template <typename Predicate>
void waitUntil(Predicate predicate,
               const std::chrono::milliseconds timeout =
                   std::chrono::seconds(2)) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!predicate() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}

void testGlobalMotionEstimatorRecoversBackgroundShift() {
    require(aimer::global_motion_contract::sourceSize == 320 &&
                aimer::global_motion_contract::processSize == 320 &&
                aimer::global_motion_contract::processScale == 1.0f &&
                aimer::global_motion_contract::sourceScale == 1.0f &&
                aimer::global_motion_contract::maxForwardBackwardErrorProcessPx == 2.0f,
            "GMC native coordinate contract changed");
    cv::Mat reference(320, 320, CV_8UC3, cv::Scalar(18, 18, 18));
    for (int y = 12; y < 220; y += 16) {
        for (int x = 12; x < 308; x += 16) {
            const int value = 80 + ((x * 7 + y * 11) % 150);
            cv::circle(reference, {x, y}, 3,
                       cv::Scalar(value, 255 - value / 2, 120), -1);
            cv::line(reference, {x - 5, y + 6}, {x + 6, y - 5},
                     cv::Scalar(220, 90, value), 1);
        }
    }

    const cv::Matx23f shift{1.0f, 0.0f, 7.0f,
                            0.0f, 1.0f, -4.0f};
    cv::Mat current;
    cv::warpAffine(reference, current, shift, reference.size(),
                   cv::INTER_LINEAR, cv::BORDER_REFLECT101);

    GlobalMotionFrameSignature signature;
    signature.captureWidth = 2560;
    signature.captureHeight = 1600;
    signature.regionWidth = 320;
    signature.regionHeight = 320;
    GlobalMotionEstimator estimator;
    const auto t0 = std::chrono::steady_clock::now();
    const auto first = estimator.prepare(reference, 1, t0, signature, {});
    require(!first.pairValid, "the first GMC frame must only establish a reference");
    auto prepared = estimator.prepare(
        current, 2, t0 + std::chrono::microseconds(12500), signature, {});
    const auto result = GlobalMotionEstimator::finalize(
        std::move(prepared), {}, {160.0f, 160.0f});
    require(result.valid, "textured translated background must produce valid GMC");
    require(std::abs(result.motionAtReference.x - 7.0f) < 0.8f &&
                std::abs(result.motionAtReference.y + 4.0f) < 0.8f,
            "GMC must recover the full-resolution background displacement");
    require(result.inlierCount >= 24 && result.coveredGridCells >= 6,
            "GMC must enforce inlier count and spatial coverage");
    require(std::isfinite(result.elapsedMs) && result.elapsedMs >= 0.0,
            "GMC must record finite processing time");
}

void testGlobalMotionEstimatorHandlesAffineMotionAndMasks() {
    cv::Mat background(320, 320, CV_8UC3, cv::Scalar(24, 24, 24));
    for (int y = 10; y < 225; y += 14) {
        for (int x = 10; x < 310; x += 14) {
            const int value = 50 + ((x * 13 + y * 17) % 190);
            const int offset = ((x / 14 + y / 14) % 5) - 2;
            cv::circle(background, {x + offset, y - offset}, 2,
                       cv::Scalar(value, 230 - value / 3, 90), -1);
            cv::line(background,
                     {x - 4, y + 4 + offset},
                     {x + 5 + offset, y - 4},
                     cv::Scalar(210, 70 + value / 4, value), 1);
        }
    }
    cv::Mat reference = background.clone();
    const cv::Rect2f referenceTarget(120.0f, 60.0f, 36.0f, 64.0f);
    cv::rectangle(reference, cv::Rect(referenceTarget), cv::Scalar(0, 0, 255), -1);

    cv::Mat affine = cv::getRotationMatrix2D({160.0, 160.0}, 0.7, 1.005);
    affine.at<double>(0, 2) += 4.0;
    affine.at<double>(1, 2) -= 3.0;
    cv::Mat current;
    cv::warpAffine(background, current, affine, background.size(),
                   cv::INTER_LINEAR, cv::BORDER_REFLECT101);
    const cv::Rect2f currentTarget(123.0f, 57.0f, 36.0f, 64.0f);
    cv::rectangle(current, cv::Rect(currentTarget), cv::Scalar(0, 0, 255), -1);
    cv::rectangle(current, {0, 235, 320, 85}, cv::Scalar(255, 255, 255), -1);

    GlobalMotionFrameSignature signature;
    signature.captureWidth = 2560;
    signature.captureHeight = 1600;
    signature.regionWidth = 320;
    signature.regionHeight = 320;
    GlobalMotionEstimator estimator;
    const auto t0 = std::chrono::steady_clock::now();
    (void)estimator.prepare(reference, 10, t0, signature, {referenceTarget});
    auto prepared = estimator.prepare(
        current, 11, t0 + std::chrono::microseconds(12500),
        signature, {referenceTarget});
    if (!prepared.pairValid) {
        std::cerr << "GMC affine preparation diagnostics: points="
                  << prepared.referencePoints.size() << '\n';
    }
    const cv::Point2f targetPoint{
        referenceTarget.x + referenceTarget.width * 0.5f,
        referenceTarget.y + referenceTarget.height * 0.5f
    };
    const auto result = GlobalMotionEstimator::finalize(
        std::move(prepared), {currentTarget}, targetPoint);
    const cv::Point2f expected{
        static_cast<float>(affine.at<double>(0, 0) * targetPoint.x +
                           affine.at<double>(0, 1) * targetPoint.y +
                           affine.at<double>(0, 2) - targetPoint.x),
        static_cast<float>(affine.at<double>(1, 0) * targetPoint.x +
                           affine.at<double>(1, 1) * targetPoint.y +
                           affine.at<double>(1, 2) - targetPoint.y)
    };
    if (!result.valid || cv::norm(result.motionAtReference - expected) >= 1.2f) {
        std::cerr << "GMC affine diagnostics: valid=" << result.valid
                  << " mode=" << toString(result.mode)
                  << " inliers=" << result.inlierCount
                  << " ratio=" << result.inlierRatio
                  << " cells=" << result.coveredGridCells
                  << " median=" << result.medianResidualPx
                  << " p90=" << result.p90ResidualPx
                  << " motion=(" << result.motionAtReference.x << ','
                  << result.motionAtReference.y << ") expected=("
                  << expected.x << ',' << expected.y << ")\n";
    }
    require(result.valid &&
                cv::norm(result.motionAtReference - expected) < 1.2f,
            "GMC must recover mild affine camera motion despite target and weapon masks");

    estimator.reset();
    cv::Mat flat(320, 320, CV_8UC3, cv::Scalar(32, 32, 32));
    (void)estimator.prepare(flat, 20, t0, signature, {});
    auto flatPrepared = estimator.prepare(
        flat, 21, t0 + std::chrono::microseconds(12500), signature, {});
    const auto flatResult = GlobalMotionEstimator::finalize(
        std::move(flatPrepared), {}, {160.0f, 160.0f});
    require(!flatResult.valid,
            "feature-poor frames must disable velocity compensation instead of fabricating zero motion");
}

Detector::Detection makeDetection(const std::initializer_list<cv::Rect> boxes,
                                  const int classId = TARGET_CLASS,
                                  const float confidence = 0.9f) {
    Detector::Detection detection;
    int index = 0;
    for (const auto &box: boxes) {
        detection.boxes.push_back(box);
        detection.label_id.push_back(classId);
        detection.confidences.push_back(confidence);
        detection.valid.push_back(index++);
    }
    return detection;
}

Detector::Detection makeScoredDetection(
    const std::initializer_list<std::pair<cv::Rect, float>> candidates,
    const int classId = TARGET_CLASS) {
    Detector::Detection detection;
    int index = 0;
    for (const auto &[box, confidence] : candidates) {
        detection.boxes.push_back(box);
        detection.label_id.push_back(classId);
        detection.confidences.push_back(confidence);
        detection.valid.push_back(index++);
    }
    return detection;
}

Detector::Detection makePreciseDetection(
    const std::initializer_list<std::pair<cv::Rect2f, float>> candidates,
    const int classId = TARGET_CLASS) {
    Detector::Detection detection;
    int index = 0;
    for (const auto &[box, confidence] : candidates) {
        detection.boxes.push_back(box);
        detection.label_id.push_back(classId);
        detection.confidences.push_back(confidence);
        detection.valid.push_back(index++);
    }
    return detection;
}

struct FusionFixtureObservation {
    cv::Rect2f box;
    int classId{-1};
    float confidence{0.0f};
    int sourceIndex{-1};
};

Detector::Detection makeFusionDetection(
    const std::initializer_list<FusionFixtureObservation> observations) {
    Detector::Detection detection;
    detection.decodeConfidenceThreshold = 0.25f;
    detection.highConfidenceThreshold = 0.60f;
    detection.allowedClassMask = aimer::detector::kCtPersonClassMask;
    int detectionIndex = 0;
    for (const auto &observation : observations) {
        detection.boxes.push_back(observation.box);
        detection.label_id.push_back(observation.classId);
        detection.confidences.push_back(observation.confidence);
        detection.sourceIndices.push_back(observation.sourceIndex);
        detection.valid.push_back(detectionIndex++);
    }
    return detection;
}

[[nodiscard]] Detector::Detection decodeTopK300Fixture(
    const std::vector<float> &output,
    const std::uint32_t allowedClassMask) {
    const auto decoded = aimer::detector::EndToEndTopK300Adapter::decode(
        output, 0.25f, 0.60f, allowedClassMask, true);
    Detector::Detection detection;
    detection.decodeConfidenceThreshold = 0.25f;
    detection.highConfidenceThreshold = 0.60f;
    detection.allowedClassMask = decoded.diagnostics.allowedClassMask;
    detection.preferredClassId = decoded.diagnostics.preferredClassId;
    detection.bodyClassId = decoded.diagnostics.bodyClassId;
    detection.headClassId = decoded.diagnostics.headClassId;
    detection.rawCandidateCount = decoded.diagnostics.rawCandidateCount;
    detection.preferredClassMaxRawConfidence =
        decoded.diagnostics.preferredClassMaxRawConfidence;
    detection.preferredClassAboveThresholdCount =
        decoded.diagnostics.preferredClassAboveThresholdCount;
    detection.bodyClassMaxRawConfidence =
        decoded.diagnostics.bodyClassMaxRawConfidence;
    detection.bodyClassAboveThresholdCount =
        decoded.diagnostics.bodyClassAboveThresholdCount;
    detection.headClassMaxRawConfidence =
        decoded.diagnostics.headClassMaxRawConfidence;
    detection.headClassAboveThresholdCount =
        decoded.diagnostics.headClassAboveThresholdCount;
    detection.preNmsCandidateCount = static_cast<int>(decoded.candidates.size());
    detection.postNmsCandidateCount = static_cast<int>(decoded.candidates.size());
    int index = 0;
    for (const auto &candidate : decoded.candidates) {
        detection.boxes.emplace_back(
            candidate.x1, candidate.y1,
            candidate.x2 - candidate.x1,
            candidate.y2 - candidate.y1);
        detection.label_id.push_back(candidate.classId);
        detection.confidences.push_back(candidate.confidence);
        detection.sourceIndices.push_back(candidate.sourceIndex);
        detection.valid.push_back(index++);
        if (candidate.confidence >= detection.highConfidenceThreshold) {
            ++detection.highCandidateCount;
        } else {
            ++detection.lowCandidateCount;
        }
    }
    return detection;
}

[[nodiscard]] double percentile95(std::vector<double> samples) {
    require(!samples.empty(), "P95 requires at least one timing sample");
    std::sort(samples.begin(), samples.end());
    const std::size_t index = std::min(
        samples.size() - 1,
        static_cast<std::size_t>(
            std::ceil(static_cast<double>(samples.size()) * 0.95)) - 1);
    return samples[index];
}

void testPersonObservationFusionSingleHeadOnlyAndRoles() {
    const auto policy = aimer::resolveAimRegionPolicy("ct", true);
    const auto detection = makeFusionDetection({
        {{100.0f, 100.0f, 60.0f, 120.0f}, 0, 0.93f, 10},
        {{115.0f, 80.0f, 30.0f, 30.0f}, 1, 0.91f, 11},
        {{250.0f, 40.0f, 24.0f, 24.0f}, 1, 0.88f, 21},
        {{20.0f, 20.0f, 50.0f, 100.0f}, 2, 0.99f, 30},
        {{30.0f, 10.0f, 20.0f, 20.0f}, 3, 0.99f, 31},
    });
    const auto fused = fusePersonObservations(
        detection, policy, 0.30f, 0.08f);
    require(fused.bodyObservations.size() == 1 &&
                fused.headObservations.size() == 2,
            "fusion must ignore opposing-family role observations");
    require(fused.persons.size() == 2 && fused.pairedPersonCount == 1 &&
                fused.headOnlyPersonCount == 1 &&
                fused.ambiguousPairCount == 0 &&
                fused.suppressedDuplicateHeadCount == 0,
            "single paired person plus one isolated head-only person is incorrect");
    const PersonObservation &paired = fused.persons[0];
    require(paired.body.has_value() && paired.head.has_value() && paired.paired &&
                paired.body->sourceIndex == 10 && paired.head->sourceIndex == 11 &&
                paired.acquisitionEligible && paired.continuationEligible &&
                paired.regionSwitchEligible &&
                std::abs(paired.pairCost - (0.5f * 5.0f / 120.0f)) < 1.0e-6f,
            "the clear body/head pair does not preserve roles or fixed cost");
    const PersonObservation &headOnly = fused.persons[1];
    require(!headOnly.body.has_value() && headOnly.head.has_value() &&
                !headOnly.paired && headOnly.head->sourceIndex == 21 &&
                headOnly.acquisitionEligible && headOnly.continuationEligible &&
                headOnly.regionSwitchEligible,
            "an isolated High head must remain an acquisition-eligible person");
}

void testPersonObservationFusionDeterministicAssignmentAndOrder() {
    const auto policy = aimer::resolveAimRegionPolicy("ct_head", true);
    const auto ordered = makeFusionDetection({
        {{80.0f, 100.0f, 100.0f, 120.0f}, 0, 0.92f, 10},
        {{115.0f, 80.0f, 20.0f, 30.0f}, 1, 0.90f, 11},
        {{120.0f, 100.0f, 100.0f, 120.0f}, 0, 0.91f, 20},
        {{165.0f, 80.0f, 20.0f, 30.0f}, 1, 0.89f, 21},
    });
    const auto reversed = makeFusionDetection({
        {{165.0f, 80.0f, 20.0f, 30.0f}, 1, 0.89f, 21},
        {{120.0f, 100.0f, 100.0f, 120.0f}, 0, 0.91f, 20},
        {{115.0f, 80.0f, 20.0f, 30.0f}, 1, 0.90f, 11},
        {{80.0f, 100.0f, 100.0f, 120.0f}, 0, 0.92f, 10},
    });
    const auto first = fusePersonObservations(ordered, policy, 0.30f, 0.08f);
    const auto second = fusePersonObservations(reversed, policy, 0.30f, 0.08f);
    require(first.persons.size() == 2 && second.persons.size() == 2 &&
                first.pairedPersonCount == 2 && second.pairedPersonCount == 2 &&
                first.ambiguousPairCount == 0 && second.ambiguousPairCount == 0,
            "cross-over fixture must produce two clear one-to-one people");
    for (std::size_t index = 0; index < first.persons.size(); ++index) {
        const auto &left = first.persons[index];
        const auto &right = second.persons[index];
        require(left.body.has_value() && left.head.has_value() &&
                    right.body.has_value() && right.head.has_value() &&
                    left.body->sourceIndex == right.body->sourceIndex &&
                    left.head->sourceIndex == right.head->sourceIndex &&
                    std::abs(left.pairCost - right.pairCost) < 1.0e-7f,
                "detection-array order changed the stable one-to-one assignment");
    }
    require(first.persons[0].body->sourceIndex == 10 &&
                first.persons[0].head->sourceIndex == 11 &&
                first.persons[1].body->sourceIndex == 20 &&
                first.persons[1].head->sourceIndex == 21,
            "minimum-cost assignment crossed the two person identities");

    for (int repeat = 0; repeat < 20; ++repeat) {
        const auto replay = fusePersonObservations(
            reversed, policy, 0.30f, 0.08f);
        require(replay.persons[0].head->sourceIndex == 11 &&
                    replay.persons[1].head->sourceIndex == 21,
                "repeated person fusion is not deterministic");
    }
}

void testPersonObservationFusionAmbiguityLowAndDuplicateSuppression() {
    const auto policy = aimer::resolveAimRegionPolicy("ct", true);
    const auto ambiguous = fusePersonObservations(
        makeFusionDetection({
            {{100.0f, 100.0f, 80.0f, 120.0f}, 0, 0.94f, 10},
            {{140.0f, 100.0f, 80.0f, 120.0f}, 0, 0.93f, 20},
            {{150.0f, 85.0f, 20.0f, 30.0f}, 1, 0.92f, 30},
        }),
        policy, 0.30f, 0.08f);
    require(ambiguous.persons.size() == 2 &&
                ambiguous.pairedPersonCount == 0 &&
                ambiguous.ambiguousPairCount == 1 &&
                ambiguous.ambiguousHeadObservations.size() == 1 &&
                ambiguous.suppressedHeadObservations.size() == 1 &&
                ambiguous.headOnlyPersonCount == 0,
            "equal-cost cross-over head must be ambiguous and non-actionable");
    require(std::all_of(
                ambiguous.persons.begin(), ambiguous.persons.end(),
                [](const PersonObservation &person) {
                    return person.body.has_value() && !person.head.has_value();
                }),
            "ambiguous heads must not remove their body candidates");

    const auto duplicate = fusePersonObservations(
        makeFusionDetection({
            {{100.0f, 100.0f, 80.0f, 120.0f}, 0, 0.94f, 10},
            {{130.0f, 85.0f, 20.0f, 30.0f}, 1, 0.92f, 11},
            {{160.0f, 85.0f, 20.0f, 30.0f}, 1, 0.88f, 12},
        }),
        policy, 0.30f, 0.08f);
    require(duplicate.persons.size() == 1 &&
                duplicate.persons[0].paired &&
                duplicate.persons[0].head->sourceIndex == 11 &&
                duplicate.pairedPersonCount == 1 &&
                duplicate.suppressedDuplicateHeadCount == 1 &&
                duplicate.headOnlyPersonCount == 0,
            "a feasible duplicate head must not become a second person candidate");

    const auto lowAndShadow = fusePersonObservations(
        makeFusionDetection({
            {{100.0f, 100.0f, 80.0f, 120.0f}, 0, 0.45f, 10},
            {{130.0f, 85.0f, 20.0f, 30.0f}, 1, 0.90f, 11},
            {{260.0f, 50.0f, 20.0f, 24.0f}, 1, 0.45f, 21},
            {{300.0f, 50.0f, 20.0f, 24.0f}, 1, 0.27f, 22},
        }),
        policy, 0.30f, 0.08f);
    require(lowAndShadow.pairedPersonCount == 0 &&
                lowAndShadow.persons.size() == 2 &&
                lowAndShadow.persons[0].body.has_value() &&
                !lowAndShadow.persons[0].acquisitionEligible &&
                lowAndShadow.persons[0].continuationEligible &&
                lowAndShadow.persons[1].head.has_value() &&
                lowAndShadow.persons[1].head->sourceIndex == 21 &&
                !lowAndShadow.persons[1].acquisitionEligible &&
                lowAndShadow.persons[1].continuationEligible &&
                lowAndShadow.suppressedDuplicateHeadCount == 1,
            "Low roles must only continue and must never establish a pair or acquisition");
}

void testAdaptiveAimRegionBodyHeadBodyStateMachine() {
    const auto snapshot = makeTrackingSnapshot({
        {"selection.body_first_head_fallback_enabled", true},
    });
    aimer::TrackingConfigScope scope(snapshot);
    const auto ctPolicy = aimer::resolveAimRegionPolicy("ct", *snapshot);
    const auto ctHeadPolicy = aimer::resolveAimRegionPolicy(
        "ct_head", *snapshot);
    TargetTracker tracker(160.0f, 160.0f, 320.0f, 320.0f);

    const auto bodyAndHead = [] {
        return makeFusionDetection({
            {{120.0f, 100.0f, 80.0f, 140.0f}, 0, 0.94f, 10},
            {{145.0f, 75.0f, 30.0f, 35.0f}, 1, 0.92f, 11},
        });
    };
    const auto headOnly = [] (const float confidence = 0.92f) {
        return makeFusionDetection({
            {{145.0f, 75.0f, 30.0f, 35.0f}, 1, confidence, 11},
        });
    };

    const auto acquired = tracker.update(
        bodyAndHead(), ctPolicy, *snapshot, 0.0125);
    require(acquired.hasTarget && acquired.observedThisFrame &&
                acquired.aimRegionState == AimRegionState::Body &&
                acquired.selectedAimRegionClassId == 0 &&
                acquired.rawBox.width == 80.0f &&
                acquired.aimRegionSwitchCount == 0 &&
                acquired.aimAnchorRevision == 1 &&
                acquired.aimRegionSwitchReason ==
                    AimRegionSwitchReason::InitialBody &&
                acquired.bodyCandidateCount == 1 &&
                acquired.headCandidateCount == 1 &&
                acquired.pairedPersonCount == 1 &&
                acquired.ambiguousPairCount == 0 &&
                acquired.candidateDiagnostics.size() == 1 &&
                acquired.candidateDiagnostics.front().detectionRole ==
                    aimer::DetectionRole::Body &&
                acquired.candidateDiagnostics.front().paired &&
                std::isfinite(acquired.candidateDiagnostics.front().pairCost) &&
                acquired.candidateDiagnostics.front().activeRegionCandidate &&
                acquired.candidateDiagnostics.front().personTrackletId != 0,
            "adaptive acquisition must select the High body when both roles exist");
    const int personTrackId = acquired.trackId;
    const std::uint64_t personTrackletId = acquired.selectedTrackletId;
    const std::uint64_t originalTrackSwitchCount = acquired.trackSwitchCount;

    const auto confirmed = tracker.update(
        bodyAndHead(), ctHeadPolicy, *snapshot, 0.0125);
    require(confirmed.trackId == personTrackId &&
                confirmed.selectedTrackletId == personTrackletId &&
                confirmed.aimRegionState == AimRegionState::Body &&
                confirmed.aimAnchorRevision == 1,
            "ct and ct_head must be equivalent while adaptive mode is enabled");

    const auto firstMissingBody = tracker.update(
        headOnly(), ctHeadPolicy, *snapshot, 0.0125);
    require(firstMissingBody.hasTarget &&
                !firstMissingBody.observedThisFrame &&
                firstMissingBody.trackId == personTrackId &&
                firstMissingBody.selectedTrackletId == personTrackletId &&
                firstMissingBody.aimRegionState == AimRegionState::Body &&
                !firstMissingBody.aimRegionSwitched,
            "one missing-body frame must retain Body prediction");

    const auto switchedToHead = tracker.update(
        headOnly(), ctPolicy, *snapshot, 0.0125);
    require(switchedToHead.hasTarget && switchedToHead.observedThisFrame &&
                switchedToHead.trackId == personTrackId &&
                switchedToHead.selectedTrackletId == personTrackletId &&
                switchedToHead.aimRegionState ==
                    AimRegionState::HeadFallback &&
                switchedToHead.aimRegionSwitched &&
                switchedToHead.aimRegionSwitchCount == 1 &&
                switchedToHead.trackSwitchCount == originalTrackSwitchCount &&
                switchedToHead.aimAnchorRevision == 2 &&
                switchedToHead.selectedAimRegionClassId == 1 &&
                switchedToHead.aimRegionSwitchReason ==
                    AimRegionSwitchReason::BodyMissing &&
                switchedToHead.bodyCandidateCount == 0 &&
                switchedToHead.headCandidateCount == 1 &&
                switchedToHead.candidateDiagnostics.size() == 1 &&
                switchedToHead.candidateDiagnostics.front().detectionRole ==
                    aimer::DetectionRole::Head &&
                switchedToHead.candidateDiagnostics.front().activeRegionCandidate &&
                switchedToHead.rawBox.width == 30.0f &&
                !switchedToHead.ocmVelocityTrusted &&
                !switchedToHead.oruApplied,
            "two High head frames must switch regions without changing person identity or retaining velocity");

    const auto lowHeadContinuation = tracker.update(
        headOnly(0.45f), ctHeadPolicy, *snapshot, 0.0125);
    require(lowHeadContinuation.hasTarget &&
                lowHeadContinuation.trackId == personTrackId &&
                lowHeadContinuation.aimRegionState ==
                    AimRegionState::HeadFallback &&
                lowHeadContinuation.measurementQuality ==
                    MeasurementQuality::Low &&
                !lowHeadContinuation.aimRegionSwitched,
            "a confirmed HeadFallback region must accept a legal Low continuation");

    const auto firstBodyRecovery = tracker.update(
        bodyAndHead(), ctPolicy, *snapshot, 0.0125);
    require(firstBodyRecovery.hasTarget &&
                firstBodyRecovery.trackId == personTrackId &&
                firstBodyRecovery.selectedTrackletId == personTrackletId &&
                firstBodyRecovery.aimRegionState ==
                    AimRegionState::HeadFallback &&
                firstBodyRecovery.rawBox.width == 30.0f &&
                !firstBodyRecovery.aimRegionSwitched,
            "one High body recovery frame must retain the current head region");

    const auto switchedToBody = tracker.update(
        bodyAndHead(), ctHeadPolicy, *snapshot, 0.0125);
    require(switchedToBody.hasTarget && switchedToBody.observedThisFrame &&
                switchedToBody.trackId == personTrackId &&
                switchedToBody.selectedTrackletId == personTrackletId &&
                switchedToBody.aimRegionState == AimRegionState::Body &&
                switchedToBody.aimRegionSwitched &&
                switchedToBody.aimRegionSwitchCount == 2 &&
                switchedToBody.trackSwitchCount == originalTrackSwitchCount &&
                switchedToBody.aimAnchorRevision == 3 &&
                switchedToBody.selectedAimRegionClassId == 0 &&
                switchedToBody.aimRegionSwitchReason ==
                    AimRegionSwitchReason::BodyRecovered &&
                switchedToBody.rawBox.width == 80.0f &&
                !switchedToBody.ocmVelocityTrusted &&
                !switchedToBody.oruApplied,
            "two High body recovery frames must restore Body without a person handoff");
}

void testAdaptiveAimRegionLowAndAmbiguityPermissions() {
    const auto snapshot = makeTrackingSnapshot({
        {"selection.body_first_head_fallback_enabled", true},
    });
    aimer::TrackingConfigScope scope(snapshot);
    const auto policy = aimer::resolveAimRegionPolicy("ct", *snapshot);

    TargetTracker lowAcquireTracker(160.0f, 160.0f, 320.0f, 320.0f);
    const auto lowAcquire = lowAcquireTracker.update(
        makeFusionDetection({
            {{120.0f, 100.0f, 80.0f, 140.0f}, 0, 0.45f, 10},
            {{145.0f, 75.0f, 30.0f, 35.0f}, 1, 0.45f, 11},
        }),
        policy, *snapshot, 0.0125);
    require(!lowAcquire.hasTarget && lowAcquire.trackId == 0 &&
                lowAcquire.aimRegionState == AimRegionState::Searching &&
                lowAcquire.selectedAimRegionClassId == -1 &&
                lowAcquire.aimRegionSwitchReason == AimRegionSwitchReason::None,
            "Low body/head observations must not acquire an adaptive target");

    TargetTracker bodyTracker(160.0f, 160.0f, 320.0f, 320.0f);
    const auto bodyOnly = makeFusionDetection({
        {{120.0f, 100.0f, 80.0f, 140.0f}, 0, 0.94f, 10},
    });
    const auto bodyAcquired = bodyTracker.update(
        bodyOnly, policy, *snapshot, 0.0125);
    (void)bodyTracker.update(bodyOnly, policy, *snapshot, 0.0125);
    const auto lowHeadOnly = makeFusionDetection({
        {{145.0f, 75.0f, 30.0f, 35.0f}, 1, 0.45f, 11},
    });
    const auto firstLowHead = bodyTracker.update(
        lowHeadOnly, policy, *snapshot, 0.0125);
    const auto secondLowHead = bodyTracker.update(
        lowHeadOnly, policy, *snapshot, 0.0125);
    require(firstLowHead.trackId == bodyAcquired.trackId &&
                secondLowHead.trackId == bodyAcquired.trackId &&
                firstLowHead.aimRegionState == AimRegionState::Body &&
                secondLowHead.aimRegionState == AimRegionState::Body &&
                !firstLowHead.observedThisFrame &&
                !secondLowHead.observedThisFrame &&
                secondLowHead.aimRegionSwitchCount == 0,
            "Low head observations must neither continue Body nor trigger Body-to-Head");

    TargetTracker headTracker(160.0f, 160.0f, 320.0f, 320.0f);
    const auto headOnly = makeFusionDetection({
        {{150.0f, 80.0f, 20.0f, 30.0f}, 1, 0.94f, 30},
    });
    const auto headAcquired = headTracker.update(
        headOnly, policy, *snapshot, 0.0125);
    (void)headTracker.update(headOnly, policy, *snapshot, 0.0125);
    const auto ambiguous = makeFusionDetection({
        {{100.0f, 100.0f, 80.0f, 120.0f}, 0, 0.94f, 10},
        {{140.0f, 100.0f, 80.0f, 120.0f}, 0, 0.93f, 20},
        {{150.0f, 80.0f, 20.0f, 30.0f}, 1, 0.92f, 30},
    });
    const auto ambiguousFirst = headTracker.update(
        ambiguous, policy, *snapshot, 0.0125);
    const auto ambiguousSecond = headTracker.update(
        ambiguous, policy, *snapshot, 0.0125);
    require(ambiguousFirst.trackId == headAcquired.trackId &&
                ambiguousSecond.trackId == headAcquired.trackId &&
                ambiguousFirst.aimRegionState ==
                    AimRegionState::HeadFallback &&
                ambiguousSecond.aimRegionState ==
                    AimRegionState::HeadFallback &&
                ambiguousSecond.aimRegionSwitchCount == 0 &&
                ambiguousSecond.aimRegionSwitchReason ==
                    AimRegionSwitchReason::AmbiguousPairHold &&
                ambiguousSecond.ambiguousPairCount == 1 &&
                ambiguousSecond.rawBox.width == 20.0f,
            "an ambiguous current head may continue but must not trigger Head-to-Body");
}

void testAdaptiveAimRegionMultiTargetIdentityAndHandoff() {
    const auto snapshot = makeTrackingSnapshot({
        {"selection.body_first_head_fallback_enabled", true},
        {"occlusion.confirm_frames", std::int64_t{0}},
    });
    aimer::TrackingConfigScope scope(snapshot);
    const auto policy = aimer::resolveAimRegionPolicy("ct_head", *snapshot);

    TargetTracker stickyHeadTracker(160.0f, 160.0f, 320.0f, 320.0f);
    const auto currentHeadOnly = makeFusionDetection({
        {{145.0f, 75.0f, 30.0f, 35.0f}, 1, 0.94f, 11},
    });
    const auto headAcquired = stickyHeadTracker.update(
        currentHeadOnly, policy, *snapshot, 0.0125);
    (void)stickyHeadTracker.update(
        currentHeadOnly, policy, *snapshot, 0.0125);
    const auto withOtherBody = stickyHeadTracker.update(
        makeFusionDetection({
            {{145.0f, 75.0f, 30.0f, 35.0f}, 1, 0.93f, 11},
            {{230.0f, 105.0f, 60.0f, 120.0f}, 0, 0.99f, 20},
        }),
        policy, *snapshot, 0.0125);
    require(withOtherBody.hasTarget &&
                withOtherBody.trackId == headAcquired.trackId &&
                withOtherBody.selectedTrackletId ==
                    headAcquired.selectedTrackletId &&
                withOtherBody.aimRegionState ==
                    AimRegionState::HeadFallback &&
                withOtherBody.rawBox.width == 30.0f &&
                withOtherBody.trackSwitchCount ==
                    headAcquired.trackSwitchCount,
            "another person's body must not globally suppress the selected head");

    TargetTracker handoffTracker(320.0f, 320.0f);
    const auto initial = handoffTracker.update(
        makeFusionDetection({
            {{260.0f, 292.0f, 40.0f, 72.0f}, 0, 0.92f, 10},
        }),
        policy, *snapshot, 0.0125);
    require(initial.hasTarget,
            "adaptive handoff fixture must acquire the first person");
    bool observedRealHandoff = false;
    TargetTracker::UpdateResult last = initial;
    for (int frame = 0; frame < 10; ++frame) {
        last = handoffTracker.update(
            makeFusionDetection({
                {{260.0f, 292.0f, 40.0f, 72.0f}, 0, 0.92f, 10},
                {{static_cast<float>(360 - frame * 14), 292.0f,
                  40.0f, 72.0f}, 0, 0.95f, 20},
            }),
            policy, *snapshot, 0.0125);
        if (last.selectionReason ==
            TargetSelectionReason::OcclusionHandoff) {
            observedRealHandoff = true;
            break;
        }
    }
    require(observedRealHandoff && last.trackId != initial.trackId &&
                last.trackSwitchCount == initial.trackSwitchCount + 1 &&
                last.aimRegionSwitchCount == 0,
            "a real other-person handoff must still create a new track and switch count");
}

void testAdaptiveAimRegionPerformanceGate() {
    constexpr int warmupFrameCount = 128;
    constexpr int measurementFrameCount = 2048;
    constexpr double maximumP95IncrementMs = 0.5;
    const std::vector<float> output = makeTopK300Output({
        {120.0f, 100.0f, 200.0f, 240.0f, 0.94f, 1},
        {145.0f, 75.0f, 175.0f, 110.0f, 0.92f, 0},
        {30.0f, 110.0f, 90.0f, 230.0f, 0.91f, 1},
        {48.0f, 85.0f, 72.0f, 115.0f, 0.89f, 0},
        {230.0f, 105.0f, 290.0f, 225.0f, 0.90f, 1},
        {248.0f, 80.0f, 272.0f, 110.0f, 0.88f, 0},
        {78.0f, 205.0f, 128.0f, 305.0f, 0.87f, 1},
        {93.0f, 184.0f, 113.0f, 209.0f, 0.86f, 0},
    });
    require(output.size() == 300U * 6U,
            "A10 performance fixture must contain exactly 300 candidate rows");

    const auto snapshot = makeTrackingSnapshot({
        {"selection.body_first_head_fallback_enabled", true},
    });
    aimer::TrackingConfigScope scope(snapshot);
    const auto adaptivePolicy = aimer::resolveAimRegionPolicy("ct", *snapshot);
    TargetTracker exactTracker(160.0f, 160.0f, 320.0f, 320.0f);
    TargetTracker adaptiveTracker(160.0f, 160.0f, 320.0f, 320.0f);
    std::uint64_t decodePassCount = 0;
    int candidateOverflowCount = 0;
    std::uint64_t resultChecksum = 0;

    const auto runExactFrame = [&]() {
        const auto started = std::chrono::steady_clock::now();
        const Detector::Detection detection = decodeTopK300Fixture(
            output, aimer::detector::kCtBodyClassMask);
        ++decodePassCount;
        const auto result = exactTracker.update(detection, 0, false, 0.0125);
        const auto finished = std::chrono::steady_clock::now();
        candidateOverflowCount += detection.candidateOverflowCount;
        resultChecksum += static_cast<std::uint64_t>(
            std::max(0, result.trackId) + std::max(0, result.bodyCandidateCount));
        return std::chrono::duration<double, std::milli>(
            finished - started).count();
    };
    const auto runAdaptiveFrame = [&]() {
        const auto started = std::chrono::steady_clock::now();
        const Detector::Detection detection = decodeTopK300Fixture(
            output, aimer::detector::kCtPersonClassMask);
        ++decodePassCount;
        const auto result = adaptiveTracker.update(
            detection, adaptivePolicy, *snapshot, 0.0125);
        const auto finished = std::chrono::steady_clock::now();
        candidateOverflowCount += detection.candidateOverflowCount;
        resultChecksum += static_cast<std::uint64_t>(
            std::max(0, result.trackId) + std::max(0, result.pairedPersonCount));
        return std::chrono::duration<double, std::milli>(
            finished - started).count();
    };

    for (int frame = 0; frame < warmupFrameCount; ++frame) {
        if ((frame & 1) == 0) {
            static_cast<void>(runExactFrame());
            static_cast<void>(runAdaptiveFrame());
        } else {
            static_cast<void>(runAdaptiveFrame());
            static_cast<void>(runExactFrame());
        }
    }

    std::vector<double> exactSamples;
    std::vector<double> adaptiveSamples;
    exactSamples.reserve(measurementFrameCount);
    adaptiveSamples.reserve(measurementFrameCount);
    for (int frame = 0; frame < measurementFrameCount; ++frame) {
        if ((frame & 1) == 0) {
            exactSamples.push_back(runExactFrame());
            adaptiveSamples.push_back(runAdaptiveFrame());
        } else {
            adaptiveSamples.push_back(runAdaptiveFrame());
            exactSamples.push_back(runExactFrame());
        }
    }

    const double exactP95Ms = percentile95(std::move(exactSamples));
    const double adaptiveP95Ms = percentile95(std::move(adaptiveSamples));
    const double incrementP95Ms = adaptiveP95Ms - exactP95Ms;
    require(decodePassCount ==
                static_cast<std::uint64_t>(
                    2 * (warmupFrameCount + measurementFrameCount)),
            "each performance-fixture frame must execute exactly one decode pass");
    require(candidateOverflowCount == 0,
            "A10 performance fixture must not overflow candidate capacity");
    require(resultChecksum != 0,
            "A10 performance fixture results must remain observable");
    require(incrementP95Ms <= maximumP95IncrementMs,
            "dual-class decode, person fusion and Tracker exceeded the 0.5 ms P95 increment gate");
    std::cout << "A10_PERFORMANCE rows=300 warmup=" << warmupFrameCount
              << " measurement=" << measurementFrameCount
              << " exact_p95_ms=" << exactP95Ms
              << " adaptive_p95_ms=" << adaptiveP95Ms
              << " increment_p95_ms=" << incrementP95Ms
              << " decode_passes_per_frame=1 candidate_overflow=0 checksum="
              << resultChecksum << std::endl;
}

void testBodyAimTopRatioCoordinates() {
    const cv::Rect2f bodyBox{100.0f, 200.0f, 40.0f, 100.0f};
    const std::array<std::pair<double, float>, 4> cases{{
        {0.40, 0.10f},
        {0.22, 0.28f},
        {0.00, 0.50f},
        {-0.40, 0.90f},
    }};
    for (const auto &[offsetRatio, topRatio] : cases) {
        const auto snapshot = makeTrackingSnapshot({
            {"control.body_anchor_offset_ratio", offsetRatio},
        });
        aimer::TrackingConfigScope scope(snapshot);
        const cv::Point2f bodyAim = getAimPointForBox(bodyBox, false);
        const cv::Point2f headAim = getAimPointForBox(bodyBox, true);
        require(std::abs(bodyAim.x - 120.0f) < 1.0e-6f &&
                    std::abs(bodyAim.y - (200.0f + 100.0f * topRatio)) <
                        1.0e-5f &&
                    std::abs(headAim.x - 120.0f) < 1.0e-6f &&
                    std::abs(headAim.y - 250.0f) < 1.0e-6f,
                "10/28/50/90 percent body coordinates must be exact and must not alter head centers");
    }
}

void testAimAnchorRevisionObserverAndControllerHandoff() {
    const auto config = makeTrackingSnapshot({});
    aimer::TrackingConfigScope scope(config);

    std::uint64_t observerRevision = 0;
    require(!consumeAimAnchorRevision(0, observerRevision) &&
                consumeAimAnchorRevision(1, observerRevision) &&
                observerRevision == 1 &&
                !consumeAimAnchorRevision(1, observerRevision) &&
                !consumeAimAnchorRevision(0, observerRevision),
            "observer aim-anchor revisions must be monotonic and consumed once");

    GlobalMotionResult validGmc;
    validGmc.valid = true;
    validGmc.mode = GlobalMotionMode::MedianTranslation;
    validGmc.motionVarianceX = 0.25f;
    validGmc.motionVarianceY = 0.25f;
    const auto t0 = std::chrono::steady_clock::time_point{} +
                    std::chrono::seconds(1);
    GlobalMotionCompensatedObserver observer;
    GlobalMotionCompensatedObserver::ObservationResult bodyMotion;
    for (int frame = 0; frame < 10; ++frame) {
        bodyMotion = observer.observe(
            {static_cast<float>(frame) * 6.25f, 0.0f},
            t0 + std::chrono::microseconds(frame * 12500),
            80.0f, 140.0f, 0.2f, validGmc);
    }
    require(bodyMotion.measurementAccepted &&
                bodyMotion.localTargetVelocityPxS.x > 100.0f &&
                bodyMotion.velocityConfidence > 0.15f,
            "body fixture must establish positive trusted velocity before handoff");

    require(consumeAimAnchorRevision(2, observerRevision),
            "a newer head anchor must trigger one observer handoff");
    observer.reset();
    const auto firstHead = observer.observe(
        {-40.0f, 12.0f}, t0 + std::chrono::milliseconds(125),
        30.0f, 35.0f, 0.2f, validGmc);
    require(firstHead.measurementAccepted &&
                firstHead.status == ObserverMeasurementStatus::Initialized &&
                std::abs(firstHead.estimatedError.x + 40.0f) < 0.001f &&
                firstHead.predictedError == firstHead.estimatedError &&
                firstHead.localTargetVelocityPxS == cv::Point2f{} &&
                firstHead.mixedVelocityPxS == cv::Point2f{} &&
                firstHead.velocityConfidence == 0.0f,
            "first head High must accept position without inheriting body velocity");
    require(!consumeAimAnchorRevision(2, observerRevision) &&
                !consumeAimAnchorRevision(1, observerRevision),
            "duplicate and stale observer revisions must not reset twice");
    const auto secondHead = observer.observe(
        {-46.0f, 12.0f}, t0 + std::chrono::microseconds(137500),
        30.0f, 35.0f, 0.2f, validGmc);
    require(secondHead.measurementAccepted &&
                secondHead.mixedVelocityPxS.x < 0.0f,
            "head velocity must rebuild from new-region evidence only");

    const GameSettings settings = GameSettings::getSettings("cs2");
    constexpr float displayWidth = 2560.0f;
    constexpr float displayHeight = 1600.0f;
    PendingCommandPredictor predictor;
    ContinuousAimController controller;
    std::uint64_t controllerRevision = 0;
    require(consumeAimAnchorRevision(1, controllerRevision),
            "the initial control anchor must be consumed");
    const auto commandTime = t0 + std::chrono::seconds(2);
    predictor.recordSuccessfulCommand(
        commandTime + std::chrono::milliseconds(1), 10, 0);
    const auto pendingBefore = predictor.predict(
        {40.0f, 0.0f}, {}, 0.0f, 0.0f, 16.0,
        commandTime, settings, 1.0f, displayWidth, displayHeight,
        AimMappingMode::AdaptiveResolution);
    controller.begin(
        1, {40.0f, 0.0f}, {1000.0f, 0.0f},
        40.0f, 1.0f, 1.0f);
    ContinuousAimController::StepResult oldStep;
    for (int tick = 0; tick < 5; ++tick) {
        oldStep = controller.step(0.002);
    }
    require(pendingBefore.pendingCommandEffectPx.x > 0.0f &&
                oldStep.currentRateX > 0.0f,
            "control handoff fixture must contain old pending motion and rate");

    require(consumeAimAnchorRevision(2, controllerRevision),
            "a newer controller anchor must trigger one cleanup");
    predictor.reset();
    controller.reset();
    const auto afterCleanup = predictor.predict(
        {-40.0f, 12.0f}, {}, 0.0f, 0.0f, 16.0,
        commandTime, settings, 1.0f, displayWidth, displayHeight,
        AimMappingMode::AdaptiveResolution);
    require(afterCleanup.pendingCommandEffectPx == cv::Point2f{} &&
                afterCleanup.trustedVelocityPxS == cv::Point2f{} &&
                afterCleanup.error == cv::Point2f(-40.0f, 12.0f),
            "anchor cleanup must remove pending commands and velocity feedforward");

    controller.begin(
        2, afterCleanup.error, {},
        std::hypot(afterCleanup.error.x, afterCleanup.error.y),
        1.0f, 0.0f);
    const auto firstNewStep = controller.step(0.002);
    ContinuousAimController cleanReference;
    cleanReference.begin(
        2, afterCleanup.error, {},
        std::hypot(afterCleanup.error.x, afterCleanup.error.y),
        1.0f, 0.0f);
    const auto referenceStep = cleanReference.step(0.002);
    require(std::isfinite(firstNewStep.currentRateX) &&
                std::isfinite(firstNewStep.currentRateY) &&
                std::isfinite(firstNewStep.positionServoTermX) &&
                firstNewStep.positionServoTermX < 0.0f &&
                firstNewStep.velocityServoTermX == 0.0f &&
                firstNewStep.velocityServoTermY == 0.0f &&
                std::hypot(firstNewStep.currentRateX,
                           firstNewStep.currentRateY) <=
                    controller.accelerationLimit() * 0.002f + 0.01f &&
                std::hypot(firstNewStep.currentRateX,
                           firstNewStep.currentRateY) <=
                    controller.rateLimit() + 0.01f &&
                firstNewStep.dx == referenceStep.dx &&
                firstNewStep.dy == referenceStep.dy &&
                std::abs(firstNewStep.currentRateX -
                         referenceStep.currentRateX) < 0.001f &&
                std::abs(firstNewStep.currentRateY -
                         referenceStep.currentRateY) < 0.001f,
            "first new-region position command must be finite, bounded and clean-state deterministic");
    require(!consumeAimAnchorRevision(2, controllerRevision),
            "the controller must consume each anchor revision only once");
}

const TargetCandidateDiagnostic *findCurrentCandidate(
    const TargetTracker::UpdateResult &result,
    const float expectedAimX = std::numeric_limits<float>::quiet_NaN()) {
    const auto found = std::find_if(
        result.candidateDiagnostics.begin(),
        result.candidateDiagnostics.end(),
        [&](const TargetCandidateDiagnostic &candidate) {
            return candidate.candidateValid &&
                (!std::isfinite(expectedAimX) ||
                 std::abs(candidate.aimPoint.x - expectedAimX) < 0.01f);
        });
    return found == result.candidateDiagnostics.end() ? nullptr : &(*found);
}

void testTrackingConfigHotReloadDetectionTrackerAndMotion() {
    const auto defaults = makeTrackingSnapshot({});
    const auto detectionTuned = makeTrackingSnapshot({
        {"confidence.decode", 0.10},
        {"confidence.shadow_low", 0.20},
        {"confidence.low", 0.40},
        {"confidence.high", 0.80},
    });
    {
        aimer::TrackingConfigScope scope(detectionTuned);
        const Detector::TrackingThresholds thresholds =
            Detector::activeTrackingThresholds();
        require(std::abs(thresholds.decode - 0.10f) < 1.0e-6f &&
                    std::abs(thresholds.shadowLow - 0.20f) < 1.0e-6f &&
                    std::abs(thresholds.low - 0.40f) < 1.0e-6f &&
                    std::abs(thresholds.high - 0.80f) < 1.0e-6f,
                "detector confidence tiers must switch at the active frame snapshot");
    }

    const auto retainedAfterOneMiss = [](const auto &snapshot) {
        aimer::TrackingConfigScope scope(snapshot);
        TargetTracker tracker(160.0f, 160.0f, 320.0f, 320.0f);
        const auto acquired = tracker.update(
            makeDetection({cv::Rect(145, 140, 30, 40)}),
            TARGET_CLASS, true, 0.0125);
        require(acquired.hasTarget, "lifecycle fixture must acquire a target");
        return tracker.update(
            Detector::Detection{}, TARGET_CLASS, true, 0.016);
    };
    const auto defaultRetention = retainedAfterOneMiss(defaults);
    const auto zeroRetention = retainedAfterOneMiss(makeTrackingSnapshot({
        {"tracking.maximum_retained_missed", 0.0},
    }));
    require(defaultRetention.hasTarget && !zeroRetention.hasTarget,
            "zero lifecycle retention must take effect without restarting the tracker process");

    const auto acquireOffsetTarget = [](const auto &snapshot) {
        aimer::TrackingConfigScope scope(snapshot);
        TargetTracker tracker(160.0f, 160.0f, 320.0f, 320.0f);
        return tracker.update(
            makeDetection({cv::Rect(180, 140, 20, 40)}),
            TARGET_CLASS, true, 0.0125);
    };
    const auto normalGate = acquireOffsetTarget(defaults);
    const auto zeroGate = acquireOffsetTarget(makeTrackingSnapshot({
        {"association.initial_lock_distance", 0.0},
    }));
    require(normalGate.hasTarget && !zeroGate.hasTarget &&
                zeroGate.initialLockRadiusRejected,
            "association initial-lock distance must hot-update at the next frame boundary");

    const auto distanceSelection = makeTrackingSnapshot({
        {"selection.score_distance_weight", 1.0},
        {"selection.score_iou_weight", 0.0},
        {"selection.score_confidence_weight", 0.0},
        {"selection.score_direction_weight", 0.0},
        {"selection.score_size_weight", 0.0},
    });
    const auto confidenceSelection = makeTrackingSnapshot({
        {"selection.score_distance_weight", 0.0},
        {"selection.score_iou_weight", 0.0},
        {"selection.score_confidence_weight", 1.0},
        {"selection.score_direction_weight", 0.0},
        {"selection.score_size_weight", 0.0},
    });
    const auto selectCandidate = [](const auto &snapshot) {
        aimer::TrackingConfigScope scope(snapshot);
        TargetTracker tracker(160.0f, 160.0f, 320.0f, 320.0f);
        return tracker.update(
            makeScoredDetection({
                {cv::Rect(160, 150, 20, 20), 0.61f},
                {cv::Rect(175, 150, 20, 20), 0.99f},
            }),
            TARGET_CLASS, true, 0.0125);
    };
    const auto distanceSelected = selectCandidate(distanceSelection);
    const auto confidenceSelected = selectCandidate(confidenceSelection);
    require(distanceSelected.hasTarget && confidenceSelected.hasTarget &&
                distanceSelected.rawAimPoint.x < 175.0f &&
                confidenceSelected.rawAimPoint.x > 180.0f,
            "selection weights must change the selected high-confidence candidate");

    const auto countOcclusionHandoffs = [](const auto &snapshot) {
        aimer::TrackingConfigScope scope(snapshot);
        TargetTracker tracker(320.0f, 320.0f);
        const auto first = tracker.update(
            makeDetection({cv::Rect(260, 292, 40, 72)}),
            TARGET_CLASS, true, 0.0125);
        require(first.hasTarget, "occlusion hot-update fixture must acquire a target");
        int handoffs = 0;
        for (int frame = 0; frame < 10; ++frame) {
            const auto result = tracker.update(
                makeDetection({
                    cv::Rect(260, 292, 40, 72),
                    cv::Rect(360 - frame * 14, 292, 40, 72),
                }),
                TARGET_CLASS, true, 0.0125);
            require(result.hasTarget,
                    "occlusion hot-update fixture must retain a valid target");
            if (result.selectionReason ==
                TargetSelectionReason::OcclusionHandoff) {
                ++handoffs;
            }
        }
        return handoffs;
    };
    const int immediateHandoffs = countOcclusionHandoffs(makeTrackingSnapshot({
        {"occlusion.confirm_frames", std::int64_t{0}},
    }));
    const int suppressedHandoffs = countOcclusionHandoffs(makeTrackingSnapshot({
        {"occlusion.confirm_frames", std::int64_t{100}},
    }));
    require(immediateHandoffs == 1 && suppressedHandoffs == 0,
            "occlusion confirmation frames must govern handoff timing at runtime");

    const GameSettings settings = GameSettings::getSettings("cs2");
    const auto predictMotion = [&](const auto &snapshot) {
        aimer::TrackingConfigScope scope(snapshot);
        PendingCommandPredictor predictor;
        return predictor.predict(
            {}, {1000.0f, 0.0f}, 1.0f, 1.0f, 20.0,
            std::chrono::steady_clock::time_point{} + std::chrono::seconds(1),
            settings, 1.0f, 2560.0f, 1600.0f,
            AimMappingMode::AdaptiveResolution);
    };
    const auto normalMotion = predictMotion(defaults);
    const auto zeroMotion = predictMotion(makeTrackingSnapshot({
        {"motion.maximum_prediction_distance", 0.0},
    }));
    require(normalMotion.error.x > 15.0f &&
                std::abs(zeroMotion.error.x) < 1.0e-6f,
            "motion prediction distance must hot-update and define a safe zero boundary");

    AssistDecision normalFastDecision;
    {
        aimer::TrackingConfigScope scope(defaults);
        normalFastDecision = decideAssist(
            40.0, 20.0, true, true, 0, 1.0f,
            true, false, "gpu");
    }
    AssistDecision zeroFastDecision;
    {
        aimer::TrackingConfigScope scope(makeTrackingSnapshot({
            {"motion.fast_target_speed", 0.0},
        }));
        zeroFastDecision = decideAssist(
            40.0, 20.0, true, true, 0, 1.0f,
            true, false, "gpu");
    }
    require(normalFastDecision.state == AssistState::Active &&
                zeroFastDecision.state == AssistState::Stale,
            "zero fast-target speed must select the finite fast stale boundary");
}

void testTrackingConfigHotReloadObserverGmcControlFireAndAutoAim() {
    const auto defaults = makeTrackingSnapshot({});
    const auto zeroObserverVelocityVariance = makeTrackingSnapshot({
        {"observer.initial_velocity_variance", 0.0},
    });
    GlobalMotionResult validGmc;
    validGmc.valid = true;
    validGmc.mode = GlobalMotionMode::MedianTranslation;
    validGmc.motionVarianceX = 0.25f;
    validGmc.motionVarianceY = 0.25f;
    const auto t0 = std::chrono::steady_clock::time_point{} +
                    std::chrono::seconds(1);
    const auto observeStep = [&](const auto &snapshot) {
        aimer::TrackingConfigScope scope(snapshot);
        GlobalMotionCompensatedObserver observer;
        const auto first = observer.observe(
            {}, t0, 64.0f, 64.0f, 0.2f, validGmc);
        require(first.measurementAccepted,
                "observer hot-update fixture must initialize");
        return observer.observe(
            {20.0f, 0.0f}, t0 + std::chrono::microseconds(12500),
            64.0f, 64.0f, 0.2f, validGmc);
    };
    const auto normalObserver = observeStep(defaults);
    const auto zeroVarianceObserver = observeStep(zeroObserverVelocityVariance);
    require(normalObserver.measurementAccepted &&
                zeroVarianceObserver.measurementAccepted &&
                std::isfinite(normalObserver.estimatedError.x) &&
                std::isfinite(zeroVarianceObserver.estimatedError.x) &&
                normalObserver.estimatedError.x >
                    zeroVarianceObserver.estimatedError.x + 1.0f,
            "observer initial velocity covariance must alter the next correction without NaN");
    {
        aimer::TrackingConfigScope scope(makeTrackingSnapshot({
            {"observer.nis_normal_limit", 0.0},
            {"observer.nis_severe_limit", 1000.0},
            {"observer.confidence_recovery", 0.0},
        }));
        GlobalMotionCompensatedObserver observer;
        (void)observer.observe(
            {}, t0, 64.0f, 64.0f, 0.2f, validGmc);
        const auto zeroBoundary = observer.observe(
            {10.0f, 0.0f}, t0 + std::chrono::microseconds(12500),
            16.0f, 16.0f, 0.9f, validGmc);
        require(zeroBoundary.measurementAccepted &&
                    std::isfinite(zeroBoundary.estimatedError.x) &&
                    std::isfinite(zeroBoundary.positionNis) &&
                    std::isfinite(zeroBoundary.velocityConfidence),
                "zero observer NIS and recovery thresholds must remain finite under robust correction");
    }

    cv::Mat reference(320, 320, CV_8UC3, cv::Scalar(18, 18, 18));
    for (int y = 12; y < 220; y += 16) {
        for (int x = 12; x < 308; x += 16) {
            cv::circle(reference, {x, y}, 3,
                       cv::Scalar(120, 210, 70), -1);
            cv::line(reference, {x - 4, y + 5}, {x + 5, y - 4},
                     cv::Scalar(220, 80, 170), 1);
        }
    }
    cv::Mat shifted;
    cv::warpAffine(
        reference, shifted,
        cv::Mat(cv::Matx23f{1.0f, 0.0f, 5.0f,
                            0.0f, 1.0f, -3.0f}),
        reference.size(), cv::INTER_LINEAR, cv::BORDER_REFLECT101);
    GlobalMotionFrameSignature signature;
    signature.captureWidth = 2560;
    signature.captureHeight = 1600;
    signature.regionWidth = 320;
    signature.regionHeight = 320;
    const auto zeroGmcCapacity = makeTrackingSnapshot({
        {"gmc.grid_size", std::int64_t{0}},
        {"gmc.max_features", std::int64_t{0}},
    });
    {
        aimer::TrackingConfigScope scope(zeroGmcCapacity);
        GlobalMotionEstimator estimator;
        (void)estimator.prepare(reference, 1, t0, signature, {});
        const auto prepared = estimator.prepare(
            shifted, 2, t0 + std::chrono::microseconds(12500),
            signature, {});
        require(!prepared.pairValid && prepared.referencePoints.empty() &&
                    prepared.currentPoints.empty(),
                "zero GMC grid and feature capacity must safely disable extraction");
    }
    {
        aimer::TrackingConfigScope outerScope(defaults);
        GlobalMotionWorker worker;
        worker.submit(reference, 10, t0, signature, {}, zeroGmcCapacity);
        const auto first = worker.wait(10);
        worker.submit(
            shifted, 11, t0 + std::chrono::microseconds(12500),
            signature, {}, zeroGmcCapacity);
        const auto second = worker.wait(11);
        require(!first.pairValid && !second.pairValid &&
                    second.referencePoints.empty(),
                "GMC worker must retain the submitted frame snapshot instead of its caller's active profile");
    }

    const auto zeroControllerLimits = makeTrackingSnapshot({
        {"control.normal_rate_limit", 0.0},
        {"control.normal_acceleration_limit", 0.0},
        {"control.center_error_scale", 0.0},
    });
    {
        aimer::TrackingConfigScope scope(zeroControllerLimits);
        ContinuousAimController controller;
        controller.begin(1, {100.0f, 0.0f}, {}, 100.0f, 1.0f, 0.0f);
        int emitted = 0;
        for (int step = 0; step < 20; ++step) {
            emitted += std::abs(controller.step(0.002).dx);
        }
        require(controller.rateLimit() == 0.0f &&
                    controller.accelerationLimit() == 0.0f && emitted == 0 &&
                    std::isfinite(controller.bandwidth()) &&
                    std::isfinite(controller.dampingRatio()),
                "zero controller limits and center scale must suppress output without invalid state");
    }

    const auto zeroFireWindow = makeTrackingSnapshot({
        {"fire.release_hold", 0.0},
        {"fire.burst_cap", 0.0},
        {"fire.fade_out", 0.0},
    });
    FireGainScheduler::Output normalFire;
    {
        aimer::TrackingConfigScope scope(defaults);
        FireGainScheduler scheduler;
        normalFire = scheduler.update(t0, true, true);
    }
    FireGainScheduler::Output zeroFire;
    {
        aimer::TrackingConfigScope scope(zeroFireWindow);
        FireGainScheduler scheduler;
        zeroFire = scheduler.update(t0, true, true);
    }
    require(normalFire.enabled && normalFire.blend == 1.0f &&
                !zeroFire.enabled && zeroFire.blend == 0.0f,
            "fire gain timing must hot-update and make a zero-duration burst immediately inactive");

    const GameSettings settings = GameSettings::getSettings("cs2");
    const cv::Rect2f bodyBox(100.0f, 100.0f, 40.0f, 80.0f);
    LocalMouseJacobian defaultJacobian;
    cv::Point2f defaultBodyAim;
    {
        aimer::TrackingConfigScope scope(defaults);
        defaultJacobian = resolveLocalMouseJacobian(
            {}, settings, 1.0f, 2560.0f, 1600.0f,
            AimMappingMode::AdaptiveResolution);
        defaultBodyAim = getAimPointForBox(bodyBox, false);
    }
    const auto tunedAutoAim = makeTrackingSnapshot({
        {"control.cs2_jacobian_calibration_x", 0.50},
        {"control.cs2_jacobian_calibration_y", 0.50},
        {"control.body_anchor_offset_ratio", 0.0},
    });
    LocalMouseJacobian tunedJacobian;
    cv::Point2f tunedBodyAim;
    {
        aimer::TrackingConfigScope scope(tunedAutoAim);
        tunedJacobian = resolveLocalMouseJacobian(
            {}, settings, 1.0f, 2560.0f, 1600.0f,
            AimMappingMode::AdaptiveResolution);
        tunedBodyAim = getAimPointForBox(bodyBox, false);
    }
    require(tunedJacobian.xPxPerCount < defaultJacobian.xPxPerCount * 0.60f &&
                tunedJacobian.yPxPerCount < defaultJacobian.yPxPerCount * 0.60f &&
                tunedBodyAim.y > defaultBodyAim.y + 15.0f &&
                std::abs(tunedBodyAim.y - 140.0f) < 1.0e-6f,
            "autoAim Jacobian calibration and body anchor must use the active configuration");
}

void testTrackingConfigFrameRevisionResetTrackAndPauseBoundaries() {
    aimer::TrackingConfig config;
    const auto frameSnapshot = config.snapshot();
    aimer::TrackingConfigApplyResult detectionUpdate;
    {
        aimer::TrackingConfigScope frameScope(frameSnapshot);
        auto values = config.defaultValues();
        values.at("confidence.decode") = 0.10;
        values.at("confidence.shadow_low") = 0.20;
        values.at("confidence.low") = 0.40;
        values.at("confidence.high") = 0.80;
        detectionUpdate = config.replaceAll(
            values, frameSnapshot->revision());
        require(detectionUpdate.applied && detectionUpdate.ok() &&
                    detectionUpdate.snapshot->revision() ==
                        frameSnapshot->revision() + 1 &&
                    detectionUpdate.snapshot->pendingResetScopes().empty(),
                "none-scope detection update must publish one new revision without resets");
        require(aimer::activeTrackingConfigSnapshot() == frameSnapshot &&
                    std::abs(Detector::activeTrackingThresholds().high - 0.60f) <
                        1.0e-6f,
                "a configuration publish must not alter an in-flight frame scope");
        {
            aimer::TrackingConfigScope nextFrameScope(
                detectionUpdate.snapshot);
            require(aimer::activeTrackingConfigSnapshot() ==
                        detectionUpdate.snapshot &&
                        std::abs(
                            Detector::activeTrackingThresholds().high - 0.80f) <
                            1.0e-6f,
                    "the next frame scope must observe the new complete revision");
        }
        require(aimer::activeTrackingConfigSnapshot() == frameSnapshot,
                "nested configuration scope must restore the outer frame snapshot");
    }
    require(frameSnapshot->revision() == 1 &&
                std::abs(frameSnapshot->floating("confidence.high") - 0.60) <
                    1.0e-12 &&
                std::abs(detectionUpdate.snapshot->floating("confidence.high") -
                         0.80) < 1.0e-12,
            "published revisions must remain immutable after replacement");

    TargetTracker tracker(160.0f, 160.0f, 320.0f, 320.0f);
    int firstTrackId = 0;
    {
        aimer::TrackingConfigScope scope(detectionUpdate.snapshot);
        const auto acquired = tracker.update(
            makeDetection({cv::Rect(145, 140, 30, 40)}),
            TARGET_CLASS, true, 0.0125);
        require(acquired.hasTarget && acquired.trackId > 0,
                "reset-scope fixture must acquire its first track");
        firstTrackId = acquired.trackId;
    }

    auto trackerValues = config.snapshot()->values();
    trackerValues.at("association.initial_lock_distance") = 100.0;
    const auto trackerUpdate = config.replaceAll(
        trackerValues, config.snapshot()->revision());
    require(trackerUpdate.applied && trackerUpdate.ok() &&
                trackerUpdate.snapshot->pendingResetScopes().size() == 1 &&
                aimer::trackingResetScopeIncludes(
                    trackerUpdate.snapshot->pendingResetScopes(),
                    aimer::TrackingResetScope::Tracker),
            "tracker parameter update must request only the tracker reset scope");
    if (aimer::trackingResetScopeIncludes(
            trackerUpdate.snapshot->pendingResetScopes(),
            aimer::TrackingResetScope::Tracker)) {
        tracker.reset();
    }
    int secondTrackId = 0;
    {
        aimer::TrackingConfigScope scope(trackerUpdate.snapshot);
        const auto reacquired = tracker.update(
            makeDetection({cv::Rect(145, 140, 30, 40)}),
            TARGET_CLASS, true, 0.0125);
        require(reacquired.hasTarget && reacquired.trackId != firstTrackId,
                "tracker-scope reset must force a new public track identity");
        secondTrackId = reacquired.trackId;
    }
    require(shouldResetControlForTrack(firstTrackId, secondTrackId),
            "track identity transition after a config reset must clear control state");

    GlobalMotionResult validGmc;
    validGmc.valid = true;
    validGmc.mode = GlobalMotionMode::MedianTranslation;
    validGmc.motionVarianceX = 0.25f;
    validGmc.motionVarianceY = 0.25f;
    const auto t0 = std::chrono::steady_clock::time_point{} +
                    std::chrono::seconds(1);
    GlobalMotionCompensatedObserver observer;
    {
        aimer::TrackingConfigScope scope(trackerUpdate.snapshot);
        const auto initialized = observer.observe(
            {}, t0, 64.0f, 64.0f, 0.2f, validGmc);
        require(initialized.measurementAccepted && observer.initialized(),
                "observer reset-scope fixture must initialize state");
    }
    auto observerValues = config.snapshot()->values();
    observerValues.at("observer.initial_velocity_variance") = 0.0;
    const auto observerUpdate = config.replaceAll(
        observerValues, config.snapshot()->revision());
    require(observerUpdate.applied && observerUpdate.ok() &&
                aimer::trackingResetScopeIncludes(
                    observerUpdate.snapshot->pendingResetScopes(),
                    aimer::TrackingResetScope::Observer),
            "observer parameter update must publish the observer reset scope");
    if (aimer::trackingResetScopeIncludes(
            observerUpdate.snapshot->pendingResetScopes(),
            aimer::TrackingResetScope::Observer)) {
        observer.reset();
    }
    require(!observer.initialized(),
            "observer-scope reset must discard covariance and velocity history");

    cv::Mat flat(320, 320, CV_8UC3, cv::Scalar(24, 24, 24));
    GlobalMotionFrameSignature signature;
    signature.captureWidth = 2560;
    signature.captureHeight = 1600;
    signature.regionWidth = 320;
    signature.regionHeight = 320;
    GlobalMotionEstimator estimator;
    {
        aimer::TrackingConfigScope scope(observerUpdate.snapshot);
        (void)estimator.prepare(flat, 1, t0, signature, {});
    }
    auto gmcValues = config.snapshot()->values();
    gmcValues.at("gmc.minimum_inliers") = std::int64_t{23};
    const auto gmcUpdate = config.replaceAll(
        gmcValues, config.snapshot()->revision());
    require(gmcUpdate.applied && gmcUpdate.ok() &&
                aimer::trackingResetScopeIncludes(
                    gmcUpdate.snapshot->pendingResetScopes(),
                    aimer::TrackingResetScope::Gmc),
            "GMC parameter update must publish the GMC reset scope");
    if (aimer::trackingResetScopeIncludes(
            gmcUpdate.snapshot->pendingResetScopes(),
            aimer::TrackingResetScope::Gmc)) {
        estimator.reset();
    }
    {
        aimer::TrackingConfigScope scope(gmcUpdate.snapshot);
        const auto afterReset = estimator.prepare(
            flat, 2, t0 + std::chrono::microseconds(12500), signature, {});
        require(!afterReset.pairValid && afterReset.referenceSequence == 0,
                "GMC-scope reset must discard the previous frame reference");
    }

    const GameSettings settings = GameSettings::getSettings("cs2");
    ContinuousAimController controller;
    PendingCommandPredictor predictor;
    {
        aimer::TrackingConfigScope scope(gmcUpdate.snapshot);
        controller.begin(
            1, {20.0f, 0.0f}, {100.0f, 0.0f},
            20.0f, 1.0f, 1.0f);
        predictor.recordSuccessfulCommand(
            t0 + std::chrono::milliseconds(1), 10, 0);
        const auto beforeReset = predictor.predict(
            {20.0f, 0.0f}, {}, 0.0f, 0.0f, 16.0,
            t0 + std::chrono::milliseconds(5), settings, 1.0f,
            2560.0f, 1600.0f, AimMappingMode::AdaptiveResolution);
        require(controller.desiredRate().x > 0.0f &&
                    beforeReset.pendingCommandEffectPx.x > 0.0f,
                "controller reset-scope fixture must contain active plan and command history");
    }
    auto controllerValues = config.snapshot()->values();
    controllerValues.at("control.normal_rate_limit") = 5900.0;
    const auto controllerUpdate = config.replaceAll(
        controllerValues, config.snapshot()->revision());
    require(controllerUpdate.applied && controllerUpdate.ok() &&
                aimer::trackingResetScopeIncludes(
                    controllerUpdate.snapshot->pendingResetScopes(),
                    aimer::TrackingResetScope::Controller),
            "controller parameter update must publish the controller reset scope");
    {
        aimer::TrackingConfigScope scope(controllerUpdate.snapshot);
        if (aimer::trackingResetScopeIncludes(
                controllerUpdate.snapshot->pendingResetScopes(),
                aimer::TrackingResetScope::Controller)) {
            controller.reset();
        }
        const auto afterReset = predictor.predict(
            {20.0f, 0.0f}, {}, 0.0f, 0.0f, 16.0,
            t0 + std::chrono::milliseconds(5), settings, 1.0f,
            2560.0f, 1600.0f, AimMappingMode::AdaptiveResolution);
        require(controller.desiredRate() == cv::Point2f{} &&
                    afterReset.pendingCommandEffectPx.x > 0.0f &&
                    std::abs(controller.rateLimit() - 5900.0f) < 1.0e-6f,
                "profile controller reset must cancel plans while retaining successful physical events");
    }

    const std::set<aimer::TrackingResetScope> allScope{
        aimer::TrackingResetScope::All};
    require(aimer::trackingResetScopeIncludes(
                allScope, aimer::TrackingResetScope::Tracker) &&
                aimer::trackingResetScopeIncludes(
                    allScope, aimer::TrackingResetScope::Observer) &&
                aimer::trackingResetScopeIncludes(
                    allScope, aimer::TrackingResetScope::Gmc) &&
                aimer::trackingResetScopeIncludes(
                    allScope, aimer::TrackingResetScope::Controller),
            "all reset scope must include every runtime state owner");

    RuntimeState state(
        {"ct", "ct_head", "t", "t_head"}, "ct_head", 1.0f, 1.0f,
        "gpu", 0, "test", {"none", "none", "none", "none"});
    const std::uint64_t runningGeneration = state.getResetToken();
    AimSnapshot prePause;
    prePause.resetToken = runningGeneration;
    prePause.configRevision = controllerUpdate.snapshot->revision();
    require(isAimSnapshotGenerationCurrent(prePause, runningGeneration),
            "pre-pause snapshot must initially belong to the running generation");
    state.setPaused(true);
    require(state.isPaused() &&
                state.getResetToken() == runningGeneration + 1 &&
                !isInferenceGenerationCurrent(
                    runningGeneration, state.getResetToken(), true, false) &&
                !isAimSnapshotGenerationCurrent(
                    prePause, state.getResetToken()),
            "pause must invalidate in-flight inference and published aim snapshots");
    state.setPaused(false);
    const std::uint64_t resumedGeneration = state.getResetToken();
    require(!state.isPaused() &&
                resumedGeneration == runningGeneration + 2 &&
                !isAimSnapshotGenerationCurrent(
                    prePause, resumedGeneration),
            "resume must start another generation instead of reviving pre-pause state");
    AimSnapshot resumed;
    resumed.resetToken = resumedGeneration;
    resumed.configRevision = controllerUpdate.snapshot->revision();
    require(isAimSnapshotGenerationCurrent(resumed, resumedGeneration) &&
                resumed.configRevision ==
                    controllerUpdate.snapshot->revision(),
            "fresh resumed snapshots must match both generation and config revision");
    resumed.configRevision = frameSnapshot->revision();
    require(isAimSnapshotGenerationCurrent(resumed, resumedGeneration) &&
                resumed.configRevision !=
                    controllerUpdate.snapshot->revision(),
            "generation validity must not hide a stale frame configuration revision");
}

void testDetectorCapacityAlwaysPreservesHighConfidenceCandidates() {
    const auto saturated = Detector::planCandidateCapacity(4, 100, 4);
    require(saturated.highCount == 4 && saturated.lowCount == 0 &&
                saturated.overflowCount == 100,
            "low-confidence overflow must never displace a high-confidence candidate");

    const auto shared = Detector::planCandidateCapacity(2, 100, 4);
    require(shared.highCount == 2 && shared.lowCount == 2 &&
                shared.overflowCount == 98,
            "low-confidence candidates may only consume capacity left after all high candidates");
}

void testTrackerKeepsTrackId() {
    TargetTracker tracker(320.0f, 320.0f);
    int trackId = 0;

    for (int frame = 0; frame < 10; ++frame) {
        const auto result = tracker.update(
            makeDetection({cv::Rect(290 + frame * 3, 290, 36, 72)}),
            TARGET_CLASS,
            true,
            1.0 / 30.0);
        require(result.hasTarget, "continuous target should stay available");
        require(result.lockState == LockState::Locked, "continuous target should stay locked");
        if (frame == 0) {
            trackId = result.trackId;
            require(trackId > 0, "first target should get a non-zero track id");
        } else {
            require(result.trackId == trackId, "continuous target should keep the same track id");
        }
    }
}

void testTrackerMissingFrames() {
    TargetTracker tracker(320.0f, 320.0f);
    const auto first = tracker.update(
        makeDetection({cv::Rect(300, 280, 40, 80)}),
        TARGET_CLASS,
        true,
        1.0 / 30.0);
    require(first.hasTarget, "initial target should lock");
    const int trackId = first.trackId;

    const auto retained = tracker.update(
        Detector::Detection{}, TARGET_CLASS, true, 0.060);
    require(retained.hasTarget, "target should be retained through 60 ms of missing measurements");
    require(retained.lockState == LockState::Locked,
            "target should stay locked before the 75 ms continuity boundary");
    require(retained.missedFrames == 1, "missed frame count should increment per measurement");
    require(retained.trackId == trackId, "time-based miss tolerance should keep the track id");

    const auto lost = tracker.update(
        Detector::Detection{}, TARGET_CLASS, true, 0.016);
    require(!lost.hasTarget, "target should be unavailable after cumulative missing time exceeds 75 ms");
    require(lost.lockState == LockState::Lost,
            "target should enter Lost after cumulative missing time exceeds 75 ms");
    require(lost.missedFrames == 2, "lost result should preserve the measurement miss count");
}

void testTrackerUsesIrregularMeasurementIntervals() {
    TargetTracker tracker(320.0f, 320.0f);
    const std::vector<double> intervals{0.0125, 0.025, 0.050};
    int trackId = 0;
    int x = 294;
    for (const double dt : intervals) {
        const auto result = tracker.update(
            makeDetection({cv::Rect(x, 288, 40, 80)}),
            TARGET_CLASS,
            true,
            dt);
        require(result.hasTarget, "12.5/25/50 ms measurements should remain trackable");
        if (trackId == 0) trackId = result.trackId;
        require(result.trackId == trackId,
                "irregular intervals within 75 ms must keep one track");
        x += 4;
    }

    const auto reacquired = tracker.update(
        makeDetection({cv::Rect(x + 2, 288, 40, 80)}),
        TARGET_CLASS,
        true,
        0.076);
    require(reacquired.hasTarget, "current measurement should seed a new track after a long gap");
    require(reacquired.trackId != trackId,
            "a single measurement gap above 75 ms must create a new track");
}

void testTrackletObservedCentricMotionUsesTwentyMillisecondHistory() {
    TargetTracker tracker(320.0f, 320.0f);
    TargetTracker::UpdateResult result;
    for (int frame = 0; frame < 3; ++frame) {
        result = tracker.update(
            makeDetection({cv::Rect(240 + frame * 10, 288, 40, 80)}),
            TARGET_CLASS, true, 0.010);
    }

    require(result.hasTarget && result.ocmVelocityTrusted,
            "three coherent 100 FPS observations must produce trusted OCM velocity");
    require(std::abs(result.ocmHorizonMs - 20.0f) < 0.01f,
            "OCM must select the observation pair nearest the 20 ms target horizon");
    require(std::abs(result.ocmActualDtMs - 20.0f) < 0.01f,
            "OCM telemetry must expose the actual selected observation interval");
    require(std::abs(result.ocmVelocityPxS.x - 1000.0f) < 1.0f &&
                std::abs(result.ocmVelocityPxS.y) < 1.0f,
            "OCM velocity must divide center displacement by the real observation interval");
}

void testTrackletOcmCapsMissingPredictionAndOruUsesActualIntervals() {
    TargetTracker tracker(320.0f, 320.0f);
    int trackId = 0;
    for (int frame = 0; frame < 3; ++frame) {
        const auto result = tracker.update(
            makeDetection({cv::Rect(240 + frame * 10, 288, 40, 80)}),
            TARGET_CLASS, true, 0.010);
        if (trackId == 0) trackId = result.trackId;
    }

    const auto missing = tracker.update(
        Detector::Detection{}, TARGET_CLASS, true, 0.030);
    require(missing.hasTarget && missing.missedFrames == 1,
            "a 30 ms missing interval must remain inside the 75 ms continuity boundary");

    const auto reobserved = tracker.update(
        makeDetection({cv::Rect(300, 288, 40, 80)}),
        TARGET_CLASS, true, 0.010);
    require(reobserved.hasTarget && reobserved.trackId == trackId,
            "a high-confidence observation inside 75 ms must keep the public track id");
    require(std::abs(reobserved.ocmPredictionDtMs - 10.0f) < 0.01f,
            "OCM association prediction after a miss must be capped at 10 ms");
    require(!reobserved.ocmVelocityTrusted,
            "the first observation after a miss must not derive velocity across the full gap");
    require(reobserved.oruApplied && reobserved.oruSteps == 2 &&
                std::abs(reobserved.oruGapMs - 40.0f) < 0.01f,
            "ORU must replay the actual 30 ms missing interval and 10 ms reobservation interval");
}

void testOruRequiresExplicitMissAndCapsReplayAtEightSteps() {
    TargetTracker continuous(320.0f, 320.0f);
    (void)continuous.update(
        makeDetection({cv::Rect(280, 288, 40, 80)}),
        TARGET_CLASS, true, 0.010);
    const auto scheduled = continuous.update(
        makeDetection({cv::Rect(282, 288, 40, 80)}),
        TARGET_CLASS, true, 0.018);
    require(!scheduled.oruApplied,
            "an 18 ms scheduling interval without an explicit miss must not trigger ORU");
    require(scheduled.oruRejectReason == OruRejectReason::NoExplicitMiss,
            "normal scheduling must report why ORU was not applicable");

    TargetTracker replay(320.0f, 320.0f);
    const auto first = replay.update(
        makeDetection({cv::Rect(280, 288, 40, 80)}),
        TARGET_CLASS, true, 0.006);
    for (int frame = 0; frame < 9; ++frame) {
        const auto missing = replay.update(
            Detector::Detection{}, TARGET_CLASS, true, 0.006);
        require(missing.hasTarget,
                "nine 6 ms missing observations must remain inside the 75 ms continuity boundary");
    }
    const auto reobserved = replay.update(
        makeDetection({cv::Rect(280, 288, 40, 80)}),
        TARGET_CLASS, true, 0.006);
    require(reobserved.hasTarget && reobserved.trackId == first.trackId,
            "a 60 ms reobservation gap must retain the selected track");
    require(reobserved.oruApplied && reobserved.oruSteps == 8 &&
                std::abs(reobserved.oruGapMs - 60.0f) < 0.01f,
            "ORU must preserve actual timestamps while limiting replay to eight updates");
}

void testLowConfidenceCannotCreateOrConfirmTracks() {
    TargetTracker tracker(320.0f, 320.0f);
    const auto lowOnly = tracker.update(
        makeDetection({cv::Rect(296, 282, 40, 80)}, TARGET_CLASS, 0.45f),
        TARGET_CLASS, true, 0.010);
    require(!lowOnly.hasTarget && lowOnly.lowCandidateCount == 1 &&
                lowOnly.retainedTrackletCount == 0,
            "a low-confidence candidate must not create a tracklet or public track");
    const TargetCandidateDiagnostic *lowDiagnostic =
        findCurrentCandidate(lowOnly);
    require(lowDiagnostic != nullptr && lowDiagnostic->classId == TARGET_CLASS &&
                std::abs(lowDiagnostic->confidence - 0.45f) < 0.001f &&
                std::abs(lowDiagnostic->aimPoint.x - 316.0f) < 0.001f &&
                std::abs(lowDiagnostic->aimPoint.y - 322.0f) < 0.001f &&
                std::abs(lowDiagnostic->centerDistancePx -
                         std::hypot(4.0f, 2.0f)) < 0.01f &&
                std::abs(lowDiagnostic->appliedGatePx - 220.0f) < 0.001f &&
                lowDiagnostic->rejectionReason ==
                    "low_candidate_forbidden_action" &&
                !lowDiagnostic->selectionVisible,
            "Low-only rejection must retain the real candidate geometry and gate");

    const auto firstHigh = tracker.update(
        makeDetection({cv::Rect(296, 282, 40, 80)}),
        TARGET_CLASS, true, 0.010);
    require(firstHigh.hasTarget, "a high-confidence candidate must still acquire immediately");
    const auto unconfirmedLow = tracker.update(
        makeDetection({cv::Rect(298, 282, 40, 80)}, TARGET_CLASS, 0.45f),
        TARGET_CLASS, true, 0.010);
    require(unconfirmedLow.hasTarget && !unconfirmedLow.observedThisFrame &&
                !unconfirmedLow.lowConfidenceMatch &&
                unconfirmedLow.measurementQuality == MeasurementQuality::Predicted,
            "a tracklet with only one high-confidence observation must not use stage two");
    require(unconfirmedLow.lowMatchRejectReason ==
                TrackingRejectReason::TrackUnconfirmed &&
                toString(unconfirmedLow.lowMatchRejectReason) == "track_unconfirmed",
            "stage-two rejection telemetry must identify an unconfirmed tracklet");
}

void testConfirmedTrackUsesLowConfidenceOnlyForConservativeContinuation() {
    TargetTracker tracker(320.0f, 320.0f);
    const auto first = tracker.update(
        makeDetection({cv::Rect(292, 282, 40, 80)}),
        TARGET_CLASS, true, 0.010);
    (void)tracker.update(
        makeDetection({cv::Rect(294, 282, 40, 80)}),
        TARGET_CLASS, true, 0.010);

    const auto low = tracker.update(
        makeDetection({cv::Rect(296, 282, 40, 80)}, TARGET_CLASS, 0.45f),
        TARGET_CLASS, true, 0.010);
    require(low.hasTarget && low.trackId == first.trackId && low.observedThisFrame,
            "a confirmed selected track must retain its public identity through a valid low match");
    require(low.associationVisible && !low.selectionVisible && low.lowConfidenceMatch &&
                low.measurementQuality == MeasurementQuality::Low &&
                low.associationStage == AssociationStage::LowConfidence,
            "a low match must be association-visible but excluded from target selection");
    require(low.trackConfirmed && low.lastHighAgeMs > 0.0f &&
                low.associationCost <= 0.55f &&
                low.lowMatchRejectReason == TrackingRejectReason::None &&
                low.oruRejectReason == OruRejectReason::NotHighConfidence,
            "accepted low continuation must expose confirmation, age, cost and ORU diagnostics");
    require(std::abs(low.targetVelocityPxS.x) < 0.001f &&
                std::abs(low.targetVelocityPxS.y) < 0.001f &&
                low.targetSpeedPxS < 0.001f && !low.oruApplied,
            "a low match must not produce velocity feedforward or ORU");
}

void testLowConfidenceDoesNotRefreshHighLifetime() {
    TargetTracker tracker(320.0f, 320.0f);
    const auto first = tracker.update(
        makeDetection({cv::Rect(292, 282, 40, 80)}),
        TARGET_CLASS, true, 0.010);
    (void)tracker.update(
        makeDetection({cv::Rect(294, 282, 40, 80)}),
        TARGET_CLASS, true, 0.010);

    TargetTracker::UpdateResult continued;
    for (int frame = 0; frame < 3; ++frame) {
        continued = tracker.update(
            makeDetection({cv::Rect(296 + frame * 2, 282, 40, 80)}, TARGET_CLASS, 0.45f),
            TARGET_CLASS, true, 0.020);
        require(continued.hasTarget && continued.lowConfidenceMatch &&
                    continued.trackId == first.trackId,
                "selected low continuation must remain available before the 75 ms high-age limit");
    }

    const auto expired = tracker.update(
        makeDetection({cv::Rect(304, 282, 40, 80)}, TARGET_CLASS, 0.45f),
        TARGET_CLASS, true, 0.020);
    require(!expired.hasTarget && expired.lockState == LockState::Lost,
            "continuous low matches must not extend a selected track beyond 75 ms since high confidence");
}

void testHiddenLowContinuationExpiresAtOneHundredTwentyFiveMilliseconds() {
    TargetTracker tracker(320.0f, 320.0f);
    const auto highPair = makeScoredDetection({
        {cv::Rect(296, 282, 40, 80), 0.90f},
        {cv::Rect(400, 282, 40, 80), 0.88f},
    });
    const auto first = tracker.update(highPair, TARGET_CLASS, true, 0.010);
    (void)tracker.update(highPair, TARGET_CLASS, true, 0.010);

    TargetTracker::UpdateResult retained;
    for (int frame = 0; frame < 6; ++frame) {
        retained = tracker.update(makeScoredDetection({
            {cv::Rect(296, 282, 40, 80), 0.90f},
            {cv::Rect(400, 282, 40, 80), 0.45f},
        }), TARGET_CLASS, true, 0.020);
        require(retained.trackId == first.trackId && !retained.crowdMode &&
                    retained.trackSwitchCount == 0,
                "a hidden low-confidence tracklet must not influence public selection or Crowd");
    }
    require(retained.retainedTrackletCount == 2,
            "a hidden confirmed tracklet may be retained through 120 ms since its last high match");

    const auto expired = tracker.update(makeScoredDetection({
        {cv::Rect(296, 282, 40, 80), 0.90f},
        {cv::Rect(400, 282, 40, 80), 0.45f},
    }), TARGET_CLASS, true, 0.020);
    require(expired.hasTarget && expired.trackId == first.trackId &&
                expired.retainedTrackletCount == 1 && expired.trackSwitchCount == 0,
            "a hidden low-confidence tracklet must expire after 125 ms without a new high match");
}

void testLowConfidenceUniquenessAndShadowGates() {
    TargetTracker ambiguous(320.0f, 320.0f);
    const auto first = ambiguous.update(
        makeDetection({cv::Rect(292, 282, 40, 80)}),
        TARGET_CLASS, true, 0.010);
    (void)ambiguous.update(
        makeDetection({cv::Rect(294, 282, 40, 80)}),
        TARGET_CLASS, true, 0.010);
    const auto rejected = ambiguous.update(makeScoredDetection({
        {cv::Rect(296, 282, 40, 80), 0.45f},
        {cv::Rect(297, 282, 40, 80), 0.44f},
    }), TARGET_CLASS, true, 0.010);
    require(rejected.hasTarget && rejected.trackId == first.trackId &&
                !rejected.observedThisFrame && !rejected.lowConfidenceMatch,
            "two nearly equivalent low candidates must be rejected by the 0.08 uniqueness margin");

    const auto shadow = ambiguous.update(
        makeDetection({cv::Rect(298, 282, 40, 80)}, TARGET_CLASS, 0.27f),
        TARGET_CLASS, true, 0.010);
    require(shadow.shadowLowCandidateCount == 1 && !shadow.lowConfidenceMatch &&
                shadow.measurementQuality == MeasurementQuality::Predicted,
            "0.25-0.30 shadow candidates must be counted without entering association");
}

void testLowConfidenceCannotTriggerOruAfterMissingFrame() {
    TargetTracker tracker(320.0f, 320.0f);
    const auto first = tracker.update(
        makeDetection({cv::Rect(292, 282, 40, 80)}),
        TARGET_CLASS, true, 0.010);
    (void)tracker.update(
        makeDetection({cv::Rect(294, 282, 40, 80)}),
        TARGET_CLASS, true, 0.010);
    (void)tracker.update(Detector::Detection{}, TARGET_CLASS, true, 0.020);
    const auto low = tracker.update(
        makeDetection({cv::Rect(298, 282, 40, 80)}, TARGET_CLASS, 0.45f),
        TARGET_CLASS, true, 0.020);
    require(low.hasTarget && low.trackId == first.trackId && low.lowConfidenceMatch &&
                !low.oruApplied && low.oruSteps == 0,
            "a low-confidence reobservation must never trigger ORU");
}

void testTrackerInitialLockRadius() {
    TargetTracker nativeTracker(160.0f, 160.0f, 320.0f, 320.0f);
    require(std::abs(nativeTracker.initialAcquisitionRadiusPx() - 110.0f) < 0.001f,
            "preview acquisition radius must expose the real native tracker gate");
    TargetTracker tracker(320.0f, 320.0f);
    const auto farResult = tracker.update(
        makeDetection({cv::Rect(20, 20, 40, 80)}),
        TARGET_CLASS,
        true,
        1.0 / 30.0);
    require(!farResult.hasTarget, "initial lock should ignore targets outside the activation radius");
    require(farResult.lockState == LockState::Searching, "far initial target should keep tracker searching");
    require(farResult.initialLockRadiusRejected,
            "initial-radius rejection must be explicit in acquisition diagnostics");
}

void testCandidateDiagnosticsPreserveInitialLockBoundary() {
    struct BoundaryCase {
        float distancePx;
        bool accepted;
    };
    constexpr BoundaryCase cases[] = {
        {109.9f, true},
        {110.0f, true},
        {110.1f, false},
    };

    for (const auto &[distancePx, accepted] : cases) {
        TargetTracker tracker(160.0f, 160.0f, 320.0f, 320.0f);
        const cv::Rect2f box(159.0f + distancePx, 159.0f, 2.0f, 2.0f);
        const auto result = tracker.update(
            makePreciseDetection({{box, 0.91f}}),
            TARGET_CLASS, true, 0.0125);
        const TargetCandidateDiagnostic *diagnostic =
            findCurrentCandidate(result, 160.0f + distancePx);
        require(diagnostic != nullptr,
                "initial-lock boundary must retain the current detector candidate");
        require(diagnostic->classId == TARGET_CLASS &&
                    std::abs(diagnostic->box.x - box.x) < 0.001f &&
                    std::abs(diagnostic->box.y - box.y) < 0.001f &&
                    std::abs(diagnostic->confidence - 0.91f) < 0.001f &&
                    std::abs(diagnostic->aimPoint.x - (160.0f + distancePx)) <
                        0.001f &&
                    std::abs(diagnostic->aimPoint.y - 160.0f) < 0.001f &&
                    std::abs(diagnostic->centerDistancePx - distancePx) < 0.01f &&
                    std::abs(diagnostic->appliedGatePx - 110.0f) < 0.001f,
                "initial-lock diagnostic fields must preserve subpixel geometry");
        require(result.hasTarget == accepted &&
                    result.initialLockRadiusRejected == !accepted &&
                    diagnostic->rejectionReason ==
                        (accepted ? "none" : "initial_lock_radius"),
                "initial-lock comparison must accept 110.0 px and reject 110.1 px");
    }
}

void testCandidateDiagnosticsPreserveMinimumAssociationGateBoundary() {
    struct BoundaryCase {
        float distancePx;
        bool associated;
    };
    constexpr BoundaryCase cases[] = {
        {31.9f, true},
        {32.0f, true},
        {32.1f, false},
    };

    for (const auto &[distancePx, associated] : cases) {
        TargetTracker tracker(160.0f, 160.0f, 320.0f, 320.0f);
        const auto initial = tracker.update(
            makePreciseDetection({{cv::Rect2f(159.0f, 159.0f, 2.0f, 2.0f),
                                   0.92f}}),
            TARGET_CLASS, true, 0.0125);
        require(initial.hasTarget && initial.observedThisFrame,
                "association boundary fixture must acquire its initial track");

        const cv::Rect2f moved(
            159.0f + distancePx, 159.0f, 2.0f, 2.0f);
        const auto result = tracker.update(
            makePreciseDetection({{moved, 0.93f}}),
            TARGET_CLASS, true, 0.0125);
        const TargetCandidateDiagnostic *diagnostic =
            findCurrentCandidate(result, 160.0f + distancePx);
        require(diagnostic != nullptr &&
                    std::abs(diagnostic->appliedGatePx - 32.0f) < 0.001f &&
                    std::abs(diagnostic->centerDistancePx - distancePx) < 0.01f,
                "association boundary must expose the native 32 px gate and candidate distance");
        require(result.observedThisFrame == associated &&
                    diagnostic->rejectionReason ==
                        (associated ? "none" : "outside_spatial_gate"),
                "association comparison must accept 32.0 px and reject 32.1 px");
    }
}

void testIdentityAmbiguityRetainsRejectedCandidates() {
    TargetTracker tracker(160.0f, 160.0f, 320.0f, 320.0f);
    const auto initial = tracker.update(makePreciseDetection({
        {cv::Rect2f(155.0f, 155.0f, 10.0f, 10.0f), 0.93f},
        {cv::Rect2f(205.0f, 155.0f, 10.0f, 10.0f), 0.91f},
    }), TARGET_CLASS, true, 0.0125);
    require(initial.hasTarget && initial.retainedTrackletCount == 2,
            "identity ambiguity fixture must establish two tracklets");

    const auto ambiguous = tracker.update(makePreciseDetection({
        {cv::Rect2f(180.0f, 155.0f, 10.0f, 10.0f), 0.93f},
        {cv::Rect2f(182.0f, 155.0f, 10.0f, 10.0f), 0.91f},
    }), TARGET_CLASS, true, 0.0125);
    require(ambiguous.identityAmbiguous &&
                ambiguous.selectionState ==
                    TargetSelectionState::IdentityAmbiguous &&
                ambiguous.hasTarget && !ambiguous.observedThisFrame,
            "near-equal overlapping assignments must enter identity ambiguity");
    const auto currentCount = std::count_if(
        ambiguous.candidateDiagnostics.begin(),
        ambiguous.candidateDiagnostics.end(),
        [](const TargetCandidateDiagnostic &candidate) {
            return candidate.candidateValid;
        });
    require(currentCount == 2,
            "identity ambiguity must retain both current detector candidates");
    for (const auto &candidate : ambiguous.candidateDiagnostics) {
        if (!candidate.candidateValid) continue;
        require(candidate.rejectionReason == "identity_ambiguous" &&
                    candidate.classId == TARGET_CLASS &&
                    std::abs(candidate.appliedGatePx - 32.0f) < 0.001f &&
                    std::isfinite(candidate.aimPoint.x) &&
                    std::isfinite(candidate.centerDistancePx),
                "ambiguous candidates must expose real geometry and a common rejection reason");
    }
}

void testSuccessorRejectionRetainsRealCandidate() {
    TargetTracker tracker(160.0f, 160.0f, 320.0f, 320.0f);
    const auto initial = tracker.update(
        makePreciseDetection({{cv::Rect2f(155.0f, 155.0f, 10.0f, 10.0f),
                               0.94f}}),
        TARGET_CLASS, true, 0.0125);
    require(initial.hasTarget,
            "successor rejection fixture must acquire an initial target");
    for (int frame = 0; frame < 6; ++frame) {
        const auto retained = tracker.update(
            Detector::Detection{}, TARGET_CLASS, true, 0.0125);
        require(retained.hasTarget,
                "selected track must remain predicted through the 75 ms boundary");
    }

    const cv::Rect2f freshSuccessor(215.0f, 155.0f, 10.0f, 10.0f);
    const auto rejected = tracker.update(
        makePreciseDetection({{freshSuccessor, 0.95f}}),
        TARGET_CLASS, true, 0.0125);
    const TargetCandidateDiagnostic *diagnostic =
        findCurrentCandidate(rejected, 220.0f);
    require(!rejected.hasTarget && rejected.successorGateRejected &&
                rejected.lockState == LockState::Lost &&
                diagnostic != nullptr &&
                diagnostic->rejectionReason == "successor_gate" &&
                diagnostic->classId == TARGET_CLASS &&
                std::abs(diagnostic->box.x - freshSuccessor.x) < 0.001f &&
                std::abs(diagnostic->confidence - 0.95f) < 0.001f &&
                std::abs(diagnostic->aimPoint.x - 220.0f) < 0.001f &&
                std::abs(diagnostic->centerDistancePx - 60.0f) < 0.001f &&
                std::abs(diagnostic->appliedGatePx - 32.0f) < 0.001f,
            "an unconfirmed successor must be rejected without losing its real candidate fields");
}

void testTrackerDoesNotSwitchToFrameCenterDistractor() {
    TargetTracker tracker(320.0f, 320.0f);
    const auto first = tracker.update(
        makeDetection({cv::Rect(292, 292, 36, 72)}),
        TARGET_CLASS,
        true,
        1.0 / 30.0);
    require(first.hasTarget, "initial target should lock");
    const int trackId = first.trackId;

    const auto crossed = tracker.update(
        makeDetection({
            cv::Rect(292, 292, 36, 72),
            cv::Rect(302, 292, 36, 72),
        }),
        TARGET_CLASS,
        true,
        1.0 / 30.0);
    require(crossed.hasTarget, "tracker should keep a target through one-frame crossing");
    require(crossed.trackId == trackId, "crossing should not create a new track");
    require(std::abs(crossed.aimPoint.x - first.aimPoint.x) < 5.0f,
            "tracker should prefer the predicted locked target over the frame-center distractor");
}

void testCrowdLockKeepsCurrentSideBySideTarget() {
    TargetTracker tracker(320.0f, 320.0f);
    const auto first = tracker.update(
        makeDetection({cv::Rect(288, 292, 36, 72)}),
        TARGET_CLASS,
        true,
        1.0 / 30.0);
    require(first.hasTarget, "initial target should lock before crowd test");
    const int trackId = first.trackId;

    for (int frame = 0; frame < 12; ++frame) {
        const auto result = tracker.update(
            makeDetection({
                cv::Rect(288, 292, 36, 72),
                cv::Rect(310, 292, 36, 72),
            }),
            TARGET_CLASS,
            true,
            1.0 / 30.0);
        require(result.hasTarget, "side-by-side crowd should keep a target");
        require(result.crowdMode, "side-by-side close candidates should enter crowd mode");
        require(result.trackId == trackId, "crowd-lock should not switch away from the visible current target");
        require(std::abs(result.aimPoint.x - first.aimPoint.x) < 8.0f,
                "crowd-lock should keep the original target point");
    }
}

void testVisibleOriginalIgnoresCloserNonOccludingTarget() {
    TargetTracker tracker(320.0f, 320.0f);
    const auto first = tracker.update(
        makeDetection({cv::Rect(220, 292, 40, 72)}),
        TARGET_CLASS, true, 0.0125);
    require(first.hasTarget, "original target should lock before non-occluding entrant test");
    const int trackId = first.trackId;

    for (int frame = 0; frame < 20; ++frame) {
        const auto result = tracker.update(
            makeDetection({
                cv::Rect(220, 292, 40, 72),
                cv::Rect(300, 292, 40, 72),
            }),
            TARGET_CLASS, true, 0.0125);
        require(result.hasTarget && result.trackId == trackId,
                "a visible original must not be stolen by a closer non-occluding target");
        require(result.selectionReason == TargetSelectionReason::None,
                "clear visible tracking must not report a target switch");
        require(std::abs(result.rawAimPoint.x - 240.0f) < 2.0f,
                "visible original identity must stay selected");
    }
}

void testCandidateOrderDoesNotChangeIdentity() {
    TargetTracker ordered(320.0f, 320.0f);
    TargetTracker reversed(320.0f, 320.0f);
    const auto firstOrdered = ordered.update(
        makeDetection({cv::Rect(220, 292, 40, 72)}),
        TARGET_CLASS, true, 0.0125);
    const auto firstReversed = reversed.update(
        makeDetection({cv::Rect(220, 292, 40, 72)}),
        TARGET_CLASS, true, 0.0125);
    require(firstOrdered.hasTarget && firstReversed.hasTarget,
            "both trackers should acquire the same initial target");

    for (int frame = 0; frame < 12; ++frame) {
        const cv::Rect original(220 + frame, 292, 40, 72);
        const cv::Rect distractor(340 - frame, 292, 40, 72);
        const auto left = ordered.update(
            makeDetection({original, distractor}), TARGET_CLASS, true, 0.0125);
        const auto right = reversed.update(
            makeDetection({distractor, original}), TARGET_CLASS, true, 0.0125);
        require(left.hasTarget && right.hasTarget,
                "candidate order test must keep a valid target");
        require(std::abs(left.rawAimPoint.x - right.rawAimPoint.x) < 0.01f,
                "one-to-one assignment must be invariant to detection array order");
    }
}

void testOccludingEntrantCreatesOneExplicitHandoff() {
    TargetTracker tracker(320.0f, 320.0f);
    const auto first = tracker.update(
        makeDetection({cv::Rect(260, 292, 40, 72)}),
        TARGET_CLASS,
        true,
        0.0125);
    require(first.hasTarget, "initial target should lock before occlusion test");
    const int trackId = first.trackId;
    int switchedTrackId = trackId;
    int explicitHandoffs = 0;

    for (int frame = 0; frame < 10; ++frame) {
        const int entrantX = 360 - frame * 14;
        const auto result = tracker.update(
            makeDetection({
                cv::Rect(260, 292, 40, 72),
                cv::Rect(entrantX, 292, 40, 72),
            }),
            TARGET_CLASS,
            true,
            0.0125);
        require(result.hasTarget, "occluding targets should keep a valid lock");
        if (result.selectionReason == TargetSelectionReason::OcclusionHandoff) {
            ++explicitHandoffs;
            require(result.previousTrackletId != result.selectedTrackletId,
                    "occlusion handoff must change the selected tracklet identity");
        }
        switchedTrackId = result.trackId;
    }
    require(explicitHandoffs == 1,
            "one entrant crossing the target must create exactly one explicit handoff");
    require(switchedTrackId != trackId,
            "occlusion handoff must create a new public track id");
}

void testDisappearedTargetSelectsNearestSuccessorAnchor() {
    TargetTracker tracker(320.0f, 320.0f);
    const auto first = tracker.update(
        makeDetection({cv::Rect(180, 280, 40, 80)}),
        TARGET_CLASS,
        true,
        0.0125);
    require(first.hasTarget, "initial target should lock before successor test");
    const int firstTrackId = first.trackId;

    for (int frame = 0; frame < 3; ++frame) {
        const auto visible = tracker.update(
            makeDetection({
                cv::Rect(180, 280, 40, 80),
                cv::Rect(110, 280, 40, 80),
                cv::Rect(280, 280, 40, 80),
            }),
            TARGET_CLASS, true, 0.0125);
        require(visible.trackId == firstTrackId,
                "visible original target must ignore a candidate nearer the crosshair");
    }

    TargetTracker::UpdateResult successor;
    for (int frame = 0; frame < 7; ++frame) {
        successor = tracker.update(
            makeDetection({
                cv::Rect(110, 280, 40, 80),
                cv::Rect(280, 280, 40, 80),
            }),
            TARGET_CLASS, true, 0.0125);
    }
    require(successor.hasTarget,
            "a stable visible successor should be selected after the 75 ms boundary");
    require(successor.trackId != firstTrackId,
            "successor selection must create a new track id");
    require(successor.selectionReason ==
                TargetSelectionReason::TargetDisappearedSuccessor,
            "the switch must be reported as an anchor-based successor selection");
    require(std::abs(successor.rawAimPoint.x - 130.0f) < 2.0f,
            "successor must be nearest the old target, not nearest the crosshair");
    require(successor.trackSwitchCount == 1,
            "successor selection should increment track switch count once");
}

void testEdgeCandidateDoesNotStealCenterTarget() {
    TargetTracker tracker(320.0f, 320.0f);
    const auto first = tracker.update(
        makeDetection({cv::Rect(300, 280, 40, 80)}),
        TARGET_CLASS,
        true,
        1.0 / 30.0);
    require(first.hasTarget, "center target should lock before edge test");
    const int trackId = first.trackId;

    const auto result = tracker.update(
        makeDetection({
            cv::Rect(300, 280, 40, 80),
            cv::Rect(0, 280, 80, 80),
        }),
        TARGET_CLASS,
        true,
        1.0 / 30.0);
    require(result.hasTarget, "center target should stay available with an edge candidate");
    require(result.trackId == trackId, "edge candidate should not steal a visible center target");
    require(std::abs(result.aimPoint.x - first.aimPoint.x) < 3.0f,
            "edge candidate should not move the aim point off the center target");
}

void testKalmanOutputsCorrectedStateAndObservationCount() {
    TargetTracker tracker(320.0f, 320.0f);
    const auto first = tracker.update(
        makeDetection({cv::Rect(290, 280, 40, 80)}),
        TARGET_CLASS, true, 0.0125);
    require(first.trackObservations == 1,
            "new track should begin with one valid observation");
    require(first.aimPoint == first.rawAimPoint,
            "new track must start exactly at its first detection");

    const auto second = tracker.update(
        makeDetection({cv::Rect(330, 280, 40, 80)}),
        TARGET_CLASS, true, 0.0125);
    require(second.trackObservations == 2,
            "corrected observations should be counted monotonically");
    require(std::abs(second.aimPoint.x - second.rawAimPoint.x) > 0.01f,
            "valid observed output should come from the Kalman corrected state");
}

void testKalmanConvergesAcrossMeasurementRatesAndSpeeds() {
    for (const int measurementHz : {60, 80, 120}) {
        for (const float speedPxS : {60.0f, 300.0f, 800.0f}) {
            TargetTracker tracker(320.0f, 320.0f);
            const double dt = 1.0 / measurementHz;
            const int frameCount = std::max(8, measurementHz / 5);
            int trackId = 0;
            TargetTracker::UpdateResult finalResult;
            for (int frame = 0; frame < frameCount; ++frame) {
                const float time = static_cast<float>(frame * dt);
                const float noise = frame % 2 == 0 ? -1.5f : 1.5f;
                const int centerX = static_cast<int>(std::lround(
                    250.0f + speedPxS * time + noise));
                finalResult = tracker.update(
                    makeDetection({
                        cv::Rect(centerX - 20, 280, 40, 80)}),
                    TARGET_CLASS, true, dt);
                require(finalResult.hasTarget,
                        "moving target should remain trackable across measurement rates");
                if (trackId == 0) trackId = finalResult.trackId;
                require(finalResult.trackId == trackId,
                        "steady moving target must not create false track switches");
            }
            require(finalResult.trackObservations == frameCount,
                    "every valid moving measurement should correct the same track");
            require(std::abs(
                        finalResult.aimPoint.x -
                        finalResult.rawAimPoint.x) < 18.0f,
                    "Kalman estimate should converge near moving detections");
        }
    }
}

void testFloatDetectionAndAimPointPreserveSubpixelCoordinates() {
    const cv::Rect2f box{284.25f, 272.50f, 19.50f, 37.25f};
    const cv::Point2f expected{294.0f, 291.125f};
    const cv::Point2f aimPoint = getAimPointForBox(box, true);
    require(std::abs(aimPoint.x - expected.x) < 1e-5f &&
                std::abs(aimPoint.y - expected.y) < 1e-5f,
            "float detection box must reach the aim point without rounding");

    Detector::Detection detection;
    detection.boxes.push_back(box);
    detection.label_id.push_back(TARGET_CLASS);
    detection.confidences.push_back(0.9f);
    detection.valid.push_back(0);
    TargetTracker tracker(320.0f, 320.0f);
    const auto result = tracker.update(detection, TARGET_CLASS, true, 0.0125);
    require(result.hasTarget && result.rawBox.x == box.x &&
                result.rawBox.y == box.y &&
                result.rawBox.width == box.width &&
                result.rawBox.height == box.height,
            "tracker must retain the floating-point detection geometry");
    require(std::abs(result.rawAimPoint.x - expected.x) < 1e-5f &&
                std::abs(result.rawAimPoint.y - expected.y) < 1e-5f,
            "tracker aim point must retain subpixel coordinates");
}

void testNative320TrackerMigrationPreservesPhysicalMotion() {
    const auto detectionAt = [](const float centerX, const float centerY) {
        Detector::Detection detection;
        detection.boxes.emplace_back(
            centerX - 10.25f, centerY - 20.50f, 20.50f, 41.0f);
        detection.label_id.push_back(TARGET_CLASS);
        detection.confidences.push_back(0.90f);
        detection.valid.push_back(0);
        return detection;
    };

    TargetTracker legacy(320.0f, 320.0f, 640.0f, 640.0f);
    TargetTracker native(160.0f, 160.0f, 320.0f, 320.0f);
    const std::vector<float> offsets{-40.0f, -30.0f, -20.0f, -10.0f,
                                     0.0f, 10.0f, 4.0f, -2.0f, -8.0f};
    const GameSettings settings = GameSettings::getSettings("cs2");
    for (const float offset : offsets) {
        const auto legacyResult = legacy.update(
            detectionAt(320.0f + offset, 312.0f),
            TARGET_CLASS, true, 0.0125);
        const auto nativeResult = native.update(
            detectionAt(160.0f + offset, 152.0f),
            TARGET_CLASS, true, 0.0125);
        require(legacyResult.hasTarget == nativeResult.hasTarget &&
                    legacyResult.trackId == nativeResult.trackId &&
                    legacyResult.associationStage == nativeResult.associationStage &&
                    legacyResult.measurementQuality == nativeResult.measurementQuality,
                "320 coordinate translation must preserve association outcomes");
        require(std::abs((legacyResult.rawAimPoint.x - 320.0f) -
                         (nativeResult.rawAimPoint.x - 160.0f)) < 1e-4f &&
                    std::abs((legacyResult.rawAimPoint.y - 320.0f) -
                         (nativeResult.rawAimPoint.y - 160.0f)) < 1e-4f,
                "translated raw aim deltas must remain physically identical");
        require(cv::norm(legacyResult.targetVelocityPxS -
                         nativeResult.targetVelocityPxS) < 1e-3f,
                "translated target velocity and direction must remain identical");

        const cv::Point2f legacyCounts = mapPixelsToCalibratedMouseCounts(
            {legacyResult.rawAimPoint.x - 320.0f,
             legacyResult.rawAimPoint.y - 320.0f},
            settings, 1.0f, 2560.0f, 1600.0f,
            AimMappingMode::AdaptiveResolution);
        const cv::Point2f nativeCounts = mapPixelsToCalibratedMouseCounts(
            {nativeResult.rawAimPoint.x - 160.0f,
             nativeResult.rawAimPoint.y - 160.0f},
            settings, 1.0f, 2560.0f, 1600.0f,
            AimMappingMode::AdaptiveResolution);
        require(cv::norm(legacyCounts - nativeCounts) < 1e-4f,
                "320 coordinate translation must preserve final mouse counts");
    }

    TargetTracker insideGate(160.0f, 160.0f, 320.0f, 320.0f);
    TargetTracker outsideGate(160.0f, 160.0f, 320.0f, 320.0f);
    const auto accepted = insideGate.update(
        detectionAt(265.0f, 160.0f), TARGET_CLASS, true, 0.0125);
    const auto rejected = outsideGate.update(
        detectionAt(275.0f, 160.0f), TARGET_CLASS, true, 0.0125);
    require(accepted.hasTarget && !rejected.hasTarget &&
                rejected.initialLockRadiusRejected,
            "native frame-relative initial lock radius must remain 110 model pixels");

    const cv::Point2f actualClientCounts = mapPixelsToCalibratedMouseCounts(
        {80.0f, 40.0f}, settings, 1.0f, 2560.0f, 1600.0f,
        AimMappingMode::AdaptiveResolution);
    const cv::Point2f invalidModelSizedFov = mapPixelsToCalibratedMouseCounts(
        {80.0f, 40.0f}, settings, 1.0f, 320.0f, 320.0f,
        AimMappingMode::AdaptiveResolution);
    require(cv::norm(actualClientCounts - invalidModelSizedFov) > 1.0f,
            "the 320 model crop must never substitute for full client FOV geometry");
}

void testCs2FourByThreeStretchMapping() {
    const GameSettings settings = GameSettings::getSettings("cs2");
    require(std::abs(settings.render_aspect_ratio - 4.0f / 3.0f) < 1e-6f,
            "CS2 render aspect ratio must be fixed to 4:3");

    constexpr float x = 100.0f;
    constexpr float y = 100.0f;
    const cv::Point2f mapped = mapScreenDeltaToMouseCommand(
        x, y, settings, 1.0f, 2560.0f, 1600.0f,
        AimMappingMode::AdaptiveResolution);
    const float verticalHalfFov = settings.field_radian;
    const float horizontalHalfFov = std::atan(
        std::tan(verticalHalfFov) * (4.0f / 3.0f));
    const float expectedX = std::atan2(
        x, 1280.0f / std::tan(horizontalHalfFov)) *
        settings.pixels_per_radian * settings.default_sensitivity;
    const float expectedY = std::atan2(
        y, 800.0f / std::tan(verticalHalfFov)) *
        settings.pixels_per_radian * settings.default_sensitivity;
    require(std::abs(mapped.x - expectedX) / std::abs(expectedX) < 0.01f,
            "4:3 stretched horizontal mapping error must stay below 1%");
    require(std::abs(mapped.y - expectedY) / std::abs(expectedY) < 0.01f,
            "stretched vertical mapping error must stay below 1%");

    const cv::Point2f halfSensitivity = mapScreenDeltaToMouseCommand(
        x, y, settings, 0.5f, 2560.0f, 1600.0f,
        AimMappingMode::AdaptiveResolution);
    require(std::abs(halfSensitivity.x / mapped.x - 2.0f) < 0.01f,
            "game sensitivity must affect only physical mouse-count calibration");
}

void testPresentTimestampValidation() {
    using Clock = std::chrono::steady_clock;
    const auto anchor = Clock::time_point(std::chrono::seconds(100));
    DesktopPresentClock clock(1000, 1000, anchor);
    Clock::time_point converted{};

    require(clock.convertAndValidate(0, anchor + std::chrono::seconds(2), converted) ==
                PresentTimestampStatus::Zero,
            "LastPresentTime == 0 must be classified as no desktop update");
    require(clock.convertAndValidate(1500, anchor + std::chrono::seconds(2), converted) ==
                PresentTimestampStatus::Valid,
            "valid QPC presentation time should convert");
    require(converted == anchor + std::chrono::milliseconds(500),
            "QPC conversion should preserve the presentation offset");
    require(clock.convertAndValidate(1500, anchor + std::chrono::seconds(2), converted) ==
                PresentTimestampStatus::NonMonotonic,
            "duplicate presentation times must be rejected");
    require(clock.convertAndValidate(4000, anchor + std::chrono::seconds(2), converted) ==
                PresentTimestampStatus::Future,
            "presentation times in the future must be rejected");
    require(clock.convertAndValidate(1600, anchor + std::chrono::seconds(2), converted) ==
                PresentTimestampStatus::Valid,
            "later valid presentation times should remain monotonic");
}

void testFramePacketOwnershipAndSingleSlotOverwrite() {
    static_assert(!std::is_copy_constructible_v<FramePacket>);
    static_assert(!std::is_copy_assignable_v<FramePacket>);
    static_assert(std::is_move_constructible_v<FramePacket>);

    std::uint64_t sequence = 0;
    CaptureResult noUpdate;
    noUpdate.status = CaptureStatus::NoDesktopUpdate;
    require(!makeFramePacket(std::move(noUpdate), sequence).has_value(),
            "pointer-only DXGI updates must not create FramePacket objects");
    require(sequence == 0, "discarded capture results must not consume a sequence");

    CaptureResult ready;
    ready.status = CaptureStatus::FrameReady;
    ready.frame = cv::Mat(320, 320, CV_8UC3, cv::Scalar(7, 8, 9));
    ready.info.regionWidth = 320;
    ready.info.regionHeight = 320;
    ready.accumulatedFrames = 3;
    auto packet = makeFramePacket(std::move(ready), sequence);
    require(packet.has_value() && packet->captureSequence == 1,
            "one accumulated DXGI result must create exactly one sequence");
    require(packet->accumulatedFrames == 3,
            "FramePacket should retain DXGI AccumulatedFrames metadata");

    LatestFrameSlot slot;
    require(slot.publish(std::move(*packet)), "first mailbox publish should succeed");

    CaptureResult newer;
    newer.status = CaptureStatus::FrameReady;
    newer.frame = cv::Mat(320, 320, CV_8UC3, cv::Scalar(17, 18, 19));
    newer.info.regionWidth = 320;
    newer.info.regionHeight = 320;
    auto newerPacket = makeFramePacket(std::move(newer), sequence);
    require(slot.publish(std::move(*newerPacket)), "newer mailbox publish should succeed");
    require(slot.overwriteCount() == 1, "capacity-one mailbox must count overwritten waiting frames");

    std::stop_source stopSource;
    auto popped = slot.waitAndPop(stopSource.get_token(), std::chrono::milliseconds(1));
    require(popped.status == LatestFrameSlot::WaitStatus::Frame && popped.packet.has_value(),
            "consumer should receive the newest waiting frame");
    require(popped.packet->captureSequence == 2,
            "mailbox overwrite must preserve only the newest sequence");
    require(popped.packet->frame.at<cv::Vec3b>(0, 0)[0] == 17,
            "moved cv::Mat storage must belong exclusively to the consumed packet");
    slot.close();
    auto closed = slot.waitAndPop(stopSource.get_token(), std::chrono::milliseconds(1));
    require(closed.status == LatestFrameSlot::WaitStatus::Closed,
            "closed mailbox must wake consumers without producing a frame");
}

struct SimulatedPipelineResult {
    int captured{0};
    int inferred{0};
    int overwritten{0};
    double capacityFps{0.0};
    double maxAgeMs{0.0};
    std::vector<int> inferredSequences;
};

SimulatedPipelineResult simulateCapacityOnePipeline(
    const double inputIntervalMs,
    const double inferDurationMs,
    const double durationMs) {
    SimulatedPipelineResult result;
    result.capacityFps = inferDurationMs > 0.0
                             ? 1000.0 / inferDurationMs
                             : 0.0;
    int waitingSequence = 0;
    int inFlightSequence = 0;
    double inFlightPresentMs = 0.0;
    double completionMs = std::numeric_limits<double>::infinity();
    double nextCaptureMs = 0.0;

    while (nextCaptureMs < durationMs || inFlightSequence != 0 || waitingSequence != 0) {
        const double nextEventMs = std::min(nextCaptureMs, completionMs);
        if (!std::isfinite(nextEventMs)) break;

        if (completionMs <= nextCaptureMs) {
            ++result.inferred;
            result.inferredSequences.push_back(inFlightSequence);
            result.maxAgeMs = std::max(result.maxAgeMs, completionMs - inFlightPresentMs);
            inFlightSequence = 0;
            completionMs = std::numeric_limits<double>::infinity();
            if (waitingSequence != 0) {
                inFlightSequence = waitingSequence;
                inFlightPresentMs = (waitingSequence - 1) * inputIntervalMs;
                waitingSequence = 0;
                completionMs = nextEventMs + inferDurationMs;
            }
            continue;
        }

        if (nextCaptureMs < durationMs) {
            const int sequenceId = ++result.captured;
            if (inFlightSequence == 0) {
                inFlightSequence = sequenceId;
                inFlightPresentMs = nextCaptureMs;
                completionMs = nextCaptureMs + inferDurationMs;
            } else {
                if (waitingSequence != 0) ++result.overwritten;
                waitingSequence = sequenceId;
            }
            nextCaptureMs += inputIntervalMs;
        } else {
            nextCaptureMs = std::numeric_limits<double>::infinity();
        }
    }
    return result;
}

void testCaptureInferenceRateSemantics() {
    const auto fast = simulateCapacityOnePipeline(12.5, 5.0, 1000.0);
    require(fast.captured == 80 && fast.inferred == 80,
            "80 Hz input with 5 ms inference should complete each fresh frame once");
    require(std::abs(fast.capacityFps - 200.0) < 0.001,
            "5 ms Detector::infer duration should report about 200 FPS capacity");
    require(fast.overwritten == 0, "fast inference should not overwrite mailbox frames");

    const auto slow = simulateCapacityOnePipeline(12.5, 20.0, 1000.0);
    require(slow.captured == 80, "slow inference must not throttle capture publication");
    require(slow.inferred >= 49 && slow.inferred <= 51,
            "80 Hz input with 20 ms inference should complete about 50 fresh frames");
    require(std::abs(slow.capacityFps - 50.0) < 0.001,
            "20 ms Detector::infer duration should report about 50 FPS capacity");
    require(slow.overwritten > 0, "slow inference must overwrite stale waiting frames instead of queueing");
    require(slow.maxAgeMs < 40.0, "capacity-one mailbox must keep target age bounded");
    for (size_t index = 1; index < slow.inferredSequences.size(); ++index) {
        require(slow.inferredSequences[index] > slow.inferredSequences[index - 1],
                "inferred capture sequences must be strictly increasing without repeats");
    }
}

void testGenerationRules() {
    require(isInferenceGenerationCurrent(7, 7, false, false),
            "matching active inference generation should be accepted");
    require(!isInferenceGenerationCurrent(7, 8, false, false),
            "generation change during inference must discard the result");
    require(!isInferenceGenerationCurrent(7, 7, true, false),
            "paused inference result must be discarded");
    require(!isInferenceGenerationCurrent(7, 7, false, true),
            "shutdown inference result must be discarded");

    AimSnapshot snapshot;
    snapshot.resetToken = 9;
    require(isAimSnapshotGenerationCurrent(snapshot, 9),
            "control should accept only the current generation snapshot");
    require(!isAimSnapshotGenerationCurrent(snapshot, 10),
            "old AimSnapshot generation must not produce mouse output");

    RuntimeState state(
        {"head", "enemy"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    const std::uint64_t initial = state.getResetToken();
    state.setPaused(true);
    const std::uint64_t paused = state.getResetToken();
    state.setPaused(false);
    const std::uint64_t resumed = state.getResetToken();
    require(paused == initial + 1 && resumed == paused + 1,
            "pause and resume transitions must each increment generation");
    require(state.setTarget("enemy"), "test target change should succeed");
    require(state.getResetToken() == resumed + 1,
            "target change must increment generation");
}

void testInferenceCapacityUsesCompleteInferDurations() {
    RuntimeState state(
        {"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    state.recordInferenceDuration(5.0);
    state.recordInferenceDuration(5.0);
    const RuntimePerformanceSummary summary = state.getPerformanceSummary();
    require(std::abs(summary.inferCapacityFps - 200.0) < 0.001,
            "two complete 5 ms Detector::infer calls should report 200 FPS capacity");
    require(std::abs(summary.inferTotalMsP50 - 5.0) < 0.001 &&
                std::abs(summary.inferTotalMsP95 - 5.0) < 0.001 &&
                std::abs(summary.inferTotalMsP99 - 5.0) < 0.001,
            "complete inference duration distribution should retain p50/p95/p99");
    require(summary.inferTotalSampleCount == 2 &&
                summary.performanceSampleLimit == 2048,
            "performance telemetry should expose its retained sample count and limit");
}

void testControlServerBindFailsSynchronously() {
    WSADATA wsaData{};
    require(WSAStartup(MAKEWORD(2, 2), &wsaData) == 0,
            "test WSAStartup should succeed");
    const SOCKET occupied = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    require(occupied != INVALID_SOCKET, "test should create an occupied socket");

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    require(bind(occupied, reinterpret_cast<const sockaddr *>(&address),
                 sizeof(address)) == 0,
            "test should bind an ephemeral loopback port");
    require(listen(occupied, 1) == 0, "test occupied socket should listen");
    int addressLength = sizeof(address);
    require(getsockname(occupied, reinterpret_cast<sockaddr *>(&address),
                        &addressLength) == 0,
            "test should resolve the occupied port");

    RuntimeState state(
        {"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    FakeDetector detector;
    auto server = ControlServerTestAccess::make(state, detector, ntohs(address.sin_port));
    bool threw = false;
    try {
        server.start();
    } catch (const std::exception &ex) {
        threw = std::string(ex.what()).find("Winsock error=") != std::string::npos;
    }
    require(threw, "ControlServer::start must synchronously report an occupied port");
    server.stop();
    closesocket(occupied);
    WSACleanup();
}

void testControlServerStopIsIdempotent() {
    RuntimeState state(
        {"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    FakeDetector detector;
    auto server = ControlServerTestAccess::make(state, detector, 0);
    require(server.boundPort() == 0, "Stopped server must not publish a port");
    server.start();
    const auto port = server.boundPort();
    require(port != 0 && port != 47639, "Dynamic server must publish a non-legacy port");
    const SOCKET client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    require(client != INVALID_SOCKET, "Dynamic port test socket creation failed");
    sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const auto connected = connect(client, reinterpret_cast<const sockaddr *>(&address), sizeof(address));
    closesocket(client);
    require(connected == 0, "Published dynamic port must accept a real loopback connection");
    server.stop();
    require(server.boundPort() == 0, "Stopped server must clear its published port");
    server.stop();
    server.start();
    require(server.boundPort() != 0 && server.boundPort() != 47639, "Restart must allocate a valid dynamic port");
    server.stop();
    auto legacyPort = ControlServerTestAccess::make(state, detector, 47639);
    bool rejected = false;
    try { legacyPort.start(); }
    catch (const std::runtime_error &error) {
        rejected = std::string(error.what()) == "CORE_CONTROL_LEGACY_PORT";
    }
    require(rejected && legacyPort.boundPort() == 0, "The v1 control port must be rejected before binding");
}

void testBenchmarkCapabilitiesPreserveTraceQueues() {
    RuntimeState state({"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    FakeDetector detector;
    auto server = ControlServerTestAccess::make(state, detector, 0);
    const auto session = state.startTrackingTraceSession();
    TrackingTraceRecord tracking;
    tracking.sessionId = session.sessionId;
    require(state.pushTrackingTrace(tracking), "tracking fixture queued");
    const auto capabilities = controlJson(server, TestJson{{"command", "get_benchmark_capabilities"}});
    require(capabilities.at("ok") == true && capabilities.at("schema") == "aime.v2.benchmark-collection.v1",
            "collection capabilities schema");
    const auto &fields = capabilities.at("fields");
    require(fields.size() == 5 && fields.at("tracking_trace").size() > 100
            && fields.at("selection_candidates").size() > 20 && fields.at("raw_input_trace").size() > 20,
            "compiled serializers expose complete fields even without live samples");
    require(state.isTrackingTraceRecording() && state.getTrackingTraceSessionId() == session.sessionId,
            "capability query preserves active session");
    const auto drain = state.drainTrackingTrace(1024);
    require(drain.records.size() == 1, "capability query must not consume queued samples");
    const auto rejected = controlJson(server, TestJson{{"command", "get_benchmark_capabilities"}, {"value", 1}});
    require(rejected.at("ok") == false, "capability query rejects unexpected payload fields");
}

void testBasicSettingsStatusPreservesFloatPrecision() {
    RuntimeState state({"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    FakeDetector detector;
    auto server = ControlServerTestAccess::make(state, detector, 0);
    for (const float value : {0.001234567f, 1.23456789f, (std::numeric_limits<float>::max)()}) {
        const auto reply = controlJson(server, TestJson{{"command", "set_game_sensitivity"}, {"value", value}});
        require(reply.at("ok").get<bool>() && reply.at("game_sensitivity").get<float>() == value,
                "sensitivity ack must round-trip the native float");
        require(state.getGameSensitivity() == value, "status formatting must preserve runtime sensitivity");
    }
    for (const float value : {0.50012345f, 1.123456789f, 1.49987654f}) {
        const auto reply = controlJson(server, TestJson{{"command", "set_tracking_strength"}, {"value", value}});
        require(reply.at("ok").get<bool>() && reply.at("tracking_strength").get<float>() == value,
                "strength ack must round-trip the native float");
        const auto status = controlJson(server, std::string("{\"command\":\"get_status\"}"));
        require(status.at("tracking_strength").get<float>() == value && state.getTrackingStrength() == value,
                "a subsequent read must preserve confirmed strength");
    }
}
void testPreviewLifecycleStateAndErrorProjection() {
    RuntimeState state(
        {"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    FakeDetector detector;
    auto server = ControlServerTestAccess::make(state, detector, 0);

    const std::string initial = ControlServerTestAccess::request(
        server, "{\"command\":\"get_status\"}");
    require(initial.find("\"preview_enabled\":false") != std::string::npos &&
                initial.find("\"preview_state\":\"disabled\"") !=
                    std::string::npos &&
                initial.find("\"preview_error\":\"\"") != std::string::npos,
            "disabled preview must expose an empty-error lifecycle state");

    const std::string enabled = ControlServerTestAccess::request(
        server, "{\"command\":\"set_preview_enabled\",\"value\":true}");
    require(enabled.find("\"preview_enabled\":true") != std::string::npos &&
                enabled.find("\"preview_state\":\"opening\"") !=
                    std::string::npos,
            "enabling preview must synchronously publish opening");
    state.setPreviewLifecycleState(DebugPreviewLifecycleState::WaitingFrame);
    const std::string waiting = ControlServerTestAccess::request(
        server, "{\"command\":\"get_status\"}");
    require(waiting.find("\"preview_state\":\"waiting_frame\"") !=
                std::string::npos,
            "an open window without a snapshot must publish waiting_frame");
    state.setPreviewLifecycleState(DebugPreviewLifecycleState::Rendering);
    const std::string rendering = ControlServerTestAccess::request(
        server, "{\"command\":\"get_status\"}");
    require(rendering.find("\"preview_state\":\"rendering\"") !=
                std::string::npos,
            "the first rendered snapshot must publish rendering");

    state.setPreviewFailure("synthetic \"draw\" failure");
    const std::string failed = ControlServerTestAccess::request(
        server, "{\"command\":\"get_status\"}");
    require(failed.find("\"preview_enabled\":false") != std::string::npos &&
                failed.find("\"preview_state\":\"error\"") !=
                    std::string::npos &&
                failed.find("\"preview_error\":\"synthetic \\\"draw\\\" failure\"") !=
                    std::string::npos,
            "preview failures must disable the switch and retain escaped error detail");

    state.setPreviewEnabled(true);
    const DebugPreviewRuntimeStatus reopened = state.getPreviewRuntimeStatus();
    require(reopened.state == DebugPreviewLifecycleState::Opening &&
                reopened.error.empty(),
            "reopening after an error must clear the latched preview error");
    state.setPreviewEnabled(false);
    const DebugPreviewRuntimeStatus disabled = state.getPreviewRuntimeStatus();
    require(disabled.state == DebugPreviewLifecycleState::Disabled &&
                disabled.error.empty(),
            "explicit disable must finish in disabled with no stale error");
}

void testRemovedDiagnosticRecordingCommandsAreUnsupported() {
    RuntimeState state(
        {"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    FakeDetector detector;
    auto server = ControlServerTestAccess::make(state, detector, 0);
    const std::string timestampEnabled = ControlServerTestAccess::request(
        server,
        "{\"command\":\"set_preview_show_benchmark_timestamp\",\"value\":true}");
    const std::string status = ControlServerTestAccess::request(
        server, "{\"command\":\"get_status\"}");
    require(timestampEnabled.find("\"ok\":true") != std::string::npos &&
                status.find("\"preview_show_benchmark_timestamp\":true") !=
                    std::string::npos,
            "Benchmark timestamp preview option must hot-update and round-trip");
    const std::string start = ControlServerTestAccess::request(
        server, "{\"command\":\"start_diagnostic_recording\",\"value\":\"D:\\\\unused\"}");
    const std::string stop = ControlServerTestAccess::request(
        server, "{\"command\":\"stop_diagnostic_recording\"}");
    require(start.find("\"ok\":false") != std::string::npos &&
                start.find("unsupported command") != std::string::npos &&
                stop.find("\"ok\":false") != std::string::npos &&
                stop.find("unsupported command") != std::string::npos,
            "removed diagnostic recording commands must fail as unsupported");
    require(!state.isShutdownRequested(),
            "removed diagnostic recording commands must not request shutdown");
}

void testTrackingParameterControlProtocolAndLockLifecycle() {
    RuntimeState state(
        {"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    FakeDetector detector;
    auto server = ControlServerTestAccess::make(state, detector, 0);

    const TestJson initial = controlJson(
        server, TestJson{{"command", "get_tracking_parameters"}});
    require(initial.value("ok", false) && initial.contains("parameters") &&
                initial["parameters"].is_object() &&
                initial["parameters"].size() == 133,
            "get_tracking_parameters must return the complete parameter object");
    for (const char *field : {"revision", "manifest_sha256", "profile_sha256",
                              "changed_parameters", "reset_scope", "errors",
                              "locked"}) {
        require(initial.contains(field),
                std::string("tracking response is missing field: ") + field);
    }
    const std::uint64_t initialRevision = initial.at("revision").get<std::uint64_t>();
    const std::string initialProfile = initial.at("profile_sha256").get<std::string>();

    TestJson changedParameters = initial.at("parameters");
    changedParameters["association.low_max_cost"] = 0.65;
    const TestJson applyRequest = {
        {"command", "apply_tracking_parameters"},
        {"base_revision", initialRevision},
        {"parameters", changedParameters},
        {"source", "protocol-test"}};
    const TestJson applied = controlJson(server, applyRequest);
    require(applied.value("ok", false) && applied.at("revision").get<std::uint64_t>() ==
                initialRevision + 1 &&
                std::find(applied.at("changed_parameters").begin(),
                          applied.at("changed_parameters").end(),
                          TestJson("association.low_max_cost")) !=
                    applied.at("changed_parameters").end() &&
                std::find(applied.at("reset_scope").begin(),
                          applied.at("reset_scope").end(), TestJson("tracker")) !=
                    applied.at("reset_scope").end() &&
                applied.at("profile_sha256").get<std::string>() != initialProfile,
            "a complete valid parameter package must apply atomically");
    const std::uint64_t appliedRevision = applied.at("revision").get<std::uint64_t>();

    TestJson staleRequest = applyRequest;
    staleRequest["base_revision"] = initialRevision;
    staleRequest["parameters"]["association.low_max_cost"] = 0.66;
    const TestJson stale = controlJson(server, staleRequest);
    require(!stale.value("ok", true) && hasProtocolError(stale, "revision_conflict") &&
                stale.at("revision").get<std::uint64_t>() == appliedRevision,
            "a stale base_revision must be rejected without changing the snapshot");

    TestJson invalidRange = applyRequest;
    invalidRange["base_revision"] = appliedRevision;
    invalidRange["parameters"] = changedParameters;
    invalidRange["parameters"]["association.low_max_cost"] = 100.0;
    const TestJson rangeRejected = controlJson(server, invalidRange);
    require(!rangeRejected.value("ok", true) &&
                hasProtocolError(rangeRejected, "out_of_range") &&
                rangeRejected.at("revision").get<std::uint64_t>() == appliedRevision,
            "an out-of-range package must leave the active snapshot unchanged");

    TestJson unknownParameter = applyRequest;
    unknownParameter["base_revision"] = appliedRevision;
    unknownParameter["parameters"] = changedParameters;
    unknownParameter["parameters"]["unknown.parameter"] = 1.0;
    const TestJson unknownRejected = controlJson(server, unknownParameter);
    require(!unknownRejected.value("ok", true) &&
                hasProtocolError(unknownRejected, "unknown_parameter") &&
                unknownRejected.at("revision").get<std::uint64_t>() == appliedRevision,
            "unknown parameters must be rejected atomically");

    TestJson missingParameter = applyRequest;
    missingParameter["base_revision"] = appliedRevision;
    missingParameter["parameters"] = changedParameters;
    missingParameter["parameters"].erase("association.low_max_cost");
    const TestJson missingRejected = controlJson(server, missingParameter);
    require(!missingRejected.value("ok", true) &&
                hasProtocolError(missingRejected, "missing_parameter") &&
                missingRejected.at("revision").get<std::uint64_t>() ==
                    appliedRevision,
            "an incomplete parameter object must be rejected atomically");

    TestJson wrongType = applyRequest;
    wrongType["base_revision"] = appliedRevision;
    wrongType["parameters"] = changedParameters;
    wrongType["parameters"]["association.low_max_cost"] = "0.66";
    const TestJson typeRejected = controlJson(server, wrongType);
    require(!typeRejected.value("ok", true) &&
                hasProtocolError(typeRejected, "type_mismatch") &&
                typeRejected.at("revision").get<std::uint64_t>() == appliedRevision,
            "incorrect JSON parameter types must be rejected atomically");

    TestJson duplicateRequest = applyRequest;
    duplicateRequest["base_revision"] = appliedRevision;
    std::string duplicateJson = duplicateRequest.dump();
    const std::string parametersPrefix = "\"parameters\":{";
    const std::size_t parametersStart = duplicateJson.find(parametersPrefix);
    require(parametersStart != std::string::npos,
            "test package must contain a parameters object");
    duplicateJson.insert(
        parametersStart + parametersPrefix.size(),
        "\"association.low_max_cost\":0.67,");
    const TestJson duplicateRejected = controlJson(server, duplicateJson);
    require(!duplicateRejected.value("ok", true) &&
                duplicateRejected.value("message", "").find("duplicate") !=
                    std::string::npos &&
                state.trackingConfig().snapshot()->revision() == appliedRevision,
            "duplicate JSON fields must be rejected before transaction commit");

    const TestJson malformed = controlJson(
        server, std::string("{\"command\":\"apply_tracking_parameters\","));
    require(!malformed.value("ok", true),
            "malformed JSON must be rejected");
    std::string invalidNumber = duplicateRequest.dump();
    const std::string validNumber = "\"association.low_max_cost\":0.65";
    const std::size_t numberPosition = invalidNumber.find(validNumber);
    require(numberPosition != std::string::npos,
            "test package must contain the selected numeric parameter");
    invalidNumber.replace(numberPosition, validNumber.size(),
                          "\"association.low_max_cost\":1e9999");
    const TestJson invalidNumberRejected = controlJson(server, invalidNumber);
    require(!invalidNumberRejected.value("ok", true) &&
                state.trackingConfig().snapshot()->revision() == appliedRevision,
            "overflowing JSON numbers must be rejected without changing the snapshot");
    std::string oversized = "{\"command\":\"get_status\",\"padding\":\"";
    oversized.append(64 * 1024, 'x');
    oversized += "\"}";
    const TestJson oversizedRejected = controlJson(server, oversized);
    require(!oversizedRejected.value("ok", true),
            "requests over the protocol size limit must be rejected");

    const std::uint32_t currentPid = GetCurrentProcessId();
    const TestJson lockRequest = {
        {"command", "lock_tracking_parameters"},
        {"session_id", "benchmark-session"},
        {"owner_pid", currentPid},
        {"lease_ms", 500}};
    const TestJson locked = controlJson(server, lockRequest);
    require(locked.value("ok", false) && locked.value("locked", false) &&
                locked.at("lock").at("session_id") == "benchmark-session" &&
                locked.at("lock").at("revision").get<std::uint64_t>() ==
                    appliedRevision,
            "a live owner must be able to acquire a bounded configuration lock");

    TestJson lockedApply = applyRequest;
    lockedApply["base_revision"] = appliedRevision;
    lockedApply["parameters"] = changedParameters;
    lockedApply["parameters"]["association.low_max_cost"] = 0.67;
    const TestJson applyWhileLocked = controlJson(server, lockedApply);
    require(!applyWhileLocked.value("ok", true) &&
                hasProtocolError(applyWhileLocked, "locked") &&
                applyWhileLocked.value("locked", false) &&
                state.trackingConfig().snapshot()->revision() == appliedRevision,
            "apply must remain forbidden while the Benchmark lock is active");
    const TestJson resetWhileLocked = controlJson(
        server, TestJson{{"command", "reset_tracking_parameters"},
                         {"base_revision", appliedRevision},
                         {"source", "protocol-test"}});
    require(!resetWhileLocked.value("ok", true) &&
                hasProtocolError(resetWhileLocked, "locked"),
            "reset must remain forbidden while the Benchmark lock is active");

    const TestJson wrongHeartbeat = controlJson(
        server, TestJson{{"command", "heartbeat_tracking_parameters_lock"},
                         {"session_id", "other-session"}});
    require(!wrongHeartbeat.value("ok", true) &&
                hasProtocolError(wrongHeartbeat, "lock_session_mismatch") &&
                wrongHeartbeat.value("locked", false),
            "a heartbeat from another session must not renew the lock");
    const TestJson heartbeat = controlJson(
        server, TestJson{{"command", "heartbeat_tracking_parameters_lock"},
                         {"session_id", "benchmark-session"}});
    require(heartbeat.value("ok", false) && heartbeat.value("locked", false),
            "the owning session must be able to renew its lease");
    const TestJson wrongUnlock = controlJson(
        server, TestJson{{"command", "unlock_tracking_parameters"},
                         {"session_id", "other-session"}});
    require(!wrongUnlock.value("ok", true) &&
                hasProtocolError(wrongUnlock, "lock_session_mismatch"),
            "a different session must not unlock the Benchmark lock");
    const TestJson unlocked = controlJson(
        server, TestJson{{"command", "unlock_tracking_parameters"},
                         {"session_id", "benchmark-session"}});
    require(unlocked.value("ok", false) && !unlocked.value("locked", true),
            "the owning session must be able to explicitly unlock");

    const TestJson timeoutLock = controlJson(
        server, TestJson{{"command", "lock_tracking_parameters"},
                         {"session_id", "timeout-session"},
                         {"owner_pid", currentPid}, {"lease_ms", 100}});
    require(timeoutLock.value("ok", false), "short lease lock must be accepted");
    std::this_thread::sleep_for(std::chrono::milliseconds(180));
    const TestJson afterTimeout = controlJson(
        server, TestJson{{"command", "get_tracking_parameters"}});
    require(!afterTimeout.value("locked", true),
            "an expired tracking parameter lease must release automatically");
    for (const int invalidLease : {99, 60001}) {
        const TestJson rejectedLease = controlJson(
            server, TestJson{{"command", "lock_tracking_parameters"},
                             {"session_id", "invalid-lease"},
                             {"owner_pid", currentPid},
                             {"lease_ms", invalidLease}});
        require(!rejectedLease.value("ok", true) &&
                    hasProtocolError(rejectedLease, "invalid_lease") &&
                    !rejectedLease.value("locked", true),
                "out-of-bounds tracking parameter leases must be rejected");
    }

    STARTUPINFOW startupInfo{};
    startupInfo.cb = sizeof(startupInfo);
    PROCESS_INFORMATION processInfo{};
    std::wstring commandLine =
        L"cmd.exe /d /s /c \"ping 127.0.0.1 -n 2 > nul\"";
    std::vector<wchar_t> mutableCommandLine(commandLine.begin(), commandLine.end());
    mutableCommandLine.push_back(L'\0');
    const BOOL created = CreateProcessW(
        nullptr, mutableCommandLine.data(), nullptr, nullptr, FALSE,
        CREATE_NO_WINDOW, nullptr, nullptr, &startupInfo, &processInfo);
    require(created != FALSE, "test owner process must start");
    const TestJson childLock = controlJson(
        server, TestJson{{"command", "lock_tracking_parameters"},
                         {"session_id", "child-session"},
                         {"owner_pid", processInfo.dwProcessId},
                         {"lease_ms", 5000}});
    const DWORD childWait = WaitForSingleObject(processInfo.hProcess, 5000);
    CloseHandle(processInfo.hThread);
    CloseHandle(processInfo.hProcess);
    require(childLock.value("ok", false) && childWait == WAIT_OBJECT_0,
            "a live auxiliary process must be accepted as lock owner");
    const TestJson afterOwnerExit = controlJson(
        server, TestJson{{"command", "get_tracking_parameters"}});
    require(!afterOwnerExit.value("locked", true),
            "owner process exit must release the tracking parameter lock");

    const TestJson current = controlJson(
        server, TestJson{{"command", "get_tracking_parameters"}});
    const std::uint64_t currentRevision = current.at("revision").get<std::uint64_t>();
    const TestJson reset = controlJson(
        server, TestJson{{"command", "reset_tracking_parameters"},
                         {"base_revision", currentRevision},
                         {"source", "protocol-test"}});
    require(reset.value("ok", false) &&
                reset.at("profile_sha256").get<std::string>() == initialProfile,
            "explicit reset must restore the complete default profile");
}

void testA14MeasurementNoiseAndBandwidthBounds() {
    const auto defaults = makeTrackingSnapshot({});
    const auto t0 = std::chrono::steady_clock::time_point{} +
                    std::chrono::seconds(1);
    const auto firstObservation = [&](
        const aimer::TrackingConfigSnapshotPtr &snapshot,
        const float boxHeight) {
        aimer::TrackingConfigScope scope(snapshot);
        GlobalMotionCompensatedObserver observer;
        return observer.observe(
            {4.0f, -2.0f}, t0, 32.0f, boxHeight, 0.8f,
            GlobalMotionResult{});
    };

    const auto smallBox = firstObservation(defaults, 16.0f);
    const auto referenceBox = firstObservation(defaults, 64.0f);
    require(smallBox.measurementAccepted && referenceBox.measurementAccepted &&
                std::abs(smallBox.positionVarianceX - 9.0f) < 1.0e-5f &&
                std::abs(smallBox.positionVarianceY - 4.0f) < 1.0e-5f &&
                std::abs(referenceBox.positionVarianceX - 2.25f) < 1.0e-5f &&
                std::abs(referenceBox.positionVarianceY - 1.0f) < 1.0e-5f,
            "A14 measurement-noise defaults must preserve the 16/64 px baseline");

    const auto measurementCandidate = makeTrackingSnapshot({
        {"observer.measurement_scale_max", 1.0},
        {"observer.measurement_std_x_base", 0.5},
        {"observer.measurement_std_y_base", 0.3},
    });
    const auto candidateSmallBox = firstObservation(
        measurementCandidate, 16.0f);
    require(candidateSmallBox.measurementAccepted &&
                std::abs(candidateSmallBox.positionVarianceX - 0.25f) <
                    1.0e-5f &&
                std::abs(candidateSmallBox.positionVarianceY - 0.09f) <
                    1.0e-5f,
            "the three approved measurement overrides must reach observer variance");

    const auto bandwidthFor = [](const aimer::TrackingConfigSnapshotPtr &snapshot) {
        aimer::TrackingConfigScope scope(snapshot);
        ContinuousAimController controller;
        controller.begin(1, {10.0f, 0.0f}, {}, 240.0f, 1.0f, 1.0f);
        return controller.bandwidth();
    };
    const float lowerClamped = bandwidthFor(makeTrackingSnapshot({
        {"control.normal_bandwidth_base", 0.0},
        {"control.normal_bandwidth_center_coefficient", 0.0},
    }));
    const float upperClamped = bandwidthFor(makeTrackingSnapshot({
        {"control.normal_bandwidth_base", 500.0},
        {"control.normal_bandwidth_center_coefficient", 0.0},
    }));
    require(std::abs(lowerClamped - 20.0f) < 0.01f &&
                std::abs(upperClamped - 70.0f) < 0.01f,
            "controller bandwidth must use the fixed 20/70 rad/s bounds");
}

int integrateControllerAtFrequency(const int controlHz) {
    ContinuousAimController controller;
    controller.begin(
        7, {10.0f, 0.0f}, {}, 100.0f, 1.0f, 0.0f);
    int cumulative = 0;
    const int steps = controlHz / 5;
    for (int index = 0; index < steps; ++index) {
        cumulative += controller.step(1.0 / controlHz).dx;
    }
    return cumulative;
}

void testContinuousControllerCurveAndTimeNormalization() {
    ContinuousAimController controller;
    controller.begin(
        1, {1.0f, 0.0f}, {}, 240.0f, 1.0f, 0.0f);
    const float outerBandwidth = controller.bandwidth();
    controller.begin(
        2, {1.0f, 0.0f}, {}, 120.0f, 1.0f, 0.0f);
    const float middleBandwidth = controller.bandwidth();
    controller.begin(
        3, {1.0f, 0.0f}, {}, 0.0f, 1.0f, 0.0f);
    const float centerBandwidth = controller.bandwidth();
    require(outerBandwidth < middleBandwidth &&
                middleBandwidth < centerBandwidth,
            "continuous lock strength must increase strictly toward center");

    controller.begin(
        4, {1.0f, 0.0f}, {}, 120.0f - 0.001f, 1.0f, 0.0f);
    const float before120 = controller.bandwidth();
    controller.begin(
        5, {1.0f, 0.0f}, {}, 120.0f + 0.001f, 1.0f, 0.0f);
    require(std::abs(controller.bandwidth() - before120) < 0.01f,
            "radial servo bandwidth must remain continuous");
    require(std::abs(centerBandwidth - 55.0f) < 0.01f &&
                outerBandwidth >= 50.0f && outerBandwidth < 50.01f,
            "v1.18.3 must use the reviewed 50 to 55 rad/s normal servo range");
    require(controller.dampingRatio() >= 1.08f &&
                controller.dampingRatio() <= 1.15f,
            "v1.18.3 normal damping must stay in the reviewed over-damped range");

    controller.begin(
        6, {1.0f, 0.0f}, {}, 60.0f, 0.5f, 0.0f);
    const float weak = controller.bandwidth();
    controller.begin(
        7, {1.0f, 0.0f}, {}, 60.0f, 1.5f, 0.0f);
    require(controller.bandwidth() > weak,
            "tracking strength must scale closed-loop bandwidth");

    const int total400 = integrateControllerAtFrequency(400);
    const int total500 = integrateControllerAtFrequency(500);
    const int total1000 = integrateControllerAtFrequency(1000);
    require(std::abs(total400 - total500) <= 2 &&
                std::abs(total500 - total1000) <= 2,
            "400/500/1000 Hz control must preserve total time-integrated output");

    const GameSettings settings = GameSettings::getSettings("cs2");
    constexpr float displayWidth = 2560.0f;
    constexpr float displayHeight = 1600.0f;
    const LocalMouseJacobian centerJacobian = resolveLocalMouseJacobian(
        {}, settings, 1.0f, displayWidth, displayHeight,
        AimMappingMode::AdaptiveResolution);
    require(std::abs(centerJacobian.xPxPerCount - 0.477f) < 0.01f &&
                std::abs(centerJacobian.yPxPerCount - 0.381f) < 0.01f,
            "runtime center Jacobian must match the measured v1.10 response");

    const LocalMouseJacobian outerJacobian = resolveLocalMouseJacobian(
        {300.0f, 300.0f}, settings, 1.0f,
        displayWidth, displayHeight,
        AimMappingMode::AdaptiveResolution);
    require(outerJacobian.xPxPerCount > centerJacobian.xPxPerCount &&
                outerJacobian.xPxPerCount <= centerJacobian.xPxPerCount * 1.301f &&
                outerJacobian.yPxPerCount > centerJacobian.yPxPerCount &&
                outerJacobian.yPxPerCount <= centerJacobian.yPxPerCount * 1.301f,
            "local Jacobian growth must be continuous and capped at 1.30x");

    LocalMouseJacobian previous = centerJacobian;
    for (int radius = 1; radius <= 320; ++radius) {
        const LocalMouseJacobian current = resolveLocalMouseJacobian(
            {static_cast<float>(radius), static_cast<float>(radius)},
            settings, 1.0f, displayWidth, displayHeight,
            AimMappingMode::AdaptiveResolution);
        require(current.xPxPerCount >= previous.xPxPerCount &&
                    current.yPxPerCount >= previous.yPxPerCount &&
                    current.xPxPerCount - previous.xPxPerCount < 0.001f &&
                    current.yPxPerCount - previous.yPxPerCount < 0.001f,
                "local Jacobian must remain continuous across the 640px crop");
        previous = current;
    }

    for (const cv::Point2f pixelError : {
             cv::Point2f{0.1f, -0.1f}, cv::Point2f{5.0f, -10.0f},
             cv::Point2f{20.0f, 20.0f}, cv::Point2f{320.0f, -320.0f}}) {
        const LocalMouseJacobian jacobian = resolveLocalMouseJacobian(
            pixelError, settings, 1.0f, displayWidth, displayHeight,
            AimMappingMode::AdaptiveResolution);
        const cv::Point2f counts = mapPixelsToCalibratedMouseCounts(
            pixelError, settings, 1.0f, displayWidth, displayHeight,
            AimMappingMode::AdaptiveResolution);
        const cv::Point2f reconstructed{
            counts.x * jacobian.xPxPerCount,
            counts.y * jacobian.yPxPerCount};
        require(std::abs(reconstructed.x - pixelError.x) <=
                    std::max(0.001f, std::abs(pixelError.x) * 0.01f) &&
                    std::abs(reconstructed.y - pixelError.y) <=
                    std::max(0.001f, std::abs(pixelError.y) * 0.01f),
                "pixel/count local-Jacobian round trip must stay within 1%");
    }

    const cv::Point2f command = mapPixelsToCalibratedMouseCounts(
        {}, settings, 1.0f,
        displayWidth, displayHeight,
        AimMappingMode::AdaptiveResolution);

    controller.reset();
    controller.begin(8, command, {}, 0.0f, 1.0f, 0.0f);
    int emitted = 0;
    for (int i = 0; i < 120; ++i) {
        const auto step = controller.step(0.002);
        emitted += std::abs(step.dx) + std::abs(step.dy);
    }
    require(emitted == 0, "exact zero error must not emit a synthetic mouse count");

    for (const float radialError : {0.1f, 0.5f, 1.0f, 5.0f, 20.0f}) {
        controller.reset();
        const cv::Point2f actualCommand = mapPixelsToCalibratedMouseCounts(
            {radialError, 0.0f}, settings, 1.0f,
            displayWidth, displayHeight,
            AimMappingMode::AdaptiveResolution);
        controller.begin(
            20 + static_cast<std::uint64_t>(radialError * 10.0f),
            actualCommand, {}, radialError, 1.0f, 0.0f);
        int scaledOutput = 0;
        bool continuousResponse = false;
        for (int i = 0; i < 200; ++i) {
            const auto step = controller.step(0.002);
            scaledOutput += std::abs(step.dx);
            continuousResponse = continuousResponse ||
                                 std::abs(step.currentRateX) > 1e-6f;
        }
        require(continuousResponse,
                "actual 0.1-20 px errors must enter the continuous controller");
        if (std::abs(actualCommand.x) >= 0.5f) {
            require(scaledOutput > 0,
                    "representable non-zero pixel errors must emit a mouse count");
        }
    }

    for (const float stepError : {1.0f, 5.0f, 20.0f, 100.0f}) {
        controller.reset();
        controller.begin(
            300 + static_cast<std::uint64_t>(stepError),
            {stepError, 0.0f}, {}, stepError, 1.0f, 0.0f);
        int previousSign = 0;
        int reversalCount = 0;
        for (int i = 0; i < 1000; ++i) {
            const int dx = controller.step(0.002).dx;
            const int sign = dx > 0 ? 1 : (dx < 0 ? -1 : 0);
            if (sign != 0) {
                if (previousSign != 0 && sign != previousSign) ++reversalCount;
                previousSign = sign;
            }
        }
        require(reversalCount <= 2,
                "1/5/20/100 count steps must not repeatedly reverse");
    }

    controller.reset();
    controller.begin(
        9, {10000.0f, 0.0f}, {}, 200.0f, 1.0f, 0.0f);
    const auto limited = controller.step(0.002);
    require(limited.accelerationLimited,
            "abnormal detection must be acceleration-limited immediately");
    bool reachedRateLimit = limited.rateLimited;
    for (int i = 0; i < 20 && !reachedRateLimit; ++i) {
        reachedRateLimit = controller.step(0.002).rateLimited;
    }
    require(reachedRateLimit,
            "sustained abnormal error must remain bounded by the rate limit");
    controller.cancel();
    const auto cancelled = controller.step(0.002);
    require(cancelled.dx == 0 && cancelled.dy == 0,
            "cancel must clear current rate and fractional residual immediately");

    require(!controller.step(0.002).coasting,
            "v1.13 controller must not restore the removed Coast path");
}

void testControllerTuningGmcAndReacquireLimits() {
    ContinuousAimController normal;
    normal.begin(1, {10.0f, 0.0f}, {1000.0f, 0.0f},
                 240.0f, 1.0f, 1.0f);
    require(std::abs(normal.bandwidth() - 50.0f) < 0.01f &&
                std::abs(normal.rateLimit() - 6000.0f) < 0.01f &&
                std::abs(normal.accelerationLimit() - 450000.0f) < 0.01f,
            "normal control must use the reviewed 50 rad/s and 6000/450000 limits");

    ContinuousAimController::Tuning fireTuning;
    fireTuning.fireGainBlend = 1.0f;
    normal.begin(2, {10.0f, 0.0f}, {1000.0f, 0.0f},
                 240.0f, 1.0f, 1.0f, false, false, true, fireTuning);
    require(std::abs(normal.bandwidth() - 56.0f) < 0.01f &&
                std::abs(normal.dampingRatio() - 1.12f) < 0.01f &&
                normal.fireGainEnabled(),
            "outer fire tuning must use 56 rad/s and 1.12 damping");
    normal.begin(3, {10.0f, 0.0f}, {1000.0f, 0.0f},
                 0.0f, 1.0f, 1.0f, false, false, true, fireTuning);
    require(std::abs(normal.bandwidth() - 62.0f) < 0.01f &&
                std::abs(normal.dampingRatio() - 1.20f) < 0.01f,
            "center fire tuning must use 62 rad/s and 1.20 damping");

    ContinuousAimController::Tuning reacquireTuning;
    reacquireTuning.reacquireGainEnabled = true;
    normal.updateTuning(reacquireTuning);
    require(normal.reacquireGainEnabled() &&
                std::abs(normal.rateLimit() - 6800.0f) < 0.01f &&
                std::abs(normal.accelerationLimit() - 540000.0f) < 0.01f,
            "reacquire tuning must use the reviewed 6800/540000 limits");

    ContinuousAimController gmcSuppressed;
    ContinuousAimController::Tuning noVelocity;
    noVelocity.gmcVelocityWeight = 0.0f;
    gmcSuppressed.begin(1, {10.0f, 0.0f}, {1000.0f, 0.0f},
                        10.0f, 1.0f, 1.0f,
                        false, false, true, noVelocity);
    const auto positionOnly = gmcSuppressed.step(0.002);
    require(std::abs(gmcSuppressed.desiredRate().x) < 0.001f &&
                positionOnly.positionServoTermX > 0.0f &&
                std::abs(positionOnly.velocityServoTermX) < 0.001f,
            "zero GMC weight must disable velocity feed-forward without disabling position servo");

    require(std::abs(computeGmcVelocityWeight(true, 0.20f) - 1.0f) < 0.001f &&
                std::abs(computeGmcVelocityWeight(true, 0.30f) - 0.5f) < 0.001f &&
                computeGmcVelocityWeight(true, 0.40f) == 0.0f &&
                computeGmcVelocityWeight(false, 0.10f) == 0.0f &&
                computeGmcVelocityWeight(
                    true, std::numeric_limits<float>::quiet_NaN()) == 0.0f,
            "GMC velocity weight must follow the reviewed 0.20/0.40 residual boundaries");
}

void testFireGainSchedulerWindowsAndImmediateDisqualification() {
    const auto t0 = std::chrono::steady_clock::time_point{} +
        std::chrono::seconds(1);
    const auto at = [&](const int milliseconds) {
        return t0 + std::chrono::milliseconds(milliseconds);
    };

    FireGainScheduler scheduler;
    require(!scheduler.update(at(0), false, true).enabled,
            "fire gain must remain disabled before a Mouse1 press edge");
    require(scheduler.update(at(1), true, true).blend == 1.0f,
            "Mouse1 press edge must start the fire gain burst");
    require(scheduler.update(at(50), false, true).blend == 1.0f &&
                scheduler.update(at(129), false, true).blend == 1.0f,
            "fire gain must remain full through the 80 ms release hold");
    const auto halfFade = scheduler.update(at(145), false, true);
    require(halfFade.enabled && std::abs(halfFade.blend - 0.5f) < 0.02f,
            "fire gain must linearly fade over 30 ms after the release hold");
    require(!scheduler.update(at(160), false, true).enabled,
            "fire gain fade must finish 30 ms after the hold window");

    scheduler.reset();
    require(scheduler.update(at(0), true, true).enabled &&
                scheduler.update(at(259), true, true).blend == 1.0f,
            "held Mouse1 must retain fire gain before the 260 ms burst cap");
    require(scheduler.update(at(275), true, true).enabled &&
                !scheduler.update(at(290), true, true).enabled &&
                !scheduler.update(at(300), true, true).enabled,
            "a held burst must fade out at 260 ms and stay disabled until release");
    require(!scheduler.update(at(310), false, true).enabled &&
                scheduler.update(at(320), true, true).enabled,
            "a new burst may start only after Mouse1 is released and pressed again");

    scheduler.reset();
    require(scheduler.update(at(0), true, true).enabled,
            "eligible press must start before disqualification test");
    require(!scheduler.update(at(10), true, false).enabled &&
                !scheduler.update(at(20), true, true).enabled,
            "ineligible state must immediately clear gain and must not restart while held");
    require(!scheduler.update(at(30), false, true).enabled &&
                scheduler.update(at(40), true, true).enabled,
            "eligibility recovery must wait for a new physical press edge");
}

void testTrackAgeAndControllerGainEligibility() {
    TargetTracker tracker(320.0f, 320.0f);
    const auto first = tracker.update(
        makeDetection({cv::Rect(292, 282, 40, 80)}),
        TARGET_CLASS, true, 0.010);
    require(first.hasTarget && std::abs(first.trackAgeMs) < 0.001f,
            "a newly published Track must start at zero milliseconds of age");
    const auto second = tracker.update(
        makeDetection({cv::Rect(294, 282, 40, 80)}),
        TARGET_CLASS, true, 0.050);
    require(second.trackId == first.trackId &&
                std::abs(second.trackAgeMs - 50.0f) < 0.01f,
            "public Track age must accumulate the real frame interval");
    const auto low = tracker.update(
        makeDetection({cv::Rect(296, 282, 40, 80)}, TARGET_CLASS, 0.45f),
        TARGET_CLASS, true, 0.020);
    require(low.lowConfidenceMatch &&
                std::abs(low.trackAgeMs - 70.0f) < 0.01f,
            "low-confidence continuation must preserve and advance public Track age");

    const auto switched = tracker.update(
        makeDetection({cv::Rect(292, 282, 40, 80)}, TARGET_CLASS + 1, 0.90f),
        TARGET_CLASS + 1, true, 0.010);
    require(switched.hasTarget && switched.trackId != first.trackId &&
                std::abs(switched.trackAgeMs) < 0.001f,
            "a new public Track after a target-class switch must restart Track age");

    const auto high = resolveControllerGainDecision(
        true, true, true, true, true, MeasurementQuality::High,
        false, true, 101.0, 500.0f, true, 0.30f);
    require(high.highMeasurementEligible && high.reacquireGainEnabled &&
                high.fireGainEligible &&
                std::abs(high.gmcVelocityWeight - 0.5f) < 0.001f,
            "eligible high measurement must enable reviewed reacquire and fire gates");
    const auto young = resolveControllerGainDecision(
        true, true, true, true, true, MeasurementQuality::High,
        false, true, 10.0, 119.0f, true, 0.20f);
    require(young.reacquireGainEnabled,
            "a high-confidence Track younger than 120 ms must enable reacquire limits");
    const auto mature = resolveControllerGainDecision(
        true, true, true, true, true, MeasurementQuality::High,
        false, true, 10.0, 120.0f, true, 0.20f);
    require(!mature.reacquireGainEnabled,
            "a mature small-error Track must remain on normal limits");
    const auto lowQuality = resolveControllerGainDecision(
        true, true, true, true, false, MeasurementQuality::Low,
        false, true, 200.0, 10.0f, true, 0.20f);
    require(!lowQuality.highMeasurementEligible &&
                !lowQuality.reacquireGainEnabled &&
                !lowQuality.fireGainEligible,
            "Low measurement must never enable reacquire or fire gain");
    const auto predicted = resolveControllerGainDecision(
        true, true, true, false, false, MeasurementQuality::Predicted,
        false, false, 200.0, 10.0f, true, 0.20f);
    require(!predicted.reacquireGainEnabled && !predicted.fireGainEligible,
            "Predicted measurement must never enable high gains");
    const auto ambiguous = resolveControllerGainDecision(
        true, true, true, true, true, MeasurementQuality::High,
        true, true, 200.0, 10.0f, true, 0.20f);
    require(!ambiguous.reacquireGainEnabled && !ambiguous.fireGainEligible,
            "identity ambiguity must immediately disable high gains");
    const auto invalidGmc = resolveControllerGainDecision(
        true, true, true, true, true, MeasurementQuality::High,
        false, true, 200.0, 10.0f, false, 0.0f);
    require(invalidGmc.reacquireGainEnabled &&
                !invalidGmc.fireGainEligible &&
                invalidGmc.gmcVelocityWeight == 0.0f,
            "invalid GMC must disable fire velocity enhancement without disabling position reacquire");
}

void testDefaultControllerTrajectoryGolden() {
    ContinuousAimController controller;
    controller.reset();
    cv::Point2f position{40.0f, -25.0f};
    std::string trace;
    for (int tick = 0; tick < 500; ++tick) {
        const cv::Point2f velocity = tick < 250
            ? cv::Point2f{80.0f, -35.0f} : cv::Point2f{-120.0f, 50.0f};
        if (tick % 5 == 0)
            controller.begin(static_cast<std::uint64_t>(tick / 5 + 1),
                position, velocity, std::hypot(position.x, position.y),
                0.85f, 0.7f, tick == 250, tick == 250);
        const double dt = tick % 3 == 0 ? 0.004 : 0.002;
        const auto result = controller.step(dt);
        position += velocity * static_cast<float>(dt)
            - cv::Point2f{static_cast<float>(result.dx), static_cast<float>(result.dy)};
        trace += TestJson::array({result.dx, result.dy, result.currentRateX,
            result.currentRateY, result.positionServoTermX, result.positionServoTermY,
            result.velocityServoTermX, result.velocityServoTermY,
            result.directionBrakeTickX, result.directionBrakeTickY,
            result.rateLimited, result.accelerationLimited}).dump();
    }
    require(aime::runtime::sha256Text(trace) ==
                "ff0350a086a1bbe59ffea9702d439860b92647c1c17bc9a6b9e30edb8336e610",
            "default axis settings must preserve every original controller tick");
}

void testAxisDemandRatiosAndIndependentDisable() {
    for (const bool xEnabled : {false, true}) {
        for (const bool yEnabled : {false, true}) {
            for (const float ratio : {0.5f, 1.0f, 1.5f}) {
                for (const float sign : {-1.0f, 1.0f}) {
                    ContinuousAimController reference;
                    ContinuousAimController axes;
                    reference.reset();
                    axes.reset();
                    ContinuousAimController::Tuning tuning;
                    tuning.xEnabled = xEnabled;
                    tuning.yEnabled = yEnabled;
                    tuning.xTrackingRatio = ratio;
                    tuning.yTrackingRatio = 2.0f - ratio;
                    const cv::Point2f position{1.5f * sign, -1.25f * sign};
                    const cv::Point2f velocity{-2.0f * sign, 3.0f * sign};
                    reference.begin(1, position, velocity, 8.0f, 0.8f, 0.7f);
                    axes.begin(1, position, velocity, 8.0f, 0.8f, 0.7f,
                        false, false, true, tuning);
                    require(axes.bandwidth() == reference.bandwidth() &&
                                axes.dampingRatio() == reference.dampingRatio(),
                            "axis controls must retain the shared bandwidth and damping");
                    for (int tick = 0; tick < 200; ++tick) {
                        const auto expected = reference.step(0.002);
                        const auto actual = axes.step(0.002);
                        require(!actual.rateLimited && !actual.accelerationLimited,
                                "linear ratio fixture must remain below shared safety limits");
                        require(std::abs(actual.currentRateX -
                                    (xEnabled ? expected.currentRateX * ratio : 0.0f)) < 0.005f &&
                                    std::abs(actual.currentRateY -
                                    (yEnabled ? expected.currentRateY * (2.0f - ratio) : 0.0f)) < 0.005f,
                                "ratios must scale calibrated position and velocity demand once");
                        require((xEnabled || (actual.dx == 0 && actual.positionServoTermX == 0.0f &&
                                    actual.velocityServoTermX == 0.0f)) &&
                                    (yEnabled || (actual.dy == 0 && actual.positionServoTermY == 0.0f &&
                                    actual.velocityServoTermY == 0.0f)),
                                "disabled axes must have zero output and servo state");
                    }
                }
            }
        }
    }
    ContinuousAimController controller;
    controller.reset();
    controller.begin(1, {100.0f, -100.0f}, {}, 140.0f, 1.0f, 0.8f);
    for (int tick = 0; tick < 8; ++tick) static_cast<void>(controller.step(0.002));
    const auto reversal = controller.begin(
        2, {-100.0f, 100.0f}, {}, 140.0f, 1.0f, 0.8f, true, true);
    require(reversal.x.brakeTriggered && reversal.y.brakeTriggered,
            "disable test must begin with real direction brake state");
    ContinuousAimController::Tuning disabled;
    disabled.xEnabled = false;
    controller.updateTuning(disabled);
    const auto oneAxis = controller.step(0.002);
    require(oneAxis.dx == 0 && oneAxis.currentRateX == 0.0f &&
                !oneAxis.directionBrakeTickX && oneAxis.directionBrakeTickY &&
                oneAxis.currentRateY != 0.0f,
            "disabling one axis must not clear the other axis's rate or brake state");
    disabled.yEnabled = false;
    controller.updateTuning(disabled);
    for (int tick = 0; tick < 20; ++tick) {
        const auto output = controller.step(0.002);
        require(output.dx == 0 && output.dy == 0 &&
                    output.currentRateX == 0.0f && output.currentRateY == 0.0f &&
                    !output.directionBrakeTickX && !output.directionBrakeTickY,
                "disable must clear braking, rate and sub-count residuals immediately");
    }
    controller.updateTuning({});
    const auto restored = controller.step(0.002);
    require(restored.dx == 0 && restored.dy == 0 &&
                restored.currentRateX == 0.0f && restored.currentRateY == 0.0f,
            "reenabling without a fresh sample must not replay disabled demand");
    controller.begin(3, {100.0f, -100.0f}, {}, 140.0f, 1.0f, 0.8f);
    const auto fresh = controller.step(0.002);
    require(fresh.dx > 0 && fresh.dy < 0, "fresh demand must restore both enabled axes");
    controller.cancel();
    const auto cancelled = controller.step(0.002);
    require(cancelled.dx == 0 && cancelled.dy == 0,
            "pause, stale target and failed dispatch cancellation must retain zero output");
    for (int tick = 0; tick < 40; ++tick) {
        ContinuousAimController::Tuning switching;
        switching.xEnabled = tick % 2 != 0;
        switching.yEnabled = tick % 4 >= 2;
        controller.begin(static_cast<std::uint64_t>(tick + 4),
            {100.0f, -100.0f}, {-50.0f, 75.0f}, 140.0f, 1.0f, 0.8f,
            true, true, true, switching);
        const auto output = controller.step(0.002);
        require((switching.xEnabled || (output.dx == 0 && output.currentRateX == 0.0f)) &&
                    (switching.yEnabled || (output.dy == 0 && output.currentRateY == 0.0f)),
                "rapid axis switching must not replay a disabled residual");
    }
}

void testTrackingDispatchUsesCurrentCommittedAxes() {
    RuntimeState state({"head", "body"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    state.setInputBackendAvailable(true);
    const auto original = state.trackingConfig().snapshot();
    int calls = 0;
    cv::Point dispatched{};
    const auto sink = [&](const int dx, const int dy) {
        ++calls;
        dispatched = {dx, dy};
        return true;
    };
    require(state.dispatchTrackingMovement(original->revision(), state.getResetToken(), state.outputPermissionSnapshot().revision, 8, -9, sink).dispatched()
                && calls == 1 && dispatched == cv::Point(8, -9),
            "default dispatch must preserve actual signed coordinates");
    auto values = original->values();
    values["control.x_enabled"] = false;
    auto changed = state.applyTrackingParameters(values, original->revision());
    require(changed.result.ok(), "axis disable must commit through the existing parameter transaction");
    require(!state.dispatchTrackingMovement(original->revision(), state.getResetToken(), state.outputPermissionSnapshot().revision, 8, -9, sink).dispatched()
                && calls == 1, "old revision must never dispatch after a new profile commits");
    auto current = changed.result.snapshot;
    require(state.dispatchTrackingMovement(current->revision(), state.getResetToken(), state.outputPermissionSnapshot().revision, 8, -9, sink).dispatched()
                && calls == 2 && dispatched == cv::Point(0, -9),
            "final dispatch must mask disabled axes even if its caller supplies stale movement");
    state.setPaused(true);
    require(!state.dispatchTrackingMovement(current->revision(), state.getResetToken(), state.outputPermissionSnapshot().revision, 8, -9, sink).dispatched(),
            "paused state must reject final dispatch");
    state.setPaused(false);
    const auto generation = state.getResetToken();
    require(state.setTarget("body") &&
                !state.dispatchTrackingMovement(current->revision(), generation, state.outputPermissionSnapshot().revision, 8, -9, sink).dispatched(),
            "old target generation must reject final dispatch");
    require(!state.dispatchTrackingMovement(current->revision(), state.getResetToken(), state.outputPermissionSnapshot().revision, 0, 0, sink).dispatched() &&
                !state.dispatchTrackingMovement(current->revision(), state.getResetToken(), state.outputPermissionSnapshot().revision, 8, -9, {}).dispatched() &&
                !state.dispatchTrackingMovement(current->revision(), state.getResetToken(), state.outputPermissionSnapshot().revision, 8, -9,
                    [](int, int) { return false; }).dispatched(),
            "zero movement, absent sink and failed driver must not report successful output");
    state.setInputBackendAvailable(true);

    std::promise<void> entered, release, updateStarted, updateCompleted;
    auto enteredFuture = entered.get_future();
    auto releaseFuture = release.get_future();
    auto startedFuture = updateStarted.get_future();
    auto completedFuture = updateCompleted.get_future();
    bool dispatchedBeforeCommit = false;
    bool committed = false;
    values["control.y_enabled"] = false;
    std::thread output([&] {
        dispatchedBeforeCommit = state.dispatchTrackingMovement(
            current->revision(), state.getResetToken(), state.outputPermissionSnapshot().revision, 8, -9, [&](int, int) {
                entered.set_value();
                return releaseFuture.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
            }).dispatched();
    });
    const bool reached = enteredFuture.wait_for(std::chrono::seconds(1)) == std::future_status::ready;
    std::thread update([&] {
        updateStarted.set_value();
        committed = state.applyTrackingParameters(values, current->revision()).result.ok();
        updateCompleted.set_value();
    });
    const bool started = startedFuture.wait_for(std::chrono::seconds(1)) == std::future_status::ready;
    const bool serialized = completedFuture.wait_for(std::chrono::milliseconds(20))
        == std::future_status::timeout;
    release.set_value();
    output.join();
    update.join();
    require(reached && started && serialized && dispatchedBeforeCommit && committed,
            "parameter publication must wait until the preceding physical dispatch completes");
    require(!state.dispatchTrackingMovement(state.trackingConfig().snapshot()->revision(),
                state.getResetToken(), state.outputPermissionSnapshot().revision, 8, -9, sink).dispatched(),
            "both disabled axes must reject output after their commit completes");
}

void testInputBackendOperationProtocolAndRetry() {
    using aime::runtime::InputBackend;
    using aime::runtime::NativeErrorDomain;
    RuntimeState state({"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    FakeDetector detector;
    auto server = ControlServerTestAccess::make(state, detector, 0);
    auto request = TestJson{{"command", "set_input_backend"}, {"backend", "logitech"},
        {"base_revision", 1}, {"operation_id", "retry.1"}, {"confirmed", false}};
    require(controlJson(server, request).at("error_code") == "INPUT_BACKEND_UNSUPPORTED",
        "control smoke without an input owner must reject backend operations");
    state.initializeInputBackendState({false, InputBackend::Logitech, "INPUT_DEVICE_NOT_FOUND",
        NativeErrorDomain::IbInputSimulator, static_cast<std::int64_t>(Send::Error::DeviceNotFound)}, {}, std::nullopt);
    const auto startup = controlJson(server, TestJson{{"command", "get_status"}}).at("input_backend");
    require(startup.at("requested_backend") == "logitech" && startup.at("active_backend") == "none"
        && startup.at("native_domain") == "IbInputSimulator" && startup.at("native_value") == "6"
        && startup.at("effect") == "unverified" && !state.outputPermissionSnapshot().permitsTracking(),
        "failed default Logitech initialization must remain queryable with its real native domain");
    request["base_revision"] = state.inputBackendSnapshot().revision;
    for (const auto backend : {"windows", "auto", "none"}) {
        auto invalid = request; invalid["backend"] = backend;
        require(controlJson(server, invalid).at("error_code") == "INPUT_OPERATION_INVALID",
            "only the two exact public backend values are valid");
    }
    auto windows = request; windows["backend"] = "windows_standard";
    require(controlJson(server, windows).at("error_code") == "INPUT_CONFIRMATION_REQUIRED",
        "Windows must have explicit current-request confirmation");
    auto bad = request; bad["confirmed"] = "true";
    require(controlJson(server, bad).at("error_code") == "INPUT_OPERATION_INVALID",
        "confirmation must be a boolean");
    bad = request; bad["operation_id"] = "bad id";
    require(controlJson(server, bad).at("error_code") == "INPUT_OPERATION_INVALID",
        "operation identifiers must be bounded and canonical");
    bad = request; bad["extra"] = true;
    require(controlJson(server, bad).at("error_code") == "INPUT_OPERATION_INVALID",
        "backend requests must reject unknown fields");
    const auto token = state.getResetToken();
    state.setPaused(true);
    const auto pausedToken = state.getResetToken();
    require(state.lockTrackingParameters("input-test-lock", GetCurrentProcessId(), 1000).ok,
        "the existing benchmark lease must be available for the boundary test");
    require(controlJson(server, request).at("error_code") == "INPUT_BENCHMARK_LOCKED",
        "backend operations must respect an active benchmark owner");
    require(state.unlockTrackingParameters("input-test-lock").ok, "the test must release its lease");
    require(controlJson(server, request).at("ok").get<bool>(), "Logitech retry must be accepted");
    const auto revision = state.inputBackendSnapshot().revision;
    require(controlJson(server, request).at("ok").get<bool>() && state.inputBackendSnapshot().revision == revision,
        "a repeated operation ID must be idempotent");
    auto competing = request; competing["operation_id"] = "retry.2";
    require(controlJson(server, competing).at("error_code") == "INPUT_OPERATION_BUSY",
        "at most one backend operation can be pending or running");
    const auto operation = state.takeInputBackendOperation();
    require(operation && !state.takeInputBackendOperation(), "the lifecycle owner must take an operation once");
    const auto switching = controlJson(server, TestJson{{"command", "get_input_backend_operation"},
        {"operation_id", "retry.1"}});
    require(switching.at("ok").get<bool>() && switching.at("input_backend").at("stage") == "switching"
        && switching.at("input_backend").at("operation").at("state") == "running",
        "status queries must remain available while initialization is running");
    const MouseInitializationResult failed{false, InputBackend::Logitech, "INPUT_DEVICE_OPEN_FAILED",
        NativeErrorDomain::IbInputSimulator, static_cast<std::int64_t>(Send::Error::DeviceOpenFailed)};
    require(!state.completeInputBackendOperation("old", failed, {}, std::nullopt),
        "an old operation cannot commit a current result");
    require(state.completeInputBackendOperation("retry.1", failed, {}, std::nullopt),
        "failure must commit its exact result");
    require(state.inputBackendSnapshot().active == InputBackend::None && state.isPaused()
        && state.getResetToken() == pausedToken && pausedToken > token
        && !state.outputPermissionSnapshot().permitsTracking(),
        "switch failure must preserve pause and stay closed without fallback or algorithm reset");
    request["operation_id"] = "retry.2";
    require(controlJson(server, request).at("error_code") == "INPUT_REVISION_STALE",
        "completed operations must make previous state revisions stale");
    request["base_revision"] = state.inputBackendSnapshot().revision;
    request["backend"] = "windows_standard"; request["confirmed"] = true;
    require(controlJson(server, request).at("ok").get<bool>(), "explicit Windows choice must be accepted");
    require(state.takeInputBackendOperation().has_value(), "Windows operation must reach the same owner");
    const MouseInitializationResult ready{true, InputBackend::Windows, {}, NativeErrorDomain::IbInputSimulator, 0};
    require(state.completeInputBackendOperation("retry.2", ready, "Windows Standard Input", std::nullopt),
        "successful explicit selection must commit");
    require(state.isPaused() && state.inputBackendSnapshot().effect == "unverified"
        && state.inputBackendSnapshot().active == InputBackend::Windows && state.getResetToken() == pausedToken,
        "initialization success cannot imply effect verification or resume control");
    require(!state.completeInputBackendOperation("retry.1", failed, {}, std::nullopt)
        && state.inputBackendSnapshot().active == InputBackend::Windows,
        "an older completion cannot overwrite the new backend");
    require(controlJson(server, TestJson{{"command", "get_input_backend_operation"},
        {"operation_id", "retry.1"}}).at("error_code") == "INPUT_OPERATION_UNKNOWN",
        "bounded operation storage must not return a new result for an old ID");
    state.setPaused(false);
    const auto config = state.trackingConfig().snapshot();
    require(state.dispatchTrackingMovement(config->revision(), state.getResetToken(),
        state.outputPermissionSnapshot().revision, 2, -3, [](int, int) { return true; }).dispatched()
        && state.inputBackendSnapshot().effect == "api_accepted",
        "successful nonzero API dispatch must report only API acceptance");
    require(state.dispatchTrackingMovement(config->revision(), state.getResetToken(),
        state.outputPermissionSnapshot().revision, 2, -3, [](int, int) { return false; }).status == TrackingDispatchStatus::DriverRejected
        && state.inputBackendSnapshot().code == "INPUT_DISPATCH_FAILED"
        && !state.outputPermissionSnapshot().permitsTracking(),
        "API rejection must invalidate input state and close output atomically");
}

void testInputBackendShutdownAndDispatchBoundary() {
    using aime::runtime::InputBackend;
    using aime::runtime::NativeErrorDomain;
    RuntimeState state({"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    const MouseInitializationResult ready{true, InputBackend::Logitech, {}, NativeErrorDomain::IbInputSimulator, 0};
    state.initializeInputBackendState(ready, "Logitech", std::nullopt);
    const auto config = state.trackingConfig().snapshot();
    const auto permission = state.outputPermissionSnapshot();
    const auto token = state.getResetToken();
    std::promise<void> entered, release;
    auto released = release.get_future();
    auto dispatch = std::async(std::launch::async, [&] {
        return state.dispatchTrackingMovement(config->revision(), token, permission.revision,
            4, 3, [&](int, int) { entered.set_value(); released.wait(); return true; });
    });
    entered.get_future().wait();
    std::promise<void> attempting;
    InputBackendOperation operation{"switch.1", InputBackend::Logitech, state.inputBackendSnapshot().revision, false};
    auto queued = std::async(std::launch::async, [&] { attempting.set_value(); return state.queueInputBackendOperation(operation); });
    attempting.get_future().wait();
    const auto waiting = queued.wait_for(std::chrono::milliseconds(20));
    release.set_value();
    require(dispatch.get().dispatched() && queued.get().empty() && waiting == std::future_status::timeout,
        "backend acceptance must wait for the previous dispatch protected boundary");
    require(!state.outputPermissionSnapshot().permitsTracking() && state.takeInputBackendOperation(),
        "the accepted switch must revoke output before the owner starts initialization");
    int calls = 0;
    const auto stale = state.dispatchTrackingMovement(config->revision(), token, permission.revision,
        4, 3, [&](int, int) { ++calls; return true; });
    require(stale.status == TrackingDispatchStatus::StalePlan && calls == 0,
        "old planned movements cannot be dispatched during a switch");
    state.requestShutdown();
    require(!state.completeInputBackendOperation("switch.1", ready, "Logitech", std::nullopt)
        && state.inputBackendSnapshot().operation->state == "cancelled"
        && !state.outputPermissionSnapshot().permitsTracking() && !state.takeInputBackendOperation(),
        "shutdown must cancel the operation and prevent late initialization reopening output");
    RuntimeState pending({"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    pending.initializeInputBackendState(ready, "Logitech", std::nullopt);
    require(pending.queueInputBackendOperation({"pending.1", InputBackend::Logitech,
        pending.inputBackendSnapshot().revision, false}).empty(), "pending shutdown fixture must accept");
    pending.requestShutdown();
    const auto cancelledRevision = pending.outputPermissionSnapshot().revision;
    pending.requestShutdown();
    require(!pending.takeInputBackendOperation() && pending.inputBackendSnapshot().operation->state == "cancelled"
        && pending.outputPermissionSnapshot().revision == cancelledRevision
        && pending.queueInputBackendOperation({"pending.2", InputBackend::Logitech,
            pending.inputBackendSnapshot().revision, false}) == "INPUT_SHUTDOWN",
        "pending operations and duplicate shutdown must remain cancelled without starting the DLL");
}

void testControlledInputVerificationProtocol() {
    using aime::runtime::InputBackend;
    using aime::runtime::NativeErrorDomain;
    RuntimeState state({"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    const MouseInitializationResult ready{true, InputBackend::Windows, {}, NativeErrorDomain::IbInputSimulator, 0};
    state.initializeInputBackendState(ready, "Windows Standard Input", std::nullopt);
    FakeDetector detector;
    auto server = ControlServerTestAccess::make(state, detector, 0);
    auto request = TestJson{{"command", "verify_current_input"}, {"operation_id", "verify.1"},
        {"base_revision", state.inputBackendSnapshot().revision}, {"diagnostic_window", 123},
        {"process_id", GetCurrentProcessId()}};
    require(controlJson(server, request).at("error_code") == "INPUT_VERIFICATION_REJECTED",
        "input verification requires pause without changing that preference");
    state.setPaused(true);
    auto invalid = request; invalid["process_id"] = std::uint64_t{1} << 32;
    require(controlJson(server, invalid).at("error_code") == "INPUT_OPERATION_INVALID",
        "verification cannot accept overflowing process identifiers");
    require(controlJson(server, request).at("ok").get<bool>(),
        "current Windows verification must not request backend initialization or confirmation again");
    const auto accepted = controlJson(server, TestJson{{"command", "get_status"}}).at("input_backend");
    require(accepted.at("stage") == "verifying" && accepted.at("operation").at("kind") == "verify_input"
        && !state.outputPermissionSnapshot().permitsTracking(), "verification must close normal tracking output");
    require(state.takeInputBackendOperation().has_value(), "verification must use the lifecycle owner");
    int calls = 0;
    auto result = state.dispatchInputVerification("verify.1", [] { return false; }, [&] { ++calls; return true; });
    require(result.status == TrackingDispatchStatus::Blocked && calls == 0,
        "an unsafe diagnostic window must never reach the input API");
    result = state.dispatchInputVerification("verify.1", [] { return true; }, [&] { ++calls; return true; });
    require(result.dispatched() && calls == 1, "a guarded explicit diagnostic may dispatch while paused");
    const MouseInitializationResult observed{true, InputBackend::Windows, "INPUT_DESKTOP_OBSERVED", NativeErrorDomain::None, {}};
    require(state.completeInputBackendOperation("verify.1", observed, "Windows Standard Input", {}, "desktop_observed")
        && state.inputBackendSnapshot().effect == "desktop_observed" && state.isPaused(),
        "observed evidence must commit without changing backend or pause");
    request["operation_id"] = "verify.2"; request["base_revision"] = state.inputBackendSnapshot().revision;
    require(controlJson(server, request).at("ok").get<bool>() && state.takeInputBackendOperation(),
        "next diagnostic fixture must be running");
    require(controlJson(server, TestJson{{"command", "cancel_input_verification"},
        {"operation_id", "verify.2"}}).at("ok").get<bool>() && state.inputBackendSnapshot().operation->state == "cancelling",
        "running cancellation must retain ownership until cursor recovery finishes");
    require(!state.dispatchInputVerification("verify.2", [] { return true; }, [&] { ++calls; return true; }).dispatched()
        && calls == 1, "cancelled verification cannot inject another displacement");
    require(state.queueInputBackendOperation({"switch.during.verify", InputBackend::Logitech,
        state.inputBackendSnapshot().revision, false}) == "INPUT_OPERATION_BUSY",
        "backend initialization cannot overlap diagnostic recovery");
    const MouseInitializationResult uncertain{true, InputBackend::Windows, "INPUT_EFFECT_INCONCLUSIVE", NativeErrorDomain::None, {}};
    require(state.completeInputBackendOperation("verify.2", uncertain, "Windows Standard Input", {}, "inconclusive")
        && state.inputBackendSnapshot().operation->state == "cancelled" && state.isPaused(),
        "cancelled observation must release ownership and preserve pause");
    request["operation_id"] = "verify.3"; request["base_revision"] = state.inputBackendSnapshot().revision;
    require(controlJson(server, request).at("ok").get<bool>(), "pending verification fixture must be accepted");
    require(controlJson(server, TestJson{{"command", "cancel_input_verification"},
        {"operation_id", "verify.3"}}).at("ok").get<bool>() && !state.takeInputBackendOperation()
        && state.inputBackendSnapshot().stage == "ready", "pending cancellation must not start native work");
    request["operation_id"] = "verify.4"; request["base_revision"] = state.inputBackendSnapshot().revision;
    require(controlJson(server, request).at("ok").get<bool>() && state.takeInputBackendOperation(),
        "configuration change fixture must be running");
    const auto config = state.trackingConfig().snapshot();
    auto values = config->values(); values["control.x_enabled"] = false;
    require(state.applyTrackingParameters(values, config->revision()).result.ok(), "fixture configuration must commit");
    require(state.dispatchInputVerification("verify.4", [] { return true; }, [&] { ++calls; return true; }).reason
        == "verification_configuration_changed" && calls == 1,
        "configuration changes must abort a diagnostic at its final dispatch boundary");
    require(state.completeInputBackendOperation("verify.4", uncertain, "Windows Standard Input", {}, "inconclusive"),
        "aborted configuration fixture must finish safely");
    request["operation_id"] = "verify.5"; request["base_revision"] = state.inputBackendSnapshot().revision;
    require(controlJson(server, request).at("ok").get<bool>() && state.takeInputBackendOperation(),
        "API rejection fixture must be running");
    require(state.dispatchInputVerification("verify.5", [] { return true; }, [&] { ++calls; return false; }).status
        == TrackingDispatchStatus::DriverRejected && calls == 2, "only actual API rejection is a dispatch failure");
    const MouseInitializationResult rejected{false, InputBackend::Windows, "INPUT_DISPATCH_FAILED", NativeErrorDomain::None, {}};
    require(state.completeInputBackendOperation("verify.5", rejected, "Windows Standard Input", {}, "inconclusive")
        && state.inputBackendSnapshot().stage == "unavailable" && state.inputBackendSnapshot().active == InputBackend::Windows
        && !state.outputPermissionSnapshot().permitsTracking() && state.isPaused(),
        "diagnostic dispatch failure must close output and retain the actually selected backend without fallback");
    const auto activity = state.getRawInputActivityRevision();
    state.pushRawInputTrace(RawInputTraceRecord{});
    require(state.getRawInputActivityRevision() == activity + 1,
        "activity evidence must remain available without starting or consuming a trace session");
}

void testTrackingOutputPermissionReasonsAndRevisions() {
    RuntimeState state({"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    const auto config = state.trackingConfig().snapshot();
    const auto generation = state.getResetToken();
    int calls = 0;
    const auto sink = [&](int dx, int dy) { ++calls; return dx == 8 && dy == -9; };
    const auto dispatch = [&](std::uint64_t permission) {
        const auto boundary = state.outputPermissionSnapshot();
        return state.dispatchTrackingMovement(config->revision(), generation, permission, 8, -9, sink,
            boundary.captureSequenceFloor + 1, boundary.frameNotBefore + std::chrono::nanoseconds(1));
    };
    bool triggerDown = false;
    state.setKeyTrackingQueries({[&](int key) { return key == VK_F10 && triggerDown; },
        [](const CaptureRuntimeStatus &) { return KeyTrackingFocus{10, 20, true}; }});
    state.setRawInputMonitorStatus(true, {});
    state.setTriggerInputMonitorStatus(true, {});
    auto permission = state.outputPermissionSnapshot();
    auto result = dispatch(permission.revision);
    require(!permission.permitsTracking() && result.status == TrackingDispatchStatus::Blocked
        && result.reason == "input_backend_unavailable" && result.errorCode.empty() && calls == 0,
        "uninitialized backend must block without claiming a driver failure");
    state.setInputBackendAvailable(true);
    result = dispatch(permission.revision);
    require(result.status == TrackingDispatchStatus::StalePlan && result.errorCode.empty() && calls == 0,
        "backend changes must invalidate previously planned output");
    permission = state.outputPermissionSnapshot();
    require(dispatch(permission.revision).dispatched() && calls == 1,
        "disabled new features must preserve the existing signed output");
    state.setInputBackendAvailable(true);
    require(state.outputPermissionSnapshot().revision == permission.revision,
        "unchanged permission state must not invalidate a plan");
    require(state.configureKeyTracking(true, "F10"), "valid trigger configuration must succeed");
    state.synchronizeKeyTracking();
    permission = state.outputPermissionSnapshot();
    result = dispatch(permission.revision);
    require(result.status == TrackingDispatchStatus::Blocked && result.reason == "trigger_not_held"
        && result.errorCode.empty() && calls == 1, "unheld trigger is a normal output block");
    triggerDown = true;
    state.onTrackingKeyEvent(VK_F10, true);
    permission = state.outputPermissionSnapshot();
    require(dispatch(permission.revision).dispatched() && calls == 2, "held permission must permit fresh output");
    state.setPreviewOutputSafe(false);
    result = dispatch(state.outputPermissionSnapshot().revision);
    require(result.status == TrackingDispatchStatus::Blocked && result.reason == "preview_output_unsafe"
        && result.errorCode.empty() && calls == 2, "preview protection must not dispatch or claim driver failure");
    state.setPreviewOutputSafe(true);
    result = dispatch(permission.revision);
    require(result.status == TrackingDispatchStatus::StalePlan && result.reason == "permission_revision_changed"
        && calls == 2, "revoked then restored permission must never replay an older plan");
    require(state.configureKeyTracking(false, "none"), "key tracking disable must succeed");
    require(dispatch(state.outputPermissionSnapshot().revision).dispatched() && calls == 3,
        "turning off key tracking must restore the original output condition");
    const auto beforeFailure = state.outputPermissionSnapshot();
    result = state.dispatchTrackingMovement(config->revision(), generation, beforeFailure.revision, 8, -9,
        [&](int, int) { ++calls; return false; }, beforeFailure.captureSequenceFloor + 1,
        beforeFailure.frameNotBefore + std::chrono::nanoseconds(1));
    require(result.status == TrackingDispatchStatus::DriverRejected && result.errorCode == "INPUT_DISPATCH_FAILED"
        && !state.outputPermissionSnapshot().inputBackendAvailable && calls == 4,
        "only driver rejection may report dispatch failure and it must close output permission");
    result = dispatch(state.outputPermissionSnapshot().revision);
    require(result.status == TrackingDispatchStatus::Blocked && result.errorCode.empty() && calls == 4,
        "a rejected backend must stay closed until explicitly made available");
    require(state.getResetToken() == generation && state.trackingConfig().snapshot()->revision() == config->revision()
        && state.trackingConfig().snapshot()->profileSha256() == config->profileSha256(),
        "permission changes must not reset the algorithm or modify the profile");
}

void testPreviewProtectionRequiresFreshFrames() {
    RuntimeState state({"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    state.setInputBackendAvailable(true);
    const auto profile = state.trackingConfig().snapshot();
    const auto generation = state.getResetToken();
    state.noteCapturedFrame(10);
    int calls = 0;
    const auto dispatch = [&](std::uint64_t sequence, std::chrono::steady_clock::time_point captured) {
        return state.dispatchTrackingMovement(profile->revision(), generation,
            state.outputPermissionSnapshot().revision, 8, -9, [&](int, int) { ++calls; return true; }, sequence, captured);
    };
    const auto originalTime = std::chrono::steady_clock::now();
    require(dispatch(10, originalTime).dispatched(), "baseline without preview protection");
    for (const auto protection : {PreviewOutputProtection::Dragging, PreviewOutputProtection::Overlap,
                                 PreviewOutputProtection::CaptureUnknown}) {
        state.setPreviewOutputProtection(protection);
        const auto unsafe = state.outputPermissionSnapshot();
        const int before = calls;
        require(!unsafe.permitsTracking() && !dispatch(11, originalTime).dispatched() && calls == before,
            "preview geometry must synchronously revoke output without moving or pausing");
        state.setPreviewOutputProtection(PreviewOutputProtection::Safe);
        const auto boundary = state.outputPermissionSnapshot();
        require(boundary.captureSequenceFloor == 10 && !boundary.acceptsFrame(10, originalTime)
            && !dispatch(10, boundary.frameNotBefore + std::chrono::nanoseconds(1)).dispatched()
            && !dispatch(11, boundary.frameNotBefore).dispatched(),
            "safe geometry must reject both old sequences and pre-boundary presentation times");
        const auto fresh = boundary.frameNotBefore + std::chrono::nanoseconds(1);
        require(dispatch(11, fresh).dispatched(), "fresh safe frame did not restore output");
        const auto stable = state.outputPermissionSnapshot();
        state.setPreviewOutputProtection(PreviewOutputProtection::Safe);
        require(state.outputPermissionSnapshot().revision == stable.revision, "same geometry should not reset demand");
    }
    CaptureRuntimeStatus capture;
    capture.windowHandle = 30; capture.windowPid = 40;
    capture.desktopCaptureRegion = {0, 0, 320, 320};
    capture.outputDesktopRegion = {0, 0, 1920, 1080};
    state.setCaptureStatus(capture);
    auto boundary = state.outputPermissionSnapshot();
    require(!dispatch(11, originalTime).dispatched() && dispatch(11, boundary.frameNotBefore + std::chrono::nanoseconds(1)).dispatched(),
        "capture identity change must wait for a new frame");
    const auto same = boundary.revision;
    state.setCaptureStatus(capture);
    require(state.outputPermissionSnapshot().revision == same, "capture status polling must not advance safety boundary");
    capture.desktopCaptureRegion.left = 80;
    state.setCaptureStatus(capture);
    require(state.outputPermissionSnapshot().revision > same, "capture crop movement must advance safety boundary");

    bool down = false;
    KeyTrackingFocus focus{50, 60, true};
    state.setKeyTrackingQueries({[&](int key) { return key == VK_F10 && down; },
        [&](const CaptureRuntimeStatus &) { return focus; }});
    state.setRawInputMonitorStatus(true, {}); state.setTriggerInputMonitorStatus(true, {});
    require(state.configureKeyTracking(true, "F10"), "focus safety fixture configuration");
    state.synchronizeKeyTracking(); down = true; state.onTrackingKeyEvent(VK_F10, true);
    boundary = state.outputPermissionSnapshot();
    const auto pureHoldBoundary = boundary.frameNotBefore;
    down = false; state.onTrackingKeyEvent(VK_F10, false);
    down = true; state.onTrackingKeyEvent(VK_F10, true);
    require(state.outputPermissionSnapshot().frameNotBefore == pureHoldBoundary,
        "pure trigger press must reuse a current valid snapshot without a full detector reset");
    focus = {70, 80, true}; state.synchronizeKeyTracking();
    require(!state.outputPermissionSnapshot().triggerHeld && !dispatch(11, originalTime).dispatched(),
        "a new foreground identity must revoke an existing hold");
    down = false; state.onTrackingKeyEvent(VK_F10, false);
    down = true; state.onTrackingKeyEvent(VK_F10, true);
    boundary = state.outputPermissionSnapshot();
    require(!dispatch(11, pureHoldBoundary).dispatched() &&
        dispatch(11, boundary.frameNotBefore + std::chrono::nanoseconds(1)).dispatched(),
        "new foreground hold may only use a frame after its identity boundary");
    require(state.getResetToken() == generation && state.trackingConfig().snapshot()->profileSha256() == profile->profileSha256(),
        "preview and frame safety must not reset tracking or change parameters");
    state.setPaused(true);
    state.setPreviewOutputProtection(PreviewOutputProtection::Overlap);
    state.setPreviewOutputProtection(PreviewOutputProtection::Safe);
    require(state.isPaused() && !dispatch(12, std::chrono::steady_clock::now()).dispatched(),
        "clearing preview protection must preserve the user's pause preference");
}

void testCaptureChangesRefreshPreviewGeometryImmediately() {
    RuntimeState state({"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    state.setInputBackendAvailable(true);
    CaptureRuntimeStatus capture;
    capture.desktopCaptureRegion = {0, 0, 320, 320};
    state.setCaptureStatus(capture);
    PreviewOutputSafety geometry;
    geometry.windowRect = {400, 0, 200, 200};
    geometry.visible = true;
    state.setPreviewOutputGeometry(geometry);
    require(state.outputPermissionSnapshot().previewSafe, "valid separated physical geometry should be safe");
    geometry.dragging = true;
    state.setPreviewOutputGeometry(geometry);
    require(state.outputPermissionSnapshot().previewProtection == PreviewOutputProtection::Dragging,
        "native drag notification must close output before another frame");
    geometry.dragging = false;
    state.setPreviewOutputGeometry(geometry);
    capture.desktopCaptureRegion.left = 450;
    state.setCaptureStatus(capture);
    require(!state.outputPermissionSnapshot().previewSafe &&
        state.outputPermissionSnapshot().previewProtection == PreviewOutputProtection::Overlap,
        "capture region change must protect output using stored geometry without waiting for preview polling");
    FakeDetector detector;
    auto server = ControlServerTestAccess::make(state, detector, 0);
    require(controlJson(server, {{"command", "get_status"}}).at("preview_output_message") ==
        "预览与捕获区域重叠，辅助输出已停止", "overlap status must carry the specified Chinese message");
    geometry.visible = false;
    state.setPreviewOutputGeometry(geometry);
    const auto boundary = state.outputPermissionSnapshot();
    require(boundary.previewSafe && boundary.frameNotBefore != std::chrono::steady_clock::time_point{},
        "hidden or closed preview clears geometry protection but requires a fresh frame");
    capture.desktopCaptureRegion = {};
    state.setCaptureStatus(capture);
    geometry.visible = true;
    state.setPreviewOutputGeometry(geometry);
    require(state.outputPermissionSnapshot().previewProtection == PreviewOutputProtection::CaptureUnknown,
        "visible preview with unknown actual capture must not permit output");
    geometry.visible = false;
    state.setPreviewOutputGeometry(geometry);
    require(state.outputPermissionSnapshot().previewSafe && !state.isPaused(),
        "closed preview should preserve normal capture and user pause state");
}

void testHotkeyRecordingProtocolAndLease() {
    RuntimeState state({"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    state.setInputBackendAvailable(true);
    FakeDetector detector;
    auto server = ControlServerTestAccess::make(state, detector, 0);
    const auto generation = state.getResetToken();
    require(controlJson(server, {{"command", "set_hotkey_recording"}, {"value", true}}).at("hotkey_recording") == true,
        "recording protection should be confirmed before local capture");
    const auto revision = state.outputPermissionSnapshot().revision;
    int actions = 0, outputs = 0;
    require(!state.performHotkeyAction([&] { ++actions; }) && actions == 0 &&
        !state.dispatchTrackingMovement(state.trackingConfig().snapshot()->revision(), generation, revision,
            8, -9, [&](int, int) { ++outputs; return true; }).dispatched() && outputs == 0,
        "recording must suppress original actions and output");
    require(controlJson(server, {{"command", "set_hotkey_recording"}, {"value", true}}).at("ok") == true
        && state.outputPermissionSnapshot().revision == revision, "lease renewal should not generate new output generations");
    state.expireHotkeyRecording(std::chrono::steady_clock::now() + std::chrono::seconds(3));
    require(!state.isHotkeyRecording() && state.outputPermissionSnapshot().revision > revision &&
        state.getResetToken() == generation && !state.isPaused(), "lost GUI lease must release without resetting detection or pause");
    require(state.lockTrackingParameters("recording-test-lock", GetCurrentProcessId(), 1000).ok, "recording lock fixture");
    require(!controlJson(server, {{"command", "set_hotkey_recording"}, {"value", true}}).at("ok").get<bool>()
        && !state.isHotkeyRecording(), "Benchmark lock must reject recording start");
    require(controlJson(server, {{"command", "set_hotkey_recording"}, {"value", false}}).at("ok") == true,
        "recording cleanup should remain accepted under protection");
    require(state.unlockTrackingParameters("recording-test-lock").ok, "recording fixture release");
    require(!controlJson(server, {{"command", "set_hotkey_recording"}, {"value", 1}}).at("ok").get<bool>(),
        "recording flag must reject a numeric substitute");
}

void testAtomicHotkeyPreferencesDoNotEnableAutomaticOutput() {
    RuntimeState state({"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    state.setInputBackendAvailable(true);
    const HotkeyBindings initial{"F10", "none", "none", "none", "none", "F11", "F12"};
    require(state.configureKeyTracking(true, "F11", nullptr, &initial), "atomic hotkey fixture");
    const auto before = state.outputPermissionSnapshot();
    FakeDetector detector;
    auto server = ControlServerTestAccess::make(state, detector, 0);
    const TestJson keys{{"pause", "F11"}, {"resume", "none"}, {"ct_head", "none"},
        {"t_head", "none"}, {"head_body_adaptive", "none"}, {"key_tracking_toggle", "F9"}};
    auto request = TestJson{{"command", "configure_key_tracking"}, {"enabled", true},
        {"trigger", "F10"}, {"hotkeys", keys}, {"base_revision", before.keyTrackingRevision}};
    require(controlJson(server, request).at("ok").get<bool>(), "atomic key swap should avoid intermediate conflicts");
    require(state.getHotkeyBindings().pause == "F11" && state.getHotkeyBindings().trackingTrigger == "F10"
        && state.getHotkeyBindings().keyTrackingToggle == "F9"
        && state.outputPermissionSnapshot().keyTrackingEnabled && !state.outputPermissionSnapshot().permitsTracking()
        && state.outputPermissionSnapshot().revision > before.revision, "atomic swap briefly enabled automatic output");
    const auto committed = state.getHotkeyBindings();
    const auto permission = state.outputPermissionSnapshot().revision;
    request["hotkeys"]["pause"] = "Ctrl+F10";
    request["base_revision"] = state.outputPermissionSnapshot().keyTrackingRevision;
    require(!controlJson(server, request).at("ok").get<bool>() && state.getHotkeyBindings() == committed
        && state.outputPermissionSnapshot().revision == permission, "invalid complete bundle partially applied");
    request["hotkeys"] = keys; request["hotkeys"].erase("resume");
    require(!controlJson(server, request).at("ok").get<bool>() && state.getHotkeyBindings() == committed,
        "incomplete full bundle should leave every setting intact");
    request["hotkeys"] = keys;
    request["hotkeys"].erase("key_tracking_toggle");
    require(controlJson(server, request).at("ok").get<bool>() && state.getHotkeyBindings() == committed,
        "legacy five-action bundle must preserve the stored toggle binding");
    for (const auto &invalid : std::vector<TestJson>{"Mouse1", "Ctrl+F10", 1}) {
        request["hotkeys"]["key_tracking_toggle"] = invalid;
        request["base_revision"] = state.outputPermissionSnapshot().keyTrackingRevision;
        require(!controlJson(server, request).at("ok").get<bool>() && state.getHotkeyBindings() == committed,
            "invalid toggle in a complete bundle must not partially commit");
    }
    const auto oldRevision = state.outputPermissionSnapshot().keyTrackingRevision;
    require(executeHotkeyAction(state, HotkeyAction::ToggleKeyTracking), "runtime mode action fixture");
    request["hotkeys"] = keys; request["base_revision"] = oldRevision;
    require(!controlJson(server, request).at("ok").get<bool>() && !state.outputPermissionSnapshot().keyTrackingEnabled &&
        state.getHotkeyBindings() == committed, "mode action must stale a configuration plan without replacing bindings");
    const auto beforeBinding = state.outputPermissionSnapshot().keyTrackingRevision;
    const auto updated = controlJson(server, {{"command", "set_hotkey_key_tracking_toggle"}, {"value", "Ctrl+F12"}});
    require(updated.at("ok").get<bool>() && updated.at("hotkey_key_tracking_toggle") == "Ctrl+F12" &&
        updated.at("hotkey_tracking_trigger") == "F10" &&
        updated.at("key_tracking_revision").get<std::uint64_t>() > beforeBinding,
        "individual toggle RPC must confirm the independent binding and stale older configuration plans");
    request["hotkeys"].erase("key_tracking_toggle");
    request["base_revision"] = oldRevision;
    require(!controlJson(server, request).at("ok").get<bool>() && state.getHotkeyBindings().keyTrackingToggle == "Ctrl+F12",
        "stale legacy payload must preserve the newly committed toggle binding");
    request["hotkeys"]["key_tracking_toggle"] = "none";
    request["enabled"] = false;
    request["base_revision"] = state.outputPermissionSnapshot().keyTrackingRevision;
    require(controlJson(server, request).at("ok").get<bool>() && state.getHotkeyBindings().keyTrackingToggle == "none" &&
        state.getHotkeyBindings().pause == "F11" && state.getHotkeyBindings().trackingTrigger == "F10",
        "complete bundle must explicitly clear only the requested toggle binding");
}

void testRuntimeFailureKeepsTypedFirstCause() {
    RuntimeState state({"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    state.setInputBackendAvailable(true);
    const auto revision = state.outputPermissionSnapshot().revision;
    const aime::runtime::NativeRuntimeError source("CAPTURE_API_FAILED",
        aime::runtime::NativeErrorDomain::HRESULT, static_cast<std::int64_t>(E_ACCESSDENIED));
    state.reportRuntimeFailure(aime::runtime::exceptionEvent(source, aime::runtime::ErrorModule::Capture,
        aime::runtime::ErrorStage::Capture, "CORE_CAPTURE_FAILED"));
    const auto first = state.runtimeFailure();
    require(first && first->native_domain == aime::runtime::NativeErrorDomain::HRESULT
        && first->native_value == static_cast<std::int64_t>(E_ACCESSDENIED) && first->code == "CAPTURE_API_FAILED"
        && first->stage == aime::runtime::ErrorStage::Capture && state.isShutdownRequested()
        && !state.outputPermissionSnapshot().permitsTracking() && state.outputPermissionSnapshot().revision > revision,
        "fatal capture must retain its actual HRESULT and revoke before shutdown");
    state.setLastError("CONTROL_TIMEOUT"); state.clearLastError();
    state.reportRuntimeFailure(aime::runtime::exceptionEvent(std::runtime_error("arbitrary exception text"),
        aime::runtime::ErrorModule::Control, aime::runtime::ErrorStage::Connect, "CORE_CONTROL_SERVER_FAILED"));
    require(state.runtimeFailure()->event_id == first->event_id && state.getLastError() == first->code
        && state.runtimeFailure()->native_value == first->native_value, "secondary failure or clearing must not replace the first cause");
    FakeDetector detector; auto server = ControlServerTestAccess::make(state, detector, 0);
    const auto status = controlJson(server, {{"command", "get_status"}});
    require(aime::runtime::parseErrorEvent(status.at("runtime_failure_event").dump()).event_id == first->event_id,
        "GUI status must retain the same source failure event");
    RuntimeState normal({"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    normal.requestShutdown();
    require(!normal.runtimeFailure(), "normal shutdown must not synthesize a failure event");
    const auto unknown = aime::runtime::exceptionEvent(std::runtime_error("API failed HRESULT=0x80070005"),
        aime::runtime::ErrorModule::Detection, aime::runtime::ErrorStage::Detect, "CORE_DETECTION_FAILED");
    require(unknown.native_domain == aime::runtime::NativeErrorDomain::None && !unknown.native_value,
        "exception text must never be reinterpreted as a claimed native result");
}

void testRuntimeDiagnosticSourceAndPolling() {
    namespace rt = aime::runtime;
    rt::RuntimeContext context;
    context.mode = "dev"; context.namespace_id = "dev:runtime-diagnostic-tests";
    context.instance_id = "runtime-diagnostic";
    context.build_id = rt::sha256Text("runtime diagnostics");
    context.package_root = rt::currentExecutable().parent_path();
    context.data_root = context.package_root.parent_path() / "diagnostic-fixtures" /
        (std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
    context.logs_root = context.data_root / "logs"; context.state_root = context.data_root / "state";
    context.credentials_file = context.state_root / "credentials.json";
    rt::RuntimeLog log(context, "core");
    RuntimeState state({"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    state.bindRuntimeLog(log);
    FakeDetector detector; auto server = ControlServerTestAccess::make(state, detector, 0, &log);
    require(log.flush(), "diagnostic producer initial flush");
    const auto before = rt::fs::file_size(log.file());
    for (int i = 0; i < 8; ++i) {
        require(controlJson(server, {{"command", "get_status"}}).at("ok") == true, "status fixture");
        require(controlJson(server, {{"command", "get_tracking_parameters"}}).at("ok") == true, "parameter fixture");
    }
    require(log.flush() && rt::fs::file_size(log.file()) == before, "normal polling must not write per-request records");
    const auto rejected = controlJson(server, {{"command", "configure_key_tracking"}, {"enabled", true},
        {"trigger", "none"}, {"base_revision", state.outputPermissionSnapshot().keyTrackingRevision}});
    require(rejected.at("ok") == false && rejected.contains("control_event"), "rejected transaction has source result");
    state.reportMonitorFailure(ERROR_ACCESS_DENIED);
    const auto monitor = state.monitorFailure();
    require(monitor && monitor->native_domain == rt::NativeErrorDomain::Win32 &&
        monitor->native_value == ERROR_ACCESS_DENIED, "monitor source carries actual Win32 domain");
    state.reportMonitorFailure(ERROR_ACCESS_DENIED);
    require(state.monitorFailure()->event_id == monitor->event_id && state.monitorFailure()->occurrence_count == 2,
        "repeated monitor failure must reuse bounded canonical event");
    state.reportRuntimeFailure(rt::exceptionEvent(rt::NativeRuntimeError("CAPTURE_API_FAILED",
        rt::NativeErrorDomain::HRESULT, E_ACCESSDENIED), rt::ErrorModule::Capture, rt::ErrorStage::Capture, "CORE_CAPTURE_FAILED"));
    const auto first = state.runtimeFailure();
    state.reportRuntimeFailure(rt::exceptionEvent(std::runtime_error("CONTROL_TIMEOUT"), rt::ErrorModule::Control,
        rt::ErrorStage::Connect, "CORE_CONTROL_SERVER_FAILED"));
    require(log.flush(), "diagnostic source flush");
    std::ifstream file(log.file(), std::ios::binary); std::string line;
    bool foundFirst = false, foundParent = false, foundResult = false;
    while (std::getline(file, line)) {
        const auto record = TestJson::parse(line);
        if (record.at("event").is_null()) continue;
        const auto event = rt::parseErrorEvent(record.at("event").dump());
        if (event.event_id == first->event_id) {
            foundFirst = true;
            require(rt::serializeErrorEvent(event) == rt::serializeErrorEvent(*first), "source/read/status event identity and native fields agree");
        }
        foundParent |= event.parent_event_id == first->event_id;
        foundResult |= record.at("event") == rejected.at("control_event");
    }
    require(file.eof() && foundFirst && foundParent && foundResult, "source first cause, later timeout parent and control result retained");
}

void testBasicConfigurationProtectionPreservesPauseAndTracking() {
    RuntimeState state({"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    state.setInputBackendAvailable(true);
    const auto profile = state.trackingConfig().snapshot();
    const auto token = state.getResetToken();
    FakeDetector detector; auto server = ControlServerTestAccess::make(state, detector, 0);
    require(controlJson(server, {{"command", "set_configuration_applying"}, {"value", true}})
        .at("configuration_applying") == true, "preference transaction must confirm output protection");
    require(state.lockTrackingParameters("guarded-capture", GetCurrentProcessId(), 1000).errorCode == "configuration_busy",
        "Benchmark must not freeze half-applied output conditions");
    auto permission = state.outputPermissionSnapshot();
    int calls = 0;
    const auto result = state.dispatchTrackingMovement(profile->revision(), token, permission.revision,
        8, -9, [&](int, int) { ++calls; return true; });
    require(result.reason == "configuration_applying" && result.errorCode.empty() && calls == 0
        && !state.isPaused() && state.getResetToken() == token, "configuration protection must stop output without pausing detection");
    require(controlJson(server, {{"command", "set_configuration_applying"}, {"value", false}}).at("ok") == true,
        "completed preference transaction should clear output protection");
    require(!state.isPaused() && state.outputPermissionSnapshot().permitsTracking(), "guard must preserve running pause preference");
    state.setPaused(true);
    require(state.setConfigurationApplying(true) && state.setConfigurationApplying(false) && state.isPaused(),
        "guard release must preserve an existing user pause");
}

void testKeyTrackingConfigurationRevisionIsIndependentOfHold() {
    RuntimeState state({"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    state.setInputBackendAvailable(true); state.setRawInputMonitorStatus(true, {});
    state.setTriggerInputMonitorStatus(true, {});
    bool down = false;
    state.setKeyTrackingQueries({[&](int key) { return key == VK_F10 && down; },
        [](const CaptureRuntimeStatus &) { return KeyTrackingFocus{10, 20, true}; }});
    FakeDetector detector; auto server = ControlServerTestAccess::make(state, detector, 0);
    const auto base = state.outputPermissionSnapshot().keyTrackingRevision;
    const auto request = TestJson{{"command", "configure_key_tracking"}, {"base_revision", base},
        {"enabled", true}, {"trigger", "F10"}};
    require(controlJson(server, request).at("ok") == true, "configuration compare-and-swap");
    const auto committed = state.outputPermissionSnapshot().keyTrackingRevision;
    require(committed > base && !controlJson(server, request).at("ok").get<bool>(),
        "old configuration revision must reject after an acknowledged commit");
    state.synchronizeKeyTracking(); down = true; state.onTrackingKeyEvent(VK_F10, true);
    const auto heldRevision = state.outputPermissionSnapshot().revision;
    down = false; state.onTrackingKeyEvent(VK_F10, false);
    require(state.outputPermissionSnapshot().revision > heldRevision &&
        state.outputPermissionSnapshot().keyTrackingRevision == committed, "physical release must not create a configuration revision");
    require(controlJson(server, {{"command", "configure_key_tracking"}, {"base_revision", committed},
        {"enabled", false}, {"trigger", "none"}}).at("ok") == true, "physical key state must not stale a configuration plan");
    const auto before = state.getHotkeyBindings();
    require(!controlJson(server, {{"command", "configure_key_tracking"}, {"enabled", true}, {"trigger", "F11"}})
        .at("ok").get<bool>() && state.getHotkeyBindings() == before, "missing compare revision must not change configuration");
}

void testHotkeyVoiceUsesConfirmedActionChanges() {
    struct Speech {
        std::mutex mutex;
        std::vector<std::wstring> phrases;
    };
    struct Backend final : HotkeyVoiceBackend {
        Speech &speech;
        explicit Backend(Speech &value) : speech(value) {}
        HotkeyVoiceResult initialize() override { return {}; }
        HotkeyVoiceResult speak(std::wstring_view phrase) override {
            std::scoped_lock lock(speech.mutex);
            speech.phrases.emplace_back(phrase);
            return {};
        }
        HotkeyVoiceResult purge() override { return {}; }
    };
    Speech speech;
    HotkeyVoice voice({}, [&] { return std::make_unique<Backend>(speech); });
    RuntimeState state({"ct_head", "t_head"}, "ct_head", 1.0f, 1.0f, "gpu", 0, "test");
    state.bindHotkeyVoice(voice);
    FakeDetector detector;
    auto server = ControlServerTestAccess::make(state, detector, 0);
    require(!state.hotkeyVoiceStatus().enabled && !executeHotkeyAction(state, HotkeyAction::Resume),
        "default voice must be disabled and an unchanged action must not count");
    require(controlJson(server, {{"command", "set_hotkey_voice_enabled"}, {"value", true}})
        .at("ok").get<bool>(), "voice preference RPC");
    const auto waitFor = [&](std::size_t count) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        for (;;) {
            { std::scoped_lock lock(speech.mutex); if (speech.phrases.size() == count) return; }
            require(std::chrono::steady_clock::now() < deadline, "confirmed speech was not submitted");
            std::this_thread::yield();
        }
    };
    const auto readyDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!voice.snapshot().available) {
        require(std::chrono::steady_clock::now() < readyDeadline, "fake voice readiness deadline");
        require(voice.snapshot().stage != "failed", "fake voice failed");
        std::this_thread::yield();
    }
    require(executeHotkeyAction(state, HotkeyAction::Pause), "pause change");
    waitFor(1);
    require(!executeHotkeyAction(state, HotkeyAction::Pause), "same pause counted as a change");
    require(executeHotkeyAction(state, HotkeyAction::Resume), "resume change");
    waitFor(2);
    require(!executeHotkeyAction(state, HotkeyAction::SelectCtHead), "same target counted as a change");
    require(executeHotkeyAction(state, HotkeyAction::SelectTHead), "T target change");
    waitFor(3);
    require(executeHotkeyAction(state, HotkeyAction::SelectCtHead), "CT target change");
    waitFor(4);
    const bool adaptive = state.trackingConfig().snapshot()->boolean("selection.body_first_head_fallback_enabled");
    require(executeHotkeyAction(state, HotkeyAction::ToggleHeadBodyAdaptive), "adaptive commit");
    waitFor(5);
    require(state.configureKeyTracking(false, "none") &&
        !executeHotkeyAction(state, HotkeyAction::ToggleKeyTracking), "mode without trigger must not announce success");
    require(state.configureKeyTracking(false, "F10") &&
        executeHotkeyAction(state, HotkeyAction::ToggleKeyTracking), "enable mode action");
    waitFor(6);
    require(executeHotkeyAction(state, HotkeyAction::ToggleKeyTracking), "disable mode action");
    waitFor(7);
    require(controlJson(server, {{"command", "set_configuration_applying"}, {"value", true}}).at("ok").get<bool>() &&
        !executeHotkeyAction(state, HotkeyAction::ToggleKeyTracking), "configuration guard must suppress mode action speech");
    require(controlJson(server, {{"command", "set_configuration_applying"}, {"value", false}}).at("ok").get<bool>(),
        "release voice fixture configuration guard");
    require(state.lockTrackingParameters("voice-action-lock", GetCurrentProcessId(), 1000).ok, "voice lock");
    require(!executeHotkeyAction(state, HotkeyAction::ToggleHeadBodyAdaptive) &&
        !executeHotkeyAction(state, HotkeyAction::ToggleKeyTracking) &&
        !controlJson(server, {{"command", "set_hotkey_voice_enabled"}, {"value", false}}).at("ok").get<bool>(),
        "Benchmark must reject voice changes and adaptive speech");
    require(state.unlockTrackingParameters("voice-action-lock").ok, "voice lock release");
    state.setHotkeyRecording(true);
    require(!state.performHotkeyAction([&] { (void)executeHotkeyAction(state, HotkeyAction::Pause); }) &&
        !state.isPaused(), "recording must suppress both action and speech");
    require(!state.performHotkeyAction([&] { (void)executeHotkeyAction(state, HotkeyAction::ToggleKeyTracking); }),
        "recording must suppress mode action and speech");
    state.setHotkeyRecording(false);
    RuntimeState unavailable({"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    unavailable.bindHotkeyVoice(voice);
    require(!executeHotkeyAction(unavailable, HotkeyAction::SelectCtHead), "absent target counted as success");
    require(!controlJson(server, {{"command", "set_hotkey_voice_enabled"}, {"value", 1}})
        .at("ok").get<bool>() && state.hotkeyVoiceStatus().enabled, "voice bool type protection");
    const auto status = controlJson(server, {{"command", "get_status"}});
    require(status.at("hotkey_voice_enabled") == true && status.at("hotkey_voice_available") == true &&
        status.at("hotkey_voice_stage") == "ready", "voice status projection");
    require(controlJson(server, {{"command", "set_hotkey_voice_enabled"}, {"value", false}})
        .at("ok").get<bool>(), "disable voice RPC");
    require(executeHotkeyAction(state, HotkeyAction::ToggleKeyTracking) &&
        executeHotkeyAction(state, HotkeyAction::ToggleKeyTracking), "disabled voice must not block mode actions");
    voice.shutdown();
    std::scoped_lock lock(speech.mutex);
    require(speech.phrases == std::vector<std::wstring>{L"关", L"开", L"T头部", L"CT头部", adaptive ? L"关" : L"开", L"开", L"关"},
        "speech must reflect only the exact committed actions");
}

void testKeyTrackingOutputDemandMatrix() {
    const auto settings = GameSettings::getSettings("cs2");
    for (int axes = 0; axes < 4; ++axes) {
        for (const bool enabled : {false, true}) {
            for (const bool held : {false, true}) {
                for (const double calibration : {1.0, 2.0}) {
                    RuntimeState state({"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
                    state.setInputBackendAvailable(true);
                    bool down = false;
                    int keyQueries = 0;
                    state.setKeyTrackingQueries({[&](int key) { ++keyQueries; return key == VK_F10 && down; },
                        [](const CaptureRuntimeStatus &) { return KeyTrackingFocus{10, 20, true}; }});
                    state.setTriggerInputMonitorStatus(true, {});
                    state.setRawInputMonitorStatus(true, {});
                    require(state.configureKeyTracking(enabled, enabled ? "F10" : "none"), "matrix configuration");
                    state.synchronizeKeyTracking();
                    down = held;
                    if (held) state.onTrackingKeyEvent(VK_F10, true);
                    const auto original = state.trackingConfig().snapshot();
                    auto values = original->values();
                    values["control.x_enabled"] = bool(axes & 1);
                    values["control.y_enabled"] = bool(axes & 2);
                    values["control.x_tracking_ratio"] = 0.65;
                    values["control.y_tracking_ratio"] = 1.35;
                    values["control.cs2_jacobian_calibration_x"] = calibration;
                    values["control.cs2_jacobian_calibration_y"] = calibration;
                    const auto changed = state.applyTrackingParameters(values, original->revision());
                    require(changed.result.ok(), "matrix profile commit");
                    const auto profile = changed.result.snapshot;
                    const aimer::TrackingConfigScope scope(profile);
                    ContinuousAimController controller;
                    ContinuousAimController::Tuning tuning;
                    tuning.xEnabled = axes & 1; tuning.yEnabled = axes & 2;
                    tuning.xTrackingRatio = 0.65f; tuning.yTrackingRatio = 1.35f;
                    const auto command = mapPixelsToCalibratedMouseCounts({80.0f, -70.0f}, settings,
                        1.0f, 2560.0f, 1600.0f, AimMappingMode::AdaptiveResolution);
                    const auto permission = state.outputPermissionSnapshot();
                    std::uint64_t revision = 0;
                    require(synchronizeTrackingOutputDemand(permission, revision, controller), "initial permission observed");
                    int calls = 0, totalX = 0, totalY = 0;
                    std::uint64_t trackingSequence = 0;
                    for (int frame = 0; frame < 12; ++frame) {
                        ++trackingSequence;
                        (void)synchronizeTrackingOutputDemand(permission, revision, controller);
                        if (permission.permitsTracking())
                            controller.begin(trackingSequence, command, {}, 100.0f, 1.0f, 0.0f,
                                false, false, true, tuning);
                        for (int tick = 0; tick < 5; ++tick) {
                            const auto movement = controller.step(0.002);
                            if (!permission.permitsTracking()) require(controller.desiredRate() == cv::Point2f{}
                                && movement.dx == 0 && movement.dy == 0 && !movement.coasting
                                && !movement.directionBrakeTickX && !movement.directionBrakeTickY,
                                "closed gate retains no demand, residual, rate or brake");
                            if (movement.dx || movement.dy) {
                                const auto result = state.dispatchTrackingMovement(profile->revision(), state.getResetToken(),
                                    revision, movement.dx, movement.dy, [&](int dx, int dy) {
                                        ++calls; totalX += std::abs(dx); totalY += std::abs(dy);
                                        require((axes & 1) || dx == 0, "disabled X reached backend");
                                        require((axes & 2) || dy == 0, "disabled Y reached backend");
                                        return true;
                                    });
                                require(result.dispatched(), "matrix allowed movement rejected");
                            }
                        }
                    }
                    require(trackingSequence == 12, "tracking must advance independently of output");
                    const bool allowed = !enabled || held;
                    require(bool(totalX) == (allowed && bool(axes & 1)) &&
                            bool(totalY) == (allowed && bool(axes & 2)), "XY by mode by hold output matrix");
                    require(allowed || calls == 0, "unheld trigger must never invoke backend");
                    if (!enabled) require(keyQueries == 0, "default mode added a keyboard condition");
                    if (enabled && held) {
                        controller.begin(99, -command, {}, 100.0f, 1.0f, 0.0f, true, true, true, tuning);
                        const auto oldPermission = state.outputPermissionSnapshot();
                        down = false; state.onTrackingKeyEvent(VK_F10, false);
                        down = true; state.onTrackingKeyEvent(VK_F10, true);
                        const auto next = state.outputPermissionSnapshot();
                        const int beforeCalls = calls;
                        require(!state.dispatchTrackingMovement(profile->revision(), state.getResetToken(),
                            oldPermission.revision, 8, -9, [&](int, int) { ++calls; return true; }).dispatched()
                            && calls == beforeCalls && next.revision != oldPermission.revision,
                            "rapid release and press must invalidate the computed old plan");
                        require(synchronizeTrackingOutputDemand(next, revision, controller), "new hold cancels old demand");
                        for (int tick = 0; tick < 8; ++tick) {
                            const auto step = controller.step(0.002);
                            require(step.dx == 0 && step.dy == 0 && step.currentRateX == 0 && step.currentRateY == 0
                                && !step.coasting && !step.directionBrakeTickX && !step.directionBrakeTickY,
                                "cancelled residual or braking was replayed");
                        }
                        controller.begin(100, command, {}, 100.0f, 1.0f, 0.0f, false, false, true, tuning);
                        int x = 0, y = 0;
                        for (int tick = 0; tick < 20; ++tick) { const auto step = controller.step(0.002);
                            x += std::abs(step.dx); y += std::abs(step.dy); }
                        require(bool(x) == bool(axes & 1) && bool(y) == bool(axes & 2),
                            "new demand must explicitly restore current axis tuning after cancel");
                    }
                    require(state.trackingConfig().snapshot()->profileSha256() == profile->profileSha256()
                        && profile->floating("control.x_tracking_ratio") == 0.65
                        && profile->floating("control.y_tracking_ratio") == 1.35
                        && profile->floating("control.cs2_jacobian_calibration_x") == calibration,
                        "output gate changed the ratios or calibration");
                }
            }
        }
    }
}

void testKeyTrackingConfigurationProtocol() {
    RuntimeState state({"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    state.setInputBackendAvailable(true);
    FakeDetector detector;
    auto server = ControlServerTestAccess::make(state, detector, 0);
    const auto initial = state.outputPermissionSnapshot().revision;
    const auto enabled = controlJson(server, {{"command", "configure_key_tracking"},
        {"enabled", true}, {"trigger", "Ctrl+Mouse4"}, {"base_revision", state.outputPermissionSnapshot().keyTrackingRevision}});
    require(enabled.at("ok").get<bool>() && enabled.at("hotkey_tracking_trigger") == "Ctrl+Mouse4"
        && enabled.at("output_permission").at("phase") == "waiting_release"
        && enabled.at("output_permission").at("key_tracking_enabled") == true
        && state.outputPermissionSnapshot().revision > initial && !state.isPaused(), "atomic trigger RPC status");
    const auto committed = state.outputPermissionSnapshot().revision;
    for (auto request : std::vector<nlohmann::json>{
            {{"command", "configure_key_tracking"}, {"enabled", true}, {"trigger", "none"}},
            {{"command", "configure_key_tracking"}, {"enabled", 1}, {"trigger", "F11"}},
            {{"command", "configure_key_tracking"}, {"enabled", true}, {"trigger", "Mouse1+Mouse2"}},
            {{"command", "configure_key_tracking"}, {"enabled", true}},
            {{"command", "configure_key_tracking"}, {"enabled", false}, {"trigger", "none"}, {"unexpected", true}}}) {
        request["base_revision"] = state.outputPermissionSnapshot().keyTrackingRevision;
        require(!controlJson(server, request).at("ok").get<bool>() &&
            state.outputPermissionSnapshot().revision == committed &&
            state.getHotkeyBindings().trackingTrigger == "Ctrl+Mouse4", "malformed RPC must leave both fields unchanged");
    }
    for (const auto *binding : {"Mouse1", "Ctrl+Mouse2"}) {
        const auto result = controlJson(server, {{"command", "configure_key_tracking"}, {"enabled", true},
            {"trigger", binding}, {"base_revision", state.outputPermissionSnapshot().keyTrackingRevision}});
        require(result.at("ok").get<bool>() && result.at("hotkey_tracking_trigger") == binding
            && result.at("output_permission").at("phase") == "waiting_release",
            "primary mouse trigger RPC must confirm the exact binding and await a fresh press");
    }
    require(controlJson(server, {{"command", "configure_key_tracking"}, {"enabled", false}, {"trigger", "none"},
        {"base_revision", state.outputPermissionSnapshot().keyTrackingRevision}})
        .at("ok").get<bool>() && state.outputPermissionSnapshot().permitsTracking(), "disable RPC restores automatic mode");
    const auto session = state.startTrackingTraceSession();
    TrackingTraceRecord record;
    record.outputPermissionRevision = committed; record.keyTrackingEnabled = true;
    record.triggerHeld = false; record.outputAllowed = false; record.noOutputReason = "trigger_not_held";
    require(state.pushTrackingTrace(record), "permission trace fixture");
    require(state.lockTrackingParameters("key-protocol-lock", GetCurrentProcessId(), 1000).ok,
        "configuration lock fixture");
    require(!controlJson(server, {{"command", "configure_key_tracking"}, {"enabled", true}, {"trigger", "F11"},
        {"base_revision", state.outputPermissionSnapshot().keyTrackingRevision}})
        .at("ok").get<bool>() && !state.outputPermissionSnapshot().keyTrackingEnabled,
        "Benchmark lock must reject key mode mutation");
    require(state.unlockTrackingParameters("key-protocol-lock").ok, "configuration lease release");
    const auto trace = controlJson(server, {{"command", "drain_tracking_trace"}});
    require(trace.at("records").at(0).at("output_permission_revision") == committed &&
        trace.at("records").at(0).at("no_output_reason") == "trigger_not_held", "Trace loses permission evidence");
    (void)session;
}

void testTrackingOutputRevocationsSerializeWithDispatch() {
    using Revoke = void (*)(RuntimeState &);
    for (const auto revoke : std::array<Revoke, 6>{
            [](RuntimeState &state) { state.setInputBackendAvailable(false); },
            [](RuntimeState &state) { state.setPreviewOutputSafe(false); },
            [](RuntimeState &state) { (void)state.configureKeyTracking(true, "F10"); },
            [](RuntimeState &state) { (void)state.toggleKeyTracking(); },
            [](RuntimeState &state) { state.setPaused(true); },
            [](RuntimeState &state) { state.requestShutdown(); }}) {
        RuntimeState state({"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
        state.setInputBackendAvailable(true);
        require(state.configureKeyTracking(false, "F10"), "revocation trigger fixture");
        const auto config = state.trackingConfig().snapshot();
        const auto generation = state.getResetToken();
        const auto permission = state.outputPermissionSnapshot();
        std::promise<void> entered, release, started, committed;
        auto enteredFuture = entered.get_future(); auto releaseFuture = release.get_future();
        auto startedFuture = started.get_future(); auto committedFuture = committed.get_future();
        TrackingDispatchResult dispatched;
        std::thread output([&] {
            dispatched = state.dispatchTrackingMovement(config->revision(), generation, permission.revision, 8, -9,
                [&](int, int) { entered.set_value(); return releaseFuture.wait_for(std::chrono::seconds(2)) == std::future_status::ready; });
        });
        const bool reached = enteredFuture.wait_for(std::chrono::seconds(1)) == std::future_status::ready;
        std::thread update([&] { started.set_value(); revoke(state); committed.set_value(); });
        const bool updateStarted = startedFuture.wait_for(std::chrono::seconds(1)) == std::future_status::ready;
        const bool serialized = committedFuture.wait_for(std::chrono::milliseconds(20)) == std::future_status::timeout;
        release.set_value(); output.join(); update.join();
        require(reached && updateStarted && serialized && dispatched.dispatched(),
            "permission, pause and shutdown commits must wait for the preceding dispatch");
        int laterCalls = 0;
        const auto later = state.dispatchTrackingMovement(config->revision(), state.getResetToken(),
            state.outputPermissionSnapshot().revision, 8, -9, [&](int, int) { ++laterCalls; return true; });
        require(!later.dispatched() && later.errorCode.empty() && laterCalls == 0,
            "no physical output may start after a revocation commits");
    }
}

void testProfileChangePreservesDispatchedCalibrationAndTiming() {
    RuntimeState state({"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    const auto before = state.trackingConfig().snapshot();
    const auto commandTime = std::chrono::steady_clock::now();
    const auto settings = GameSettings::getSettings("cs2");
    PendingCommandPredictor predictor;
    PendingCommandPredictor::PredictionResult original;
    {
        const aimer::TrackingConfigScope scope(before);
        predictor.recordSuccessfulCommand(commandTime + std::chrono::milliseconds(1), 10, -6);
        original = predictor.predict(
            {40.0f, -20.0f}, {}, 0.0f, 0.0f, 16.0, commandTime,
            settings, 1.0f, 2560.0f, 1600.0f, AimMappingMode::AdaptiveResolution);
    }
    auto values = before->values();
    values["control.x_enabled"] = false;
    values["control.y_enabled"] = false;
    values["control.body_anchor_offset_ratio"] = 0.20;
    values["control.cs2_jacobian_calibration_x"] = 2.0;
    values["control.cs2_jacobian_calibration_y"] = 0.5;
    values["prediction.actuation_delay"] = 100.0;
    values["prediction.command_history"] = 0.0;
    const auto changed = state.applyTrackingParameters(values, before->revision());
    require(changed.result.ok(), "joint axis/calibration/prediction profile must validate");
    aimer::TrackingConfigScope scope(changed.result.snapshot);
    const auto pending = predictor.predict(
        {40.0f, -20.0f}, {}, 0.0f, 0.0f, 16.0, commandTime,
        settings, 1.0f, 2560.0f, 1600.0f, AimMappingMode::AdaptiveResolution);
    require(pending.pendingCommandEffectPx.x > 0.0f &&
                pending.pendingCommandEffectPx.y < 0.0f &&
                pending.pendingCommandEffectPx == original.pendingCommandEffectPx &&
                pending.error == original.error,
            "joint profile changes must not discard or reinterpret previously successful physical events");
    require(aimer::activeTrackingConfigSnapshot() == changed.result.snapshot,
            "per-command prediction must restore the current tick configuration");
    const auto stillPending = predictor.predict(
        {40.0f, -20.0f}, {}, 0.0f, 0.0f, 16.0, commandTime,
        settings, 1.0f, 2560.0f, 1600.0f, AimMappingMode::AdaptiveResolution);
    require(stillPending.pendingCommandEffectPx == pending.pendingCommandEffectPx,
            "prediction must not consume a successful event before its observed effect time");
    const auto observed = predictor.predict(
        {40.0f, -20.0f}, {}, 0.0f, 0.0f, 16.0,
        commandTime + std::chrono::milliseconds(7), settings, 1.0f,
        2560.0f, 1600.0f, AimMappingMode::AdaptiveResolution);
    require(observed.pendingCommandEffectPx == cv::Point2f{},
            "a frame observing the original effect time must retire the successful event");
    const auto expired = predictor.predict(
        {40.0f, -20.0f}, {}, 0.0f, 0.0f, 16.0,
        commandTime + std::chrono::seconds(2), settings, 1.0f,
        2560.0f, 1600.0f, AimMappingMode::AdaptiveResolution);
    require(expired.pendingCommandEffectPx == cv::Point2f{},
            "preserved physical history must expire through the original time window");
}

void testPendingCommandsPruneIndependentTimingAcrossProfiles() {
    RuntimeState state({"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    auto current = state.trackingConfig().snapshot();
    const auto applyTiming = [&](const double delay, const double history) {
        auto values = current->values();
        values["prediction.actuation_delay"] = delay;
        values["prediction.command_history"] = history;
        values["prediction.maximum_horizon"] = 100.0;
        const auto changed = state.applyTrackingParameters(values, current->revision());
        require(changed.result.ok(), "bounded independent prediction timing must validate");
        current = changed.result.snapshot;
    };
    const auto commandTime = std::chrono::steady_clock::now();
    const auto settings = GameSettings::getSettings("cs2");
    PendingCommandPredictor predictor;
    const auto predict = [&](const int frameMs, const double horizonMs) {
        const aimer::TrackingConfigScope scope(current);
        return predictor.predict({40.0f, -20.0f}, {}, 0.0f, 0.0f, horizonMs,
            commandTime + std::chrono::milliseconds(frameMs), settings, 1.0f,
            2560.0f, 1600.0f, AimMappingMode::AdaptiveResolution);
    };
    applyTiming(30.0, 50.0);
    {
        const aimer::TrackingConfigScope scope(current);
        predictor.recordSuccessfulCommand(commandTime, 10, -6);
    }
    applyTiming(0.0, 50.0);
    {
        const aimer::TrackingConfigScope scope(current);
        predictor.recordSuccessfulCommand(commandTime + std::chrono::milliseconds(1), -8, 5);
    }
    applyTiming(10.0, 2.0);
    {
        const aimer::TrackingConfigScope scope(current);
        predictor.recordSuccessfulCommand(commandTime + std::chrono::milliseconds(2), -3, 2);
    }
    require(predict(5, 16.0).pendingCommandEffectPx == cv::Point2f{},
            "observed and expired later entries must retire behind an unobserved earlier entry");
    const auto unexpired = predict(29, 16.0);
    require(unexpired.pendingCommandEffectPx.x > 0.0f &&
                unexpired.pendingCommandEffectPx.y < 0.0f,
            "later timing revisions must preserve the earlier unexpired successful event");
    require(predict(30, 16.0).pendingCommandEffectPx == cv::Point2f{},
            "the remaining event must retire at its own observed effect time");

    predictor.reset();
    applyTiming(100.0, 5.0);
    {
        const aimer::TrackingConfigScope scope(current);
        predictor.recordSuccessfulCommand(commandTime, 10, -6);
    }
    applyTiming(0.0, 500.0);
    require(predict(5, 100.0).pendingCommandEffectPx.x > 0.0f,
            "an unobserved command must remain at its original history boundary");
    require(predict(6, 100.0).pendingCommandEffectPx == cv::Point2f{},
            "extending a later profile history must not extend the old command expiry");
    predictor.reset();
    require(predict(0, 100.0).pendingCommandEffectPx == cv::Point2f{},
            "explicit reset must remove all successful command history");
}

void testAxisRatiosRetainOfflineStabilityAndSharedLimits() {
    for (const float ratio : {0.5f, 1.0f, 1.5f}) {
        ContinuousAimController controller;
        controller.reset();
        ContinuousAimController::Tuning tuning;
        tuning.xTrackingRatio = ratio;
        tuning.yTrackingRatio = 2.0f - ratio;
        cv::Point2f error{300.0f, -200.0f};
        for (int tick = 0; tick < 2500; ++tick) {
            const cv::Point2f velocity = tick < 1250
                ? cv::Point2f{100.0f, -60.0f} : cv::Point2f{-150.0f, 90.0f};
            if (tick % 5 == 0)
                controller.begin(static_cast<std::uint64_t>(tick / 5 + 1),
                    error, velocity, std::hypot(error.x, error.y), 1.0f, 0.8f,
                    tick == 1250, tick == 1250, true, tuning);
            const auto output = controller.step(0.002);
            require(std::isfinite(output.currentRateX) && std::isfinite(output.currentRateY) &&
                        std::hypot(output.currentRateX, output.currentRateY) <= controller.rateLimit() + 0.1f,
                    "axis ratios must not bypass the common rate limit");
            error += velocity * 0.002f -
                cv::Point2f{static_cast<float>(output.dx), static_cast<float>(output.dy)};
            require(std::hypot(error.x, error.y) < 380.0f,
                    "offline ratio loop must remain bounded through signed velocity reversal");
            if (tick > 2400)
                require(std::abs(error.x) < 40.0f && std::abs(error.y) < 40.0f,
                        "offline ratio loop must settle within its declared synthetic error budget");
        }
        controller.reset();
        controller.begin(1, {1000.0f, -1000.0f}, {15000.0f, -15000.0f},
            1400.0f, 1.0f, 0.8f, false, false, true, tuning);
        cv::Point2f previous{};
        for (int tick = 0; tick < 200; ++tick) {
            const auto output = controller.step(0.002);
            const cv::Point2f rate{output.currentRateX, output.currentRateY};
            require(std::hypot(rate.x, rate.y) <= controller.rateLimit() + 0.1f &&
                        std::hypot(rate.x - previous.x, rate.y - previous.y) / 0.002f
                            <= controller.accelerationLimit() + 1.0f,
                    "high ratio demand must retain common vector rate and acceleration limits");
            previous = rate;
        }
    }
}

void testDirectionChangeUsesAxisLocalAccelerationBoundedBraking() {
    ContinuousAimController controller;
    ContinuousAimController reference;
    controller.begin(1, {100.0f, 100.0f}, {}, 140.0f, 1.0f, 1.0f);
    reference.begin(1, {100.0f, 100.0f}, {}, 140.0f, 1.0f, 1.0f);
    ContinuousAimController::StepResult established;
    for (int tick = 0; tick < 5; ++tick) {
        established = controller.step(0.002);
        (void)reference.step(0.002);
    }
    require(established.currentRateX > 900.0f &&
                established.currentRateY > 900.0f,
            "pre-turn controller must establish a measurable two-axis rate");

    const auto direction = controller.begin(
        2, {-100.0f, 100.0f}, {}, 140.0f, 1.0f, 0.35f,
        true, false, true);
    reference.begin(
        2, {-100.0f, 100.0f}, {}, 140.0f, 1.0f, 0.35f,
        false, false, true);
    require(direction.x.event && direction.x.brakeTriggered &&
                !direction.y.event,
            "accepted horizontal reversal must trigger only horizontal braking");

    const auto firstBrake = controller.step(0.002);
    const auto firstReference = reference.step(0.002);
    require(std::abs(firstBrake.currentRateY - firstReference.currentRateY) < 0.01f,
            "single-axis reversal braking must not change the other axis response");
    require(direction.x.oldRate - firstBrake.currentRateX <= 900.1f,
            "reversal braking must respect the existing 450000 counts/s^2 limit");

    float responseMs = firstBrake.directionResponseMsX;
    int brakeTicks = firstBrake.directionBrakeTickX ? 1 : 0;
    for (int tick = 0; tick < 20 && responseMs < 0.0f; ++tick) {
        const auto step = controller.step(0.002);
        brakeTicks += step.directionBrakeTickX ? 1 : 0;
        if (step.directionResponseMsX >= 0.0f) {
            responseMs = step.directionResponseMsX;
        }
    }
    require(responseMs >= 0.0f && responseMs <= 20.0f && brakeTicks > 0,
            "conflicting old horizontal rate must stop within 20 ms");

    const auto helpfulDirection = controller.begin(
        3, {-100.0f, 100.0f}, {}, 140.0f, 1.0f, 0.35f,
        true, false, true);
    require(helpfulDirection.x.event && !helpfulDirection.x.brakeTriggered &&
                helpfulDirection.x.responseMs == 0.0f,
            "a direction event must not brake a rate already helping the new demand");
    const auto rejectedDirection = controller.begin(
        4, {100.0f, 100.0f}, {}, 140.0f, 1.0f, 0.35f,
        true, false, false);
    require(!rejectedDirection.x.event && !rejectedDirection.x.brakeTriggered,
            "a rejected observer measurement must not trigger braking");
}

void testTrackingTraceIsBoundedAndDrainable() {
    RuntimeState state(
        {"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    TrackingTraceRecord ignored;
    ignored.sequenceId = 99;
    require(!state.pushTrackingTrace(ignored),
            "tracking trace must not accumulate outside an explicit session");
    AcquisitionTraceRecord ignoredAcquisition;
    ignoredAcquisition.captureSequence = 99;
    require(!state.pushAcquisitionTrace(ignoredAcquisition),
            "acquisition trace must not accumulate outside an explicit session");
    RawInputTraceRecord ignoredRawInput;
    ignoredRawInput.rawInputDx = 4;
    require(!state.pushRawInputTrace(ignoredRawInput),
            "Raw Input trace must not accumulate outside an explicit session");

    const auto session = state.startTrackingTraceSession();
    require(session.sessionId == 1 && session.recording &&
                session.droppedCount == 0,
            "tracking trace session must start empty with a new id");
    const auto activeIdentity = state.getTrackingTraceSessionInfo();
    require(activeIdentity.recording &&
                activeIdentity.sessionId == session.sessionId,
            "preview readers must observe one consistent active Trace identity");
    TrackingTraceRecord first;
    first.sequenceId = 1;
    first.trackId = 7;
    first.emittedMouseX = 12;
    require(state.pushTrackingTrace(first),
            "active tracking trace session must accept records");
    TrackingTraceRecord second;
    second.sequenceId = 2;
    second.trackId = 7;
    second.emittedMouseX = 18;
    require(state.pushTrackingTrace(second),
            "active tracking trace session must accept consecutive records");
    AcquisitionTraceRecord acquisition;
    acquisition.captureSequence = 41;
    acquisition.rejectionReason = "initial_lock_radius";
    require(state.pushAcquisitionTrace(acquisition),
            "active trace session must accept acquisition records");
    RawInputTraceRecord rawInput;
    rawInput.rawInputQpcTicks = 123456;
    rawInput.rawInputQpcFrequency = 10000000;
    rawInput.rawInputTimeMs = 987.5;
    rawInput.rawInputDevice = "test-device";
    rawInput.rawInputEventKind = "move_button";
    rawInput.rawInputDx = 7;
    rawInput.rawInputDy = -3;
    rawInput.rawInputLeftDown = true;
    require(state.pushRawInputTrace(rawInput),
            "active trace session must accept Raw Input records");
    const auto rawInputDrain = state.drainRawInputTrace(8);
    require(rawInputDrain.records.size() == 1 &&
                rawInputDrain.records.front().recordId == 1 &&
                rawInputDrain.records.front().sessionId == session.sessionId &&
                rawInputDrain.records.front().rawInputDx == 7 &&
                rawInputDrain.records.front().rawInputLeftDown &&
                rawInputDrain.session.remainingCount == 0,
            "Raw Input drain must preserve QPC-aligned mouse diagnostics");
    const auto acquisitionDrain = state.drainAcquisitionTrace(8);
    require(acquisitionDrain.records.size() == 1 &&
                acquisitionDrain.records.front().recordId == 1 &&
                acquisitionDrain.records.front().captureSequence == 41 &&
                acquisitionDrain.records.front().rejectionReason ==
                    "initial_lock_radius",
            "acquisition trace drain must retain complete per-frame diagnostics");

    const auto firstDrain = state.drainTrackingTrace(1);
    require(firstDrain.records.size() == 1 &&
                firstDrain.records.front().sequenceId == 1 &&
                firstDrain.records.front().recordId == 1 &&
                firstDrain.session.remainingCount == 1,
            "tracking trace drain should preserve inference sequence order");
    const auto secondDrain = state.drainTrackingTrace(8);
    require(secondDrain.records.size() == 1 &&
                secondDrain.records.front().emittedMouseX == 18 &&
                secondDrain.records.front().recordId == 2,
            "tracking trace should retain cumulative mouse output per inference frame");
    require(state.drainTrackingTrace(8).records.empty(),
            "drained tracking trace records must not be duplicated");

    for (std::uint64_t index = 0; index < 80; ++index) {
        TrackingTraceRecord sample;
        sample.sequenceId = 100 + index;
        sample.trackId = 7;
        require(state.pushTrackingTrace(sample),
                "an active trace session must retain every 80 Hz sample");
    }
    const auto oneSecondDrain = state.drainTrackingTrace(1024);
    require(oneSecondDrain.records.size() == 80 &&
                oneSecondDrain.session.remainingCount == 0 &&
                oneSecondDrain.session.droppedCount == 0,
            "one transport poll must drain all 80 Hz tracking records without sampling");
    for (std::size_t index = 1; index < oneSecondDrain.records.size(); ++index) {
        require(
            oneSecondDrain.records[index].recordId ==
                oneSecondDrain.records[index - 1].recordId + 1 &&
                oneSecondDrain.records[index].sequenceId >
                oneSecondDrain.records[index - 1].sequenceId,
            "trace record ids must be contiguous and snapshot sequences monotonic");
    }

    std::jthread stopAcknowledger([&](std::stop_token) {
        while (!state.isTrackingTraceStopRequested()) {
            std::this_thread::yield();
        }
        state.completeTrackingTraceStop();
    });
    const auto stopped =
        state.stopTrackingTraceSession(std::chrono::milliseconds(100));
    require(stopped.stopFlushed && !stopped.recording,
            "tracking trace stop must wait for the control-side flush");
    const auto inactiveIdentity = state.getTrackingTraceSessionInfo();
    require(!inactiveIdentity.recording &&
                inactiveIdentity.sessionId == session.sessionId,
            "stopped Trace identity must remain addressable but inactive");
    require(!state.pushTrackingTrace(first),
            "stopped tracking trace session must reject later records");
    require(!state.pushAcquisitionTrace(acquisition),
            "stopped trace session must reject later acquisition records");
    require(!state.pushRawInputTrace(rawInput),
            "stopped trace session must reject later Raw Input records");
}

void testAimRegionStatusAndTraceTruthProjection() {
    require(std::string(AIME_ALGORITHM_REVISION) ==
                "v1.23-person-fusion-body-first-head-fallback" &&
                activeAimRegionName(AimRegionState::Searching) == "none" &&
                activeAimRegionName(AimRegionState::Body) == "body" &&
                activeAimRegionName(AimRegionState::HeadFallback) == "head",
            "algorithm revision and active-region vocabulary must remain fixed");
    const std::array<std::pair<AimRegionSwitchReason, std::string>, 9>
        reasonVocabulary{{
            {AimRegionSwitchReason::None, "none"},
            {AimRegionSwitchReason::LegacyExact, "legacy_exact"},
            {AimRegionSwitchReason::InitialBody, "initial_body"},
            {AimRegionSwitchReason::InitialHeadOnly, "initial_head_only"},
            {AimRegionSwitchReason::BodyMissing, "body_missing"},
            {AimRegionSwitchReason::BodyRecovered, "body_recovered"},
            {AimRegionSwitchReason::AmbiguousPairHold,
             "ambiguous_pair_hold"},
            {AimRegionSwitchReason::TargetChanged, "target_changed"},
            {AimRegionSwitchReason::ConfigChanged, "config_changed"},
        }};
    for (const auto &[reason, expected] : reasonVocabulary) {
        require(toString(reason) == expected,
                "aim-region switch reason vocabulary changed");
    }

    RuntimeState state(
        {"ct", "ct_head", "t", "t_head"}, "ct_head",
        1.0f, 1.0f, "gpu", 0, "test");
    AimRegionRuntimeStatus status;
    status.targetName = "ct_head";
    status.requestedTargetClassId = 1;
    status.effectiveTargetFamily = "ct";
    status.headBodyAdaptiveEnabled = true;
    status.bodyAimTopRatio = 0.28f;
    status.allowedClassMask = 3;
    status.bodyClassId = 0;
    status.headClassId = 1;
    status.selectedClassId = 0;
    status.activeAimRegion = AimRegionState::Body;
    status.aimRegionSwitchReason = AimRegionSwitchReason::BodyRecovered;
    status.aimAnchorRevision = 17;
    status.aimRegionSwitchCount = 4;
    status.bodyCandidateCount = 2;
    status.headCandidateCount = 1;
    status.pairedPersonCount = 1;
    status.ambiguousPairCount = 1;
    state.setAimRegionStatus(status);

    FakeDetector detector;
    auto server = ControlServerTestAccess::make(state, detector, 0);
    const TestJson statusJson = controlJson(
        server, TestJson{{"command", "get_status"}});
    require(statusJson.at("target").get<std::string>() == "ct_head" &&
                statusJson.at("target_name").get<std::string>() == "ct_head" &&
                statusJson.at("algorithm_revision").get<std::string>() ==
                    AIME_ALGORITHM_REVISION &&
                statusJson.at("requested_target_class_id").get<int>() == 1 &&
                statusJson.at("effective_target_family").get<std::string>() ==
                    "ct" &&
                statusJson.at("head_body_adaptive_enabled").get<bool>() &&
                std::abs(statusJson.at("body_aim_top_ratio").get<double>() -
                         0.28) < 1e-6 &&
                statusJson.at("allowed_class_mask").get<int>() == 3 &&
                statusJson.at("body_class_id").get<int>() == 0 &&
                statusJson.at("head_class_id").get<int>() == 1 &&
                statusJson.at("selected_class_id").get<int>() == 0 &&
                statusJson.at("active_aim_region").get<std::string>() ==
                    "body" &&
                statusJson.at("aim_region_switch_reason").get<std::string>() ==
                    "body_recovered" &&
                statusJson.at("aim_anchor_revision").get<int>() == 17 &&
                statusJson.at("aim_region_switch_count").get<int>() == 4 &&
                statusJson.at("body_candidate_count").get<int>() == 2 &&
                statusJson.at("head_candidate_count").get<int>() == 1 &&
                statusJson.at("paired_person_count").get<int>() == 1 &&
                statusJson.at("ambiguous_pair_count").get<int>() == 1,
            "status JSON must preserve original target and actual body aim truth");

    const auto session = state.startTrackingTraceSession();
    TrackingTraceRecord tracking;
    tracking.sequenceId = 1201;
    tracking.generation = 44;
    tracking.targetName = "ct_head";
    tracking.requestedTargetClassId = 1;
    tracking.effectiveTargetFamily = "ct";
    tracking.headBodyAdaptiveEnabled = true;
    tracking.bodyAimTopRatio = 0.28f;
    tracking.allowedClassMask = 3;
    tracking.bodyClassId = 0;
    tracking.headClassId = 1;
    tracking.selectedClassId = 0;
    tracking.activeAimRegion = AimRegionState::Body;
    tracking.aimRegionSwitchReason = AimRegionSwitchReason::BodyRecovered;
    tracking.aimAnchorRevision = 17;
    tracking.aimRegionSwitchCount = 4;
    tracking.bodyCandidateCount = 2;
    tracking.headCandidateCount = 1;
    tracking.pairedPersonCount = 1;
    tracking.ambiguousPairCount = 1;
    tracking.hasTarget = true;
    require(state.pushTrackingTrace(tracking),
            "same-frame tracking truth fixture must be accepted");

    AcquisitionTraceRecord acquisition;
    acquisition.sequenceId = tracking.sequenceId;
    acquisition.generation = tracking.generation;
    acquisition.captureSequence = 3301;
    acquisition.targetName = tracking.targetName;
    acquisition.requestedTargetClassId = tracking.requestedTargetClassId;
    acquisition.effectiveTargetFamily = tracking.effectiveTargetFamily;
    acquisition.headBodyAdaptiveEnabled = tracking.headBodyAdaptiveEnabled;
    acquisition.bodyAimTopRatio = tracking.bodyAimTopRatio;
    acquisition.allowedClassMask = tracking.allowedClassMask;
    acquisition.bodyClassId = tracking.bodyClassId;
    acquisition.headClassId = tracking.headClassId;
    acquisition.selectedClassId = tracking.selectedClassId;
    acquisition.activeAimRegion = tracking.activeAimRegion;
    acquisition.aimRegionSwitchReason = tracking.aimRegionSwitchReason;
    acquisition.aimAnchorRevision = tracking.aimAnchorRevision;
    acquisition.aimRegionSwitchCount = tracking.aimRegionSwitchCount;
    acquisition.bodyCandidateCount = tracking.bodyCandidateCount;
    acquisition.headCandidateCount = tracking.headCandidateCount;
    acquisition.pairedPersonCount = tracking.pairedPersonCount;
    acquisition.ambiguousPairCount = tracking.ambiguousPairCount;
    require(state.pushAcquisitionTrace(acquisition),
            "same-frame acquisition truth fixture must be accepted");

    const TestJson trackingJson = controlJson(
        server, TestJson{{"command", "drain_tracking_trace"}});
    const TestJson acquisitionJson = controlJson(
        server, TestJson{{"command", "drain_acquisition_trace"}});
    require(trackingJson.at("records").size() == 1 &&
                acquisitionJson.at("records").size() == 1,
            "same-frame truth fixture must emit one record per trace");
    const TestJson &trackingRow = trackingJson.at("records").at(0);
    const TestJson &acquisitionRow = acquisitionJson.at("records").at(0);
    const std::array<std::string, 16> commonFields{{
        "sequence_id", "generation", "target_name", "algorithm_revision",
        "requested_target_class_id", "effective_target_family",
        "head_body_adaptive_enabled", "body_aim_top_ratio",
        "allowed_class_mask", "body_class_id", "head_class_id",
        "selected_class_id", "active_aim_region",
        "aim_region_switch_reason", "aim_anchor_revision",
        "aim_region_switch_count",
    }};
    for (const std::string &field : commonFields) {
        require(trackingRow.at(field) == acquisitionRow.at(field),
                "Tracking and Acquisition truth diverged for field " + field);
    }
    require(trackingRow.at("body_candidate_count") ==
                acquisitionRow.at("body_candidate_count") &&
                trackingRow.at("head_candidate_count") ==
                    acquisitionRow.at("head_candidate_count") &&
                trackingRow.at("paired_person_count") ==
                    acquisitionRow.at("paired_person_count") &&
                trackingRow.at("ambiguous_pair_count") ==
                    acquisitionRow.at("ambiguous_pair_count") &&
                acquisitionRow.at("capture_sequence").get<int>() == 3301,
            "same-frame counts and capture sequence must remain exact");

    status.selectedClassId = -1;
    status.activeAimRegion = AimRegionState::Searching;
    status.aimRegionSwitchReason = AimRegionSwitchReason::None;
    state.setAimRegionStatus(status);
    const TestJson searching = controlJson(
        server, TestJson{{"command", "get_status"}});
    require(searching.at("selected_class_id").get<int>() == -1 &&
                searching.at("active_aim_region").get<std::string>() == "none",
            "Searching status must not masquerade as the requested class");
    require(session.sessionId == 1,
            "aim-region truth fixture must remain in its original trace session");
}

void testCandidateDiagnosticJsonProjection() {
    RuntimeState state(
        {"head"}, "head", 1.0f, 1.0f, "gpu", 0, "test");
    const auto session = state.startTrackingTraceSession();

    TrackingTraceRecord selection;
    selection.sequenceId = 901;
    selection.selectionState = TargetSelectionState::IdentityAmbiguous;
    selection.identityAmbiguous = true;
    TargetCandidateDiagnostic current;
    current.trackletId = 77;
    current.candidateValid = true;
    current.detectionRole = aimer::DetectionRole::Head;
    current.personTrackletId = 701;
    current.paired = true;
    current.pairCost = 0.125f;
    current.pairAmbiguous = true;
    current.activeRegionCandidate = true;
    current.classId = TARGET_CLASS;
    current.box = {101.25f, 82.5f, 20.5f, 40.25f};
    current.confidence = 0.875f;
    current.aimPoint = {111.5f, 102.625f};
    current.centerDistancePx = 109.9f;
    current.appliedGatePx = 110.0f;
    current.rejectionReason = "identity_ambiguous";
    current.selectionVisible = true;
    TargetCandidateDiagnostic retained;
    retained.trackletId = 88;
    retained.box = {20.0f, 30.0f, 10.0f, 12.0f};
    retained.rejectionReason = "none";
    selection.candidateDiagnostics = {current, retained};
    require(state.pushTrackingTrace(selection),
            "active trace must accept selection candidate diagnostics");

    AcquisitionTraceRecord rejected;
    rejected.sequenceId = 902;
    rejected.captureSequence = 902;
    rejected.candidateValid = true;
    rejected.candidateDetectionRole = aimer::DetectionRole::Head;
    rejected.candidatePersonTrackletId = 702;
    rejected.candidatePaired = true;
    rejected.candidatePairCost = 0.25f;
    rejected.candidatePairAmbiguous = true;
    rejected.candidateActiveRegion = true;
    rejected.candidateClassId = TARGET_CLASS;
    rejected.candidateConfidence = 0.625f;
    rejected.candidateBox = {120.25f, 130.5f, 22.75f, 44.5f};
    rejected.candidateAimPoint = {131.625f, 152.75f};
    rejected.candidateCenterDistancePx = 110.125f;
    rejected.candidateAppliedGatePx = 110.0f;
    rejected.candidateRejectionReason = "initial_lock_radius";
    rejected.rejectionReason = "initial_lock_radius";
    require(state.pushAcquisitionTrace(rejected),
            "active trace must accept a real rejected acquisition candidate");
    AcquisitionTraceRecord absent;
    absent.sequenceId = 903;
    absent.captureSequence = 903;
    absent.rejectionReason = "no_target_score_above_threshold";
    require(state.pushAcquisitionTrace(absent),
            "active trace must accept a frame with no detector candidate");

    FakeDetector detector;
    auto server = ControlServerTestAccess::make(state, detector, 0);
    const std::string selectionJson = ControlServerTestAccess::request(
        server, "{\"command\":\"drain_tracking_trace\"}");
    const std::size_t currentStart = selectionJson.find("\"tracklet_id\":77");
    const std::size_t retainedStart = selectionJson.find("\"tracklet_id\":88");
    require(currentStart != std::string::npos &&
                retainedStart != std::string::npos,
            "selection JSON must contain both current and retained rows");
    const std::string currentJson = selectionJson.substr(
        currentStart, selectionJson.find('}', currentStart) - currentStart);
    const std::string retainedJson = selectionJson.substr(
        retainedStart, selectionJson.find('}', retainedStart) - retainedStart);
    require(currentJson.find("\"candidate_valid\":true") != std::string::npos &&
                currentJson.find("\"detection_role\":\"head\"") !=
                    std::string::npos &&
                currentJson.find("\"person_tracklet_id\":701") !=
                    std::string::npos &&
                currentJson.find("\"paired\":true") != std::string::npos &&
                currentJson.find("\"pair_cost\":0.125") !=
                    std::string::npos &&
                currentJson.find("\"pair_ambiguous\":true") !=
                    std::string::npos &&
                currentJson.find("\"active_region_candidate\":true") !=
                    std::string::npos &&
                currentJson.find("\"class_id\":1") != std::string::npos &&
                currentJson.find("\"aim_point_x\":111.5") != std::string::npos &&
                currentJson.find("\"aim_point_y\":102.625") != std::string::npos &&
                currentJson.find("\"center_distance_px\":109.9") !=
                    std::string::npos &&
                currentJson.find("\"applied_gate_px\":110") !=
                    std::string::npos &&
                currentJson.find(
                    "\"rejection_reason\":\"identity_ambiguous\"") !=
                    std::string::npos,
            "selection JSON must preserve every approved current-candidate field");
    require(retainedJson.find("\"candidate_valid\":false") !=
                    std::string::npos &&
                retainedJson.find("\"detection_role\":null") !=
                    std::string::npos &&
                retainedJson.find("\"person_tracklet_id\":null") !=
                    std::string::npos &&
                retainedJson.find("\"pair_cost\":null") !=
                    std::string::npos &&
                retainedJson.find("\"class_id\":null") != std::string::npos &&
                retainedJson.find("\"aim_point_x\":null") != std::string::npos &&
                retainedJson.find("\"center_distance_px\":null") !=
                    std::string::npos &&
                retainedJson.find("\"applied_gate_px\":null") !=
                    std::string::npos,
            "retained tracklet-only JSON must use the validity bit and null candidate fields");

    const std::string acquisitionJson = ControlServerTestAccess::request(
        server, "{\"command\":\"drain_acquisition_trace\"}");
    const std::size_t rejectedStart =
        acquisitionJson.find("\"capture_sequence\":902");
    const std::size_t absentStart =
        acquisitionJson.find("\"capture_sequence\":903");
    require(rejectedStart != std::string::npos && absentStart != std::string::npos,
            "acquisition JSON must contain candidate-present and candidate-absent rows");
    const std::string rejectedJson = acquisitionJson.substr(
        rejectedStart,
        acquisitionJson.find('}', rejectedStart) - rejectedStart);
    const std::string absentJson = acquisitionJson.substr(
        absentStart, acquisitionJson.find('}', absentStart) - absentStart);
    require(rejectedJson.find("\"candidate_valid\":true") !=
                    std::string::npos &&
                rejectedJson.find("\"detection_role\":\"head\"") !=
                    std::string::npos &&
                rejectedJson.find("\"person_tracklet_id\":702") !=
                    std::string::npos &&
                rejectedJson.find("\"paired\":true") != std::string::npos &&
                rejectedJson.find("\"pair_cost\":0.25") !=
                    std::string::npos &&
                rejectedJson.find("\"pair_ambiguous\":true") !=
                    std::string::npos &&
                rejectedJson.find("\"active_region_candidate\":true") !=
                    std::string::npos &&
                rejectedJson.find("\"candidate_class_id\":1") !=
                    std::string::npos &&
                rejectedJson.find("\"candidate_confidence\":0.625") !=
                    std::string::npos &&
                rejectedJson.find("\"candidate_box_x\":120.25") !=
                    std::string::npos &&
                rejectedJson.find("\"candidate_aim_point_x\":131.625") !=
                    std::string::npos &&
                rejectedJson.find("\"candidate_center_distance_px\":110.125") !=
                    std::string::npos &&
                rejectedJson.find("\"candidate_applied_gate_px\":110") !=
                    std::string::npos &&
                rejectedJson.find(
                    "\"candidate_rejection_reason\":\"initial_lock_radius\"") !=
                    std::string::npos,
            "acquisition JSON must preserve the real rejected candidate");
    require(absentJson.find("\"candidate_valid\":false") !=
                    std::string::npos &&
                absentJson.find("\"detection_role\":null") !=
                    std::string::npos &&
                absentJson.find("\"person_tracklet_id\":null") !=
                    std::string::npos &&
                absentJson.find("\"pair_cost\":null") !=
                    std::string::npos &&
                absentJson.find("\"candidate_class_id\":null") !=
                    std::string::npos &&
                absentJson.find("\"candidate_confidence\":null") !=
                    std::string::npos &&
                absentJson.find("\"candidate_box_x\":null") !=
                    std::string::npos &&
                absentJson.find("\"candidate_aim_point_x\":null") !=
                    std::string::npos &&
                absentJson.find("\"candidate_center_distance_px\":null") !=
                    std::string::npos &&
                absentJson.find("\"candidate_applied_gate_px\":null") !=
                    std::string::npos,
            "a frame without a candidate must serialize nulls instead of a zero box");
    require(session.sessionId == 1,
            "candidate JSON fixture must remain in its original trace session");
}

void testRawInputMousePacketDecoding() {
    RAWMOUSE mouse{};
    mouse.usFlags = MOUSE_MOVE_RELATIVE;
    mouse.lLastX = 11;
    mouse.lLastY = -9;
    mouse.usButtonFlags =
        RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_BUTTON_5_UP | RI_MOUSE_WHEEL;
    mouse.usButtonData = static_cast<USHORT>(static_cast<SHORT>(-120));
    const RawInputTraceRecord record = RawInputMonitor::decodeMousePacket(
        mouse, 5000000, 10000000, 1234.5, "hid-mouse");
    require(record.rawInputRelative && record.rawInputDx == 11 &&
                record.rawInputDy == -9 &&
                record.rawInputEventKind == "move_button",
            "relative Raw Input motion must retain signed device deltas");
    require(record.rawInputLeftDown && record.rawInputButton5Up &&
                record.rawInputWheelDelta == -120 &&
                record.rawInputHorizontalWheelDelta == 0,
            "Raw Input button edges and signed wheel delta must decode exactly");
    require(record.rawInputQpcTicks == 5000000 &&
                record.rawInputQpcFrequency == 10000000 &&
                std::abs(record.rawInputTimeMs - 1234.5) < 1e-6,
            "Raw Input records must retain QPC and steady-clock alignment fields");

    RAWMOUSE absolute{};
    absolute.usFlags = MOUSE_MOVE_ABSOLUTE;
    absolute.lLastX = 100;
    absolute.lLastY = 200;
    const auto absoluteRecord = RawInputMonitor::decodeMousePacket(
        absolute, 6, 10, 2.0, "absolute-device");
    require(!absoluteRecord.rawInputRelative &&
                absoluteRecord.rawInputEventKind == "move",
            "absolute Raw Input packets must be labeled instead of misreported as relative");
}

void testAssistDecisionSuppressesStaleAndUnstableSnapshots() {
    const auto clean = decideAssist(
        24.0, 42.0, true, true, 0, 500.0f, true, false, "gpu");
    require(clean.allowMouse, "fresh stable observed target should allow mouse output");
    require(clean.state == AssistState::Active, "fresh stable target should be active");

    const auto crossing = decideAssist(
        18.0, 8.0, true, true, 0, 300.0f, true, true, "gpu");
    require(crossing.allowMouse,
            "normal target crossing sign flip must remain telemetry-only");

    const auto stale = decideAssist(
        62.0, 42.0, true, true, 0, 500.0f, true, false, "gpu");
    require(!stale.allowMouse, "old GPU target snapshot should be suppressed");
    require(stale.staleDrop, "old GPU target snapshot should count as stale");

    const auto predictedOnly = decideAssist(
        18.0, 42.0, true, false, 2, 500.0f, false, false, "gpu");
    require(!predictedOnly.allowMouse, "retained predicted-only miss should not drive the mouse");
    require(predictedOnly.unstableSuppressed, "predicted-only miss should count as unstable suppression");

    const auto rejected = decideAssist(
        18.0, 42.0, true, true, 0, 500.0f, false, false, "gpu");
    require(!rejected.allowMouse && rejected.unstableSuppressed,
            "observer-rejected measurement must not drive the mouse");
}

void testControlAwareObserverTimingAndRobustCovariance() {
    const GameSettings settings = GameSettings::getSettings("cs2");
    const auto t0 = std::chrono::steady_clock::time_point{} + std::chrono::seconds(1);
    constexpr float displayWidth = 2560.0f;
    constexpr float displayHeight = 1600.0f;
    GlobalMotionResult validGmc;
    validGmc.valid = true;
    validGmc.mode = GlobalMotionMode::MedianTranslation;
    validGmc.motionVarianceX = 0.25f;
    validGmc.motionVarianceY = 0.25f;

    GlobalMotionCompensatedObserver aligned;
    const auto first = aligned.observe(
        {20.0f, 0.0f}, t0, 64.0f, 64.0f, 0.2f,
        validGmc);
    require(first.measurementAccepted &&
                first.status == ObserverMeasurementStatus::Initialized,
            "first observer measurement must initialize exactly");
    const auto duplicateTimestamp = aligned.observe(
        {21.0f, 0.0f}, t0, 64.0f, 64.0f, 0.2f, validGmc);
    require(!duplicateTimestamp.measurementAccepted &&
                duplicateTimestamp.status ==
                    ObserverMeasurementStatus::NonMonotonicTimestamp,
            "non-monotonic observer input must remain suppressed");
    GlobalMotionCompensatedObserver invalidObserver;
    const auto invalidInput = invalidObserver.observe(
        {20.0f, 0.0f}, t0, 64.0f, 0.0f, 0.2f, validGmc);
    require(!invalidInput.measurementAccepted &&
                invalidInput.status == ObserverMeasurementStatus::InvalidInput,
            "invalid observer geometry must remain suppressed");
    PendingCommandPredictor commandPredictor;
    const auto firstPrediction = commandPredictor.predict(
        first.estimatedError, first.localTargetVelocityPxS,
        first.velocityConfidenceX, first.velocityConfidenceY,
        16.0, t0, settings, 1.0f, displayWidth, displayHeight,
        AimMappingMode::AdaptiveResolution);
    const cv::Point2f firstCommand = mapPixelsToCalibratedMouseCounts(
        firstPrediction.error, settings, 1.0f, displayWidth, displayHeight,
        AimMappingMode::AdaptiveResolution);
    ContinuousAimController firstFrameController;
    firstFrameController.begin(
        1, firstCommand, {}, std::hypot(firstPrediction.error.x,
                                       firstPrediction.error.y),
        1.0f, first.velocityConfidence);
    int firstFrameOutput = 0;
    for (int step = 0; step < 7; ++step) {
        firstFrameOutput += std::abs(firstFrameController.step(0.002).dx);
    }
    require(firstFrameOutput > 0,
            "first valid detection must drive the position servo within 14 ms");
    commandPredictor.recordSuccessfulCommand(
        t0 + std::chrono::milliseconds(1), 10, 0);
    const LocalMouseJacobian effectJacobian = resolveLocalMouseJacobian(
        {20.0f, 0.0f}, settings, 1.0f, displayWidth, displayHeight,
        AimMappingMode::AdaptiveResolution);
    const float expectedAfterEffect =
        20.0f - effectJacobian.xPxPerCount * 10.0f;
    const auto pendingPrediction = commandPredictor.predict(
        {20.0f, 0.0f}, {}, 0.0f, 0.0f, 16.0,
        t0 + std::chrono::milliseconds(5), settings, 1.0f,
        displayWidth, displayHeight,
        AimMappingMode::AdaptiveResolution);
    require(std::abs(pendingPrediction.error.x - expectedAfterEffect) < 0.8f,
            "a command after the frame and before prediction time must be applied once");
    const auto reflectedPrediction = commandPredictor.predict(
        {expectedAfterEffect, 0.0f}, {}, 0.0f, 0.0f, 16.0,
        t0 + std::chrono::microseconds(12500), settings, 1.0f,
        displayWidth, displayHeight,
        AimMappingMode::AdaptiveResolution);
    require(std::abs(reflectedPrediction.error.x - expectedAfterEffect) < 0.25f &&
                std::abs(reflectedPrediction.pendingCommandEffectPx.x) < 0.001f,
            "a command already represented by the frame must not be deducted twice");
    aligned.reset();
    const auto afterReset = aligned.observe(
        {20.0f, 0.0f}, t0 + std::chrono::milliseconds(25),
        64.0f, 64.0f, 0.2f, validGmc);
    require(afterReset.measurementAccepted &&
                std::abs(afterReset.estimatedError.x - 20.0f) < 0.001f &&
                afterReset.velocityConfidence == 0.0f,
            "observer reset must clear local velocity state");

    GlobalMotionCompensatedObserver recoilCompensated;
    (void)recoilCompensated.observe(
        {0.0f, 0.0f}, t0, 64.0f, 64.0f, 0.2f, validGmc);
    GlobalMotionCompensatedObserver::ObservationResult compensatedResult;
    for (int frame = 1; frame <= 8; ++frame) {
        GlobalMotionResult cameraShift = validGmc;
        cameraShift.motionAtReference = {5.0f, -2.0f};
        compensatedResult = recoilCompensated.observe(
            {5.0f * frame, -2.0f * frame},
            t0 + std::chrono::microseconds(frame * 12500),
            64.0f, 64.0f, 0.2f, cameraShift);
    }
    require(std::hypot(compensatedResult.localTargetVelocityPxS.x,
                       compensatedResult.localTargetVelocityPxS.y) < 20.0f,
            "coherent global camera motion must not be learned as local target velocity");
    GlobalMotionResult invalidGmc;
    const auto fallbackPosition = recoilCompensated.observe(
        {44.0f, -17.0f}, t0 + std::chrono::microseconds(9 * 12500),
        64.0f, 64.0f, 0.2f, invalidGmc);
    require(fallbackPosition.measurementAccepted &&
                fallbackPosition.velocityConfidence == 0.0f &&
                std::abs(fallbackPosition.estimatedError.x - 44.0f) < 0.001f,
            "invalid GMC must preserve immediate position servo and suppress velocity trust");

    GlobalMotionCompensatedObserver normal;
    GlobalMotionCompensatedObserver robust;
    for (GlobalMotionCompensatedObserver *observer : {&normal, &robust}) {
        (void)observer->observe(
            {}, t0, 64.0f, 64.0f, 0.2f, validGmc);
        (void)observer->observe(
            {}, t0 + std::chrono::microseconds(12500),
            64.0f, 64.0f, 0.2f, validGmc);
    }
    const auto normalUpdate = normal.observe(
        {}, t0 + std::chrono::milliseconds(25),
        64.0f, 64.0f, 0.2f, validGmc);
    const auto robustUpdate = robust.observe(
        {200.0f, 0.0f}, t0 + std::chrono::milliseconds(25),
        64.0f, 64.0f, 0.2f, validGmc);
    require(robustUpdate.measurementAccepted && robustUpdate.nisX > 100.0f,
            "isolated severe innovation with good geometry must stay accepted");
    require(std::abs(robustUpdate.estimatedError.x - 200.0f) < 80.0f,
            "good-geometry motion must preserve current position evidence");
    require(robustUpdate.positionVarianceY <=
                normalUpdate.positionVarianceY + 0.01f,
            "horizontal model mismatch must not inflate the vertical axis");

    GlobalMotionCompensatedObserver reject;
    const auto beforeReject = reject.observe(
        {}, t0, 64.0f, 64.0f, 0.2f, validGmc);
    const auto rejected = reject.observe(
        {220.0f, 0.0f}, t0 + std::chrono::microseconds(12500),
        16.0f, 16.0f, 0.9f, validGmc);
    require(!rejected.measurementAccepted &&
                rejected.status == ObserverMeasurementStatus::GeometryRejected,
            "severe NIS plus association and geometry anomalies must reject measurement");
    require(rejected.positionVarianceX >= beforeReject.positionVarianceX &&
                rejected.positionVarianceY >= beforeReject.positionVarianceY,
            "a rejected measurement must not shrink observer covariance");

    GlobalMotionCompensatedObserver reversing;
    GlobalMotionCompensatedObserver::ObservationResult steadyMotion;
    for (int frame = 0; frame < 10; ++frame) {
        steadyMotion = reversing.observe(
            {static_cast<float>(frame) * 6.25f, 0.0f},
            t0 + std::chrono::microseconds(frame * 12500),
            64.0f, 64.0f, 0.2f, validGmc);
    }
    require(steadyMotion.velocityConfidence > 0.15f,
            "steady motion must establish usable velocity confidence");

    GlobalMotionCompensatedObserver ordinaryManeuver;
    for (int frame = 0; frame < 10; ++frame) {
        (void)ordinaryManeuver.observe(
            {static_cast<float>(frame) * 6.25f, 0.0f},
            t0 + std::chrono::microseconds(frame * 12500),
            64.0f, 64.0f, 0.2f, validGmc);
    }
    const auto firstAcceleration = ordinaryManeuver.observe(
        {80.0f, 0.0f}, t0 + std::chrono::microseconds(10 * 12500),
        64.0f, 64.0f, 0.2f, validGmc);
    const auto accelerated = ordinaryManeuver.observe(
        {110.0f, 0.0f}, t0 + std::chrono::microseconds(11 * 12500),
        64.0f, 64.0f, 0.2f, validGmc);
    require(firstAcceleration.measurementAccepted &&
                accelerated.measurementAccepted && accelerated.maneuverX &&
                !accelerated.maneuverY &&
                accelerated.velocityConfidenceX <= 0.751f,
            "two coherent horizontal innovations must raise only horizontal maneuver Q");

    const auto reversal = reversing.observe(
        {37.5f, 0.0f}, t0 + std::chrono::microseconds(10 * 12500),
        64.0f, 64.0f, 0.2f, validGmc);
    require(reversal.directionChangeX && !reversal.directionChangeY &&
                reversal.maneuverX && !reversal.maneuverY &&
                reversal.velocityConfidenceX <= 0.351f &&
                reversal.velocityConfidenceY > reversal.velocityConfidenceX,
            "confirmed horizontal turn must not suppress vertical confidence");

    GlobalMotionCompensatedObserver::ObservationResult recovered = reversal;
    for (int frame = 1; frame <= 10; ++frame) {
        recovered = reversing.observe(
            {37.5f - static_cast<float>(frame) * 6.25f, 0.0f},
            t0 + std::chrono::microseconds((10 + frame) * 12500),
            64.0f, 64.0f, 0.2f, validGmc);
    }
    require(recovered.velocityConfidenceX > reversal.velocityConfidenceX,
            "stable post-turn measurements must recover confidence after the 20ms time constant");

    require(std::abs(computePredictionHorizonMs(10.0) - 16.0f) < 0.001f &&
                computePredictionHorizonMs(100.0) == 27.0f,
            "single prediction horizon must use target age plus 6 ms and cap at 27 ms");
    require(shouldResetControlForTrack(0, 1) &&
                shouldResetControlForTrack(1, 2) &&
                !shouldResetControlForTrack(2, 2),
            "zero-to-new and switch transitions must clear old control state exactly once");
}

void testHotkeyParsingAndRuntimeUpdates() {
    const HotkeyValidationResult valid = validateHotkeyBindings(
        {"Ctrl+f8", "Ctrl+f9", "Shift+Mouse4", "Alt+t"});
    require(valid.valid, "keyboard and mouse hotkey chords must validate");
    require(valid.normalized.keyTrackingToggle == "none" && valid.normalized.trackingTrigger == "none",
        "legacy aggregate bindings must default new actions and the hold trigger to none");
    require(valid.normalized.pause == "Ctrl+F8" &&
                valid.normalized.resume == "Ctrl+F9" &&
                valid.normalized.ctHead == "Shift+Mouse4" &&
                valid.normalized.tHead == "Alt+T",
            "hotkeys must use stable canonical names");

    require(!validateHotkeyBindings(
                 {"Ctrl+F8", "Alt+F8", "none", "none"}).valid,
            "two actions must not share the same main key");
    require(!validateHotkeyBindings(
                 {"Mouse1", "none", "none", "none"}).valid,
            "mouse left button must be rejected");
    require(!validateHotkeyBindings(
                 {"Alt+F4", "none", "none", "none"}).valid,
            "Windows reserved combinations must be rejected");
    require(!validateHotkeyBindings(
                 {"Q", "none", "none", "none"}).valid,
            "ordinary keyboard keys must require a modifier");
    const auto adaptiveBinding = validateHotkeyBindings({"none", "none", "none", "none", "ctrl+f10"});
    require(adaptiveBinding.valid && adaptiveBinding.normalized.headBodyAdaptive == "Ctrl+F10",
            "head/body adaptive binding must use the common canonical grammar");
    require(!validateHotkeyBindings({"F10", "none", "none", "none", "Ctrl+F10"}).valid,
            "head/body adaptive binding must participate in main-key conflicts");

    RuntimeState state(
        {"ct", "ct_head", "t", "t_head"}, "ct_head", 1.0f, 1.0f,
        "gpu", 0, "test", {"none", "none", "none", "none"});
    state.setAimAnchorStatus(7, 3);
    auto expected = state.trackingConfig().snapshot()->values();
    for (bool enabled : {true, false, true, false}) {
        require(state.toggleHeadBodyAdaptive(), "head/body hotkey must toggle through guarded parameter mutation");
        expected["selection.body_first_head_fallback_enabled"] = enabled;
        require(state.trackingConfig().snapshot()->values() == expected,
                "head/body hotkey must preserve every other parameter");
    }
    const std::string adaptiveSession = "12345678-1234-1234-1234-123456789abc";
    require(state.lockTrackingParameters(adaptiveSession, GetCurrentProcessId(), 30000).ok,
            "controlled head/body lock must start");
    require(!state.toggleHeadBodyAdaptive() && state.trackingConfig().snapshot()->values() == expected,
            "head/body hotkey must preserve parameters during configuration protection");
    require(state.unlockTrackingParameters(adaptiveSession).ok, "controlled head/body lock must release");
    require(state.getAimAnchorRevision() == 7 &&
                state.getAimRegionSwitchCount() == 3,
            "runtime aim-anchor status must round-trip atomically per field");
    state.setCaptureStatus(CaptureRuntimeStatus{
        "cs2-window", "cs2-window", true, 4242, true, "none", true,
        100, 200, 1600, 900, 320, 320,
        DesktopRect{640, 490, 320, 320},
    });
    const CaptureRuntimeStatus publishedCapture = state.getCaptureStatus();
    require(publishedCapture.requestedMode == "cs2-window" &&
                publishedCapture.effectiveMode == "cs2-window" &&
                publishedCapture.windowFound &&
                publishedCapture.windowPid == 4242 &&
                publishedCapture.outputMatch &&
                publishedCapture.fallbackReason == "none" &&
                publishedCapture.configValid,
            "runtime capture truth must publish as one consistent snapshot");
    const DesktopRect publishedCaptureRegion = state.getDesktopCaptureRegion();
    require(publishedCaptureRegion.left == 640 &&
                publishedCaptureRegion.top == 490 &&
                publishedCaptureRegion.width == 320 &&
                publishedCaptureRegion.height == 320,
            "runtime preview must receive the actual desktop capture rectangle");
    FakeDetector captureDetector;
    auto captureServer = ControlServerTestAccess::make(state, captureDetector, 0);
    const std::string captureStatus = ControlServerTestAccess::request(
        captureServer, "{\"command\":\"get_status\"}");
    require(captureStatus.find("\"capture_requested_mode\":\"cs2-window\"") !=
                std::string::npos &&
                captureStatus.find("\"capture_effective_mode\":\"cs2-window\"") !=
                    std::string::npos &&
                captureStatus.find("\"capture_window_found\":true") !=
                    std::string::npos &&
                captureStatus.find("\"capture_window_pid\":4242") !=
                    std::string::npos &&
                captureStatus.find("\"capture_output_match\":true") !=
                    std::string::npos &&
                captureStatus.find("\"capture_fallback_reason\":\"none\"") !=
                    std::string::npos &&
                captureStatus.find("\"capture_config_valid\":true") !=
                    std::string::npos &&
                captureStatus.find("\"capture_mode\":\"cs2-window\"") !=
                    std::string::npos &&
                captureStatus.find("\"aim_anchor_revision\":7") !=
                    std::string::npos &&
                captureStatus.find("\"aim_region_switch_count\":3") !=
                    std::string::npos,
            "get_status must expose capture and aim-anchor runtime truth");
    const std::uint64_t resetGeneration = state.getResetToken();
    state.setPaused(true);
    require(state.isPaused() && state.getResetToken() == resetGeneration + 1,
            "pause must change state and advance reset generation once");
    state.setPaused(true);
    require(state.getResetToken() == resetGeneration + 1,
            "repeated pause must be idempotent");
    state.setPaused(false);
    require(!state.isPaused() && state.getResetToken() == resetGeneration + 2,
            "resume must change state and advance reset generation once");
    state.setPaused(false);
    require(state.getResetToken() == resetGeneration + 2,
            "repeated resume must be idempotent");

    const std::uint64_t generation = state.getHotkeyGeneration();
    std::string error;
    require(state.setHotkeyBinding(
                HotkeyAction::Pause, "Ctrl+Mouse4", &error),
            "valid runtime hotkey update must succeed");
    require(state.getHotkeyBindings().pause == "Ctrl+Mouse4" &&
                state.getHotkeyGeneration() == generation + 1,
            "runtime hotkey update must publish a new generation");
    require(!state.setHotkeyBinding(
                HotkeyAction::SelectCtHead, "Alt+Mouse4", &error),
            "runtime update must reject a shared main key");
    require(state.setHotkeyBinding(
                HotkeyAction::Resume, "Ctrl+Mouse5", &error),
            "pause and resume must have independent runtime bindings");
    require(state.getHotkeyBindings().resume == "Ctrl+Mouse5",
            "resume binding must be stored independently from pause");
    const auto adaptiveResponse = ControlServerTestAccess::request(captureServer,
        "{\"command\":\"set_hotkey_head_body_adaptive\",\"value\":\"F10\"}");
    require(adaptiveResponse.find("\"ok\":true") != std::string::npos &&
                adaptiveResponse.find("\"hotkey_head_body_adaptive\":\"F10\"") != std::string::npos,
            "Core must accept and confirm the head/body adaptive binding");
    require(state.getHotkeyBindings().headBodyAdaptive == "F10",
            "head/body adaptive binding must persist in runtime state");

    require(!state.getDebugPreviewSettings().enabled &&
                state.getDebugPreviewSettings().showDetections &&
                !state.getDebugPreviewSettings().showBenchmarkTimestamp,
            "debug preview must default off with Benchmark timestamp hidden");
    state.setPreviewEnabled(true);
    state.setPreviewOption(&DebugPreviewSettings::showDetections, false);
    state.setPreviewOption(&DebugPreviewSettings::showPredictedAimVector, false);
    state.setPreviewOption(&DebugPreviewSettings::showBenchmarkTimestamp, true);
    state.setPreviewCounters(12, 5, 12);
    state.setPreviewFps(29.0);
    const DebugPreviewSettings preview = state.getDebugPreviewSettings();
    require(preview.enabled && !preview.showDetections &&
                !preview.showPredictedAimVector && preview.showActiveTrack &&
                preview.showBenchmarkTimestamp &&
                state.getPreviewPublishCount() == 12 &&
                state.getPreviewOverwriteCount() == 5 &&
                state.getPreviewCloneCount() == 12 &&
                std::abs(state.getPreviewFps() - 29.0) < 0.001,
            "runtime preview controls and telemetry must round-trip independently");
    state.setPreviewEnabled(false);
    require(!state.getDebugPreviewSettings().enabled && state.getPreviewFps() == 0.0,
            "disabling preview must clear only its displayed refresh rate");
}

void testCaptureModeTruthMatrix() {
    const DesktopRect output{0, 0, 1920, 1080};
    const CaptureWindowCandidate validWindow{
        true, true, 101, DesktopRect{160, 90, 1600, 900}};
    const CaptureSelection valid = resolveCaptureSelection(
        CaptureMode::Cs2Window, validWindow, output);
    require(valid.requestedMode == CaptureMode::Cs2Window &&
                valid.effectiveMode == CaptureMode::Cs2Window &&
                valid.windowFound && valid.windowPid == 101 &&
                valid.outputMatch &&
                valid.fallbackReason == CaptureFallbackReason::None &&
                valid.configValid && valid.sourceRect.left == 160,
            "a valid CS2 client on the selected output must remain cs2-window");

    const CaptureSelection missing = resolveCaptureSelection(
        CaptureMode::Cs2Window, CaptureWindowCandidate{}, output);
    require(missing.effectiveMode == CaptureMode::PrimaryCenter &&
                !missing.windowFound && missing.windowPid == 0 &&
                !missing.outputMatch &&
                missing.fallbackReason ==
                    CaptureFallbackReason::Cs2WindowNotFoundOrInvalid &&
                !missing.configValid && missing.sourceRect.left == output.left,
            "a missing CS2 window must fall back explicitly and invalidate config");

    const CaptureWindowCandidate invalidClient{
        true, false, 202, DesktopRect{100, 100, 200, 100}};
    const CaptureSelection invalid = resolveCaptureSelection(
        CaptureMode::Cs2Window, invalidClient, output);
    require(invalid.effectiveMode == CaptureMode::PrimaryCenter &&
                !invalid.windowFound && invalid.windowPid == 202 &&
                !invalid.outputMatch &&
                invalid.fallbackReason ==
                    CaptureFallbackReason::Cs2WindowNotFoundOrInvalid &&
                !invalid.configValid,
            "an invalid CS2 client must retain PID but remain an invalid fallback");

    const CaptureWindowCandidate wrongOutput{
        true, true, 303, DesktopRect{2100, 100, 1600, 900}};
    const CaptureSelection offOutput = resolveCaptureSelection(
        CaptureMode::Cs2Window, wrongOutput, output);
    require(offOutput.effectiveMode == CaptureMode::PrimaryCenter &&
                offOutput.windowFound && offOutput.windowPid == 303 &&
                !offOutput.outputMatch &&
                offOutput.fallbackReason ==
                    CaptureFallbackReason::Cs2WindowOffSelectedOutput &&
                !offOutput.configValid,
            "a valid CS2 client on another output must publish the precise fallback");

    const CaptureSelection explicitPrimary = resolveCaptureSelection(
        CaptureMode::PrimaryCenter, CaptureWindowCandidate{}, output);
    require(explicitPrimary.requestedMode == CaptureMode::PrimaryCenter &&
                explicitPrimary.effectiveMode == CaptureMode::PrimaryCenter &&
                !explicitPrimary.windowFound && explicitPrimary.windowPid == 0 &&
                explicitPrimary.outputMatch &&
                explicitPrimary.fallbackReason == CaptureFallbackReason::None &&
                explicitPrimary.configValid,
            "an explicit primary-center request must be valid and not be a fallback");
    require(std::string(captureFallbackReasonName(
                CaptureFallbackReason::Cs2WindowNotFoundOrInvalid)) ==
                "cs2_window_not_found_or_invalid" &&
                std::string(captureFallbackReasonName(
                    CaptureFallbackReason::Cs2WindowOffSelectedOutput)) ==
                    "cs2_window_off_selected_output",
            "capture fallback reasons must remain within the approved vocabulary");
}
}

int main() {
    try {
        const auto run = [](const char *name, const auto &test) {
            std::cerr << "[ RUN      ] " << name << std::endl;
            test();
        };
#define RUN_TEST(test) run(#test, test)
        RUN_TEST(testEndToEndTopK300FixtureAndFakeMouseBackend);
        RUN_TEST(testDeterministicTopK300ControlChain);
        RUN_TEST(testTrackingConfigHotReloadDetectionTrackerAndMotion);
        RUN_TEST(testTrackingConfigHotReloadObserverGmcControlFireAndAutoAim);
        RUN_TEST(testTrackingConfigFrameRevisionResetTrackAndPauseBoundaries);
        RUN_TEST(testDetectorCapacityAlwaysPreservesHighConfidenceCandidates);
        RUN_TEST(testPersonObservationFusionSingleHeadOnlyAndRoles);
        RUN_TEST(testPersonObservationFusionDeterministicAssignmentAndOrder);
        RUN_TEST(testPersonObservationFusionAmbiguityLowAndDuplicateSuppression);
        RUN_TEST(testAdaptiveAimRegionBodyHeadBodyStateMachine);
        RUN_TEST(testAdaptiveAimRegionLowAndAmbiguityPermissions);
        RUN_TEST(testAdaptiveAimRegionMultiTargetIdentityAndHandoff);
        RUN_TEST(testAdaptiveAimRegionPerformanceGate);
        RUN_TEST(testBodyAimTopRatioCoordinates);
        RUN_TEST(testAimAnchorRevisionObserverAndControllerHandoff);
        RUN_TEST(testTrackerKeepsTrackId);
        RUN_TEST(testTrackerMissingFrames);
        RUN_TEST(testTrackerUsesIrregularMeasurementIntervals);
        RUN_TEST(testTrackletObservedCentricMotionUsesTwentyMillisecondHistory);
        RUN_TEST(testTrackletOcmCapsMissingPredictionAndOruUsesActualIntervals);
        RUN_TEST(testOruRequiresExplicitMissAndCapsReplayAtEightSteps);
        RUN_TEST(testLowConfidenceCannotCreateOrConfirmTracks);
        RUN_TEST(testConfirmedTrackUsesLowConfidenceOnlyForConservativeContinuation);
        RUN_TEST(testLowConfidenceDoesNotRefreshHighLifetime);
        RUN_TEST(testHiddenLowContinuationExpiresAtOneHundredTwentyFiveMilliseconds);
        RUN_TEST(testLowConfidenceUniquenessAndShadowGates);
        RUN_TEST(testLowConfidenceCannotTriggerOruAfterMissingFrame);
        RUN_TEST(testTrackerInitialLockRadius);
        RUN_TEST(testCandidateDiagnosticsPreserveInitialLockBoundary);
        RUN_TEST(testCandidateDiagnosticsPreserveMinimumAssociationGateBoundary);
        RUN_TEST(testIdentityAmbiguityRetainsRejectedCandidates);
        RUN_TEST(testSuccessorRejectionRetainsRealCandidate);
        RUN_TEST(testTrackerDoesNotSwitchToFrameCenterDistractor);
        RUN_TEST(testCrowdLockKeepsCurrentSideBySideTarget);
        RUN_TEST(testVisibleOriginalIgnoresCloserNonOccludingTarget);
        RUN_TEST(testCandidateOrderDoesNotChangeIdentity);
        RUN_TEST(testOccludingEntrantCreatesOneExplicitHandoff);
        RUN_TEST(testDisappearedTargetSelectsNearestSuccessorAnchor);
        RUN_TEST(testEdgeCandidateDoesNotStealCenterTarget);
        RUN_TEST(testKalmanOutputsCorrectedStateAndObservationCount);
        RUN_TEST(testKalmanConvergesAcrossMeasurementRatesAndSpeeds);
        RUN_TEST(testFloatDetectionAndAimPointPreserveSubpixelCoordinates);
        RUN_TEST(testNative320TrackerMigrationPreservesPhysicalMotion);
        RUN_TEST(testCs2FourByThreeStretchMapping);
        RUN_TEST(testPresentTimestampValidation);
        RUN_TEST(testFramePacketOwnershipAndSingleSlotOverwrite);
        RUN_TEST(testCaptureInferenceRateSemantics);
        RUN_TEST(testGenerationRules);
        RUN_TEST(testInferenceCapacityUsesCompleteInferDurations);
        RUN_TEST(testA14MeasurementNoiseAndBandwidthBounds);
        RUN_TEST(testContinuousControllerCurveAndTimeNormalization);
        RUN_TEST(testControllerTuningGmcAndReacquireLimits);
        RUN_TEST(testFireGainSchedulerWindowsAndImmediateDisqualification);
        RUN_TEST(testTrackAgeAndControllerGainEligibility);
        RUN_TEST(testDefaultControllerTrajectoryGolden);
        RUN_TEST(testAxisDemandRatiosAndIndependentDisable);
        RUN_TEST(testTrackingDispatchUsesCurrentCommittedAxes);
        RUN_TEST(testTrackingOutputPermissionReasonsAndRevisions);
        RUN_TEST(testInputBackendOperationProtocolAndRetry);
        RUN_TEST(testInputBackendShutdownAndDispatchBoundary);
        RUN_TEST(testControlledInputVerificationProtocol);
        RUN_TEST(testTrackingOutputRevocationsSerializeWithDispatch);
        RUN_TEST(testKeyTrackingOutputDemandMatrix);
        RUN_TEST(testPreviewProtectionRequiresFreshFrames);
        RUN_TEST(testCaptureChangesRefreshPreviewGeometryImmediately);
        RUN_TEST(testHotkeyVoiceUsesConfirmedActionChanges);
        RUN_TEST(testAtomicHotkeyPreferencesDoNotEnableAutomaticOutput);
        RUN_TEST(testHotkeyRecordingProtocolAndLease);
        RUN_TEST(testKeyTrackingConfigurationRevisionIsIndependentOfHold);
        RUN_TEST(testBasicConfigurationProtectionPreservesPauseAndTracking);
        RUN_TEST(testRuntimeFailureKeepsTypedFirstCause);
        RUN_TEST(testRuntimeDiagnosticSourceAndPolling);
        RUN_TEST(testKeyTrackingConfigurationProtocol);
        RUN_TEST(testProfileChangePreservesDispatchedCalibrationAndTiming);
        RUN_TEST(testPendingCommandsPruneIndependentTimingAcrossProfiles);
        RUN_TEST(testAxisRatiosRetainOfflineStabilityAndSharedLimits);
        RUN_TEST(testDirectionChangeUsesAxisLocalAccelerationBoundedBraking);
        RUN_TEST(testTrackingTraceIsBoundedAndDrainable);
        RUN_TEST(testAimRegionStatusAndTraceTruthProjection);
        RUN_TEST(testCandidateDiagnosticJsonProjection);
        RUN_TEST(testRawInputMousePacketDecoding);
        RUN_TEST(testAssistDecisionSuppressesStaleAndUnstableSnapshots);
        RUN_TEST(testControlAwareObserverTimingAndRobustCovariance);
        RUN_TEST(testCaptureModeTruthMatrix);
        RUN_TEST(testHotkeyParsingAndRuntimeUpdates);
        RUN_TEST(testGlobalMotionEstimatorRecoversBackgroundShift);
        RUN_TEST(testGlobalMotionEstimatorHandlesAffineMotionAndMasks);
        RUN_TEST(testControlServerBindFailsSynchronously);
        RUN_TEST(testControlServerStopIsIdempotent);
        RUN_TEST(testBasicSettingsStatusPreservesFloatPrecision);
        RUN_TEST(testBenchmarkCapabilitiesPreserveTraceQueues);
        RUN_TEST(testPreviewLifecycleStateAndErrorProjection);
        RUN_TEST(testRemovedDiagnosticRecordingCommandsAreUnsupported);
        RUN_TEST(testTrackingParameterControlProtocolAndLockLifecycle);
#undef RUN_TEST
    } catch (const std::exception &ex) {
        std::cerr << "AimRuntimeTests failed: " << ex.what() << std::endl;
        return 1;
    }

    std::cout << "AimRuntimeTests passed" << std::endl;
    return 0;
}
