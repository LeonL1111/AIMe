/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "AimRuntime.hpp"
#include "DebugPreviewTypes.hpp"
#include "DesktopRect.hpp"
#include "HotkeyManager.hpp"
#include "TrackingConfig.hpp"
#include "ErrorCode.hpp"

class Detector;
namespace aime::runtime { class RuntimeLog; }
struct MouseInitializationResult;
struct PreviewOutputSafety;
class HotkeyVoice;
struct HotkeyVoiceStatus;

struct TrackingParametersLockInfo {
    bool locked{false};
    std::string sessionId;
    std::uint32_t ownerPid{0};
    std::uint64_t revision{0};
    std::string manifestSha256;
    std::string profileSha256;
    std::int64_t leaseMs{0};
    std::int64_t remainingLeaseMs{0};
};

struct TrackingParametersMutationResult {
    aimer::TrackingConfigApplyResult result;
    bool rejectedByLock{false};
    TrackingParametersLockInfo lock;
};

struct TrackingParametersLockOperationResult {
    bool ok{false};
    TrackingParametersLockInfo lock;
    std::string errorCode;
    std::string error;
};

struct RuntimePerformanceSummary {
    double inferFpsP1{0.0};
    double inferFpsP50{0.0};
    double inferFpsP95{0.0};
    double inferCapacityFps{0.0};
    std::uint64_t inferTotalSampleCount{0};
    std::uint64_t pipelineSampleCount{0};
    std::uint64_t performanceSampleLimit{0};
    double inferTotalMsAvg{0.0};
    double inferTotalMsP50{0.0};
    double inferTotalMsP95{0.0};
    double inferTotalMsP99{0.0};
    double captureMsAvg{0.0};
    double captureMsP95{0.0};
    double captureMsP99{0.0};
    double preprocessMsAvg{0.0};
    double preprocessMsP95{0.0};
    double preprocessMsP99{0.0};
    double ortRunMsAvg{0.0};
    double ortRunMsP95{0.0};
    double ortRunMsP99{0.0};
    double postprocessMsAvg{0.0};
    double postprocessMsP95{0.0};
    double postprocessMsP99{0.0};
    double h2dMsAvg{0.0};
    double h2dMsP95{0.0};
    double h2dMsP99{0.0};
    double cudaComputeMsAvg{0.0};
    double cudaComputeMsP95{0.0};
    double cudaComputeMsP99{0.0};
    double d2hMsAvg{0.0};
    double d2hMsP95{0.0};
    double d2hMsP99{0.0};
    double trackMsAvg{0.0};
    double trackMsP95{0.0};
    double trackMsP99{0.0};
    double detectLoopMsAvg{0.0};
    double detectLoopMsP95{0.0};
    double detectLoopMsP99{0.0};
    double frameToPublishMsAvg{0.0};
    double frameToPublishMsP95{0.0};
    double frameToPublishMsP99{0.0};
    double inferPipelineMsAvg{0.0};
    double inferPipelineMsP95{0.0};
    double inferPipelineMsP99{0.0};
    bool ioBindingEnabled{false};
    bool cudaGraphEnabled{false};
    std::string cudaGraphFallbackReason;
    std::string requestedGpuMode{"not-applicable"};
    std::string activeGpuMode{"not-applicable"};
    bool gpuModeSelfTestPassed{true};
    std::string gpuModeFallbackReason;
};

struct CaptureRuntimeStatus {
    std::string requestedMode{"primary-center"};
    std::string effectiveMode{"primary-center"};
    bool windowFound{false};
    std::uint32_t windowPid{0};
    bool outputMatch{true};
    std::string fallbackReason{"none"};
    bool configValid{true};
    int captureLeft{0};
    int captureTop{0};
    int captureWidth{0};
    int captureHeight{0};
    int cropWidth{0};
    int cropHeight{0};
    DesktopRect desktopCaptureRegion{};
    std::uintptr_t windowHandle{0};
    DesktopRect outputDesktopRegion{};
};

struct AimRegionRuntimeStatus {
    std::string targetName;
    int requestedTargetClassId{-1};
    std::string effectiveTargetFamily{"none"};
    bool headBodyAdaptiveEnabled{false};
    float bodyAimTopRatio{0.28f};
    std::uint32_t allowedClassMask{0};
    int bodyClassId{-1};
    int headClassId{-1};
    int selectedClassId{-1};
    AimRegionState activeAimRegion{AimRegionState::Searching};
    AimRegionSwitchReason aimRegionSwitchReason{
        AimRegionSwitchReason::None};
    std::uint64_t aimAnchorRevision{0};
    std::uint64_t aimRegionSwitchCount{0};
    int bodyCandidateCount{0};
    int headCandidateCount{0};
    int pairedPersonCount{0};
    int ambiguousPairCount{0};
};

struct TrackingTraceRecord {
    std::uint64_t sessionId{0};
    std::uint64_t recordId{0};
    std::uint64_t sequenceId{0};
    std::uint64_t generation{0};
    std::uint64_t outputPermissionRevision{0};
    bool keyTrackingEnabled{false};
    bool triggerHeld{false};
    bool outputAllowed{false};
    std::string noOutputReason;
    std::string eventType{"sample"};
    std::string endReason;
    std::string targetName;
    std::string algorithmRevision{AIME_ALGORITHM_REVISION};
    int requestedTargetClassId{-1};
    std::string effectiveTargetFamily{"none"};
    bool headBodyAdaptiveEnabled{false};
    float bodyAimTopRatio{0.28f};
    std::uint32_t allowedClassMask{0};
    int bodyClassId{-1};
    int headClassId{-1};
    AimRegionState activeAimRegion{AimRegionState::Searching};
    AimRegionSwitchReason aimRegionSwitchReason{
        AimRegionSwitchReason::None};
    std::uint64_t aimAnchorRevision{0};
    std::uint64_t aimRegionSwitchCount{0};
    int bodyCandidateCount{0};
    int headCandidateCount{0};
    int pairedPersonCount{0};
    int ambiguousPairCount{0};
    bool hasTarget{false};
    LockState lockState{LockState::Searching};
    int trackId{0};
    int trackObservations{0};
    int candidateCount{0};
    int highCandidateCount{0};
    int lowCandidateCount{0};
    int shadowLowCandidateCount{0};
    int candidateOverflowCount{0};
    bool observedThisFrame{false};
    bool crowdMode{false};
    std::uint64_t selectedTrackletId{0};
    std::uint64_t previousTrackletId{0};
    TargetSelectionState selectionState{TargetSelectionState::Searching};
    TargetSelectionReason selectionReason{TargetSelectionReason::None};
    bool selectedTargetVisible{false};
    bool identityAmbiguous{false};
    bool occlusionDetected{false};
    std::uint64_t occluderTrackletId{0};
    float successorAnchorX{0.0f};
    float successorAnchorY{0.0f};
    float successorDistancePx{0.0f};
    int visibleTrackletCount{0};
    int retainedTrackletCount{0};
    std::vector<TargetCandidateDiagnostic> candidateDiagnostics;
    bool associationVisible{false};
    bool selectionVisible{false};
    MeasurementQuality measurementQuality{MeasurementQuality::Predicted};
    AssociationStage associationStage{AssociationStage::None};
    bool lowConfidenceMatch{false};
    float associationCost{0.0f};
    float associationSecondBestMargin{0.0f};
    TrackingRejectReason lowMatchRejectReason{TrackingRejectReason::None};
    float lastHighAgeMs{0.0f};
    float trackAgeMs{0.0f};
    bool trackConfirmed{false};
    int trackMissedFrames{0};
    float ocmHorizonMs{0.0f};
    float ocmActualDtMs{0.0f};
    float ocmVelocityX{0.0f};
    float ocmVelocityY{0.0f};
    float ocmPredictionDtMs{0.0f};
    bool ocmVelocityTrusted{false};
    bool oruApplied{false};
    int oruSteps{0};
    float oruGapMs{0.0f};
    OruRejectReason oruRejectReason{OruRejectReason::None};
    bool signFlip{false};
    bool coasting{false};
    bool rateLimited{false};
    bool accelerationLimited{false};
    bool fireDown{false};
    bool firePressedEdge{false};
    std::uint64_t burstId{0};
    double frameDtMs{0.0};
    double presentationTimeMs{0.0};
    double targetAgeMs{0.0};
    double missedSeconds{0.0};
    float rawErrorX{0.0f};
    float rawErrorY{0.0f};
    float estimatedErrorX{0.0f};
    float estimatedErrorY{0.0f};
    float predictedErrorX{0.0f};
    float predictedErrorY{0.0f};
    float effectiveErrorX{0.0f};
    float effectiveErrorY{0.0f};
    float targetVelocityX{0.0f};
    float targetVelocityY{0.0f};
    float mixedVelocityX{0.0f};
    float mixedVelocityY{0.0f};
    float localTargetVelocityX{0.0f};
    float localTargetVelocityY{0.0f};
    std::uint64_t captureSequence{0};
    std::uint64_t globalMotionReferenceSequence{0};
    bool globalMotionValid{false};
    std::string globalMotionMode{"invalid"};
    float globalMotionX{0.0f};
    float globalMotionY{0.0f};
    float globalMotionRotationDegrees{0.0f};
    float globalMotionScale{1.0f};
    int globalMotionInliers{0};
    float globalMotionInlierRatio{0.0f};
    int globalMotionCoveredCells{0};
    float globalMotionCoverageRatio{0.0f};
    float globalMotionResidualPx{0.0f};
    float globalMotionP90ResidualPx{0.0f};
    float globalMotionVarianceX{0.0f};
    float globalMotionVarianceY{0.0f};
    double globalMotionMs{0.0};
    float pendingCommandEffectX{0.0f};
    float pendingCommandEffectY{0.0f};
    float positionServoTermX{0.0f};
    float positionServoTermY{0.0f};
    float velocityServoTermX{0.0f};
    float velocityServoTermY{0.0f};
    float boxWidth{0.0f};
    float boxHeight{0.0f};
    float detectionConfidence{0.0f};
    int selectedClassId{-1};
    float rawBoxCenterX{0.0f};
    float rawBoxCenterY{0.0f};
    float rawBoxWidth{0.0f};
    float rawBoxHeight{0.0f};
    float filteredBoxCenterX{0.0f};
    float filteredBoxCenterY{0.0f};
    float filteredBoxWidth{0.0f};
    float filteredBoxHeight{0.0f};
    float rawAimPointX{0.0f};
    float rawAimPointY{0.0f};
    float filteredAimPointX{0.0f};
    float filteredAimPointY{0.0f};
    float finalAimPointX{0.0f};
    float finalAimPointY{0.0f};
    float innovationX{0.0f};
    float innovationY{0.0f};
    float positionNis{0.0f};
    float nisX{0.0f};
    float nisY{0.0f};
    bool maneuverX{false};
    bool maneuverY{false};
    bool directionChangeX{false};
    bool directionChangeY{false};
    bool directionBrakeTriggeredX{false};
    bool directionBrakeTriggeredY{false};
    bool directionResidualClearedX{false};
    bool directionResidualClearedY{false};
    bool observerMeasurementAccepted{false};
    std::string observerMeasurementStatus{"uninitialized"};
    float directionOldRateX{0.0f};
    float directionOldRateY{0.0f};
    float directionNewDemandX{0.0f};
    float directionNewDemandY{0.0f};
    float directionRateAfterX{0.0f};
    float directionRateAfterY{0.0f};
    float directionResponseMsX{-1.0f};
    float directionResponseMsY{-1.0f};
    int directionBrakeTicksX{0};
    int directionBrakeTicksY{0};
    int directionWrongWayTicksX{0};
    int directionWrongWayTicksY{0};
    float measurementResidualPx{0.0f};
    float associationScore{0.0f};
    float bandwidth{0.0f};
    float dampingRatio{1.0f};
    float targetScale{1.0f};
    float velocityConfidence{0.0f};
    float velocityConfidenceX{0.0f};
    float velocityConfidenceY{0.0f};
    float gmcVelocityWeight{0.0f};
    bool reacquireGainEnabled{false};
    bool fireGainEnabled{false};
    float desiredRateX{0.0f};
    float desiredRateY{0.0f};
    float controlRateStartX{0.0f};
    float controlRateStartY{0.0f};
    float controlRateEndX{0.0f};
    float controlRateEndY{0.0f};
    float gameSensitivity{1.0f};
    float trackingStrength{1.0f};
    float confThreshold{0.0f};
    float nmsThreshold{0.0f};
    double firstCommandDelayMs{-1.0};
    std::int64_t emittedMouseX{0};
    std::int64_t emittedMouseY{0};
    AssistState assistState{AssistState::Idle};
};

struct AcquisitionTraceRecord {
    std::uint64_t sessionId{0};
    std::uint64_t recordId{0};
    std::uint64_t sequenceId{0};
    std::uint64_t generation{0};
    std::uint64_t captureSequence{0};
    std::string targetName;
    std::string algorithmRevision{AIME_ALGORITHM_REVISION};
    int selectedClassId{-1};
    int requestedTargetClassId{-1};
    std::string effectiveTargetFamily{"none"};
    bool headBodyAdaptiveEnabled{false};
    float bodyAimTopRatio{0.28f};
    std::uint32_t allowedClassMask{0};
    int bodyClassId{-1};
    int headClassId{-1};
    AimRegionState activeAimRegion{AimRegionState::Searching};
    AimRegionSwitchReason aimRegionSwitchReason{
        AimRegionSwitchReason::None};
    std::uint64_t aimAnchorRevision{0};
    std::uint64_t aimRegionSwitchCount{0};
    int bodyCandidateCount{0};
    int headCandidateCount{0};
    int pairedPersonCount{0};
    int ambiguousPairCount{0};
    double presentationTimeMs{0.0};
    double inferenceStartTimeMs{0.0};
    double inferenceCompletedTimeMs{0.0};
    double trackingCompletedTimeMs{0.0};
    double snapshotPublishTimeMs{0.0};
    double controlPublishTimeMs{-1.0};
    double controlPlanEligibleTimeMs{-1.0};
    double controllerStartTimeMs{-1.0};
    double nonzeroCommandTimeMs{-1.0};
    int rawCandidateCount{0};
    float preferredClassMaxRawConfidence{-1.0f};
    int preferredClassAboveThresholdCount{0};
    int preNmsCandidateCount{0};
    int postNmsCandidateCount{0};
    int trackerCandidateCount{0};
    bool initialLockRadiusRejected{false};
    bool successorGateRejected{false};
    bool trackerAccepted{false};
    bool newTrackAcquired{false};
    bool trackEstablished{false};
    bool controlPublished{false};
    bool controlPlanEligible{false};
    bool controllerStarted{false};
    bool nonzeroCommandEmitted{false};
    int trackId{0};
    LockState lockState{LockState::Searching};
    std::string rejectionReason;
    std::string noOutputReason;
    float confThreshold{0.0f};
    float nmsThreshold{0.0f};
    float rawBoxCenterX{0.0f};
    float rawBoxCenterY{0.0f};
    float rawBoxWidth{0.0f};
    float rawBoxHeight{0.0f};
    float filteredBoxCenterX{0.0f};
    float filteredBoxCenterY{0.0f};
    float filteredBoxWidth{0.0f};
    float filteredBoxHeight{0.0f};
    float rawAimPointX{0.0f};
    float rawAimPointY{0.0f};
    float filteredAimPointX{0.0f};
    float filteredAimPointY{0.0f};
    float finalAimPointX{0.0f};
    float finalAimPointY{0.0f};
    bool candidateValid{false};
    int candidateClassId{-1};
    float candidateConfidence{std::numeric_limits<float>::quiet_NaN()};
    cv::Rect2f candidateBox{
        std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::quiet_NaN()};
    cv::Point2f candidateAimPoint{
        std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::quiet_NaN()};
    float candidateCenterDistancePx{std::numeric_limits<float>::quiet_NaN()};
    float candidateAppliedGatePx{std::numeric_limits<float>::quiet_NaN()};
    std::string candidateRejectionReason;
    aimer::DetectionRole candidateDetectionRole{
        aimer::DetectionRole::Body};
    std::uint64_t candidatePersonTrackletId{0};
    bool candidatePaired{false};
    float candidatePairCost{std::numeric_limits<float>::quiet_NaN()};
    bool candidatePairAmbiguous{false};
    bool candidateActiveRegion{false};
};

struct TrackingTraceSessionInfo {
    std::uint64_t sessionId{0};
    std::uint64_t droppedCount{0};
    std::size_t remainingCount{0};
    bool recording{false};
    bool stopFlushed{true};
};

struct TrackingTraceDrainResult {
    std::vector<TrackingTraceRecord> records;
    TrackingTraceSessionInfo session;
};

struct AcquisitionTraceDrainResult {
    std::vector<AcquisitionTraceRecord> records;
    TrackingTraceSessionInfo session;
};

struct RawInputTraceRecord {
    std::uint64_t sessionId{0};
    std::uint64_t recordId{0};
    std::int64_t rawInputQpcTicks{0};
    std::int64_t rawInputQpcFrequency{0};
    double rawInputTimeMs{0.0};
    std::string rawInputDevice;
    std::string rawInputEventKind{"unknown"};
    bool rawInputRelative{true};
    std::int64_t rawInputDx{0};
    std::int64_t rawInputDy{0};
    std::uint32_t rawInputButtonFlags{0};
    std::int32_t rawInputWheelDelta{0};
    std::int32_t rawInputHorizontalWheelDelta{0};
    bool rawInputLeftDown{false};
    bool rawInputLeftUp{false};
    bool rawInputRightDown{false};
    bool rawInputRightUp{false};
    bool rawInputMiddleDown{false};
    bool rawInputMiddleUp{false};
    bool rawInputButton4Down{false};
    bool rawInputButton4Up{false};
    bool rawInputButton5Down{false};
    bool rawInputButton5Up{false};
};

struct RawInputTraceDrainResult {
    std::vector<RawInputTraceRecord> records;
    TrackingTraceSessionInfo session;
};

enum class KeyTrackingPhase { WaitingRelease, Released, Held };
enum class PreviewOutputProtection { Safe, Dragging, Overlap, CaptureUnknown };

struct OutputPermissionSnapshot {
    std::uint64_t revision{1};
    std::uint64_t keyTrackingRevision{1};
    bool inputBackendAvailable{false};
    bool previewSafe{true};
    bool keyTrackingEnabled{false};
    bool triggerHeld{false};
    bool hotkeyRecording{false};
    bool configurationApplying{false};
    KeyTrackingPhase phase{KeyTrackingPhase::WaitingRelease};
    PreviewOutputProtection previewProtection{PreviewOutputProtection::Safe};
    std::uint64_t captureSequenceFloor{0};
    std::chrono::steady_clock::time_point frameNotBefore{};

    [[nodiscard]] bool acceptsFrame(std::uint64_t sequence,
                                   std::chrono::steady_clock::time_point captured) const noexcept {
        return frameNotBefore == std::chrono::steady_clock::time_point{} ||
            (sequence > captureSequenceFloor && captured > frameNotBefore);
    }

    [[nodiscard]] bool permitsTracking() const noexcept {
        return inputBackendAvailable && previewSafe && !hotkeyRecording && !configurationApplying && (!keyTrackingEnabled || triggerHeld);
    }
    [[nodiscard]] std::string_view blockReason() const noexcept {
        if (!inputBackendAvailable) return "input_backend_unavailable";
        if (!previewSafe) return "preview_output_unsafe";
        if (hotkeyRecording) return "hotkey_recording";
        if (configurationApplying) return "configuration_applying";
        if (keyTrackingEnabled && !triggerHeld) return "trigger_not_held";
        return {};
    }
};

// Only pending demand is cancelled; successful command effects retain their lifetime.
[[nodiscard]] bool synchronizeTrackingOutputDemand(
    const OutputPermissionSnapshot &permission, std::uint64_t &revision,
    ContinuousAimController &controller);

struct KeyTrackingFocus {
    std::uintptr_t window{0};
    std::uint32_t processId{0};
    bool eligible{false};
    bool operator==(const KeyTrackingFocus &) const = default;
};

struct KeyTrackingQueries {
    // Queries run under the dispatch lock and must not re-enter RuntimeState.
    std::function<bool(int)> keyDown;
    std::function<KeyTrackingFocus(const CaptureRuntimeStatus &)> focus;
};

[[nodiscard]] KeyTrackingQueries nativeKeyTrackingQueries(std::wstring desktopExecutable = {});

enum class TrackingDispatchStatus { Dispatched, Blocked, StalePlan, DriverRejected };

struct TrackingDispatchResult {
    TrackingDispatchStatus status{TrackingDispatchStatus::Blocked};
    std::string_view reason;
    std::string_view errorCode;

    [[nodiscard]] bool dispatched() const noexcept {
        return status == TrackingDispatchStatus::Dispatched;
    }
};

struct InputBackendOperation {
    std::string id;
    aime::runtime::InputBackend backend{aime::runtime::InputBackend::None};
    std::uint64_t baseRevision{0};
    bool confirmed{false};
    std::string requestId;
    std::string state{"pending"};
    bool verification{false};
    std::uintptr_t diagnosticWindow{0};
    std::uint32_t processId{0};
    std::uint64_t trackingRevision{0};
};

struct InputBackendSnapshot {
    std::uint64_t revision{1};
    bool supported{false};
    aime::runtime::InputBackend requested{aime::runtime::InputBackend::Logitech};
    aime::runtime::InputBackend active{aime::runtime::InputBackend::None};
    std::string stage{"unavailable"};
    std::string effect{"unverified"};
    std::string code;
    aime::runtime::NativeErrorDomain nativeDomain{aime::runtime::NativeErrorDomain::None};
    std::optional<std::int64_t> nativeValue;
    std::optional<aime::runtime::ErrorEvent> event;
    std::optional<InputBackendOperation> operation;
};

class RuntimeState {
public:
    RuntimeState(std::vector<std::string> targets,
                 std::string initialTarget,
                 float initialGameSensitivity,
                 float initialTrackingStrength,
                 std::string backend,
                 int outputIndex,
                 std::string settingsSource,
                 HotkeyBindings initialHotkeys = {});
    ~RuntimeState();

    RuntimeState(const RuntimeState &) = delete;
    RuntimeState &operator=(const RuntimeState &) = delete;

    [[nodiscard]] bool setTarget(const std::string &target, bool *changed = nullptr);
    [[nodiscard]] std::string getTarget() const;
    [[nodiscard]] const std::vector<std::string> &getTargets() const;

    [[nodiscard]] float getGameSensitivity() const;
    [[nodiscard]] bool setGameSensitivity(float value);
    [[nodiscard]] float getTrackingStrength() const;
    [[nodiscard]] bool setTrackingStrength(float value);

    bool setPaused(bool value);
    [[nodiscard]] bool isPaused() const;

    [[nodiscard]] bool setHotkeyBinding(HotkeyAction action,
                                        const std::string &binding,
                                        std::string *error = nullptr);
    [[nodiscard]] HotkeyBindings getHotkeyBindings() const;
    [[nodiscard]] bool toggleHeadBodyAdaptive(bool *enabledAfter = nullptr);
    [[nodiscard]] bool toggleKeyTracking(std::string *error = nullptr, bool *enabledAfter = nullptr);
    void bindHotkeyVoice(HotkeyVoice &voice);
    [[nodiscard]] bool configureHotkeyVoice(bool enabled, std::string *error = nullptr);
    [[nodiscard]] HotkeyVoiceStatus hotkeyVoiceStatus() const;
    void announceHotkeyAction(std::wstring_view phrase);
    [[nodiscard]] std::uint64_t getHotkeyGeneration() const;

    void requestShutdown();
    [[nodiscard]] bool isShutdownRequested() const;

    void setDriver(std::string driverName);
    [[nodiscard]] std::string getDriver() const;
    [[nodiscard]] InputBackendSnapshot inputBackendSnapshot() const;
    void initializeInputBackendState(const MouseInitializationResult &result,
                                     std::string driver,
                                     std::optional<aime::runtime::ErrorEvent> event);
    [[nodiscard]] std::string queueInputBackendOperation(InputBackendOperation operation);
    [[nodiscard]] std::optional<InputBackendOperation> takeInputBackendOperation();
    [[nodiscard]] bool completeInputBackendOperation(const std::string &id,
        const MouseInitializationResult &result, std::string driver,
        std::optional<aime::runtime::ErrorEvent> event, std::string effect = {});
    [[nodiscard]] bool cancelInputVerification(const std::string &id);
    [[nodiscard]] TrackingDispatchResult dispatchInputVerification(const std::string &id,
        const std::function<bool()> &safe, const std::function<bool()> &dispatch);

    void updateFps(double fps1s, double fps5s);
    [[nodiscard]] double getFps1s() const;
    [[nodiscard]] double getFps5s() const;
    [[nodiscard]] long long getUptimeSeconds() const;

    void setLastError(std::string error);
    void clearLastError();
    [[nodiscard]] std::string getLastError() const;
    void bindRuntimeLog(aime::runtime::RuntimeLog &log);
    void reportRuntimeFailure(aime::runtime::ErrorEvent event);
    void reportInputFailure(aime::runtime::ErrorEvent event);
    void reportMonitorFailure(std::optional<std::uint32_t> native = std::nullopt);
    [[nodiscard]] std::optional<aime::runtime::ErrorEvent> monitorFailure() const;
    [[nodiscard]] std::optional<aime::runtime::ErrorEvent> runtimeFailure() const;

    void setCaptureFps(double fps);
    [[nodiscard]] double getCaptureFps() const;
    void setInferFps(double fps);
    [[nodiscard]] double getInferFps() const;
    void setControlHz(double hz);
    [[nodiscard]] double getControlHz() const;

    [[nodiscard]] DebugPreviewSettings getDebugPreviewSettings() const noexcept;
    void setPreviewEnabled(bool enabled);
    void setPreviewLifecycleState(DebugPreviewLifecycleState state,
                                  std::string error = {});
    void setPreviewFailure(std::string error);
    [[nodiscard]] DebugPreviewRuntimeStatus getPreviewRuntimeStatus() const;
    void setPreviewOption(bool DebugPreviewSettings::*option,
                          bool enabled) noexcept;
    void setPreviewCounters(std::uint64_t publishCount,
                            std::uint64_t overwriteCount,
                            std::uint64_t cloneCount) noexcept;
    void setPreviewFps(double fps) noexcept;
    [[nodiscard]] std::uint64_t getPreviewPublishCount() const noexcept;
    [[nodiscard]] std::uint64_t getPreviewOverwriteCount() const noexcept;
    [[nodiscard]] std::uint64_t getPreviewCloneCount() const noexcept;
    [[nodiscard]] double getPreviewFps() const noexcept;
    void setCapturePipelineCounters(std::uint64_t publishedFrames,
                                    std::uint64_t mailboxOverwrites,
                                    std::uint64_t dxgiAccumulatedDrops,
                                    std::uint64_t dxgiTimestampErrors);
    [[nodiscard]] std::uint64_t getCapturePublishedCount() const;
    [[nodiscard]] std::uint64_t getMailboxOverwriteCount() const;
    [[nodiscard]] std::uint64_t getDxgiAccumulatedDropCount() const;
    [[nodiscard]] std::uint64_t getDxgiTimestampErrorCount() const;

    void setLockState(LockState lockState, int missedFrames);
    [[nodiscard]] LockState getLockState() const;
    [[nodiscard]] int getMissedFrames() const;

    void setTrackStatus(int trackId, int candidateCount);
    [[nodiscard]] int getTrackId() const;
    [[nodiscard]] int getCandidateCount() const;
    void setCrowdMode(bool crowdMode);
    [[nodiscard]] bool isCrowdMode() const;
    void setTrackSwitchCount(std::uint64_t count);
    [[nodiscard]] std::uint64_t getTrackSwitchCount() const;
    void setAimAnchorStatus(std::uint64_t revision,
                            std::uint64_t regionSwitchCount);
    [[nodiscard]] std::uint64_t getAimAnchorRevision() const;
    [[nodiscard]] std::uint64_t getAimRegionSwitchCount() const;
    void setAimRegionStatus(AimRegionRuntimeStatus status);
    [[nodiscard]] AimRegionRuntimeStatus getAimRegionStatus() const;

    void setCaptureStatus(CaptureRuntimeStatus status);
    [[nodiscard]] CaptureRuntimeStatus getCaptureStatus() const;
    [[nodiscard]] std::string getCaptureMode() const;
    [[nodiscard]] int getCaptureLeft() const;
    [[nodiscard]] int getCaptureTop() const;
    [[nodiscard]] int getCaptureWidth() const;
    [[nodiscard]] int getCaptureHeight() const;
    [[nodiscard]] int getCaptureCropWidth() const;
    [[nodiscard]] int getCaptureCropHeight() const;
    [[nodiscard]] DesktopRect getDesktopCaptureRegion() const;

    void updateBenchmarkTelemetry(double targetErrorPx,
                                  double targetAgeMs,
                                  double mouseSpeed,
                                  double mouseAccel,
                                  bool hasTarget,
                                  bool nearTarget,
                                  bool signFlip,
                                  bool overshoot,
                                  AssistState assistState,
                                  double targetSpeedPxS,
                                  double predictionLeadMs,
                                  bool staleDrop,
                                  bool unstableSuppressed,
                                  bool assistSuppressed);

    void recordInferenceDuration(double inferTotalMs);

    void updatePerformanceTelemetry(double inferFpsSample,
                                    double captureMs,
                                    double preprocessMs,
                                    double ortRunMs,
                                    double postprocessMs,
                                    double h2dMs,
                                    double cudaComputeMs,
                                    double d2hMs,
                                    double trackMs,
                                    double detectLoopMs,
                                    double frameToPublishMs,
                                    double inferPipelineMs,
                                    bool ioBindingEnabled,
                                    bool cudaGraphEnabled,
                                    std::string cudaGraphFallbackReason,
                                    std::string requestedGpuMode,
                                    std::string activeGpuMode,
                                    bool gpuModeSelfTestPassed,
                                    std::string gpuModeFallbackReason);

    [[nodiscard]] RuntimePerformanceSummary getPerformanceSummary() const;

    [[nodiscard]] double getTargetErrorPx() const;
    [[nodiscard]] double getTargetAgeMs() const;
    [[nodiscard]] double getMouseSpeed() const;
    [[nodiscard]] double getMouseAccel() const;
    [[nodiscard]] AssistState getAssistState() const;
    [[nodiscard]] double getTargetSpeedPxS() const;
    [[nodiscard]] double getPredictionLeadMs() const;
    [[nodiscard]] std::uint64_t getStaleDropCount() const;
    [[nodiscard]] std::uint64_t getUnstableSuppressedCount() const;
    [[nodiscard]] std::uint64_t getAssistSuppressedCount() const;
    [[nodiscard]] double getNearTargetJitterRmsPx() const;
    [[nodiscard]] std::uint64_t getTelemetrySamples() const;
    [[nodiscard]] std::uint64_t getLockedSamples() const;
    [[nodiscard]] std::uint64_t getNearTargetSamples() const;
    [[nodiscard]] std::uint64_t getSignFlipCount() const;
    [[nodiscard]] std::uint64_t getOvershootCount() const;

    [[nodiscard]] TrackingTraceSessionInfo startTrackingTraceSession();
    [[nodiscard]] TrackingTraceSessionInfo stopTrackingTraceSession(
        std::chrono::milliseconds timeout);
    void completeTrackingTraceStop();
    [[nodiscard]] bool isTrackingTraceRecording() const;
    [[nodiscard]] bool isTrackingTraceStopRequested() const;
    [[nodiscard]] std::uint64_t getTrackingTraceSessionId() const;
    [[nodiscard]] TrackingTraceSessionInfo getTrackingTraceSessionInfo() const;
    bool pushTrackingTrace(TrackingTraceRecord record);
    [[nodiscard]] TrackingTraceDrainResult drainTrackingTrace(
        std::size_t maxRecords);
    [[nodiscard]] std::uint64_t getTrackingTraceDroppedCount() const;
    bool pushAcquisitionTrace(AcquisitionTraceRecord record);
    [[nodiscard]] AcquisitionTraceDrainResult drainAcquisitionTrace(
        std::size_t maxRecords);
    [[nodiscard]] std::uint64_t getAcquisitionTraceDroppedCount() const;
    bool pushRawInputTrace(RawInputTraceRecord record);
    [[nodiscard]] RawInputTraceDrainResult drainRawInputTrace(
        std::size_t maxRecords);
    [[nodiscard]] std::uint64_t getRawInputTraceDroppedCount() const;
    void setRawInputMonitorStatus(bool registered, std::string error);
    [[nodiscard]] bool isRawInputMonitorRegistered() const;
    [[nodiscard]] std::string getRawInputMonitorError() const;
    void setTriggerInputMonitorStatus(bool ready, std::string error);
    [[nodiscard]] bool isTriggerInputMonitorReady() const noexcept;
    [[nodiscard]] std::string getTriggerInputMonitorError() const;
    [[nodiscard]] std::uint64_t getRawInputActivityRevision() const noexcept;

    [[nodiscard]] const std::string &getBackend() const;
    [[nodiscard]] int getOutputIndex() const;
    [[nodiscard]] std::string getSettingsSource() const;
    [[nodiscard]] std::uint64_t getResetToken() const;

    [[nodiscard]] const aimer::TrackingConfig &trackingConfig() const noexcept;
    [[nodiscard]] OutputPermissionSnapshot outputPermissionSnapshot() const;
    void setInputBackendAvailable(bool available);
    void setPreviewOutputSafe(bool safe);
    void setPreviewOutputProtection(PreviewOutputProtection protection);
    void setPreviewOutputGeometry(const PreviewOutputSafety &safety);
    void noteCapturedFrame(std::uint64_t sequence);
    [[nodiscard]] bool configureKeyTracking(bool enabled, const std::string &binding,
                                           std::string *error = nullptr,
                                           const HotkeyBindings *bindings = nullptr,
                                           std::optional<std::uint64_t> baseRevision = std::nullopt);
    void setKeyTrackingQueries(KeyTrackingQueries queries);
    void synchronizeKeyTracking();
    void onTrackingKeyEvent(int virtualKey, bool down);
    void invalidateKeyTracking();
    [[nodiscard]] KeyTrackingPhase keyTrackingPhase() const;
    bool setHotkeyRecording(bool recording);
    bool setConfigurationApplying(bool applying);
    void expireHotkeyRecording(std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());
    [[nodiscard]] bool isHotkeyRecording() const noexcept;
    // Action callbacks may use normal state methods, but must not change recording state.
    [[nodiscard]] bool performHotkeyAction(const std::function<void()> &action);
    // Callbacks must not re-enter parameter or output-permission methods under the dispatch lock.
    [[nodiscard]] TrackingDispatchResult dispatchTrackingMovement(
        std::uint64_t revision, std::uint64_t resetToken, std::uint64_t permissionRevision,
        int dx, int dy, const std::function<bool(int, int)> &dispatch,
        std::uint64_t captureSequence = 0,
        std::chrono::steady_clock::time_point captureTime = {});

    [[nodiscard]] TrackingParametersLockInfo
    trackingParametersLockInfo();
    [[nodiscard]] TrackingParametersMutationResult applyTrackingParameters(
        const aimer::TrackingConfig::Values &values,
        std::uint64_t baseRevision);
    [[nodiscard]] TrackingParametersMutationResult resetTrackingParameters(
        std::uint64_t baseRevision);
    [[nodiscard]] TrackingParametersLockOperationResult
    lockTrackingParameters(std::string sessionId,
                           std::uint32_t ownerPid,
                           std::int64_t leaseMs);
    [[nodiscard]] TrackingParametersLockOperationResult
    heartbeatTrackingParametersLock(const std::string &sessionId);
    [[nodiscard]] TrackingParametersLockOperationResult
    unlockTrackingParameters(const std::string &sessionId);
    void expireTrackingParametersLock() noexcept;

private:
    void invalidateKeyTrackingLocked();
    void requireFreshFrameLocked();
    void setPreviewOutputProtectionLocked(PreviewOutputProtection protection);
    void refreshPreviewProtectionLocked();
    void synchronizeKeyTrackingLocked();
    void releaseTrackingParametersLockLocked() noexcept;
    void expireTrackingParametersLockLocked(
        std::chrono::steady_clock::time_point now) noexcept;
    [[nodiscard]] TrackingParametersLockInfo trackingParametersLockInfoLocked(
        std::chrono::steady_clock::time_point now) const;

    std::vector<std::string> m_targets;
    std::atomic<int> m_targetIndex{0};
    std::atomic<float> m_gameSensitivity{1.0f};
    std::atomic<float> m_trackingStrength{1.0f};
    std::atomic<bool> m_paused{false};
    std::atomic<bool> m_shutdownRequested{false};
    std::atomic<std::uint64_t> m_hotkeyGeneration{1};
    aimer::TrackingConfig m_trackingConfig;

    std::atomic<double> m_fps1s{0.0};
    std::atomic<double> m_fps5s{0.0};
    std::atomic<double> m_captureFps{0.0};
    std::atomic<double> m_inferFps{0.0};
    std::atomic<double> m_controlHz{0.0};
    std::atomic<bool> m_previewEnabled{false};
    std::atomic<bool> m_previewShowDetections{true};
    std::atomic<bool> m_previewShowActiveTrack{true};
    std::atomic<bool> m_previewShowRawAimVector{true};
    std::atomic<bool> m_previewShowEstimatedAimVector{true};
    std::atomic<bool> m_previewShowPredictedAimVector{true};
    std::atomic<bool> m_previewShowAcquisitionRange{true};
    std::atomic<bool> m_previewShowPerformance{true};
    std::atomic<bool> m_previewShowBenchmarkTimestamp{false};
    std::atomic<std::uint64_t> m_previewPublishCount{0};
    std::atomic<std::uint64_t> m_previewOverwriteCount{0};
    std::atomic<std::uint64_t> m_previewCloneCount{0};
    std::atomic<double> m_previewFps{0.0};
    DebugPreviewLifecycleState m_previewLifecycleState{
        DebugPreviewLifecycleState::Disabled};
    std::string m_previewError;
    std::atomic<std::uint64_t> m_capturePublishedCount{0};
    std::atomic<std::uint64_t> m_mailboxOverwriteCount{0};
    std::atomic<std::uint64_t> m_dxgiAccumulatedDropCount{0};
    std::atomic<std::uint64_t> m_dxgiTimestampErrorCount{0};

    std::atomic<double> m_targetErrorPx{0.0};
    std::atomic<double> m_targetAgeMs{0.0};
    std::atomic<double> m_mouseSpeed{0.0};
    std::atomic<double> m_mouseAccel{0.0};
    std::atomic<int> m_assistStateValue{static_cast<int>(AssistState::Idle)};
    std::atomic<double> m_targetSpeedPxS{0.0};
    std::atomic<double> m_predictionLeadMs{0.0};
    std::atomic<double> m_nearTargetJitterSumSq{0.0};

    std::atomic<int> m_missedFrames{0};
    std::atomic<int> m_lockStateValue{static_cast<int>(LockState::Searching)};
    std::atomic<int> m_trackId{0};
    std::atomic<int> m_candidateCount{0};
    std::atomic<bool> m_crowdMode{false};
    std::atomic<std::uint64_t> m_trackSwitchCount{0};
    std::atomic<std::uint64_t> m_aimAnchorRevision{0};
    std::atomic<std::uint64_t> m_aimRegionSwitchCount{0};
    mutable std::mutex m_aimRegionStatusMutex;
    AimRegionRuntimeStatus m_aimRegionStatus;

    std::atomic<std::uint64_t> m_resetToken{1};
    std::atomic<std::uint64_t> m_telemetrySamples{0};
    std::atomic<std::uint64_t> m_lockedSamples{0};
    std::atomic<std::uint64_t> m_nearTargetSamples{0};
    std::atomic<std::uint64_t> m_signFlipCount{0};
    std::atomic<std::uint64_t> m_overshootCount{0};
    std::atomic<std::uint64_t> m_staleDropCount{0};
    std::atomic<std::uint64_t> m_unstableSuppressedCount{0};
    std::atomic<std::uint64_t> m_assistSuppressedCount{0};
    std::atomic<std::uint64_t> m_trackingTraceDroppedCount{0};
    std::atomic<std::uint64_t> m_acquisitionTraceDroppedCount{0};
    std::atomic<std::uint64_t> m_rawInputTraceDroppedCount{0};
    std::atomic<bool> m_rawInputMonitorRegistered{false};
    std::atomic<bool> m_triggerInputMonitorReady{false};
    std::atomic<std::uint64_t> m_rawInputActivityRevision{0};

    std::chrono::steady_clock::time_point m_startTime;
    mutable std::mutex m_mutex;
    struct TrackingParametersLockState {
        std::string sessionId;
        std::uint32_t ownerPid{0};
        std::uint64_t revision{0};
        std::string manifestSha256;
        std::string profileSha256;
        std::int64_t leaseMs{0};
        std::chrono::steady_clock::time_point expiresAt{};
        std::uintptr_t ownerProcessHandle{0};
    };
    mutable std::mutex m_trackingParametersMutex;
    OutputPermissionSnapshot m_outputPermission;
    KeyTrackingQueries m_keyTrackingQueries;
    HotkeyChord m_trackingChord;
    KeyTrackingPhase m_keyTrackingPhase{KeyTrackingPhase::WaitingRelease};
    KeyTrackingFocus m_trackingFocus;
    KeyTrackingFocus m_observedTrackingFocus;
    bool m_trackingFocusObserved{false};
    std::uint64_t m_latestCaptureSequence{0};
    DesktopRect m_previewWindowRect{};
    bool m_previewGeometryKnown{false};
    bool m_previewWindowVisible{false};
    bool m_previewWindowDragging{false};
    bool m_trackingTriggerDown{false};
    std::atomic<bool> m_hotkeyRecording{false};
    std::chrono::steady_clock::time_point m_hotkeyRecordingDeadline{};
    std::mutex m_hotkeyActionMutex;
    HotkeyVoice *m_hotkeyVoice{nullptr};
    std::atomic<std::uint64_t> m_hotkeyVoiceActionSequence{0};
    InputBackendSnapshot m_inputBackend;
    std::optional<TrackingParametersLockState> m_trackingParametersLock;
    mutable std::mutex m_trackingTraceMutex;
    mutable std::mutex m_rawInputTraceMutex;
    std::string m_driver;
    std::string m_lastError;
    aime::runtime::RuntimeLog *m_runtimeLog{nullptr};
    std::optional<aime::runtime::ErrorEvent> m_runtimeFailure;
    std::optional<aime::runtime::ErrorEvent> m_monitorFailure;
    std::string m_backend;
    CaptureRuntimeStatus m_captureStatus{};
    std::string m_settingsSource;
    std::string m_rawInputMonitorError;
    std::string m_triggerInputMonitorError;
    HotkeyBindings m_hotkeyBindings;

    std::deque<double> m_inferFpsSamples;
    std::deque<double> m_captureMsSamples;
    std::deque<double> m_preprocessMsSamples;
    std::deque<double> m_ortRunMsSamples;
    std::deque<double> m_postprocessMsSamples;
    std::deque<double> m_h2dMsSamples;
    std::deque<double> m_cudaComputeMsSamples;
    std::deque<double> m_d2hMsSamples;
    std::deque<double> m_inferTotalMsSamples;
    std::deque<double> m_trackMsSamples;
    std::deque<double> m_detectLoopMsSamples;
    std::deque<double> m_frameToPublishMsSamples;
    std::deque<double> m_inferPipelineMsSamples;

    bool m_ioBindingEnabled{false};
    bool m_cudaGraphEnabled{false};
    std::string m_cudaGraphFallbackReason;
    std::string m_requestedGpuMode{"not-applicable"};
    std::string m_activeGpuMode{"not-applicable"};
    bool m_gpuModeSelfTestPassed{true};
    std::string m_gpuModeFallbackReason;
    std::deque<TrackingTraceRecord> m_trackingTrace;
    std::deque<AcquisitionTraceRecord> m_acquisitionTrace;
    std::deque<RawInputTraceRecord> m_rawInputTrace;
    enum class TrackingTraceSessionState {
        Stopped,
        Recording,
        StopRequested
    };
    TrackingTraceSessionState m_trackingTraceSessionState{
        TrackingTraceSessionState::Stopped};
    std::condition_variable m_trackingTraceCondition;
    std::uint64_t m_trackingTraceSessionId{0};
    std::uint64_t m_trackingTraceNextRecordId{1};
    std::uint64_t m_trackingTraceSessionDroppedCount{0};
    std::uint64_t m_acquisitionTraceNextRecordId{1};
    std::uint64_t m_acquisitionTraceSessionDroppedCount{0};
    std::uint64_t m_rawInputTraceSessionId{0};
    std::uint64_t m_rawInputTraceNextRecordId{1};
    std::uint64_t m_rawInputTraceSessionDroppedCount{0};
    bool m_rawInputTraceRecording{false};
    int m_outputIndex{0};
};

namespace aime::runtime { class CoreInstance; class RuntimeLog; }
class ControlServer {
public:
    ControlServer(RuntimeState &runtimeState,
                  Detector &detector,
                  aime::runtime::CoreInstance &instance,
                  std::string modelRuntimeFields = {}, aime::runtime::RuntimeLog *log = nullptr);
    ~ControlServer();

    ControlServer(const ControlServer &) = delete;
    ControlServer &operator=(const ControlServer &) = delete;

    void start();
    void stop();
    [[nodiscard]] unsigned short boundPort() const noexcept;

private:
    friend struct ControlServerTestAccess;
    ControlServer(RuntimeState &runtimeState, Detector &detector, unsigned short port,
                  std::string modelRuntimeFields, aime::runtime::CoreInstance *instance,
                  aime::runtime::RuntimeLog *log = nullptr);

    void run();
    [[nodiscard]] std::string handleRequest(const std::string &request);
    [[nodiscard]] std::string handleBusinessRequest(const std::string &request,
                                                   const std::string &requestId = {});
    [[nodiscard]] std::string handleCommand(const std::string &request,
                                            const std::string &requestId);
    [[nodiscard]] std::string buildStatusResponse(bool ok,
                                                  const std::string &message) const;
    [[nodiscard]] std::string buildTrackingTraceResponse(
        std::size_t maxRecords);
    [[nodiscard]] std::string buildAcquisitionTraceResponse(
        std::size_t maxRecords);
    [[nodiscard]] std::string buildRawInputTraceResponse(
        std::size_t maxRecords);
    [[nodiscard]] static std::string serializeTrackingTrace(const TrackingTraceDrainResult &drain);
    [[nodiscard]] static std::string serializeAcquisitionTrace(const AcquisitionTraceDrainResult &drain);
    [[nodiscard]] static std::string serializeRawInputTrace(const RawInputTraceDrainResult &drain);
    [[nodiscard]] std::string buildBenchmarkCapabilities() const;
    void bindSocketOrThrow();

    RuntimeState &m_runtimeState;
    Detector &m_detector;
    unsigned short m_port;
    std::atomic<unsigned short> m_boundPort = 0;
    std::string m_modelRuntimeFields;
    aime::runtime::CoreInstance *m_instance;
    aime::runtime::RuntimeLog *m_log;
    std::atomic<bool> m_running{false};
    std::thread m_thread;
    mutable std::mutex m_lifecycleMutex;
    std::atomic<std::uintptr_t> m_listenSocket{
        static_cast<std::uintptr_t>(-1)};
    std::atomic<bool> m_expectedStop{false};
    bool m_wsaReady{false};
};
