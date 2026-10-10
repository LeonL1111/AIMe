/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <opencv2/core.hpp>
#include <opencv2/video/tracking.hpp>

#include "AimRegionPolicy.hpp"
#include "GameSettings.hpp"
#include "GlobalMotionEstimator.hpp"
#include "TrackingConfig.hpp"
#include "detector/Detector.hpp"

enum class LockState {
    Searching,
    Locked,
    Lost
};

enum class AssistState {
    Idle,
    Active,
    Coasting,
    Stale,
    Unstable
};

enum class TargetSelectionState {
    Searching,
    LockedClear,
    OcclusionPending,
    SuccessorPending,
    IdentityAmbiguous
};

enum class TargetSelectionReason {
    None,
    InitialAcquire,
    OcclusionHandoff,
    TargetDisappearedSuccessor
};

enum class ObserverMeasurementStatus {
    Uninitialized,
    Initialized,
    Accepted,
    InvalidInput,
    NonMonotonicTimestamp,
    GeometryRejected
};

enum class MeasurementQuality {
    High,
    Low,
    Predicted
};

enum class DetectionConfidenceTier {
    High,
    Low,
    Shadow
};

enum class AimRegionState {
    Searching,
    Body,
    HeadFallback
};

enum class AimRegionSwitchReason {
    None,
    LegacyExact,
    InitialBody,
    InitialHeadOnly,
    BodyMissing,
    BodyRecovered,
    AmbiguousPairHold,
    TargetChanged,
    ConfigChanged
};

inline constexpr const char *AIME_ALGORITHM_REVISION =
    "v1.23-person-fusion-body-first-head-fallback";

struct RoleObservation {
    aimer::DetectionRole role{aimer::DetectionRole::Body};
    int classId{-1};
    cv::Rect2f box{};
    float confidence{0.0f};
    DetectionConfidenceTier confidenceTier{DetectionConfidenceTier::Shadow};
    int detectionIndex{-1};
    int sourceIndex{-1};

    [[nodiscard]] bool isHigh() const noexcept {
        return confidenceTier == DetectionConfidenceTier::High;
    }

    [[nodiscard]] bool isLow() const noexcept {
        return confidenceTier == DetectionConfidenceTier::Low;
    }
};

struct PersonObservation {
    std::optional<RoleObservation> body;
    std::optional<RoleObservation> head;
    bool paired{false};
    float pairCost{std::numeric_limits<float>::quiet_NaN()};
    bool acquisitionEligible{false};
    bool continuationEligible{false};
    bool regionSwitchEligible{false};
    int stableSourceIndex{-1};
};

struct PersonObservationFusionResult {
    std::vector<RoleObservation> bodyObservations;
    std::vector<RoleObservation> headObservations;
    std::vector<RoleObservation> ambiguousHeadObservations;
    std::vector<RoleObservation> suppressedHeadObservations;
    std::vector<PersonObservation> persons;
    int pairedPersonCount{0};
    int headOnlyPersonCount{0};
    int ambiguousPairCount{0};
    int suppressedDuplicateHeadCount{0};
};

[[nodiscard]] PersonObservationFusionResult fusePersonObservations(
    const Detector::Detection &detection,
    const aimer::AimRegionPolicy &policy,
    float lowConfidenceThreshold,
    float identityMargin);

[[nodiscard]] PersonObservationFusionResult fusePersonObservations(
    const Detector::Detection &detection,
    const aimer::AimRegionPolicy &policy,
    const aimer::TrackingConfigSnapshot &config);

enum class AssociationStage {
    None,
    HighConfidence,
    LowConfidence
};

enum class TrackingRejectReason {
    None,
    CostTooHigh,
    MarginTooSmall,
    TrackUnconfirmed,
    LastHighTooOld,
    CandidateAlreadyUsed,
    IdentityAmbiguous,
    OutsideSpatialGate,
    OutsideSizeGate,
    LowCandidateForbiddenAction
};

enum class OruRejectReason {
    None,
    NoReobservation,
    NoExplicitMiss,
    NotHighConfidence,
    GapTooLarge,
    IdentityAmbiguous,
    GeometryRejected,
    StateUnavailable,
    InvalidTimeSequence,
    ReplayFailed
};

struct AssistDecision {
    AssistState state{AssistState::Idle};
    bool allowMouse{false};
    bool coasting{false};
    bool staleDrop{false};
    bool unstableSuppressed{false};
};

struct TargetCandidateDiagnostic {
    std::uint64_t trackletId{0};
    aimer::DetectionRole detectionRole{aimer::DetectionRole::Body};
    std::uint64_t personTrackletId{0};
    bool paired{false};
    float pairCost{std::numeric_limits<float>::quiet_NaN()};
    bool pairAmbiguous{false};
    bool activeRegionCandidate{false};
    cv::Rect2f box{};
    float confidence{0.0f};
    // Distinguish a current detector candidate from a retained tracklet-only row.
    bool candidateValid{false};
    int classId{-1};
    cv::Point2f aimPoint{
        std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::quiet_NaN()};
    float centerDistancePx{std::numeric_limits<float>::quiet_NaN()};
    float appliedGatePx{std::numeric_limits<float>::quiet_NaN()};
    std::string rejectionReason;
    int observations{0};
    float matchCost{0.0f};
    float distanceToSelectedPx{0.0f};
    float distanceToSuccessorAnchorPx{0.0f};
    float iouWithSelected{0.0f};
    cv::Point2f ocmVelocityPxS{};
    float ocmHorizonMs{0.0f};
    float ocmActualDtMs{0.0f};
    float ocmPredictionDtMs{0.0f};
    bool ocmVelocityTrusted{false};
    float lastHighAgeMs{0.0f};
    float trackAgeMs{0.0f};
    bool trackConfirmed{false};
    int missedFrames{0};
    bool visible{false};
    bool associationVisible{false};
    bool selectionVisible{false};
    MeasurementQuality measurementQuality{MeasurementQuality::Predicted};
    AssociationStage associationStage{AssociationStage::None};
    float secondBestMargin{0.0f};
    TrackingRejectReason lowMatchRejectReason{TrackingRejectReason::None};
    bool selected{false};
};

struct AimSnapshot {
    bool hasTarget{false};
    bool observedThisFrame{false};
    LockState lockState{LockState::Searching};
    int missedFrames{0};
    int trackId{0};
    int candidateCount{0};
    int highCandidateCount{0};
    int lowCandidateCount{0};
    int shadowLowCandidateCount{0};
    int candidateOverflowCount{0};
    bool crowdMode{false};
    std::uint64_t trackSwitchCount{0};
    AimRegionState aimRegionState{AimRegionState::Searching};
    std::uint64_t aimRegionSwitchCount{0};
    std::uint64_t aimAnchorRevision{0};
    bool aimRegionSwitched{false};
    AimRegionSwitchReason aimRegionSwitchReason{
        AimRegionSwitchReason::None};
    int selectedAimRegionClassId{-1};
    int requestedTargetClassId{-1};
    std::string effectiveTargetFamily{"none"};
    bool headBodyAdaptiveEnabled{false};
    float bodyAimTopRatio{0.28f};
    std::uint32_t allowedClassMask{0};
    int bodyClassId{-1};
    int headClassId{-1};
    int bodyCandidateCount{0};
    int headCandidateCount{0};
    int pairedPersonCount{0};
    int ambiguousPairCount{0};
    std::uint64_t selectedTrackletId{0};
    std::uint64_t previousTrackletId{0};
    TargetSelectionState selectionState{TargetSelectionState::Searching};
    TargetSelectionReason selectionReason{TargetSelectionReason::None};
    bool selectedTargetVisible{false};
    bool identityAmbiguous{false};
    bool occlusionDetected{false};
    std::uint64_t occluderTrackletId{0};
    cv::Point2f successorAnchor{};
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
    cv::Point2f ocmVelocityPxS{};
    float ocmHorizonMs{0.0f};
    float ocmActualDtMs{0.0f};
    float ocmPredictionDtMs{0.0f};
    bool ocmVelocityTrusted{false};
    bool oruApplied{false};
    int oruSteps{0};
    float oruGapMs{0.0f};
    OruRejectReason oruRejectReason{OruRejectReason::None};

    float pixelDx{0.0f};
    float pixelDy{0.0f};
    float rawPixelDx{0.0f};
    float rawPixelDy{0.0f};
    float pixelVx{0.0f};
    float pixelVy{0.0f};
    float mixedPixelVx{0.0f};
    float mixedPixelVy{0.0f};
    float targetSpeedPxS{0.0f};
    float predictionLeadMs{0.0f};
    float associationScore{0.0f};
    float measurementResidualPx{0.0f};
    float targetBoxWidth{0.0f};
    float targetBoxHeight{0.0f};
    float detectionConfidence{0.0f};
    int selectedClassId{-1};
    cv::Rect2f rawTargetBox{};
    cv::Rect2f filteredTargetBox{};
    cv::Point2f rawAimPoint{};
    cv::Point2f filteredAimPoint{};
    int detectorRawCandidateCount{0};
    float preferredClassMaxRawConfidence{-1.0f};
    int preferredClassAboveThresholdCount{0};
    int detectorPreNmsCandidateCount{0};
    int detectorPostNmsCandidateCount{0};
    bool initialLockRadiusRejected{false};
    bool successorGateRejected{false};
    float predictedPixelDx{0.0f};
    float predictedPixelDy{0.0f};
    float innovationX{0.0f};
    float innovationY{0.0f};
    float positionNis{0.0f};
    float nisX{0.0f};
    float nisY{0.0f};
    float velocityConfidence{0.0f};
    float velocityConfidenceX{0.0f};
    float velocityConfidenceY{0.0f};
    bool maneuverX{false};
    bool maneuverY{false};
    bool directionChangeX{false};
    bool directionChangeY{false};
    bool observerMeasurementAccepted{false};
    ObserverMeasurementStatus observerMeasurementStatus{
        ObserverMeasurementStatus::Uninitialized};
    std::uint64_t captureSequence{0};
    std::uint64_t globalMotionReferenceSequence{0};
    bool globalMotionValid{false};
    GlobalMotionMode globalMotionMode{GlobalMotionMode::Invalid};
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
    double frameDtMs{0.0};
    int trackObservations{0};
    double missedSeconds{0.0};
    float sourceWidth{DEFAULT_CAPTURE_SIZE};
    float sourceHeight{DEFAULT_CAPTURE_SIZE};
    std::string targetName;

    std::uint64_t sequenceId{0};
    std::uint64_t resetToken{0};
    std::uint64_t configRevision{0};
    std::chrono::steady_clock::time_point timestamp{};
    std::chrono::steady_clock::time_point inferenceStartTime{};
    std::chrono::steady_clock::time_point inferenceCompletedTime{};
    std::chrono::steady_clock::time_point trackingCompletedTime{};
    std::chrono::steady_clock::time_point publishTime{};
};

class LatestAimState {
public:
    void publish(const AimSnapshot &snapshot);
    [[nodiscard]] AimSnapshot snapshot() const;

private:
    mutable std::mutex m_mutex;
    AimSnapshot m_snapshot{};
};

class GlobalMotionCompensatedObserver {
public:
    struct ObservationResult {
        bool initialized{false};
        bool measurementAccepted{false};
        ObserverMeasurementStatus status{
            ObserverMeasurementStatus::Uninitialized};
        bool maneuvering{false};
        bool maneuverX{false};
        bool maneuverY{false};
        bool directionChangeX{false};
        bool directionChangeY{false};
        cv::Point2f estimatedError{};
        cv::Point2f predictedError{};
        cv::Point2f innovation{};
        cv::Point2f localTargetVelocityPxS{};
        cv::Point2f mixedVelocityPxS{};
        float positionNis{0.0f};
        float nisX{0.0f};
        float nisY{0.0f};
        float velocityConfidence{0.0f};
        float velocityConfidenceX{0.0f};
        float velocityConfidenceY{0.0f};
        float positionVarianceX{0.0f};
        float positionVarianceY{0.0f};
    };

    void reset();

    [[nodiscard]] ObservationResult observe(
        const cv::Point2f &rawError,
        std::chrono::steady_clock::time_point presentationTimestamp,
        float boxWidth,
        float boxHeight,
        float associationScore,
        const GlobalMotionResult &globalMotion);

    [[nodiscard]] bool initialized() const;
    [[nodiscard]] float velocityConfidence() const;

private:
    struct AxisState {
        float position{0.0f};
        float velocity{0.0f};
        float p00{0.0f};
        float p01{0.0f};
        float p10{0.0f};
        float p11{0.0f};
    };

    struct GeometryAssessment {
        bool associationAnomaly{false};
        bool areaAnomaly{false};
        bool jumpAnomaly{false};

        [[nodiscard]] int anomalyCount() const {
            return static_cast<int>(associationAnomaly) +
                   static_cast<int>(areaAnomaly) +
                   static_cast<int>(jumpAnomaly);
        }

        [[nodiscard]] bool reliable() const {
            return anomalyCount() == 0;
        }

        [[nodiscard]] bool corroboratedAnomaly() const {
            return anomalyCount() >= 2;
        }
    };

    static void advanceAxis(AxisState &axis, double dtSeconds, float spectralDensity);
    static void addProcessNoise(AxisState &axis,
                                double dtSeconds,
                                float spectralDensity);
    static void robustCorrectAxis(AxisState &axis,
                                  float measurement,
                                  float measurementVariance);
    [[nodiscard]] static float axisNis(const AxisState &axis,
                                       float innovation,
                                       float measurementVariance);
    [[nodiscard]] static bool updateUnexpectedInnovation(
        float innovation,
        float nis,
        int &lastSign,
        int &consecutiveCount);
    void advanceStateTo(std::chrono::steady_clock::time_point targetTimestamp);
    [[nodiscard]] GeometryAssessment assessGeometry(
        const cv::Point2f &rawError,
        float boxWidth,
        float boxHeight,
        float associationScore) const;
    [[nodiscard]] static bool shouldRejectMeasurement(
        const GeometryAssessment &geometry,
        float maxAxisNis);
    AxisState m_x;
    AxisState m_y;
    std::chrono::steady_clock::time_point m_stateTimestamp{};
    std::chrono::steady_clock::time_point m_maneuverUntilX{};
    std::chrono::steady_clock::time_point m_maneuverUntilY{};
    cv::Point2f m_lastRawError{};
    float m_lastBoxWidth{0.0f};
    float m_lastBoxHeight{0.0f};
    int m_observationCount{0};
    int m_unexpectedInnovationSignX{0};
    int m_unexpectedInnovationSignY{0};
    int m_unexpectedInnovationCountX{0};
    int m_unexpectedInnovationCountY{0};
    float m_velocityConfidenceX{0.0f};
    float m_velocityConfidenceY{0.0f};
    bool m_initialized{false};
};

[[nodiscard]] bool shouldPreservePendingCommandsForAxisChange(
    const aimer::TrackingConfigSnapshot &previous,
    const aimer::TrackingConfigSnapshot &current);

class PendingCommandPredictor {
public:
    struct PredictionResult {
        cv::Point2f error{};
        cv::Point2f trustedVelocityPxS{};
        cv::Point2f pendingCommandEffectPx{};
        float leadMs{0.0f};
    };

    void reset();
    void recordSuccessfulCommand(
        std::chrono::steady_clock::time_point dispatchTimestamp,
        int dx,
        int dy);

    [[nodiscard]] PredictionResult predict(
        const cv::Point2f &estimatedError,
        const cv::Point2f &localTargetVelocityPxS,
        float velocityConfidenceX,
        float velocityConfidenceY,
        double predictionHorizonMs,
        std::chrono::steady_clock::time_point frameTimestamp,
        const GameSettings &settings,
        float gameSensitivity,
        float sourceWidth,
        float sourceHeight,
        AimMappingMode mappingMode);

private:
    struct MouseCommand {
        std::chrono::steady_clock::time_point dispatchTimestamp{};
        int dx{0};
        int dy{0};
    };

    void prune(std::chrono::steady_clock::time_point referenceTimestamp);

    std::deque<MouseCommand> m_commands;
};

class ContinuousAimController {
public:
    struct Tuning {
        float fireGainBlend{0.0f};
        float gmcVelocityWeight{1.0f};
        bool reacquireGainEnabled{false};
        bool xEnabled{true};
        bool yEnabled{true};
        float xTrackingRatio{1.0f};
        float yTrackingRatio{1.0f};
    };

    void reset();
    struct AxisDirectionChangeResult {
        bool event{false};
        bool brakeTriggered{false};
        float oldRate{0.0f};
        float newDemand{0.0f};
        float responseMs{-1.0f};
    };
    struct BeginResult {
        AxisDirectionChangeResult x;
        AxisDirectionChangeResult y;
    };
    struct StepResult {
        int dx{0};
        int dy{0};
        float currentRateX{0.0f};
        float currentRateY{0.0f};
        bool rateLimited{false};
        bool accelerationLimited{false};
        bool coasting{false};
        float positionServoTermX{0.0f};
        float positionServoTermY{0.0f};
        float velocityServoTermX{0.0f};
        float velocityServoTermY{0.0f};
        bool directionBrakeTickX{false};
        bool directionBrakeTickY{false};
        bool directionWrongWayTickX{false};
        bool directionWrongWayTickY{false};
        bool directionResidualClearedX{false};
        bool directionResidualClearedY{false};
        float directionResponseMsX{-1.0f};
        float directionResponseMsY{-1.0f};
    };

    BeginResult begin(
        std::uint64_t sequenceId,
        const cv::Point2f &positionErrorCounts,
        const cv::Point2f &trustedExternalRateCountsPerSecond,
        float pixelErrorMagnitude,
        float trackingStrength,
        float velocityConfidence,
        bool directionChangeX = false,
        bool directionChangeY = false,
        bool measurementAccepted = true,
        Tuning tuning = {});
    void updateTuning(Tuning tuning);
    void cancel();

    [[nodiscard]] StepResult step(double dtSeconds);
    [[nodiscard]] float bandwidth() const;
    [[nodiscard]] float dampingRatio() const;
    [[nodiscard]] float targetScale() const;
    [[nodiscard]] float velocityConfidence() const;
    [[nodiscard]] cv::Point2f desiredRate() const;
    [[nodiscard]] float gmcVelocityWeight() const;
    [[nodiscard]] bool reacquireGainEnabled() const;
    [[nodiscard]] bool fireGainEnabled() const;
    [[nodiscard]] float rateLimit() const;
    [[nodiscard]] float accelerationLimit() const;

private:
    struct AxisBrakeState {
        bool active{false};
        float oldDirection{0.0f};
        float newDemand{0.0f};
        float elapsedMs{0.0f};
    };

    [[nodiscard]] static float resolveBandwidth(float pixelErrorMagnitude,
                                                float trackingStrength,
                                                float fireGainBlend);
    [[nodiscard]] static float resolveDamping(float pixelErrorMagnitude,
                                              float fireGainBlend);
    [[nodiscard]] static float resolveOutputScale(float pixelErrorMagnitude);
    [[nodiscard]] static cv::Point2f limitMagnitude(const cv::Point2f &value,
                                                    float limit,
                                                    bool *limited);
    [[nodiscard]] static int integrateAxis(float rate,
                                           double dtSeconds,
                                           float &residual);

    std::uint64_t m_sequenceId{0};
    cv::Point2f m_positionError{};
    cv::Point2f m_unweightedTargetRate{};
    cv::Point2f m_targetRate{};
    cv::Point2f m_currentRate{};
    float m_residualX{0.0f};
    float m_residualY{0.0f};
    float m_bandwidth{0.0f};
    float m_dampingRatio{1.0f};
    float m_outputScale{0.0f};
    float m_velocityConfidence{0.0f};
    float m_pixelErrorMagnitude{0.0f};
    float m_trackingStrength{1.0f};
    float m_gmcVelocityWeight{1.0f};
    float m_fireGainBlend{0.0f};
    float m_rateLimit{6000.0f};
    float m_accelerationLimit{450000.0f};
    bool m_reacquireGainEnabled{false};
    bool m_xEnabled{true};
    bool m_yEnabled{true};
    AxisBrakeState m_brakeX;
    AxisBrakeState m_brakeY;
};

class FireGainScheduler {
public:
    struct Output {
        float blend{0.0f};
        bool enabled{false};
    };

    void reset();
    [[nodiscard]] Output update(
        std::chrono::steady_clock::time_point now,
        bool fireDown,
        bool eligible);

private:
    bool m_previousFireDown{false};
    bool m_burstActive{false};
    bool m_fading{false};
    float m_blend{0.0f};
    std::chrono::steady_clock::time_point m_burstStart{};
    std::chrono::steady_clock::time_point m_releaseTime{};
    std::chrono::steady_clock::time_point m_fadeStart{};
};

class TargetTracker {
public:
    struct UpdateResult {
        bool hasTarget{false};
        int trackId{0};
        int candidateCount{0};
        int highCandidateCount{0};
        int lowCandidateCount{0};
        int shadowLowCandidateCount{0};
        int candidateOverflowCount{0};
        LockState lockState{LockState::Searching};
        int missedFrames{0};
        bool crowdMode{false};
        std::uint64_t trackSwitchCount{0};
        AimRegionState aimRegionState{AimRegionState::Searching};
        std::uint64_t aimRegionSwitchCount{0};
        std::uint64_t aimAnchorRevision{0};
        bool aimRegionSwitched{false};
        AimRegionSwitchReason aimRegionSwitchReason{
            AimRegionSwitchReason::None};
        int selectedAimRegionClassId{-1};
        int bodyCandidateCount{0};
        int headCandidateCount{0};
        int pairedPersonCount{0};
        int ambiguousPairCount{0};
        std::uint64_t selectedTrackletId{0};
        std::uint64_t previousTrackletId{0};
        TargetSelectionState selectionState{TargetSelectionState::Searching};
        TargetSelectionReason selectionReason{TargetSelectionReason::None};
        bool selectedTargetVisible{false};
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
        bool identityAmbiguous{false};
        bool occlusionDetected{false};
        std::uint64_t occluderTrackletId{0};
        cv::Point2f successorAnchor{};
        float successorDistancePx{0.0f};
        int visibleTrackletCount{0};
        int retainedTrackletCount{0};
        std::vector<TargetCandidateDiagnostic> candidateDiagnostics;
        bool observedThisFrame{false};
        cv::Rect2f box{};
        cv::Rect2f rawBox{};
        cv::Point2f aimPoint{};
        cv::Point2f rawAimPoint{};
        cv::Point2f targetVelocityPxS{};
        float targetSpeedPxS{0.0f};
        float measurementResidualPx{0.0f};
        float detectionConfidence{0.0f};
        cv::Point2f predictedAimPoint{};
        cv::Point2f innovation{};
        float positionNis{0.0f};
        float associationScore{0.0f};
        int trackObservations{0};
        double missedSeconds{0.0};
        cv::Point2f ocmVelocityPxS{};
        float ocmHorizonMs{0.0f};
        float ocmActualDtMs{0.0f};
        float ocmPredictionDtMs{0.0f};
        bool ocmVelocityTrusted{false};
        bool oruApplied{false};
        int oruSteps{0};
        float oruGapMs{0.0f};
        OruRejectReason oruRejectReason{OruRejectReason::None};
        bool initialLockRadiusRejected{false};
        bool successorGateRejected{false};
    };

    TargetTracker(float frameCenterX,
                  float frameCenterY,
                  float frameWidth = DEFAULT_CAPTURE_SIZE,
                  float frameHeight = DEFAULT_CAPTURE_SIZE);

    void reset();

    [[nodiscard]] UpdateResult update(const Detector::Detection &detection,
                                      int targetClassId,
                                      bool aimAtHead,
                                      double dtSeconds);

    [[nodiscard]] UpdateResult update(
        const Detector::Detection &detection,
        const aimer::AimRegionPolicy &policy,
        const aimer::TrackingConfigSnapshot &config,
        double dtSeconds);

    [[nodiscard]] float initialAcquisitionRadiusPx() const;

private:
    struct Candidate {
        cv::Rect2f box{};
        cv::Point2f aimPoint{};
        int classId{-1};
        float confidence{0.0f};
        float centerDistance{0.0f};
        float frameCenterDistance{0.0f};
        float appliedGatePx{0.0f};
        float centerDistanceNorm{0.0f};
        float iou{0.0f};
        float score{0.0f};
        float edgePenalty{0.0f};
        bool edgeBiased{false};
        std::uint64_t trackletId{0};
        int trackletObservations{0};
        float matchCost{0.0f};
        float secondBestMargin{0.0f};
        TrackingRejectReason lowMatchRejectReason{TrackingRejectReason::None};
        TrackingRejectReason rejectionReason{TrackingRejectReason::None};
        bool selectionVisible{true};
        bool aimAtHead{false};
        MeasurementQuality measurementQuality{MeasurementQuality::High};
        AssociationStage associationStage{AssociationStage::None};
    };

    struct CandidateOverrides {
        std::vector<std::uint8_t> aimAtHead;
        std::vector<int> classIds;
    };

    struct CandidateTracklet {
        struct TrustedObservation {
            double timestampSeconds{0.0};
            cv::Point2f aimPoint{};
        };

        std::uint64_t id{0};
        cv::Rect2f box{};
        cv::Rect2f previousBox{};
        cv::Point2f aimPoint{};
        cv::Point2f previousAimPoint{};
        cv::Point2f velocity{};
        std::deque<TrustedObservation> trustedObservations;
        double createdTimestampSeconds{0.0};
        double lastHighObservationSeconds{0.0};
        float ocmHorizonMs{0.0f};
        float ocmActualDtMs{0.0f};
        float ocmPredictionDtMs{0.0f};
        bool velocityTrusted{false};
        float confidence{0.0f};
        float lastMatchCost{0.0f};
        int observations{0};
        int missedFrames{0};
        int occlusionFrames{0};
        double missedSeconds{0.0};
        bool associationVisible{false};
        bool visible{false};
        MeasurementQuality measurementQuality{MeasurementQuality::Predicted};
        TrackingRejectReason lowMatchRejectReason{TrackingRejectReason::None};
        bool lowContinuationSinceHigh{false};
    };

    void initializeKalman();
    void resetTrackState();
    void initializeKalmanFromBox(const cv::Rect2f &box);
    void switchSelectedAimRegion(const RoleObservation &observation,
                                 AimRegionState nextState);
    [[nodiscard]] UpdateResult updateInternal(
        const Detector::Detection &detection,
        int targetClassId,
        bool aimAtHead,
        double dtSeconds,
        const CandidateOverrides *overrides);
    void populateAimRegionDiagnostics(UpdateResult &result,
                                      bool switchedThisFrame) const;
    void setTransition(double dtSeconds);
    void correct(const cv::Rect2f &box);
    void saveObservedKalmanState(const cv::Rect2f &box);
    [[nodiscard]] bool applyObservedReUpdate(const cv::Rect2f &box,
                                             double currentDtSeconds,
                                             int &steps,
                                             float &gapMs,
                                             OruRejectReason &rejectReason);
    void updateObservedCentricMotion(CandidateTracklet &tracklet,
                                     const cv::Point2f &aimPoint,
                                     bool resetHistory);

    [[nodiscard]] cv::Rect2f predict(double dtSeconds);
    [[nodiscard]] cv::Rect2f stateToBox(const cv::Mat &state) const;
    [[nodiscard]] static float computeIoU(const cv::Rect2f &left,
                                          const cv::Rect2f &right);
    [[nodiscard]] static cv::Rect2f clampBox(const cv::Rect2f &box);
    [[nodiscard]] float edgePenaltyFor(const Candidate &candidate) const;
    [[nodiscard]] bool isCrowded(const std::vector<Candidate> &candidates,
                                 const Candidate *sticky,
                                 const cv::Point2f &lastAimPoint) const;
    void updateTracklets(std::vector<Candidate> &candidates, double dtSeconds);
    [[nodiscard]] Candidate *findVisibleCandidate(std::vector<Candidate> &candidates,
                                                   std::uint64_t trackletId) const;
    [[nodiscard]] Candidate *findAssociatedCandidate(
        std::vector<Candidate> &candidates,
        std::uint64_t trackletId) const;
    [[nodiscard]] Candidate *selectOccluder(std::vector<Candidate> &candidates,
                                            const cv::Rect2f &predictedBox,
                                            const cv::Point2f &predictedAimPoint,
                                            bool selectedVisible,
                                            bool &identityAmbiguous);
    [[nodiscard]] Candidate *selectSuccessor(std::vector<Candidate> &candidates,
                                             const cv::Point2f &anchor,
                                             float &distancePx) const;
    [[nodiscard]] bool selectedAssignmentAmbiguous(
        const std::vector<Candidate> &candidates,
        const Candidate &selected,
        const cv::Rect2f &predictedBox,
        const cv::Point2f &predictedAimPoint) const;
    void startNewTrack(const Candidate &candidate,
                       int targetClassId,
                       bool countSwitch);

    cv::KalmanFilter m_kalman;
    float m_frameCenterX;
    float m_frameCenterY;
    float m_frameWidth;
    float m_frameHeight;
    bool m_hasTrack{false};
    bool m_hasEverLocked{false};
    int m_classId{-1};
    int m_trackId{0};
    int m_nextTrackId{1};
    int m_age{0};
    double m_trackAgeSeconds{0.0};
    int m_observedFrames{0};
    int m_missedFrames{0};
    double m_missedSeconds{0.0};
    LockState m_lockState{LockState::Searching};
    float m_lastAssociationScore{0.75f};
    cv::Rect2f m_lastBox{};
    cv::Point2f m_lastAimPoint{};
    bool m_hasLastAimPoint{false};
    std::uint64_t m_trackSwitchCount{0};
    AimRegionState m_aimRegionState{AimRegionState::Searching};
    std::uint64_t m_aimRegionSwitchCount{0};
    std::uint64_t m_aimAnchorRevision{0};
    bool m_aimAtHead{false};
    int m_activeAimRegionClassId{-1};
    int m_bodyMissingHeadHighFrames{0};
    int m_bodyRecoveryHighFrames{0};
    cv::Rect2f m_pendingAimRegionBox{};
    bool m_hasPendingAimRegionBox{false};
    std::vector<CandidateTracklet> m_tracklets;
    std::uint64_t m_nextTrackletId{1};
    std::uint64_t m_selectedTrackletId{0};
    TargetSelectionState m_selectionState{TargetSelectionState::Searching};
    cv::Point2f m_successorAnchor{};
    bool m_hasSuccessorAnchor{false};
    double m_successorAnchorAgeSeconds{0.0};
    double m_handoffCooldownSeconds{0.0};
    double m_trackerTimeSeconds{0.0};
    cv::Mat m_lastObservedKalmanState;
    cv::Mat m_lastObservedKalmanCovariance;
    cv::Rect2f m_lastObservedKalmanBox{};
    bool m_hasLastObservedKalmanState{false};
    std::deque<double> m_pendingObservationIntervals;
    TrackingRejectReason m_lastLowMatchRejectReason{TrackingRejectReason::None};
};

[[nodiscard]] std::string toString(LockState lockState);
[[nodiscard]] std::string toString(AimRegionState state);
[[nodiscard]] std::string activeAimRegionName(AimRegionState state);
[[nodiscard]] std::string toString(AimRegionSwitchReason reason);
[[nodiscard]] std::string toString(AssistState assistState);
[[nodiscard]] std::string toString(TargetSelectionState state);
[[nodiscard]] std::string toString(TargetSelectionReason reason);
[[nodiscard]] std::string toString(ObserverMeasurementStatus status);
[[nodiscard]] std::string toString(MeasurementQuality quality);
[[nodiscard]] std::string toString(AssociationStage stage);
[[nodiscard]] std::string toString(TrackingRejectReason reason);
[[nodiscard]] std::string toString(OruRejectReason reason);

[[nodiscard]] AssistDecision decideAssist(double targetAgeMs,
                                          double targetErrorPx,
                                          bool hasTarget,
                                          bool observedThisFrame,
                                          int missedFrames,
                                          float targetSpeedPxS,
                                          bool observerMeasurementAccepted,
                                          bool signFlip,
                                          const std::string &backend);

[[nodiscard]] float computePredictionHorizonMs(double targetAgeMs);

[[nodiscard]] float computeGmcVelocityWeight(bool valid,
                                             float residualPx);

struct ControllerGainDecision {
    float gmcVelocityWeight{0.0f};
    bool highMeasurementEligible{false};
    bool reacquireGainEnabled{false};
    bool fireGainEligible{false};
};

[[nodiscard]] ControllerGainDecision resolveControllerGainDecision(
    bool snapshotCurrent,
    bool allowMouse,
    bool hasTarget,
    bool associationVisible,
    bool selectionVisible,
    MeasurementQuality measurementQuality,
    bool identityAmbiguous,
    bool observerMeasurementAccepted,
    double targetErrorPx,
    float trackAgeMs,
    bool gmcValid,
    float gmcResidualPx);

[[nodiscard]] bool shouldResetControlForTrack(int cachedTrackId,
                                              int incomingTrackId);

[[nodiscard]] bool consumeAimAnchorRevision(
    std::uint64_t incomingRevision,
    std::uint64_t &consumedRevision) noexcept;

[[nodiscard]] bool isInferenceGenerationCurrent(
    std::uint64_t inferenceGeneration,
    std::uint64_t currentGeneration,
    bool paused,
    bool shutdownRequested);

[[nodiscard]] bool isAimSnapshotGenerationCurrent(
    const AimSnapshot &snapshot,
    std::uint64_t currentGeneration);
