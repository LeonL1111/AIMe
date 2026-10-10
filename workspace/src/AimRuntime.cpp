/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "AimRuntime.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <numbers>
#include <set>
#include <stdexcept>

#include "AutoAim.h"

namespace {
constexpr float BASE_INITIAL_LOCK_DISTANCE = 220.0f;
constexpr float BASE_ASSOCIATION_MIN_DISTANCE = 64.0f;
constexpr float ASSOCIATION_BOX_DIAGONAL_SCALE = 0.72f;
constexpr float ASSOCIATION_IOU_LIMIT = 0.08f;
constexpr double MAX_RETAINED_MISSED_SECONDS = 0.075;
constexpr float SCORE_WEIGHT_DISTANCE = 0.34f;
constexpr float SCORE_WEIGHT_IOU = 0.30f;
constexpr float SCORE_WEIGHT_CONFIDENCE = 0.10f;
constexpr float SCORE_WEIGHT_DIRECTION = 0.16f;
constexpr float SCORE_WEIGHT_SIZE = 0.10f;

constexpr float EDGE_DISTANCE_LIMIT = 48.0f;
constexpr float EDGE_SCORE_PENALTY = 0.30f;
constexpr float CROWD_IOU_LIMIT = 0.05f;
constexpr float CROWD_DISTANCE_MIN = 72.0f;
constexpr float CROWD_DISTANCE_BOX_SCALE = 0.85f;
constexpr float IDENTITY_AMBIGUOUS_SELECTED_COST = 0.58f;

constexpr double TRACKLET_RETAIN_SECONDS = 0.125;
constexpr double OCM_TARGET_HORIZON_SECONDS = 0.020;
constexpr double OCM_HISTORY_SECONDS = 0.075;
constexpr double OCM_MAX_MISSING_EXTRAPOLATION_SECONDS = 0.010;
constexpr std::size_t OCM_HISTORY_CAPACITY = 8;
constexpr double ORU_MAX_GAP_SECONDS = 0.075;
constexpr std::size_t ORU_MAX_STEPS = 8;
constexpr double SUCCESSOR_ANCHOR_RETAIN_SECONDS = 0.125;
constexpr double SUCCESSOR_PREDICTION_SECONDS = 0.0375;
constexpr float TRACKLET_UNMATCHED_COST = 1.20f;
constexpr float TRACKLET_INVALID_COST = 10.0f;
constexpr float TRACKLET_IDENTITY_MARGIN = 0.08f;
constexpr float ASSOCIATION_COST_DISTANCE_WEIGHT = 0.50f;
constexpr float ASSOCIATION_COST_IOU_WEIGHT = 0.30f;
constexpr float ASSOCIATION_COST_SIZE_WEIGHT = 0.15f;
constexpr float ASSOCIATION_COST_DIRECTION_WEIGHT = 0.05f;
constexpr float TRACKING_LOW_CONFIDENCE = 0.30f;
constexpr float TRACKING_SHADOW_LOW_CONFIDENCE = 0.25f;
constexpr float LOW_CONFIDENCE_MAX_MATCH_COST = 0.55f;
constexpr float OCCLUSION_IOU_LIMIT = 0.15f;
constexpr float OCCLUSION_EXPANSION = 0.10f;
constexpr float OCCLUSION_MIN_AREA_RATIO = 0.55f;
constexpr int OCCLUSION_CONFIRM_FRAMES = 2;
constexpr float SUCCESSOR_TIE_DISTANCE_PX = 12.0f;
constexpr double HANDOFF_COOLDOWN_SECONDS = 0.100;

constexpr float FAST_TARGET_SPEED_PX_S = 900.0f;
constexpr float STALE_GPU_MS = 55.0f;
constexpr float STALE_CPU_MS = 95.0f;
constexpr float FAST_STALE_GPU_MS = 36.0f;
constexpr float FAST_STALE_CPU_MS = 68.0f;
constexpr float MAX_PREDICTION_DISTANCE_PX = 26.0f;
constexpr float MAX_COMMAND_RATE_COUNTS_S = 6000.0f;
constexpr float MAX_COMMAND_ACCEL_COUNTS_S2 = 450000.0f;
constexpr float REACQUIRE_COMMAND_RATE_COUNTS_S = 6800.0f;
constexpr float REACQUIRE_COMMAND_ACCEL_COUNTS_S2 = 540000.0f;
constexpr double FIRE_RELEASE_HOLD_SECONDS = 0.080;
constexpr double FIRE_BURST_MAX_SECONDS = 0.260;
constexpr double FIRE_EXIT_FADE_SECONDS = 0.030;
constexpr float ASSOCIATION_CENTER_SPECTRAL_DENSITY = 100000.0f;
constexpr float ASSOCIATION_SIZE_SPECTRAL_DENSITY = 180.0f;

constexpr float OBSERVER_MEASUREMENT_BOX_HEIGHT_REFERENCE_PX = 64.0f;
constexpr float OBSERVER_MEASUREMENT_BOX_HEIGHT_FLOOR_PX = 16.0f;
constexpr float OBSERVER_MEASUREMENT_SCALE_MIN = 1.0f;
constexpr float OBSERVER_MEASUREMENT_SCALE_MAX = 2.0f;
constexpr float OBSERVER_MEASUREMENT_STD_X_BASE_PX = 1.5f;
constexpr float OBSERVER_MEASUREMENT_STD_Y_BASE_PX = 1.0f;
constexpr float OBSERVER_NORMAL_SPECTRAL_DENSITY = 30000.0f;
constexpr float OBSERVER_MANEUVER_SPECTRAL_DENSITY = 12000000.0f;
constexpr float OBSERVER_INITIAL_VELOCITY_VARIANCE = 600.0f * 600.0f;
constexpr float OBSERVER_NIS_NORMAL_LIMIT = 6.63f;
constexpr float OBSERVER_NIS_MANEUVER_LIMIT = 25.0f;
constexpr float OBSERVER_NIS_SEVERE_LIMIT = 100.0f;
constexpr float OBSERVER_WEIGHT_FLOOR = 0.25f;
constexpr float OBSERVER_FULL_SPEED_STD = 180.0f;
constexpr float OBSERVER_ZERO_SPEED_STD = 600.0f;
constexpr float OBSERVER_MANEUVER_CONFIDENCE_CAP = 0.75f;
constexpr float OBSERVER_DIRECTION_CHANGE_CONFIDENCE_CAP = 0.35f;
constexpr float OBSERVER_DIRECTION_CHANGE_SPEED_PX_S = 120.0f;
constexpr float OBSERVER_MANEUVER_INNOVATION_PX = 6.0f;
constexpr double OBSERVER_MANEUVER_SECONDS = 0.0375;
constexpr double OBSERVER_CONFIDENCE_RECOVERY_SECONDS = 0.020;
constexpr double ACTUATION_DELAY_SECONDS = 0.006;
constexpr double COMMAND_HISTORY_SECONDS = 0.050;
constexpr std::size_t COMMAND_HISTORY_CAPACITY = 64;
constexpr float MAX_PREDICTION_HORIZON_MS = 27.0f;
constexpr float CONTROL_CENTER_ERROR_SCALE_PX = 45.0f;
constexpr float NORMAL_BANDWIDTH_BASE = 50.0f;
constexpr float NORMAL_BANDWIDTH_CENTER_WEIGHT = 5.0f;
constexpr float CONTROL_BANDWIDTH_MIN_RAD_S = 20.0f;
constexpr float CONTROL_BANDWIDTH_MAX_RAD_S = 70.0f;
constexpr float FIRE_BANDWIDTH_BASE = 56.0f;
constexpr float FIRE_BANDWIDTH_CENTER_WEIGHT = 6.0f;
constexpr float TRACKING_STRENGTH_SCALE_BASE = 0.60f;
constexpr float TRACKING_STRENGTH_SCALE_WEIGHT = 0.40f;
constexpr float NORMAL_DAMPING_BASE = 1.08f;
constexpr float NORMAL_DAMPING_CENTER_WEIGHT = 0.07f;
constexpr float FIRE_DAMPING_BASE = 1.12f;
constexpr float FIRE_DAMPING_CENTER_WEIGHT = 0.08f;

[[nodiscard]] float configFloat(const std::string_view name) {
    return static_cast<float>(aimer::trackingConfigFloat(name));
}

[[nodiscard]] double configSeconds(const std::string_view name) {
    return aimer::trackingConfigSeconds(name);
}

[[nodiscard]] std::size_t configCapacity(const std::string_view name) {
    const auto value = aimer::trackingConfigInteger(name);
    if (value < 0) throw std::runtime_error("tracking capacity cannot be negative");
    return static_cast<std::size_t>(value);
}

[[nodiscard]] float configDistance(const std::string_view name,
                                   const float sourceScale) {
    return configFloat(name) * sourceScale;
}

[[nodiscard]] float normalizedDistance(const float distance,
                                       const float limit) {
    if (!std::isfinite(distance) || distance < 0.0f) return 1.0f;
    if (!(limit > 0.0f) || !std::isfinite(limit)) {
        return distance <= 0.0f ? 0.0f : 1.0f;
    }
    return std::clamp(distance / limit, 0.0f, 1.0f);
}

[[nodiscard]] float centerWeightFor(const float error,
                                    const float scale) {
    if (!std::isfinite(error) || error < 0.0f) return 0.0f;
    if (!(scale > 0.0f) || !std::isfinite(scale)) {
        return error <= 0.0f ? 1.0f : 0.0f;
    }
    return std::exp(-std::pow(error / scale, 2.0f));
}

[[nodiscard]] float nonnegativeRatio(const float value,
                                     const float fullScale) {
    if (!std::isfinite(value) || value <= 0.0f) return 0.0f;
    if (!(fullScale > 0.0f) || !std::isfinite(fullScale)) return 1.0f;
    return std::clamp(value / fullScale, 0.0f, 1.0f);
}

[[nodiscard]] float clampFinite(const float value,
                                const float low,
                                const float high,
                                const float fallback = 0.0f) {
    if (!std::isfinite(value)) return fallback;
    return std::clamp(value, low, high);
}

[[nodiscard]] double validFrameDt(const double dtSeconds) {
    if (!std::isfinite(dtSeconds) || dtSeconds <= 0.0) return 1.0 / 80.0;
    return std::max(dtSeconds, 1e-6);
}

[[nodiscard]] float scaledDistance(const float base,
                                   const float frameWidth,
                                   const float frameHeight) {
    const float scale = std::max(0.5f, std::min(frameWidth, frameHeight) / DEFAULT_CAPTURE_SIZE);
    return base * scale;
}

[[nodiscard]] float associationDistanceLimit(const cv::Rect2f &box,
                                             const float frameWidth,
                                             const float frameHeight) {
    const float diagonal = std::hypot(box.width, box.height);
    return std::max(
        scaledDistance(
            configDistance("association.minimum_gate", 2.0f),
            frameWidth, frameHeight),
        diagonal * configFloat("association.box_diagonal_scale"));
}

[[nodiscard]] cv::Point2f aimPointForBox(const cv::Rect2f &box,
                                         const bool aimAtHead) {
    return getAimPointForBox(box, aimAtHead);
}

[[nodiscard]] float directionPenalty(const cv::Point2f &predictedVelocity,
                                     const cv::Point2f &candidateMotion) {
    const float predictedSpeed = std::hypot(predictedVelocity.x, predictedVelocity.y);
    const float motionMagnitude = std::hypot(candidateMotion.x, candidateMotion.y);
    if (predictedSpeed < 120.0f || motionMagnitude < 1.0f) return 0.0f;

    const float cosine = std::clamp(
        (predictedVelocity.x * candidateMotion.x + predictedVelocity.y * candidateMotion.y) /
            (predictedSpeed * motionMagnitude),
        -1.0f, 1.0f);
    return (1.0f - cosine) * 0.5f;
}

[[nodiscard]] float sizePenalty(const cv::Rect2f &reference,
                                const cv::Rect2f &candidate) {
    const float referenceArea = std::max(1.0f, reference.area());
    const float candidateArea = std::max(1.0f, candidate.area());
    return std::min(1.0f, std::abs(std::log(candidateArea / referenceArea)) / 1.25f);
}

[[nodiscard]] cv::Point2f limitedVelocity(const cv::Point2f velocity) {
    constexpr float MAX_SPEED = 5000.0f;
    const float magnitude = std::hypot(velocity.x, velocity.y);
    if (!std::isfinite(magnitude) || magnitude <= 0.0f) return {};
    if (magnitude <= MAX_SPEED) return velocity;
    const float scale = MAX_SPEED / magnitude;
    return {velocity.x * scale, velocity.y * scale};
}

[[nodiscard]] cv::Rect2f interpolateBox(const cv::Rect2f &from,
                                        const cv::Rect2f &to,
                                        const float alpha) {
    const float weight = std::clamp(alpha, 0.0f, 1.0f);
    return {
        from.x + (to.x - from.x) * weight,
        from.y + (to.y - from.y) * weight,
        from.width + (to.width - from.width) * weight,
        from.height + (to.height - from.height) * weight,
    };
}

[[nodiscard]] float smoothstep(const float low,
                               const float high,
                               const float value) {
    if (!(high > low)) return value >= high ? 1.0f : 0.0f;
    const float normalized = std::clamp((value - low) / (high - low), 0.0f, 1.0f);
    return normalized * normalized * (3.0f - 2.0f * normalized);
}

[[nodiscard]] float positionNormalizedInnovationSquared(
    const cv::KalmanFilter &kalman,
    const cv::Point2f &innovation) {
    const float s00 = kalman.errorCovPre.at<float>(0, 0) +
                      kalman.measurementNoiseCov.at<float>(0, 0);
    const float s01 = kalman.errorCovPre.at<float>(0, 1) +
                      kalman.measurementNoiseCov.at<float>(0, 1);
    const float s10 = kalman.errorCovPre.at<float>(1, 0) +
                      kalman.measurementNoiseCov.at<float>(1, 0);
    const float s11 = kalman.errorCovPre.at<float>(1, 1) +
                      kalman.measurementNoiseCov.at<float>(1, 1);
    const float determinant = s00 * s11 - s01 * s10;
    if (!std::isfinite(determinant) || std::abs(determinant) < 1e-9f) {
        return 0.0f;
    }

    const float value =
        (innovation.x * (s11 * innovation.x - s01 * innovation.y) +
         innovation.y * (-s10 * innovation.x + s00 * innovation.y)) /
        determinant;
    return std::isfinite(value) ? std::max(0.0f, value) : 0.0f;
}

[[nodiscard]] std::vector<int> solveLinearAssignment(
    const std::vector<std::vector<float>> &costs) {
    if (costs.empty()) return {};
    const int rows = static_cast<int>(costs.size());
    const int columns = static_cast<int>(costs.front().size());
    if (columns < rows) {
        throw std::invalid_argument("linear assignment requires columns >= rows");
    }

    std::vector<float> rowPotential(static_cast<size_t>(rows + 1), 0.0f);
    std::vector<float> columnPotential(static_cast<size_t>(columns + 1), 0.0f);
    std::vector<int> columnMatch(static_cast<size_t>(columns + 1), 0);
    std::vector<int> previousColumn(static_cast<size_t>(columns + 1), 0);

    for (int row = 1; row <= rows; ++row) {
        columnMatch[0] = row;
        int column0 = 0;
        std::vector<float> minimum(static_cast<size_t>(columns + 1),
                                   std::numeric_limits<float>::infinity());
        std::vector<bool> used(static_cast<size_t>(columns + 1), false);
        do {
            used[static_cast<size_t>(column0)] = true;
            const int matchedRow = columnMatch[static_cast<size_t>(column0)];
            float delta = std::numeric_limits<float>::infinity();
            int column1 = 0;
            for (int column = 1; column <= columns; ++column) {
                if (used[static_cast<size_t>(column)]) continue;
                const float reduced = costs[static_cast<size_t>(matchedRow - 1)]
                                           [static_cast<size_t>(column - 1)] -
                                      rowPotential[static_cast<size_t>(matchedRow)] -
                                      columnPotential[static_cast<size_t>(column)];
                if (reduced < minimum[static_cast<size_t>(column)]) {
                    minimum[static_cast<size_t>(column)] = reduced;
                    previousColumn[static_cast<size_t>(column)] = column0;
                }
                if (minimum[static_cast<size_t>(column)] < delta) {
                    delta = minimum[static_cast<size_t>(column)];
                    column1 = column;
                }
            }
            for (int column = 0; column <= columns; ++column) {
                if (used[static_cast<size_t>(column)]) {
                    rowPotential[static_cast<size_t>(columnMatch[static_cast<size_t>(column)])] += delta;
                    columnPotential[static_cast<size_t>(column)] -= delta;
                } else {
                    minimum[static_cast<size_t>(column)] -= delta;
                }
            }
            column0 = column1;
        } while (columnMatch[static_cast<size_t>(column0)] != 0);

        do {
            const int column1 = previousColumn[static_cast<size_t>(column0)];
            columnMatch[static_cast<size_t>(column0)] =
                columnMatch[static_cast<size_t>(column1)];
            column0 = column1;
        } while (column0 != 0);
    }

    std::vector<int> assignment(static_cast<size_t>(rows), -1);
    for (int column = 1; column <= columns; ++column) {
        const int row = columnMatch[static_cast<size_t>(column)];
        if (row > 0) assignment[static_cast<size_t>(row - 1)] = column - 1;
    }
    return assignment;
}
} // namespace

PersonObservationFusionResult fusePersonObservations(
    const Detector::Detection &detection,
    const aimer::AimRegionPolicy &policy,
    const float lowConfidenceThreshold,
    const float identityMargin) {
    const float highConfidenceThreshold = detection.highConfidenceThreshold;
    if (!std::isfinite(lowConfidenceThreshold) ||
        !std::isfinite(highConfidenceThreshold) ||
        lowConfidenceThreshold < 0.0f ||
        highConfidenceThreshold < lowConfidenceThreshold ||
        highConfidenceThreshold > 1.0f) {
        throw std::invalid_argument(
            "person observation fusion confidence thresholds are invalid");
    }
    if (!std::isfinite(identityMargin) || identityMargin < 0.0f) {
        throw std::invalid_argument(
            "person observation fusion identity margin is invalid");
    }

    PersonObservationFusionResult result;
    const std::size_t detectionCount = std::min({
        detection.boxes.size(), detection.label_id.size(),
        detection.confidences.size()});
    std::vector<bool> seenDetection(detectionCount, false);
    std::set<std::pair<int, int>> stableKeys;

    for (const int detectionIndex : detection.valid) {
        if (detectionIndex < 0 ||
            static_cast<std::size_t>(detectionIndex) >= detectionCount) {
            continue;
        }
        const std::size_t index = static_cast<std::size_t>(detectionIndex);
        if (seenDetection[index]) continue;
        seenDetection[index] = true;

        const int classId = detection.label_id[index];
        if (!policy.allowsClass(classId) ||
            (!aimer::isBodyClass(policy, classId) &&
             !aimer::isHeadClass(policy, classId))) {
            continue;
        }
        const cv::Rect2f box = detection.boxes[index];
        if (!std::isfinite(box.x) || !std::isfinite(box.y) ||
            !std::isfinite(box.width) || !std::isfinite(box.height) ||
            box.width <= 0.0f || box.height <= 0.0f) {
            continue;
        }
        const float confidence = detection.confidences[index];
        if (!std::isfinite(confidence) || confidence < 0.0f ||
            confidence > 1.0f) {
            throw std::invalid_argument(
                "person observation confidence must be finite and in [0,1]");
        }
        const int sourceIndex = index < detection.sourceIndices.size()
            ? detection.sourceIndices[index]
            : detectionIndex;
        if (sourceIndex < 0 ||
            !stableKeys.emplace(classId, sourceIndex).second) {
            throw std::invalid_argument(
                "person observation source indices must be nonnegative and unique per class");
        }

        RoleObservation observation;
        observation.role = aimer::isBodyClass(policy, classId)
            ? aimer::DetectionRole::Body
            : aimer::DetectionRole::Head;
        observation.classId = classId;
        observation.box = box;
        observation.confidence = confidence;
        observation.confidenceTier = confidence >= highConfidenceThreshold
            ? DetectionConfidenceTier::High
            : confidence >= lowConfidenceThreshold
                ? DetectionConfidenceTier::Low
                : DetectionConfidenceTier::Shadow;
        observation.detectionIndex = detectionIndex;
        observation.sourceIndex = sourceIndex;
        if (observation.role == aimer::DetectionRole::Body) {
            result.bodyObservations.push_back(observation);
        } else {
            result.headObservations.push_back(observation);
        }
    }

    const auto stableLess = [](const RoleObservation &left,
                               const RoleObservation &right) {
        if (left.classId != right.classId) {
            return left.classId < right.classId;
        }
        return left.sourceIndex < right.sourceIndex;
    };
    std::sort(result.bodyObservations.begin(),
              result.bodyObservations.end(), stableLess);
    std::sort(result.headObservations.begin(),
              result.headObservations.end(), stableLess);

    const auto feasiblePair = [](const RoleObservation &body,
                                 const RoleObservation &head) {
        if (!(head.box.width < body.box.width) ||
            !(head.box.height < body.box.height)) {
            return false;
        }
        const float headCenterX = head.box.x + head.box.width * 0.5f;
        const float headCenterY = head.box.y + head.box.height * 0.5f;
        const float bodyRight = body.box.x + body.box.width;
        const float bodyCenterY = body.box.y + body.box.height * 0.5f;
        return headCenterX >= body.box.x - head.box.width * 0.5f &&
               headCenterX <= bodyRight + head.box.width * 0.5f &&
               headCenterY >= body.box.y - head.box.height &&
               headCenterY <= bodyCenterY;
    };
    const auto pairCost = [](const RoleObservation &body,
                             const RoleObservation &head) {
        const float headCenterX = head.box.x + head.box.width * 0.5f;
        const float headCenterY = head.box.y + head.box.height * 0.5f;
        const float bodyCenterX = body.box.x + body.box.width * 0.5f;
        return 0.5f * (
            std::abs(headCenterX - bodyCenterX) /
                std::max(body.box.width, 1.0f) +
            std::abs(headCenterY - body.box.y) /
                std::max(body.box.height, 1.0f));
    };

    std::vector<int> bodyPersonIndex(result.bodyObservations.size(), -1);
    for (std::size_t bodyIndex = 0;
         bodyIndex < result.bodyObservations.size(); ++bodyIndex) {
        const RoleObservation &body = result.bodyObservations[bodyIndex];
        if (body.confidenceTier == DetectionConfidenceTier::Shadow) continue;
        PersonObservation person;
        person.body = body;
        person.acquisitionEligible = body.isHigh();
        person.continuationEligible = body.isHigh() || body.isLow();
        person.regionSwitchEligible = body.isHigh();
        person.stableSourceIndex = body.sourceIndex;
        bodyPersonIndex[bodyIndex] = static_cast<int>(result.persons.size());
        result.persons.push_back(person);
    }

    std::vector<int> highBodyIndices;
    std::vector<int> highHeadIndices;
    for (std::size_t index = 0; index < result.bodyObservations.size(); ++index) {
        if (result.bodyObservations[index].isHigh()) {
            highBodyIndices.push_back(static_cast<int>(index));
        }
    }
    for (std::size_t index = 0; index < result.headObservations.size(); ++index) {
        if (result.headObservations[index].isHigh()) {
            highHeadIndices.push_back(static_cast<int>(index));
        }
    }

    std::vector<bool> ambiguousHead(result.headObservations.size(), false);
    for (const int headIndex : highHeadIndices) {
        std::vector<float> costs;
        for (const int bodyIndex : highBodyIndices) {
            const auto &body = result.bodyObservations[
                static_cast<std::size_t>(bodyIndex)];
            const auto &head = result.headObservations[
                static_cast<std::size_t>(headIndex)];
            if (feasiblePair(body, head)) costs.push_back(pairCost(body, head));
        }
        std::sort(costs.begin(), costs.end());
        if (costs.size() >= 2 && costs[1] - costs[0] < identityMargin) {
            ambiguousHead[static_cast<std::size_t>(headIndex)] = true;
        }
    }
    for (const int bodyIndex : highBodyIndices) {
        std::vector<std::pair<float, int>> costs;
        for (const int headIndex : highHeadIndices) {
            const auto &body = result.bodyObservations[
                static_cast<std::size_t>(bodyIndex)];
            const auto &head = result.headObservations[
                static_cast<std::size_t>(headIndex)];
            if (feasiblePair(body, head)) {
                costs.emplace_back(pairCost(body, head), headIndex);
            }
        }
        std::sort(costs.begin(), costs.end(),
                  [](const auto &left, const auto &right) {
                      if (left.first != right.first) {
                          return left.first < right.first;
                      }
                      return left.second < right.second;
                  });
        if (costs.size() >= 2 &&
            costs[1].first - costs[0].first < identityMargin) {
            const float bestCost = costs[0].first;
            for (const auto &[cost, headIndex] : costs) {
                if (cost - bestCost >= identityMargin) break;
                ambiguousHead[static_cast<std::size_t>(headIndex)] = true;
            }
        }
    }

    std::vector<int> clearHighHeadIndices;
    for (const int headIndex : highHeadIndices) {
        if (ambiguousHead[static_cast<std::size_t>(headIndex)]) {
            const auto &head = result.headObservations[
                static_cast<std::size_t>(headIndex)];
            result.ambiguousHeadObservations.push_back(head);
            result.suppressedHeadObservations.push_back(head);
            ++result.ambiguousPairCount;
        } else {
            clearHighHeadIndices.push_back(headIndex);
        }
    }

    std::vector<bool> pairedHead(result.headObservations.size(), false);
    if (!highBodyIndices.empty() && !clearHighHeadIndices.empty()) {
        constexpr float unmatchedCost = 1.0f;
        constexpr float invalidCost = 10.0f;
        const std::size_t assignmentSize = std::max(
            highBodyIndices.size(), clearHighHeadIndices.size());
        std::vector<std::vector<float>> costs(
            assignmentSize,
            std::vector<float>(assignmentSize, 0.0f));
        for (std::size_t row = 0; row < highBodyIndices.size(); ++row) {
            const auto &body = result.bodyObservations[
                static_cast<std::size_t>(highBodyIndices[row])];
            for (std::size_t column = 0;
                 column < clearHighHeadIndices.size(); ++column) {
                const auto &head = result.headObservations[
                    static_cast<std::size_t>(clearHighHeadIndices[column])];
                costs[row][column] = feasiblePair(body, head)
                    ? pairCost(body, head)
                    : invalidCost;
            }
            for (std::size_t column = clearHighHeadIndices.size();
                 column < assignmentSize; ++column) {
                costs[row][column] = unmatchedCost;
            }
        }

        const std::vector<int> assignment = solveLinearAssignment(costs);
        for (std::size_t row = 0; row < highBodyIndices.size(); ++row) {
            const int assignedColumn = assignment[row];
            if (assignedColumn < 0 ||
                static_cast<std::size_t>(assignedColumn) >=
                    clearHighHeadIndices.size()) {
                continue;
            }
            const int bodyIndex = highBodyIndices[row];
            const int headIndex = clearHighHeadIndices[
                static_cast<std::size_t>(assignedColumn)];
            const auto &body = result.bodyObservations[
                static_cast<std::size_t>(bodyIndex)];
            const auto &head = result.headObservations[
                static_cast<std::size_t>(headIndex)];
            if (!feasiblePair(body, head)) continue;
            const int personIndex = bodyPersonIndex[
                static_cast<std::size_t>(bodyIndex)];
            if (personIndex < 0) continue;
            PersonObservation &person = result.persons[
                static_cast<std::size_t>(personIndex)];
            person.head = head;
            person.paired = true;
            person.pairCost = pairCost(body, head);
            person.regionSwitchEligible = true;
            person.stableSourceIndex = std::min(
                person.stableSourceIndex, head.sourceIndex);
            pairedHead[static_cast<std::size_t>(headIndex)] = true;
            ++result.pairedPersonCount;
        }
    }

    for (std::size_t headIndex = 0;
         headIndex < result.headObservations.size(); ++headIndex) {
        const RoleObservation &head = result.headObservations[headIndex];
        if (head.confidenceTier == DetectionConfidenceTier::Shadow ||
            pairedHead[headIndex] || ambiguousHead[headIndex]) {
            continue;
        }
        const bool belongsToBody = std::any_of(
            result.bodyObservations.begin(), result.bodyObservations.end(),
            [&](const RoleObservation &body) {
                return body.confidenceTier != DetectionConfidenceTier::Shadow &&
                       feasiblePair(body, head);
            });
        if (belongsToBody) {
            result.suppressedHeadObservations.push_back(head);
            ++result.suppressedDuplicateHeadCount;
            continue;
        }
        if (!head.isHigh() && !head.isLow()) continue;
        PersonObservation person;
        person.head = head;
        person.acquisitionEligible = head.isHigh();
        person.continuationEligible = head.isHigh() || head.isLow();
        person.regionSwitchEligible = head.isHigh();
        person.stableSourceIndex = head.sourceIndex;
        result.persons.push_back(person);
        ++result.headOnlyPersonCount;
    }
    return result;
}

PersonObservationFusionResult fusePersonObservations(
    const Detector::Detection &detection,
    const aimer::AimRegionPolicy &policy,
    const aimer::TrackingConfigSnapshot &config) {
    return fusePersonObservations(
        detection,
        policy,
        static_cast<float>(config.floating("confidence.low")),
        static_cast<float>(config.floating("association.identity_margin")));
}

void LatestAimState::publish(const AimSnapshot &snapshot) {
    std::scoped_lock lock(m_mutex);
    m_snapshot = snapshot;
}

AimSnapshot LatestAimState::snapshot() const {
    std::scoped_lock lock(m_mutex);
    return m_snapshot;
}

void GlobalMotionCompensatedObserver::reset() {
    m_x = {};
    m_y = {};
    m_stateTimestamp = {};
    m_maneuverUntilX = {};
    m_maneuverUntilY = {};
    m_lastRawError = {};
    m_lastBoxWidth = 0.0f;
    m_lastBoxHeight = 0.0f;
    m_observationCount = 0;
    m_unexpectedInnovationSignX = 0;
    m_unexpectedInnovationSignY = 0;
    m_unexpectedInnovationCountX = 0;
    m_unexpectedInnovationCountY = 0;
    m_velocityConfidenceX = 0.0f;
    m_velocityConfidenceY = 0.0f;
    m_initialized = false;
}

void GlobalMotionCompensatedObserver::advanceAxis(AxisState &axis,
                                             const double dtSeconds,
                                             const float spectralDensity) {
    if (!(dtSeconds > 0.0)) return;
    const float dt = static_cast<float>(dtSeconds);
    axis.position += axis.velocity * dt;
    const float p00 = axis.p00 + dt * (axis.p01 + axis.p10) +
                       dt * dt * axis.p11;
    const float p01 = axis.p01 + dt * axis.p11;
    const float p10 = axis.p10 + dt * axis.p11;
    const float p11 = axis.p11;
    axis.p00 = std::max(p00, 1e-6f);
    axis.p01 = p01;
    axis.p10 = p10;
    axis.p11 = std::max(p11, 1e-6f);
    addProcessNoise(axis, dtSeconds, spectralDensity);
}

void GlobalMotionCompensatedObserver::addProcessNoise(
    AxisState &axis,
    const double dtSeconds,
    const float spectralDensity) {
    if (!(dtSeconds > 0.0) || !(spectralDensity > 0.0f)) return;
    const float dt = static_cast<float>(dtSeconds);
    const float dt2 = dt * dt;
    const float dt3 = dt2 * dt;
    const float dt4 = dt2 * dt2;
    axis.p00 = std::max(axis.p00 + spectralDensity * dt4 * 0.25f, 1e-6f);
    axis.p01 += spectralDensity * dt3 * 0.5f;
    axis.p10 += spectralDensity * dt3 * 0.5f;
    axis.p11 = std::max(axis.p11 + spectralDensity * dt2, 1e-6f);
}

void GlobalMotionCompensatedObserver::robustCorrectAxis(
    AxisState &axis,
    const float measurement,
    const float measurementVariance) {
    const float variance = std::max(measurementVariance, 1e-6f);
    const float innovationVariance = axis.p00 + variance;
    if (!std::isfinite(innovationVariance) || innovationVariance <= 1e-9f) return;

    const float innovation = measurement - axis.position;
    const float k0 = axis.p00 / innovationVariance;
    const float k1 = axis.p10 / innovationVariance;
    const float p00 = axis.p00;
    const float p01 = axis.p01;
    const float p10 = axis.p10;
    const float p11 = axis.p11;

    axis.position += k0 * innovation;
    axis.velocity += k1 * innovation;

    // Joseph covariance update for H = [1, 0].
    const float a00 = 1.0f - k0;
    const float a10 = -k1;
    const float ap00 = a00 * p00;
    const float ap01 = a00 * p01;
    const float ap10 = a10 * p00 + p10;
    const float ap11 = a10 * p01 + p11;
    const float post00 = ap00 * a00 + k0 * k0 * variance;
    const float post01 = ap00 * a10 + ap01 + k0 * k1 * variance;
    const float post10 = ap10 * a00 + k1 * k0 * variance;
    const float post11 = ap10 * a10 + ap11 + k1 * k1 * variance;
    const float symmetric = 0.5f * (post01 + post10);
    axis.p00 = std::max(post00, 1e-6f);
    axis.p01 = symmetric;
    axis.p10 = symmetric;
    axis.p11 = std::max(post11, 1e-6f);
}

float GlobalMotionCompensatedObserver::axisNis(
    const AxisState &axis,
    const float innovation,
    const float measurementVariance) {
    const float innovationVariance = axis.p00 + std::max(measurementVariance, 1e-6f);
    if (!std::isfinite(innovationVariance) || innovationVariance <= 1e-9f ||
        !std::isfinite(innovation)) {
        return 0.0f;
    }
    const float nis = innovation * innovation / innovationVariance;
    return std::isfinite(nis) ? std::max(nis, 0.0f) : 0.0f;
}

bool GlobalMotionCompensatedObserver::updateUnexpectedInnovation(
    const float innovation,
    const float nis,
    int &lastSign,
    int &consecutiveCount) {
    const bool unexpected = nis > configFloat("observer.nis_normal_limit") &&
                            std::abs(innovation) >
                                configFloat("motion.observer_maneuver_innovation");
    if (!unexpected) {
        lastSign = 0;
        consecutiveCount = 0;
        return false;
    }
    const int sign = innovation < 0.0f ? -1 : 1;
    if (sign == lastSign) {
        ++consecutiveCount;
    } else {
        lastSign = sign;
        consecutiveCount = 1;
    }
    return consecutiveCount >= 2;
}

void GlobalMotionCompensatedObserver::advanceStateTo(
    const std::chrono::steady_clock::time_point targetTimestamp) {
    if (!m_initialized || targetTimestamp <= m_stateTimestamp) return;

    while (m_stateTimestamp < targetTimestamp) {
        const bool maneuveringX = m_stateTimestamp < m_maneuverUntilX;
        const bool maneuveringY = m_stateTimestamp < m_maneuverUntilY;
        auto segmentEnd = targetTimestamp;
        if (maneuveringX && m_maneuverUntilX < segmentEnd) {
            segmentEnd = m_maneuverUntilX;
        }
        if (maneuveringY && m_maneuverUntilY < segmentEnd) {
            segmentEnd = m_maneuverUntilY;
        }
        const double dt = std::chrono::duration<double>(
            segmentEnd - m_stateTimestamp).count();
        advanceAxis(
            m_x, dt,
            maneuveringX ? configFloat("observer.maneuver_spectral_density")
                         : configFloat("observer.normal_spectral_density"));
        advanceAxis(
            m_y, dt,
            maneuveringY ? configFloat("observer.maneuver_spectral_density")
                         : configFloat("observer.normal_spectral_density"));
        m_stateTimestamp = segmentEnd;
    }
}

GlobalMotionCompensatedObserver::GeometryAssessment
GlobalMotionCompensatedObserver::assessGeometry(
    const cv::Point2f &rawError,
    const float boxWidth,
    const float boxHeight,
    const float associationScore) const {
    GeometryAssessment result;
    if (!std::isfinite(associationScore) || associationScore >= 0.74f) {
        result.associationAnomaly = true;
    }
    const float previousArea = m_lastBoxWidth * m_lastBoxHeight;
    const float currentArea = boxWidth * boxHeight;
    if (previousArea > 1.0f && currentArea > 1.0f) {
        const float areaRatio = currentArea / previousArea;
        result.areaAnomaly = areaRatio < 0.55f || areaRatio > 1.80f;
    }
    const float jump = std::hypot(rawError.x - m_lastRawError.x,
                                  rawError.y - m_lastRawError.y);
    const float jumpLimit = std::max(96.0f, 0.75f * std::hypot(boxWidth, boxHeight));
    result.jumpAnomaly = !std::isfinite(jump) || jump > jumpLimit;
    return result;
}

bool GlobalMotionCompensatedObserver::shouldRejectMeasurement(
    const GeometryAssessment &geometry,
    const float maxAxisNis) {
    return maxAxisNis > configFloat("observer.nis_severe_limit") &&
           geometry.corroboratedAnomaly();
}

GlobalMotionCompensatedObserver::ObservationResult GlobalMotionCompensatedObserver::observe(
    const cv::Point2f &rawError,
    const std::chrono::steady_clock::time_point presentationTimestamp,
    const float boxWidth,
    const float boxHeight,
    const float associationScore,
    const GlobalMotionResult &globalMotion) {
    ObservationResult result;
    if (!std::isfinite(rawError.x) || !std::isfinite(rawError.y) ||
        !std::isfinite(boxHeight) || boxHeight <= 0.0f) {
        result.status = ObserverMeasurementStatus::InvalidInput;
        return result;
    }

    const float sizeScale = std::clamp(
        std::sqrt(
            configFloat("observer.measurement_box_height_reference") /
            std::max(
                boxHeight,
                configFloat("observer.measurement_box_height_floor"))),
        configFloat("observer.measurement_scale_min"),
        configFloat("observer.measurement_scale_max"));
    const float measurementVarianceX = std::pow(
        configFloat("observer.measurement_std_x_base") * sizeScale, 2.0f);
    const float measurementVarianceY = std::pow(
        configFloat("observer.measurement_std_y_base") * sizeScale, 2.0f);

    if (!m_initialized) {
        m_x = {rawError.x, 0.0f, measurementVarianceX, 0.0f, 0.0f,
               configFloat("observer.initial_velocity_variance")};
        m_y = {rawError.y, 0.0f, measurementVarianceY, 0.0f, 0.0f,
               configFloat("observer.initial_velocity_variance")};
        m_stateTimestamp = presentationTimestamp;
        m_lastRawError = rawError;
        m_lastBoxWidth = boxWidth;
        m_lastBoxHeight = boxHeight;
        m_observationCount = 1;
        m_velocityConfidenceX = 0.0f;
        m_velocityConfidenceY = 0.0f;
        m_initialized = true;
        result.initialized = true;
        result.measurementAccepted = true;
        result.status = ObserverMeasurementStatus::Initialized;
        result.estimatedError = rawError;
        result.predictedError = rawError;
        result.positionVarianceX = measurementVarianceX;
        result.positionVarianceY = measurementVarianceY;
        return result;
    }
    if (presentationTimestamp <= m_stateTimestamp) {
        result.status = ObserverMeasurementStatus::NonMonotonicTimestamp;
        return result;
    }

    const double dtSeconds = std::chrono::duration<double>(
        presentationTimestamp - m_stateTimestamp).count();
    const cv::Point2f mixedVelocity = dtSeconds > 0.0
        ? (rawError - m_lastRawError) * static_cast<float>(1.0 / dtSeconds)
        : cv::Point2f{};
    const bool wasManeuveringX = m_stateTimestamp < m_maneuverUntilX;
    const bool wasManeuveringY = m_stateTimestamp < m_maneuverUntilY;
    advanceStateTo(presentationTimestamp);

    if (!globalMotion.valid) {
        const cv::Point2f predictedError{m_x.position, m_y.position};
        const cv::Point2f innovation = rawError - predictedError;
        m_x.position = rawError.x;
        m_y.position = rawError.y;
        m_x.p00 = std::max(m_x.p00, measurementVarianceX);
        m_y.p00 = std::max(m_y.p00, measurementVarianceY);
        m_velocityConfidenceX = 0.0f;
        m_velocityConfidenceY = 0.0f;
        m_unexpectedInnovationSignX = 0;
        m_unexpectedInnovationSignY = 0;
        m_unexpectedInnovationCountX = 0;
        m_unexpectedInnovationCountY = 0;
        m_lastRawError = rawError;
        m_lastBoxWidth = boxWidth;
        m_lastBoxHeight = boxHeight;

        result.initialized = true;
        result.measurementAccepted = true;
        result.status = ObserverMeasurementStatus::Accepted;
        result.estimatedError = rawError;
        result.predictedError = predictedError;
        result.innovation = innovation;
        result.localTargetVelocityPxS = {m_x.velocity, m_y.velocity};
        result.mixedVelocityPxS = mixedVelocity;
        result.positionVarianceX = m_x.p00;
        result.positionVarianceY = m_y.p00;
        return result;
    }

    m_x.position += globalMotion.motionAtReference.x;
    m_y.position += globalMotion.motionAtReference.y;
    const cv::Point2f predictedError{m_x.position, m_y.position};
    const cv::Point2f predictedVelocity{m_x.velocity, m_y.velocity};
    const cv::Point2f innovation{rawError.x - predictedError.x,
                                 rawError.y - predictedError.y};
    const float totalVarianceX = measurementVarianceX +
                                 std::max(globalMotion.motionVarianceX, 0.0f);
    const float totalVarianceY = measurementVarianceY +
                                 std::max(globalMotion.motionVarianceY, 0.0f);
    const float initialNisX = axisNis(m_x, innovation.x, totalVarianceX);
    const float initialNisY = axisNis(m_y, innovation.y, totalVarianceY);
    const cv::Point2f compensatedComparableError =
        rawError - globalMotion.motionAtReference;
    const GeometryAssessment geometry = assessGeometry(
        compensatedComparableError, boxWidth, boxHeight, associationScore);

    const auto isDirectionChange = [](const float predictedVelocityAxis,
                                      const float innovationAxis) {
        return std::abs(predictedVelocityAxis) >
                   configFloat("observer.direction_change_speed") &&
                std::abs(innovationAxis) >
                    configFloat("motion.observer_maneuver_innovation") &&
               predictedVelocityAxis * innovationAxis < 0.0f;
    };
    const bool directionChangeX = isDirectionChange(
        predictedVelocity.x, innovation.x);
    const bool directionChangeY = isDirectionChange(
        predictedVelocity.y, innovation.y);

    bool repeatedUnexpectedX = false;
    bool repeatedUnexpectedY = false;
    if (geometry.reliable()) {
        repeatedUnexpectedX = updateUnexpectedInnovation(
            innovation.x, initialNisX,
            m_unexpectedInnovationSignX,
            m_unexpectedInnovationCountX);
        repeatedUnexpectedY = updateUnexpectedInnovation(
            innovation.y, initialNisY,
            m_unexpectedInnovationSignY,
            m_unexpectedInnovationCountY);
    } else {
        m_unexpectedInnovationSignX = 0;
        m_unexpectedInnovationSignY = 0;
        m_unexpectedInnovationCountX = 0;
        m_unexpectedInnovationCountY = 0;
    }

    const bool maneuverX = geometry.reliable() &&
                           (directionChangeX || repeatedUnexpectedX);
    const bool maneuverY = geometry.reliable() &&
                           (directionChangeY || repeatedUnexpectedY);
    const auto maneuverDuration =
        std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(
                configSeconds("observer.maneuver_duration")));
    if (maneuverX) {
        if (!wasManeuveringX) {
            addProcessNoise(
                m_x, dtSeconds,
                configFloat("observer.maneuver_spectral_density") -
                    configFloat("observer.normal_spectral_density"));
        }
        m_maneuverUntilX = std::max(
            m_maneuverUntilX, presentationTimestamp + maneuverDuration);
    }
    if (maneuverY) {
        if (!wasManeuveringY) {
            addProcessNoise(
                m_y, dtSeconds,
                configFloat("observer.maneuver_spectral_density") -
                    configFloat("observer.normal_spectral_density"));
        }
        m_maneuverUntilY = std::max(
            m_maneuverUntilY, presentationTimestamp + maneuverDuration);
    }

    const float nisX = axisNis(m_x, innovation.x, totalVarianceX);
    const float nisY = axisNis(m_y, innovation.y, totalVarianceY);
    const float positionNis = nisX + nisY;
    const float maxAxisNis = std::max(nisX, nisY);
    const bool reject = shouldRejectMeasurement(geometry, maxAxisNis);

    const auto robustWeight = [](const float nis) {
        const float normalLimit = configFloat("observer.nis_normal_limit");
        if (nis <= normalLimit) return 1.0f;
        if (!(normalLimit > 0.0f)) {
            return configFloat("observer.robust_weight_floor");
        }
        return std::clamp(
            std::sqrt(normalLimit / std::max(nis, normalLimit)),
            configFloat("observer.robust_weight_floor"), 1.0f);
    };
    const float weightX = geometry.corroboratedAnomaly()
                              ? robustWeight(nisX)
                              : 1.0f;
    const float weightY = geometry.corroboratedAnomaly()
                              ? robustWeight(nisY)
                              : 1.0f;
    if (!reject) {
        robustCorrectAxis(m_x, rawError.x,
                          totalVarianceX / (weightX * weightX));
        robustCorrectAxis(m_y, rawError.y,
                          totalVarianceY / (weightY * weightY));
        ++m_observationCount;
        m_lastRawError = rawError;
        m_lastBoxWidth = boxWidth;
        m_lastBoxHeight = boxHeight;
    }

    const float maturity = smoothstep(
        2.0f, 4.0f, static_cast<float>(m_observationCount));
    const auto updateAxisConfidence = [&](const AxisState &axis,
                                          const float nis,
                                          const float robustAxisWeight,
                                          const bool axisManeuver,
                                          const bool directionChange,
                                          float &confidence) {
        const float velocityStd = std::sqrt(std::max(axis.p11, 0.0f));
        const float covarianceConfidence = 1.0f - smoothstep(
            configFloat("observer.full_speed_std"),
            configFloat("observer.zero_speed_std"), velocityStd);
        float targetConfidence = std::clamp(
            maturity * covarianceConfidence, 0.0f, 1.0f);
        if (geometry.corroboratedAnomaly()) {
            targetConfidence *= robustAxisWeight;
        }
        if (axisManeuver || nis > configFloat("observer.nis_maneuver_limit")) {
            targetConfidence = std::min(
                targetConfidence,
                configFloat("observer.maneuver_confidence_cap"));
        }
        if (directionChange) {
            targetConfidence = std::min(
                targetConfidence,
                configFloat("observer.direction_change_confidence_cap"));
        }
        if (reject) targetConfidence = 0.0f;

        if (targetConfidence <= confidence) {
            confidence = targetConfidence;
        } else {
            const double recoverySeconds =
                configSeconds("observer.confidence_recovery");
            const float alpha = recoverySeconds > 0.0
                ? 1.0f - static_cast<float>(std::exp(
                      -std::max(dtSeconds, 0.0) / recoverySeconds))
                : 1.0f;
            confidence += (targetConfidence - confidence) * alpha;
        }
    };
    updateAxisConfidence(
        m_x, nisX, weightX, maneuverX, directionChangeX,
        m_velocityConfidenceX);
    updateAxisConfidence(
        m_y, nisY, weightY, maneuverY, directionChangeY,
        m_velocityConfidenceY);

    result.initialized = true;
    result.measurementAccepted = !reject;
    result.status = reject
        ? ObserverMeasurementStatus::GeometryRejected
        : ObserverMeasurementStatus::Accepted;
    result.maneuverX = presentationTimestamp < m_maneuverUntilX;
    result.maneuverY = presentationTimestamp < m_maneuverUntilY;
    result.maneuvering = result.maneuverX || result.maneuverY;
    result.directionChangeX = geometry.reliable() && directionChangeX && !reject;
    result.directionChangeY = geometry.reliable() && directionChangeY && !reject;
    result.estimatedError = {m_x.position, m_y.position};
    result.predictedError = predictedError;
    result.innovation = innovation;
    result.localTargetVelocityPxS = {m_x.velocity, m_y.velocity};
    result.mixedVelocityPxS = mixedVelocity;
    result.positionNis = std::isfinite(positionNis) ? positionNis : 0.0f;
    result.nisX = std::isfinite(nisX) ? nisX : 0.0f;
    result.nisY = std::isfinite(nisY) ? nisY : 0.0f;
    result.velocityConfidenceX = m_velocityConfidenceX;
    result.velocityConfidenceY = m_velocityConfidenceY;
    result.velocityConfidence = std::min(
        m_velocityConfidenceX, m_velocityConfidenceY);
    result.positionVarianceX = m_x.p00;
    result.positionVarianceY = m_y.p00;
    return result;
}

bool GlobalMotionCompensatedObserver::initialized() const {
    return m_initialized;
}

float GlobalMotionCompensatedObserver::velocityConfidence() const {
    return std::min(m_velocityConfidenceX, m_velocityConfidenceY);
}

bool shouldPreservePendingCommandsForAxisChange(
    const aimer::TrackingConfigSnapshot &previous,
    const aimer::TrackingConfigSnapshot &current) {
    if (previous.manifestSha256() != current.manifestSha256() ||
        previous.values().size() != current.values().size()) return false;
    for (const auto &[name, value] : previous.values()) {
        if (name == "control.x_enabled" || name == "control.y_enabled" ||
            name == "control.x_tracking_ratio" || name == "control.y_tracking_ratio") continue;
        const auto found = current.values().find(name);
        if (found == current.values().end() || found->second != value) return false;
    }
    return true;
}

void PendingCommandPredictor::reset() {
    m_commands.clear();
}

void PendingCommandPredictor::recordSuccessfulCommand(
    const std::chrono::steady_clock::time_point dispatchTimestamp,
    const int dx,
    const int dy) {
    if (dx == 0 && dy == 0) return;
    prune(dispatchTimestamp);
    m_commands.push_back({dispatchTimestamp, dx, dy});
    while (m_commands.size() > configCapacity("prediction.command_history_capacity")) {
        m_commands.pop_front();
    }
}

PendingCommandPredictor::PredictionResult PendingCommandPredictor::predict(
    const cv::Point2f &estimatedError,
    const cv::Point2f &localTargetVelocityPxS,
    const float velocityConfidenceX,
    const float velocityConfidenceY,
    const double predictionHorizonMs,
    const std::chrono::steady_clock::time_point frameTimestamp,
    const GameSettings &settings,
    const float gameSensitivity,
    const float sourceWidth,
    const float sourceHeight,
    const AimMappingMode mappingMode) {
    PredictionResult result;
    const float leadMs = std::clamp(
        static_cast<float>(predictionHorizonMs), 0.0f,
        configFloat("prediction.maximum_horizon"));
    const float seconds = leadMs * 0.001f;
    result.trustedVelocityPxS = {
        localTargetVelocityPxS.x * std::clamp(velocityConfidenceX, 0.0f, 1.0f),
        localTargetVelocityPxS.y * std::clamp(velocityConfidenceY, 0.0f, 1.0f)
    };
    cv::Point2f lead = result.trustedVelocityPxS * seconds;
    const float leadMagnitude = std::hypot(lead.x, lead.y);
    if (std::isfinite(leadMagnitude) &&
        leadMagnitude > configFloat("motion.maximum_prediction_distance")) {
        lead *= configFloat("motion.maximum_prediction_distance") / leadMagnitude;
    }
    result.error = estimatedError + lead;

    const auto actuationDelay =
        std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(
                configSeconds("prediction.actuation_delay")));
    while (!m_commands.empty() &&
           m_commands.front().dispatchTimestamp + actuationDelay <= frameTimestamp) {
        m_commands.pop_front();
    }

    const auto predictionTimestamp = frameTimestamp +
        std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double, std::milli>(leadMs));
    for (const MouseCommand &command : m_commands) {
        const auto effectiveTimestamp = command.dispatchTimestamp + actuationDelay;
        if (effectiveTimestamp <= frameTimestamp ||
            effectiveTimestamp > predictionTimestamp) {
            continue;
        }
        const LocalMouseJacobian jacobian = resolveLocalMouseJacobian(
            result.error, settings, gameSensitivity,
            sourceWidth, sourceHeight, mappingMode);
        const cv::Point2f effect{
            jacobian.xPxPerCount * static_cast<float>(command.dx),
            jacobian.yPxPerCount * static_cast<float>(command.dy)
        };
        result.error -= effect;
        result.pendingCommandEffectPx += effect;
    }
    result.leadMs = leadMs;
    prune(frameTimestamp);
    return result;
}

void PendingCommandPredictor::prune(
    const std::chrono::steady_clock::time_point referenceTimestamp) {
    const auto cutoff = referenceTimestamp -
        std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(
                configSeconds("prediction.command_history")));
    while (!m_commands.empty() &&
           m_commands.front().dispatchTimestamp < cutoff) {
        m_commands.pop_front();
    }
}

void ContinuousAimController::reset() {
    m_sequenceId = 0;
    m_positionError = {};
    m_unweightedTargetRate = {};
    m_targetRate = {};
    m_currentRate = {};
    m_residualX = 0.0f;
    m_residualY = 0.0f;
    m_bandwidth = 0.0f;
    m_dampingRatio = 1.0f;
    m_outputScale = 0.0f;
    m_velocityConfidence = 0.0f;
    m_pixelErrorMagnitude = 0.0f;
    m_trackingStrength = 1.0f;
    m_gmcVelocityWeight = 1.0f;
    m_fireGainBlend = 0.0f;
    m_rateLimit = configFloat("control.normal_rate_limit");
    m_accelerationLimit = configFloat("control.normal_acceleration_limit");
    m_reacquireGainEnabled = false;
    m_xEnabled = true;
    m_yEnabled = true;
    m_brakeX = {};
    m_brakeY = {};
}

float ContinuousAimController::resolveBandwidth(const float pixelErrorMagnitude,
                                                 const float trackingStrength,
                                                 const float fireGainBlend) {
    const float error = std::max(0.0f, pixelErrorMagnitude);
    const float centerWeight = centerWeightFor(
        error, configFloat("control.center_error_scale"));
    const float strength = std::clamp(trackingStrength, 0.5f, 1.5f);
    const float normalBandwidth = configFloat("control.normal_bandwidth_base") +
        configFloat("control.normal_bandwidth_center_coefficient") * centerWeight;
    const float fireBandwidth = configFloat("fire.bandwidth_base") +
        configFloat("fire.bandwidth_center_coefficient") * centerWeight;
    const float baseBandwidth = normalBandwidth +
        (fireBandwidth - normalBandwidth) *
            std::clamp(fireGainBlend, 0.0f, 1.0f);
    const float strengthScale = configFloat("control.tracking_strength_scale_base") +
                                configFloat("control.tracking_strength_scale_weight") * strength;
    return std::clamp(
        baseBandwidth * strengthScale,
        configFloat("control.bandwidth_min"),
        configFloat("control.bandwidth_max"));
}

float ContinuousAimController::resolveDamping(const float pixelErrorMagnitude,
                                              const float fireGainBlend) {
    const float error = std::max(0.0f, pixelErrorMagnitude);
    const float centerWeight = centerWeightFor(
        error, configFloat("control.center_error_scale"));
    const float normalDamping = configFloat("control.normal_damping_base") +
                                configFloat("control.normal_damping_center_coefficient") * centerWeight;
    const float fireDamping = configFloat("fire.damping_base") +
                              configFloat("fire.damping_center_coefficient") * centerWeight;
    return normalDamping + (fireDamping - normalDamping) *
        std::clamp(fireGainBlend, 0.0f, 1.0f);
}

float ContinuousAimController::resolveOutputScale(const float pixelErrorMagnitude) {
    return std::isfinite(pixelErrorMagnitude) && pixelErrorMagnitude >= 0.0f
               ? 1.0f
               : 0.0f;
}

cv::Point2f ContinuousAimController::limitMagnitude(
    const cv::Point2f &value,
    const float limit,
    bool *limited) {
    if (limited) *limited = false;
    const float magnitude = std::hypot(value.x, value.y);
    if (!std::isfinite(magnitude)) {
        if (limited) *limited = true;
        return {};
    }
    if (magnitude <= limit || magnitude <= 0.0f) return value;
    if (limited) *limited = true;
    const float scale = limit / magnitude;
    return {value.x * scale, value.y * scale};
}

int ContinuousAimController::integrateAxis(const float rate,
                                           const double dtSeconds,
                                           float &residual) {
    const float exact = rate * static_cast<float>(dtSeconds) + residual;
    const int rounded = static_cast<int>(std::lround(exact));
    residual = exact - static_cast<float>(rounded);
    return rounded;
}

ContinuousAimController::BeginResult ContinuousAimController::begin(
    const uint64_t sequenceId,
    const cv::Point2f &positionErrorCounts,
    const cv::Point2f &trustedExternalRateCountsPerSecond,
    const float pixelErrorMagnitude,
    const float trackingStrength,
    const float velocityConfidence,
    const bool directionChangeX,
    const bool directionChangeY,
    const bool measurementAccepted,
    const Tuning tuning) {
    BeginResult result;
    if (sequenceId == m_sequenceId) return result;
    m_sequenceId = sequenceId;
    const auto ratio = [](const float value) {
        return std::isfinite(value) ? std::clamp(value, 0.5f, 1.5f) : 1.0f;
    };
    m_positionError = {positionErrorCounts.x * ratio(tuning.xTrackingRatio),
                       positionErrorCounts.y * ratio(tuning.yTrackingRatio)};
    m_unweightedTargetRate = {
        trustedExternalRateCountsPerSecond.x * ratio(tuning.xTrackingRatio),
        trustedExternalRateCountsPerSecond.y * ratio(tuning.yTrackingRatio)};
    m_pixelErrorMagnitude = pixelErrorMagnitude;
    m_trackingStrength = trackingStrength;
    m_outputScale = resolveOutputScale(pixelErrorMagnitude);
    m_velocityConfidence = std::clamp(velocityConfidence, 0.0f, 1.0f);
    updateTuning(tuning);
    const cv::Point2f compositeDemand =
        m_targetRate * m_outputScale +
        m_positionError * (m_outputScale * m_bandwidth);
    const auto beginAxis = [&](const bool directionChange,
                               const float currentRate,
                               const float demand,
                               AxisBrakeState &state,
                               AxisDirectionChangeResult &axisResult) {
        axisResult.event = directionChange && measurementAccepted;
        if (!axisResult.event) return;
        state = {};
        axisResult.oldRate = currentRate;
        axisResult.newDemand = demand;
        constexpr float minimumRate = 1.0f;
        if (std::abs(currentRate) > minimumRate &&
            std::abs(demand) > minimumRate &&
            currentRate * demand < 0.0f) {
            state.active = true;
            state.oldDirection = std::copysign(1.0f, currentRate);
            state.newDemand = demand;
            axisResult.brakeTriggered = true;
        } else {
            axisResult.responseMs = 0.0f;
        }
    };
    beginAxis(directionChangeX && m_xEnabled, m_currentRate.x, compositeDemand.x,
              m_brakeX, result.x);
    beginAxis(directionChangeY && m_yEnabled, m_currentRate.y, compositeDemand.y,
              m_brakeY, result.y);
    return result;
}

void ContinuousAimController::updateTuning(const Tuning tuning) {
    m_xEnabled = tuning.xEnabled;
    m_yEnabled = tuning.yEnabled;
    if (!m_xEnabled) {
        m_positionError.x = 0.0f;
        m_unweightedTargetRate.x = 0.0f;
        m_currentRate.x = 0.0f;
        m_residualX = 0.0f;
        m_brakeX = {};
    }
    if (!m_yEnabled) {
        m_positionError.y = 0.0f;
        m_unweightedTargetRate.y = 0.0f;
        m_currentRate.y = 0.0f;
        m_residualY = 0.0f;
        m_brakeY = {};
    }
    m_fireGainBlend = std::isfinite(tuning.fireGainBlend)
        ? std::clamp(tuning.fireGainBlend, 0.0f, 1.0f)
        : 0.0f;
    m_gmcVelocityWeight = std::isfinite(tuning.gmcVelocityWeight)
        ? std::clamp(tuning.gmcVelocityWeight, 0.0f, 1.0f)
        : 0.0f;
    m_reacquireGainEnabled = tuning.reacquireGainEnabled;
    m_targetRate = m_unweightedTargetRate * m_gmcVelocityWeight;
    m_bandwidth = resolveBandwidth(
        m_pixelErrorMagnitude, m_trackingStrength, m_fireGainBlend);
    m_dampingRatio = resolveDamping(
        m_pixelErrorMagnitude, m_fireGainBlend);
    m_rateLimit = m_reacquireGainEnabled
        ? configFloat("control.reacquire_rate_limit")
        : configFloat("control.normal_rate_limit");
    m_accelerationLimit = m_reacquireGainEnabled
        ? configFloat("control.reacquire_acceleration_limit")
        : configFloat("control.normal_acceleration_limit");
}

void ContinuousAimController::cancel() {
    m_positionError = {};
    m_unweightedTargetRate = {};
    m_targetRate = {};
    m_currentRate = {};
    m_residualX = 0.0f;
    m_residualY = 0.0f;
    m_bandwidth = 0.0f;
    m_dampingRatio = 1.0f;
    m_outputScale = 0.0f;
    m_velocityConfidence = 0.0f;
    m_pixelErrorMagnitude = 0.0f;
    m_trackingStrength = 1.0f;
    m_gmcVelocityWeight = 1.0f;
    m_fireGainBlend = 0.0f;
    m_rateLimit = configFloat("control.normal_rate_limit");
    m_accelerationLimit = configFloat("control.normal_acceleration_limit");
    m_reacquireGainEnabled = false;
    m_xEnabled = true;
    m_yEnabled = true;
    m_brakeX = {};
    m_brakeY = {};
}

ContinuousAimController::StepResult ContinuousAimController::step(
    const double dtSeconds) {
    StepResult result;
    const double dt = std::clamp(dtSeconds, 0.0005, 0.05);
    const cv::Point2f effectiveTargetRate = m_targetRate * m_outputScale;
    const cv::Point2f effectivePositionError = m_positionError * m_outputScale;
    const cv::Point2f positionServo{
        m_bandwidth * m_bandwidth * effectivePositionError.x,
        m_bandwidth * m_bandwidth * effectivePositionError.y
    };
    const cv::Point2f velocityServo{
        2.0f * m_dampingRatio * m_bandwidth *
            (effectiveTargetRate.x - m_currentRate.x),
        2.0f * m_dampingRatio * m_bandwidth *
            (effectiveTargetRate.y - m_currentRate.y)
    };
    cv::Point2f acceleration = positionServo + velocityServo;
    bool accelerationLimited = false;
    acceleration = limitMagnitude(
        acceleration, m_accelerationLimit, &accelerationLimited);
    const bool brakeX = m_brakeX.active;
    const bool brakeY = m_brakeY.active;
    if (brakeX && brakeY) {
        cv::Point2f brakeDirection{
            -m_brakeX.oldDirection,
            -m_brakeY.oldDirection,
        };
        const float magnitude = std::hypot(
            brakeDirection.x, brakeDirection.y);
        acceleration = brakeDirection *
            (m_accelerationLimit / std::max(magnitude, 1.0f));
        accelerationLimited = true;
    } else if (brakeX) {
        const float remaining = std::sqrt(std::max(
            0.0f,
            m_accelerationLimit * m_accelerationLimit -
                acceleration.y * acceleration.y));
        acceleration.x = -m_brakeX.oldDirection * remaining;
        accelerationLimited = true;
    } else if (brakeY) {
        const float remaining = std::sqrt(std::max(
            0.0f,
            m_accelerationLimit * m_accelerationLimit -
                acceleration.x * acceleration.x));
        acceleration.y = -m_brakeY.oldDirection * remaining;
        accelerationLimited = true;
    }
    m_currentRate += acceleration * static_cast<float>(dt);
    bool rateLimited = false;
    m_currentRate = limitMagnitude(
        m_currentRate, m_rateLimit, &rateLimited);
    m_positionError +=
        (effectiveTargetRate - m_currentRate) * static_cast<float>(dt);

    const auto finishBrakeAxis = [&](AxisBrakeState &state,
                                     const float currentRate,
                                     float &residual,
                                     bool &brakeTick,
                                     bool &wrongWayTick,
                                     bool &residualCleared,
                                     float &responseMs) {
        if (!state.active) return;
        brakeTick = true;
        state.elapsedMs += static_cast<float>(dt * 1000.0);
        if (currentRate * state.oldDirection > 0.0f) {
            wrongWayTick = true;
            return;
        }
        if (residual * state.newDemand < 0.0f) {
            residual = 0.0f;
            residualCleared = true;
        }
        responseMs = state.elapsedMs;
        state.active = false;
    };
    finishBrakeAxis(
        m_brakeX, m_currentRate.x, m_residualX,
        result.directionBrakeTickX, result.directionWrongWayTickX,
        result.directionResidualClearedX, result.directionResponseMsX);
    finishBrakeAxis(
        m_brakeY, m_currentRate.y, m_residualY,
        result.directionBrakeTickY, result.directionWrongWayTickY,
        result.directionResidualClearedY, result.directionResponseMsY);

    result.dx = m_xEnabled ? integrateAxis(m_currentRate.x, dt, m_residualX) : 0;
    result.dy = m_yEnabled ? integrateAxis(m_currentRate.y, dt, m_residualY) : 0;
    result.currentRateX = m_currentRate.x;
    result.currentRateY = m_currentRate.y;
    result.rateLimited = rateLimited;
    result.accelerationLimited = accelerationLimited;
    result.coasting = false;
    result.positionServoTermX = positionServo.x;
    result.positionServoTermY = positionServo.y;
    result.velocityServoTermX = velocityServo.x;
    result.velocityServoTermY = velocityServo.y;
    return result;
}

float ContinuousAimController::bandwidth() const {
    return m_bandwidth;
}

float ContinuousAimController::dampingRatio() const {
    return m_dampingRatio;
}

float ContinuousAimController::targetScale() const {
    return 1.0f;
}

float ContinuousAimController::velocityConfidence() const {
    return m_velocityConfidence;
}

cv::Point2f ContinuousAimController::desiredRate() const {
    return m_targetRate;
}

float ContinuousAimController::gmcVelocityWeight() const {
    return m_gmcVelocityWeight;
}

bool ContinuousAimController::reacquireGainEnabled() const {
    return m_reacquireGainEnabled;
}

bool ContinuousAimController::fireGainEnabled() const {
    return m_fireGainBlend > 0.0f;
}

float ContinuousAimController::rateLimit() const {
    return m_rateLimit;
}

float ContinuousAimController::accelerationLimit() const {
    return m_accelerationLimit;
}

void FireGainScheduler::reset() {
    m_previousFireDown = false;
    m_burstActive = false;
    m_fading = false;
    m_blend = 0.0f;
    m_burstStart = {};
    m_releaseTime = {};
    m_fadeStart = {};
}

FireGainScheduler::Output FireGainScheduler::update(
    const std::chrono::steady_clock::time_point now,
    const bool fireDown,
    const bool eligible) {
    const bool pressed = fireDown && !m_previousFireDown;
    const bool released = !fireDown && m_previousFireDown;

    if (!eligible) {
        m_previousFireDown = fireDown;
        m_burstActive = false;
        m_fading = false;
        m_blend = 0.0f;
        return {};
    }

    if (pressed) {
        m_burstActive = true;
        m_fading = false;
        m_blend = 1.0f;
        m_burstStart = now;
        m_releaseTime = {};
        m_fadeStart = {};
    }
    if (released && m_burstActive) {
        m_releaseTime = now;
    }

    if (m_burstActive) {
        const auto burstLimit = m_burstStart +
            std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                std::chrono::duration<double>(
                    configSeconds("fire.burst_cap")));
        auto activeLimit = burstLimit;
        if (!fireDown && m_releaseTime != std::chrono::steady_clock::time_point{}) {
            const auto releaseLimit = m_releaseTime +
                std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                    std::chrono::duration<double>(
                        configSeconds("fire.release_hold")));
            activeLimit = std::min(activeLimit, releaseLimit);
        }
        if (now >= activeLimit) {
            m_burstActive = false;
            m_fading = true;
            m_fadeStart = activeLimit;
        } else {
            m_blend = 1.0f;
        }
    }

    if (m_fading) {
        const double fadeSeconds = std::chrono::duration<double>(
            now - m_fadeStart).count();
        const double fadeDuration = configSeconds("fire.fade_out");
        m_blend = fadeDuration > 0.0
            ? std::clamp(
                  1.0f - static_cast<float>(fadeSeconds / fadeDuration),
                  0.0f, 1.0f)
            : 0.0f;
        if (m_blend <= 0.0f) {
            m_blend = 0.0f;
            m_fading = false;
        }
    }

    m_previousFireDown = fireDown;
    return {m_blend, m_blend > 0.0f};
}

TargetTracker::TargetTracker(const float frameCenterX,
                             const float frameCenterY,
                             const float frameWidth,
                             const float frameHeight)
    : m_frameCenterX(frameCenterX),
      m_frameCenterY(frameCenterY),
      m_frameWidth(std::max(1.0f, frameWidth)),
      m_frameHeight(std::max(1.0f, frameHeight)) {
    initializeKalman();
}

float TargetTracker::initialAcquisitionRadiusPx() const {
    return scaledDistance(
        configDistance("association.initial_lock_distance", 2.0f),
        m_frameWidth, m_frameHeight);
}

void TargetTracker::initializeKalman() {
    m_kalman.init(8, 4, 0, CV_32F);
    m_kalman.measurementMatrix = cv::Mat::zeros(4, 8, CV_32F);
    for (int index = 0; index < 4; ++index) {
        m_kalman.measurementMatrix.at<float>(index, index) = 1.0f;
    }
    m_kalman.measurementNoiseCov = cv::Mat::zeros(4, 4, CV_32F);
    m_kalman.measurementNoiseCov.at<float>(0, 0) = 9.0f;
    m_kalman.measurementNoiseCov.at<float>(1, 1) = 9.0f;
    m_kalman.measurementNoiseCov.at<float>(2, 2) = 25.0f;
    m_kalman.measurementNoiseCov.at<float>(3, 3) = 25.0f;
    resetTrackState();
}

void TargetTracker::resetTrackState() {
    m_hasTrack = false;
    m_classId = -1;
    m_trackId = 0;
    m_age = 0;
    m_trackAgeSeconds = 0.0;
    m_observedFrames = 0;
    m_missedFrames = 0;
    m_missedSeconds = 0.0;
    m_lockState = LockState::Searching;
    m_lastAssociationScore = 0.75f;
    m_lastBox = {};
    m_lastAimPoint = {};
    m_hasLastAimPoint = false;
    m_aimRegionState = AimRegionState::Searching;
    m_aimAtHead = false;
    m_activeAimRegionClassId = -1;
    m_bodyMissingHeadHighFrames = 0;
    m_bodyRecoveryHighFrames = 0;
    m_pendingAimRegionBox = {};
    m_hasPendingAimRegionBox = false;
    m_tracklets.clear();
    m_selectedTrackletId = 0;
    m_selectionState = TargetSelectionState::Searching;
    m_successorAnchor = {};
    m_hasSuccessorAnchor = false;
    m_successorAnchorAgeSeconds = 0.0;
    m_handoffCooldownSeconds = 0.0;
    m_trackerTimeSeconds = 0.0;
    m_lastObservedKalmanState.release();
    m_lastObservedKalmanCovariance.release();
    m_lastObservedKalmanBox = {};
    m_hasLastObservedKalmanState = false;
    m_pendingObservationIntervals.clear();
    m_lastLowMatchRejectReason = TrackingRejectReason::None;
    m_kalman.statePost = cv::Mat::zeros(8, 1, CV_32F);
    m_kalman.statePre = cv::Mat::zeros(8, 1, CV_32F);
    m_kalman.errorCovPost = cv::Mat::zeros(8, 8, CV_32F);
    m_kalman.errorCovPost.at<float>(0, 0) = 9.0f;
    m_kalman.errorCovPost.at<float>(1, 1) = 9.0f;
    m_kalman.errorCovPost.at<float>(2, 2) = 25.0f;
    m_kalman.errorCovPost.at<float>(3, 3) = 25.0f;
    m_kalman.errorCovPost.at<float>(4, 4) = 2500.0f;
    m_kalman.errorCovPost.at<float>(5, 5) = 2500.0f;
    m_kalman.errorCovPost.at<float>(6, 6) = 900.0f;
    m_kalman.errorCovPost.at<float>(7, 7) = 900.0f;
}

void TargetTracker::reset() {
    resetTrackState();
}

void TargetTracker::initializeKalmanFromBox(const cv::Rect2f &box) {
    const cv::Rect2f validBox = clampBox(box);
    m_kalman.statePost = cv::Mat::zeros(8, 1, CV_32F);
    m_kalman.statePost.at<float>(0, 0) =
        validBox.x + validBox.width * 0.5f;
    m_kalman.statePost.at<float>(1, 0) =
        validBox.y + validBox.height * 0.5f;
    m_kalman.statePost.at<float>(2, 0) = validBox.width;
    m_kalman.statePost.at<float>(3, 0) = validBox.height;
    m_kalman.statePre = m_kalman.statePost.clone();
    m_kalman.errorCovPost = cv::Mat::zeros(8, 8, CV_32F);
    m_kalman.errorCovPost.at<float>(0, 0) = 9.0f;
    m_kalman.errorCovPost.at<float>(1, 1) = 9.0f;
    m_kalman.errorCovPost.at<float>(2, 2) = 25.0f;
    m_kalman.errorCovPost.at<float>(3, 3) = 25.0f;
    m_kalman.errorCovPost.at<float>(4, 4) = 2500.0f;
    m_kalman.errorCovPost.at<float>(5, 5) = 2500.0f;
    m_kalman.errorCovPost.at<float>(6, 6) = 900.0f;
    m_kalman.errorCovPost.at<float>(7, 7) = 900.0f;
    m_kalman.errorCovPre = m_kalman.errorCovPost.clone();
}

void TargetTracker::switchSelectedAimRegion(
    const RoleObservation &observation,
    const AimRegionState nextState) {
    if (!m_hasTrack || m_selectedTrackletId == 0 ||
        observation.confidenceTier != DetectionConfidenceTier::High) {
        return;
    }
    const cv::Rect2f box = clampBox(observation.box);
    if (box.width <= 0.0f || box.height <= 0.0f) return;
    const bool aimAtHead = nextState == AimRegionState::HeadFallback;
    const cv::Point2f aimPoint = aimPointForBox(box, aimAtHead);

    initializeKalmanFromBox(box);
    const auto selectedTracklet = std::find_if(
        m_tracklets.begin(), m_tracklets.end(),
        [&](const CandidateTracklet &tracklet) {
            return tracklet.id == m_selectedTrackletId;
        });
    if (selectedTracklet != m_tracklets.end()) {
        selectedTracklet->box = box;
        selectedTracklet->previousBox = box;
        selectedTracklet->aimPoint = aimPoint;
        selectedTracklet->previousAimPoint = aimPoint;
        selectedTracklet->velocity = {};
        selectedTracklet->trustedObservations.clear();
        selectedTracklet->ocmHorizonMs = 0.0f;
        selectedTracklet->ocmActualDtMs = 0.0f;
        selectedTracklet->ocmPredictionDtMs = 0.0f;
        selectedTracklet->velocityTrusted = false;
        selectedTracklet->missedFrames = 0;
        selectedTracklet->missedSeconds = 0.0;
        selectedTracklet->associationVisible = false;
        selectedTracklet->visible = false;
        selectedTracklet->measurementQuality = MeasurementQuality::Predicted;
        selectedTracklet->lowMatchRejectReason = TrackingRejectReason::None;
        selectedTracklet->lowContinuationSinceHigh = false;
    }

    m_aimRegionState = nextState;
    m_aimAtHead = aimAtHead;
    m_activeAimRegionClassId = observation.classId;
    m_lastBox = box;
    m_lastAimPoint = aimPoint;
    m_hasLastAimPoint = true;
    m_missedFrames = 0;
    m_missedSeconds = 0.0;
    m_pendingObservationIntervals.clear();
    m_hasSuccessorAnchor = false;
    m_successorAnchor = {};
    m_successorAnchorAgeSeconds = 0.0;
    saveObservedKalmanState(box);
    ++m_aimRegionSwitchCount;
    ++m_aimAnchorRevision;
}

void TargetTracker::setTransition(const double dtSeconds) {
    const float dt = static_cast<float>(validFrameDt(dtSeconds));
    m_kalman.transitionMatrix = cv::Mat::eye(8, 8, CV_32F);
    for (int index = 0; index < 4; ++index) {
        m_kalman.transitionMatrix.at<float>(index, index + 4) = dt;
    }

    m_kalman.processNoiseCov = cv::Mat::zeros(8, 8, CV_32F);
    const float dt2 = dt * dt;
    const float dt3 = dt2 * dt;
    const float dt4 = dt2 * dt2;
    for (int index = 0; index < 4; ++index) {
        const float spectralDensity = index < 2
                                          ? configFloat("association.center_spectral_density")
                                          : configFloat("association.size_spectral_density");
        m_kalman.processNoiseCov.at<float>(index, index) = spectralDensity * dt4 * 0.25f + 1e-4f;
        m_kalman.processNoiseCov.at<float>(index, index + 4) = spectralDensity * dt3 * 0.5f;
        m_kalman.processNoiseCov.at<float>(index + 4, index) = spectralDensity * dt3 * 0.5f;
        m_kalman.processNoiseCov.at<float>(index + 4, index + 4) = spectralDensity * dt2 + 1e-3f;
    }
}

cv::Rect2f TargetTracker::stateToBox(const cv::Mat &state) const {
    const float centerX = clampFinite(state.at<float>(0, 0), 0.0f, m_frameWidth, m_frameCenterX);
    const float centerY = clampFinite(state.at<float>(1, 0), 0.0f, m_frameHeight, m_frameCenterY);
    const float width = clampFinite(state.at<float>(2, 0), 1.0f, m_frameWidth, 1.0f);
    const float height = clampFinite(state.at<float>(3, 0), 1.0f, m_frameHeight, 1.0f);

    cv::Rect2f box{centerX - width * 0.5f, centerY - height * 0.5f, width, height};
    box.x = std::clamp(box.x, 0.0f, std::max(0.0f, m_frameWidth - 1.0f));
    box.y = std::clamp(box.y, 0.0f, std::max(0.0f, m_frameHeight - 1.0f));
    box.width = std::clamp(box.width, 1.0f, std::max(1.0f, m_frameWidth - box.x));
    box.height = std::clamp(box.height, 1.0f, std::max(1.0f, m_frameHeight - box.y));
    return box;
}

cv::Rect2f TargetTracker::predict(const double dtSeconds) {
    setTransition(dtSeconds);
    return stateToBox(m_kalman.predict());
}

void TargetTracker::correct(const cv::Rect2f &box) {
    cv::Mat measurement(4, 1, CV_32F);
    measurement.at<float>(0, 0) = box.x + box.width * 0.5f;
    measurement.at<float>(1, 0) = box.y + box.height * 0.5f;
    measurement.at<float>(2, 0) = box.width;
    measurement.at<float>(3, 0) = box.height;
    m_kalman.correct(measurement);
}

void TargetTracker::saveObservedKalmanState(const cv::Rect2f &box) {
    m_lastObservedKalmanState = m_kalman.statePost.clone();
    m_lastObservedKalmanCovariance = m_kalman.errorCovPost.clone();
    m_lastObservedKalmanBox = box;
    m_hasLastObservedKalmanState =
        !m_lastObservedKalmanState.empty() && !m_lastObservedKalmanCovariance.empty();
}

bool TargetTracker::applyObservedReUpdate(const cv::Rect2f &box,
                                          const double currentDtSeconds,
                                          int &steps,
                                          float &gapMs,
                                          OruRejectReason &rejectReason) {
    steps = 0;
    gapMs = 0.0f;
    rejectReason = OruRejectReason::None;
    if (!m_hasLastObservedKalmanState || m_pendingObservationIntervals.empty()) {
        rejectReason = OruRejectReason::StateUnavailable;
        return false;
    }

    std::vector<double> cumulativeTimes;
    cumulativeTimes.reserve(m_pendingObservationIntervals.size() + 1);
    double totalGap = 0.0;
    for (const double interval : m_pendingObservationIntervals) {
        totalGap += validFrameDt(interval);
        cumulativeTimes.push_back(totalGap);
    }
    totalGap += validFrameDt(currentDtSeconds);
    cumulativeTimes.push_back(totalGap);
    if (!std::isfinite(totalGap) || totalGap <= 0.0) {
        rejectReason = OruRejectReason::InvalidTimeSequence;
        return false;
    }
    if (totalGap > configSeconds("motion.oru_max_gap")) {
        rejectReason = OruRejectReason::GapTooLarge;
        return false;
    }

    std::vector<double> replayTimes;
    const std::size_t maxReplaySteps = configCapacity("motion.oru_max_steps");
    if (maxReplaySteps == 0) {
        rejectReason = OruRejectReason::ReplayFailed;
        return false;
    }
    if (cumulativeTimes.size() <= maxReplaySteps) {
        replayTimes = cumulativeTimes;
    } else {
        replayTimes.reserve(maxReplaySteps);
        size_t previousIndex = std::numeric_limits<size_t>::max();
        for (size_t slot = 1; slot <= maxReplaySteps; ++slot) {
            size_t index =
                (slot * cumulativeTimes.size() + maxReplaySteps - 1) /
                    maxReplaySteps - 1;
            index = std::min(index, cumulativeTimes.size() - 1);
            if (index == previousIndex) continue;
            replayTimes.push_back(cumulativeTimes[index]);
            previousIndex = index;
        }
        if (replayTimes.empty() || replayTimes.back() != cumulativeTimes.back()) {
            replayTimes.push_back(cumulativeTimes.back());
        }
        if (replayTimes.size() > maxReplaySteps) {
            replayTimes.erase(replayTimes.begin());
        }
    }

    m_kalman.statePost = m_lastObservedKalmanState.clone();
    m_kalman.statePre = m_lastObservedKalmanState.clone();
    m_kalman.errorCovPost = m_lastObservedKalmanCovariance.clone();
    m_kalman.errorCovPre = m_lastObservedKalmanCovariance.clone();

    double previousTime = 0.0;
    for (const double replayTime : replayTimes) {
        const double replayDt = replayTime - previousTime;
        if (!std::isfinite(replayDt) || replayDt <= 0.0) {
            rejectReason = OruRejectReason::InvalidTimeSequence;
            return false;
        }
        setTransition(replayDt);
        (void)m_kalman.predict();
        const float alpha = static_cast<float>(replayTime / totalGap);
        correct(interpolateBox(m_lastObservedKalmanBox, box, alpha));
        previousTime = replayTime;
    }

    steps = static_cast<int>(replayTimes.size());
    gapMs = static_cast<float>(totalGap * 1000.0);
    if (steps <= 0) {
        rejectReason = OruRejectReason::ReplayFailed;
        return false;
    }
    return true;
}

void TargetTracker::updateObservedCentricMotion(CandidateTracklet &tracklet,
                                                const cv::Point2f &aimPoint,
                                                const bool resetHistory) {
    if (resetHistory) {
        tracklet.trustedObservations.clear();
        tracklet.velocity = {};
        tracklet.velocityTrusted = false;
        tracklet.ocmHorizonMs = 0.0f;
        tracklet.ocmActualDtMs = 0.0f;
    }

    tracklet.trustedObservations.push_back(
        {m_trackerTimeSeconds, aimPoint});
    while (!tracklet.trustedObservations.empty() &&
           m_trackerTimeSeconds - tracklet.trustedObservations.front().timestampSeconds >
               configSeconds("motion.ocm_history")) {
        tracklet.trustedObservations.pop_front();
    }
    while (tracklet.trustedObservations.size() >
           configCapacity("motion.ocm_history_capacity")) {
        tracklet.trustedObservations.pop_front();
    }

    tracklet.lastHighObservationSeconds = m_trackerTimeSeconds;
    if (tracklet.trustedObservations.size() < 2) return;

    const auto &current = tracklet.trustedObservations.back();
    const CandidateTracklet::TrustedObservation *reference = nullptr;
    double bestDifference = std::numeric_limits<double>::infinity();
    for (auto it = tracklet.trustedObservations.begin();
         std::next(it) != tracklet.trustedObservations.end(); ++it) {
        const double horizon = current.timestampSeconds - it->timestampSeconds;
        if (!std::isfinite(horizon) || horizon <= 0.0) continue;
        const double difference = std::abs(
            horizon - configSeconds("motion.ocm_target_horizon"));
        if (difference < bestDifference) {
            bestDifference = difference;
            reference = &(*it);
        }
    }
    if (reference == nullptr) return;

    const double horizon = current.timestampSeconds - reference->timestampSeconds;
    tracklet.velocity = limitedVelocity({
        static_cast<float>((current.aimPoint.x - reference->aimPoint.x) / horizon),
        static_cast<float>((current.aimPoint.y - reference->aimPoint.y) / horizon),
    });
    tracklet.ocmHorizonMs = static_cast<float>(
        configSeconds("motion.ocm_target_horizon") * 1000.0);
    tracklet.ocmActualDtMs = static_cast<float>(horizon * 1000.0);
    tracklet.velocityTrusted = true;
}

float TargetTracker::computeIoU(const cv::Rect2f &left,
                                const cv::Rect2f &right) {
    const float intersection = (left & right).area();
    const float unionArea = left.area() + right.area() - intersection;
    return unionArea > 0.0f ? intersection / unionArea : 0.0f;
}

cv::Rect2f TargetTracker::clampBox(const cv::Rect2f &box) {
    if (!std::isfinite(box.x) || !std::isfinite(box.y) ||
        !std::isfinite(box.width) || !std::isfinite(box.height)) {
        return {};
    }
    return {std::max(0.0f, box.x),
            std::max(0.0f, box.y),
            std::max(1.0f, box.width),
            std::max(1.0f, box.height)};
}

float TargetTracker::edgePenaltyFor(const Candidate &candidate) const {
    const float centerX = candidate.box.x + candidate.box.width * 0.5f;
    const float centerY = candidate.box.y + candidate.box.height * 0.5f;
    const float edgeDistance = std::min({centerX, centerY,
                                         std::max(0.0f, m_frameWidth - centerX),
                                         std::max(0.0f, m_frameHeight - centerY)});
    const float limit = scaledDistance(
        configDistance("association.edge_band", 2.0f),
        m_frameWidth, m_frameHeight);
    if (!(limit > 0.0f) || edgeDistance >= limit) return 0.0f;
    return std::clamp(
        (limit - std::max(0.0f, edgeDistance)) / limit,
        0.0f, 1.0f);
}

bool TargetTracker::isCrowded(const std::vector<Candidate> &candidates,
                              const Candidate *sticky,
                              const cv::Point2f &lastAimPoint) const {
    if (!sticky || candidates.size() < 2) return false;
    const float crowdDistance = std::max(
        scaledDistance(
            configDistance("association.crowd_minimum_distance", 2.0f),
            m_frameWidth, m_frameHeight),
        std::hypot(sticky->box.width, sticky->box.height) *
            configFloat("selection.crowd_distance_box_scale"));

    for (const auto &candidate : candidates) {
        if (!candidate.selectionVisible || &candidate == sticky) continue;
        const float distance = std::hypot(candidate.aimPoint.x - lastAimPoint.x,
                                          candidate.aimPoint.y - lastAimPoint.y);
        if (distance <= crowdDistance ||
            computeIoU(candidate.box, sticky->box) >=
                configFloat("selection.crowd_iou_limit")) {
            return true;
        }
    }
    return false;
}

void TargetTracker::updateTracklets(std::vector<Candidate> &candidates,
                                    const double dtSeconds) {
    const double dt = validFrameDt(dtSeconds);
    m_lastLowMatchRejectReason = TrackingRejectReason::None;
    const auto noteLowReject = [&](const TrackingRejectReason reason) {
        if (reason != TrackingRejectReason::None &&
            m_lastLowMatchRejectReason == TrackingRejectReason::None) {
            m_lastLowMatchRejectReason = reason;
        }
    };
    for (auto &tracklet : m_tracklets) {
        tracklet.previousBox = tracklet.box;
        tracklet.previousAimPoint = tracklet.aimPoint;
        tracklet.associationVisible = false;
        tracklet.visible = false;
        tracklet.measurementQuality = MeasurementQuality::Predicted;
        tracklet.lowMatchRejectReason = TrackingRejectReason::None;
    }

    const size_t trackletCount = m_tracklets.size();
    const size_t candidateCount = candidates.size();
    std::vector<bool> matchedTracklets(trackletCount, false);
    std::vector<bool> matchedCandidates(candidateCount, false);

    std::vector<cv::Point2f> predictedAims(trackletCount);
    std::vector<cv::Rect2f> predictedBoxes(trackletCount);
    std::vector<cv::Point2f> trustedVelocities(trackletCount);
    std::vector<float> associationGates(trackletCount, 1.0f);
    for (size_t trackletIndex = 0; trackletIndex < trackletCount; ++trackletIndex) {
        auto &tracklet = m_tracklets[trackletIndex];
        const double actualPredictionDt = std::max(
            0.0, m_trackerTimeSeconds - tracklet.lastHighObservationSeconds);
        const bool limitedMissingPrediction =
            tracklet.missedSeconds > 0.0 || tracklet.lowContinuationSinceHigh;
        const double predictionDt = limitedMissingPrediction
            ? std::min(
                  actualPredictionDt,
                  configSeconds("motion.ocm_missing_extrapolation"))
            : actualPredictionDt;
        tracklet.ocmPredictionDtMs = static_cast<float>(predictionDt * 1000.0);
        trustedVelocities[trackletIndex] = tracklet.velocityTrusted
            ? tracklet.velocity
            : cv::Point2f{};
        predictedAims[trackletIndex] = {
            tracklet.aimPoint.x +
                trustedVelocities[trackletIndex].x * static_cast<float>(predictionDt),
            tracklet.aimPoint.y +
                trustedVelocities[trackletIndex].y * static_cast<float>(predictionDt),
        };
        predictedBoxes[trackletIndex] = tracklet.box;
        predictedBoxes[trackletIndex].x +=
            predictedAims[trackletIndex].x - tracklet.aimPoint.x;
        predictedBoxes[trackletIndex].y +=
            predictedAims[trackletIndex].y - tracklet.aimPoint.y;
        associationGates[trackletIndex] = associationDistanceLimit(
            predictedBoxes[trackletIndex], m_frameWidth, m_frameHeight);
    }

    const auto associationCost = [&](const size_t trackletIndex,
                                     const size_t candidateIndex) {
        const auto &tracklet = m_tracklets[trackletIndex];
        const auto &candidate = candidates[candidateIndex];
        const float distance = std::hypot(
            candidate.aimPoint.x - predictedAims[trackletIndex].x,
            candidate.aimPoint.y - predictedAims[trackletIndex].y);
        const float iou = computeIoU(
            predictedBoxes[trackletIndex], candidate.box);
        if (distance > associationGates[trackletIndex] &&
            iou < configFloat("association.iou_limit")) {
            return configFloat("association.invalid_cost");
        }
        const cv::Point2f candidateMotion{
            candidate.aimPoint.x - tracklet.aimPoint.x,
            candidate.aimPoint.y - tracklet.aimPoint.y,
        };
        return configFloat("association.cost_distance_weight") *
                   normalizedDistance(distance, associationGates[trackletIndex]) +
               configFloat("association.cost_iou_weight") * (1.0f - iou) +
               configFloat("association.cost_size_weight") *
                   sizePenalty(predictedBoxes[trackletIndex], candidate.box) +
               configFloat("association.cost_direction_weight") * directionPenalty(
                   trustedVelocities[trackletIndex], candidateMotion);
    };

    std::vector<size_t> highCandidateIndices;
    std::vector<size_t> lowCandidateIndices;
    for (size_t candidateIndex = 0; candidateIndex < candidateCount; ++candidateIndex) {
        if (candidates[candidateIndex].measurementQuality == MeasurementQuality::High) {
            highCandidateIndices.push_back(candidateIndex);
        } else if (candidates[candidateIndex].measurementQuality == MeasurementQuality::Low) {
            lowCandidateIndices.push_back(candidateIndex);
        }
    }

    if (trackletCount > 0 && !highCandidateIndices.empty()) {
        const size_t assignmentSize = std::max(trackletCount, highCandidateIndices.size());
        std::vector<std::vector<float>> costs(
            assignmentSize, std::vector<float>(assignmentSize, 0.0f));
        for (size_t trackletIndex = 0; trackletIndex < trackletCount; ++trackletIndex) {
            for (size_t localCandidate = 0;
                 localCandidate < highCandidateIndices.size(); ++localCandidate) {
                const size_t candidateIndex = highCandidateIndices[localCandidate];
                costs[trackletIndex][localCandidate] = associationCost(
                    trackletIndex, candidateIndex);
                if (costs[trackletIndex][localCandidate] >=
                        configFloat("association.invalid_cost") &&
                    candidates[candidateIndex].rejectionReason ==
                        TrackingRejectReason::None) {
                    candidates[candidateIndex].rejectionReason =
                        TrackingRejectReason::OutsideSpatialGate;
                }
            }
            for (size_t column = highCandidateIndices.size();
                 column < assignmentSize; ++column) {
                costs[trackletIndex][column] =
                    configFloat("association.unmatched_cost");
            }
        }

        const auto assignment = solveLinearAssignment(costs);
        for (size_t trackletIndex = 0; trackletIndex < trackletCount; ++trackletIndex) {
            const int assigned = assignment[trackletIndex];
            if (assigned < 0 ||
                static_cast<size_t>(assigned) >= highCandidateIndices.size() ||
                    costs[trackletIndex][static_cast<size_t>(assigned)] >=
                    configFloat("association.unmatched_cost")) {
                continue;
            }

            const size_t candidateIndex =
                highCandidateIndices[static_cast<size_t>(assigned)];
            auto &tracklet = m_tracklets[trackletIndex];
            auto &candidate = candidates[candidateIndex];
            const bool resetOcmHistory =
                tracklet.missedSeconds > 0.0 || tracklet.lowContinuationSinceHigh;
            tracklet.box = candidate.box;
            tracklet.aimPoint = candidate.aimPoint;
            updateObservedCentricMotion(
                tracklet, candidate.aimPoint, resetOcmHistory);
            tracklet.confidence = candidate.confidence;
            tracklet.lastMatchCost =
                costs[trackletIndex][static_cast<size_t>(assigned)];
            tracklet.missedSeconds = 0.0;
            tracklet.missedFrames = 0;
            tracklet.associationVisible = true;
            tracklet.visible = true;
            tracklet.measurementQuality = MeasurementQuality::High;
            tracklet.lowContinuationSinceHigh = false;
            ++tracklet.observations;
            candidate.trackletId = tracklet.id;
            candidate.trackletObservations = tracklet.observations;
            candidate.matchCost = tracklet.lastMatchCost;
            candidate.associationStage = AssociationStage::HighConfidence;
            candidate.lowMatchRejectReason = TrackingRejectReason::None;
            candidate.rejectionReason = TrackingRejectReason::None;
            matchedTracklets[trackletIndex] = true;
            matchedCandidates[candidateIndex] = true;
        }
    }

    std::vector<size_t> lowEligibleTracklets;
    for (size_t trackletIndex = 0; trackletIndex < trackletCount; ++trackletIndex) {
        if (matchedTracklets[trackletIndex]) continue;
        auto &tracklet = m_tracklets[trackletIndex];
        if (tracklet.observations < 2) {
            tracklet.lowMatchRejectReason = TrackingRejectReason::TrackUnconfirmed;
            noteLowReject(tracklet.lowMatchRejectReason);
            continue;
        }
        if (m_selectionState == TargetSelectionState::IdentityAmbiguous) {
            tracklet.lowMatchRejectReason = TrackingRejectReason::IdentityAmbiguous;
            noteLowReject(tracklet.lowMatchRejectReason);
            continue;
        }
        const double highAge = std::max(
            0.0, m_trackerTimeSeconds - tracklet.lastHighObservationSeconds);
        const double maximumAge = tracklet.id == m_selectedTrackletId
            ? configSeconds("tracking.maximum_retained_missed")
            : configSeconds("tracklet.retain");
        if (highAge > maximumAge) {
            tracklet.lowMatchRejectReason = TrackingRejectReason::LastHighTooOld;
            noteLowReject(tracklet.lowMatchRejectReason);
            continue;
        }
        lowEligibleTracklets.push_back(trackletIndex);
    }

    const auto lowGateRejectReason = [&](const size_t trackletIndex,
                                         const size_t candidateIndex) {
        const auto &candidate = candidates[candidateIndex];
        const float distance = std::hypot(
            candidate.aimPoint.x - predictedAims[trackletIndex].x,
            candidate.aimPoint.y - predictedAims[trackletIndex].y);
        const float iou = computeIoU(
            predictedBoxes[trackletIndex], candidate.box);
        if (distance > associationGates[trackletIndex] &&
            iou < configFloat("association.iou_limit")) {
            return TrackingRejectReason::OutsideSpatialGate;
        }
        if (sizePenalty(predictedBoxes[trackletIndex], candidate.box) >= 1.0f) {
            return TrackingRejectReason::OutsideSizeGate;
        }
        return TrackingRejectReason::None;
    };

    if (!lowEligibleTracklets.empty() && !lowCandidateIndices.empty()) {
        const size_t assignmentSize = std::max(
            lowEligibleTracklets.size(), lowCandidateIndices.size());
        std::vector<std::vector<float>> costs(
            assignmentSize, std::vector<float>(assignmentSize, 0.0f));
        for (size_t localTracklet = 0;
             localTracklet < lowEligibleTracklets.size(); ++localTracklet) {
            for (size_t localCandidate = 0;
                 localCandidate < lowCandidateIndices.size(); ++localCandidate) {
                const size_t trackletIndex = lowEligibleTracklets[localTracklet];
                const size_t candidateIndex = lowCandidateIndices[localCandidate];
                const TrackingRejectReason gateReason = lowGateRejectReason(
                    trackletIndex, candidateIndex);
                if (gateReason != TrackingRejectReason::None) {
                    costs[localTracklet][localCandidate] =
                        configFloat("association.invalid_cost");
                    auto &tracklet = m_tracklets[trackletIndex];
                    if (tracklet.lowMatchRejectReason == TrackingRejectReason::None) {
                        tracklet.lowMatchRejectReason = gateReason;
                    }
                    candidates[candidateIndex].lowMatchRejectReason = gateReason;
                    candidates[candidateIndex].rejectionReason = gateReason;
                    noteLowReject(gateReason);
                } else {
                    costs[localTracklet][localCandidate] = associationCost(
                        trackletIndex, candidateIndex);
                }
            }
            for (size_t column = lowCandidateIndices.size();
                 column < assignmentSize; ++column) {
                costs[localTracklet][column] =
                    configFloat("association.unmatched_cost");
            }
        }

        const auto assignment = solveLinearAssignment(costs);
        for (size_t localTracklet = 0;
             localTracklet < lowEligibleTracklets.size(); ++localTracklet) {
            const int assigned = assignment[localTracklet];
            if (assigned < 0 ||
                static_cast<size_t>(assigned) >= lowCandidateIndices.size()) {
                continue;
            }
            const float assignedCost =
                costs[localTracklet][static_cast<size_t>(assigned)];
            const size_t trackletIndex = lowEligibleTracklets[localTracklet];
            const size_t candidateIndex =
                lowCandidateIndices[static_cast<size_t>(assigned)];
            auto &tracklet = m_tracklets[trackletIndex];
            auto &candidate = candidates[candidateIndex];
            if (assignedCost >= configFloat("association.invalid_cost")) {
                const TrackingRejectReason reason =
                    candidate.lowMatchRejectReason == TrackingRejectReason::None
                        ? TrackingRejectReason::OutsideSpatialGate
                        : candidate.lowMatchRejectReason;
                tracklet.lowMatchRejectReason = reason;
                candidate.lowMatchRejectReason = reason;
                candidate.rejectionReason = reason;
                noteLowReject(reason);
                continue;
            }
            if (assignedCost > configFloat("association.low_max_cost")) {
                tracklet.lowMatchRejectReason = TrackingRejectReason::CostTooHigh;
                candidate.lowMatchRejectReason = TrackingRejectReason::CostTooHigh;
                candidate.rejectionReason = TrackingRejectReason::CostTooHigh;
                noteLowReject(TrackingRejectReason::CostTooHigh);
                continue;
            }

            float rowSecond = std::numeric_limits<float>::infinity();
            for (size_t localCandidate = 0;
                 localCandidate < lowCandidateIndices.size(); ++localCandidate) {
                if (localCandidate == static_cast<size_t>(assigned)) continue;
                const float alternative = costs[localTracklet][localCandidate];
                if (alternative <= configFloat("association.low_max_cost")) {
                    rowSecond = std::min(rowSecond, alternative);
                }
            }
            float columnSecond = std::numeric_limits<float>::infinity();
            for (size_t alternativeTracklet = 0;
                 alternativeTracklet < lowEligibleTracklets.size(); ++alternativeTracklet) {
                if (alternativeTracklet == localTracklet) continue;
                const float alternative =
                    costs[alternativeTracklet][static_cast<size_t>(assigned)];
                if (alternative <= configFloat("association.low_max_cost")) {
                    columnSecond = std::min(columnSecond, alternative);
                }
            }
            const float rowMargin = std::isfinite(rowSecond)
                ? rowSecond - assignedCost
                : 1.0f;
            const float columnMargin = std::isfinite(columnSecond)
                ? columnSecond - assignedCost
                : 1.0f;
            const float margin = std::min(rowMargin, columnMargin);
            if (margin < configFloat("association.identity_margin")) {
                tracklet.lowMatchRejectReason = TrackingRejectReason::MarginTooSmall;
                candidate.lowMatchRejectReason = TrackingRejectReason::MarginTooSmall;
                candidate.rejectionReason = TrackingRejectReason::MarginTooSmall;
                noteLowReject(TrackingRejectReason::MarginTooSmall);
                continue;
            }

            if (matchedTracklets[trackletIndex] || matchedCandidates[candidateIndex]) {
                tracklet.lowMatchRejectReason = TrackingRejectReason::CandidateAlreadyUsed;
                candidate.lowMatchRejectReason = TrackingRejectReason::CandidateAlreadyUsed;
                candidate.rejectionReason = TrackingRejectReason::CandidateAlreadyUsed;
                noteLowReject(TrackingRejectReason::CandidateAlreadyUsed);
                continue;
            }
            tracklet.box = candidate.box;
            tracklet.aimPoint = candidate.aimPoint;
            tracklet.confidence = candidate.confidence;
            tracklet.lastMatchCost = assignedCost;
            tracklet.missedSeconds = 0.0;
            tracklet.missedFrames = 0;
            tracklet.associationVisible = true;
            tracklet.visible = false;
            tracklet.measurementQuality = MeasurementQuality::Low;
            tracklet.lowMatchRejectReason = TrackingRejectReason::None;
            tracklet.lowContinuationSinceHigh = true;
            candidate.trackletId = tracklet.id;
            candidate.trackletObservations = tracklet.observations;
            candidate.matchCost = assignedCost;
            candidate.secondBestMargin = margin;
            candidate.associationStage = AssociationStage::LowConfidence;
            candidate.lowMatchRejectReason = TrackingRejectReason::None;
            candidate.rejectionReason = TrackingRejectReason::None;
            matchedTracklets[trackletIndex] = true;
            matchedCandidates[candidateIndex] = true;
        }
    }

    for (size_t trackletIndex = 0; trackletIndex < trackletCount; ++trackletIndex) {
        if (matchedTracklets[trackletIndex]) continue;
        auto &tracklet = m_tracklets[trackletIndex];
        tracklet.missedSeconds += dt;
        ++tracklet.missedFrames;
        tracklet.occlusionFrames = 0;
    }

    for (const size_t candidateIndex : lowCandidateIndices) {
        if (matchedCandidates[candidateIndex]) continue;
        auto &candidate = candidates[candidateIndex];
        if (candidate.lowMatchRejectReason == TrackingRejectReason::None) {
            candidate.lowMatchRejectReason =
                TrackingRejectReason::LowCandidateForbiddenAction;
            candidate.rejectionReason = candidate.lowMatchRejectReason;
            noteLowReject(candidate.lowMatchRejectReason);
        }
    }

    for (size_t candidateIndex = 0; candidateIndex < candidateCount; ++candidateIndex) {
        if (matchedCandidates[candidateIndex]) continue;
        auto &candidate = candidates[candidateIndex];
        if (candidate.measurementQuality != MeasurementQuality::High) continue;
        CandidateTracklet tracklet;
        tracklet.id = m_nextTrackletId++;
        tracklet.createdTimestampSeconds = m_trackerTimeSeconds;
        tracklet.box = candidate.box;
        tracklet.previousBox = candidate.box;
        tracklet.aimPoint = candidate.aimPoint;
        tracklet.previousAimPoint = candidate.aimPoint;
        tracklet.confidence = candidate.confidence;
        tracklet.observations = 1;
        tracklet.missedFrames = 0;
        tracklet.associationVisible = true;
        tracklet.visible = true;
        tracklet.measurementQuality = MeasurementQuality::High;
        updateObservedCentricMotion(tracklet, candidate.aimPoint, true);
        candidate.trackletId = tracklet.id;
        candidate.trackletObservations = 1;
        candidate.matchCost = 0.0f;
        candidate.associationStage = AssociationStage::HighConfidence;
        m_tracklets.push_back(tracklet);
    }

    std::erase_if(m_tracklets, [&](const CandidateTracklet &tracklet) {
        const double highAge = std::max(
            0.0, m_trackerTimeSeconds - tracklet.lastHighObservationSeconds);
        return tracklet.id != m_selectedTrackletId &&
               highAge > configSeconds("tracklet.retain");
    });
}

TargetTracker::Candidate *TargetTracker::findVisibleCandidate(
    std::vector<Candidate> &candidates,
    const std::uint64_t trackletId) const {
    if (trackletId == 0) return nullptr;
    const auto found = std::find_if(candidates.begin(), candidates.end(),
                                    [&](const Candidate &candidate) {
                                        return candidate.trackletId == trackletId &&
                                               candidate.selectionVisible;
                                    });
    return found == candidates.end() ? nullptr : &(*found);
}

TargetTracker::Candidate *TargetTracker::findAssociatedCandidate(
    std::vector<Candidate> &candidates,
    const std::uint64_t trackletId) const {
    if (trackletId == 0) return nullptr;
    const auto found = std::find_if(candidates.begin(), candidates.end(),
                                    [&](const Candidate &candidate) {
                                        return candidate.trackletId == trackletId;
                                    });
    return found == candidates.end() ? nullptr : &(*found);
}

bool TargetTracker::selectedAssignmentAmbiguous(
    const std::vector<Candidate> &candidates,
    const Candidate &selected,
    const cv::Rect2f &predictedBox,
    const cv::Point2f &predictedAimPoint) const {
    if (selected.matchCost <
        configFloat("selection.identity_ambiguous_selected_cost")) {
        return false;
    }
    const float gate = associationDistanceLimit(predictedBox, m_frameWidth, m_frameHeight);
    for (const auto &candidate : candidates) {
        if (!candidate.selectionVisible ||
            candidate.trackletId == selected.trackletId) continue;
        if (computeIoU(candidate.box, selected.box) <
            configFloat("selection.crowd_iou_limit")) continue;
        const float distance = std::hypot(candidate.aimPoint.x - predictedAimPoint.x,
                                          candidate.aimPoint.y - predictedAimPoint.y);
        const float alternativeCost =
            configFloat("association.cost_distance_weight") *
                normalizedDistance(distance, gate) +
            configFloat("association.cost_iou_weight") *
                (1.0f - computeIoU(predictedBox, candidate.box)) +
            configFloat("association.cost_size_weight") *
                sizePenalty(predictedBox, candidate.box);
        if (std::abs(alternativeCost - selected.matchCost) <
            configFloat("association.identity_margin")) {
            return true;
        }
    }
    return false;
}

TargetTracker::Candidate *TargetTracker::selectOccluder(
    std::vector<Candidate> &candidates,
    const cv::Rect2f &predictedBox,
    const cv::Point2f &predictedAimPoint,
    const bool selectedVisible,
    bool &identityAmbiguous) {
    if (m_handoffCooldownSeconds > 0.0) {
        identityAmbiguous = false;
        if (selectedVisible) m_selectionState = TargetSelectionState::LockedClear;
        return nullptr;
    }
    Candidate *selected = findVisibleCandidate(candidates, m_selectedTrackletId);
    identityAmbiguous = selected &&
        selectedAssignmentAmbiguous(candidates, *selected, predictedBox, predictedAimPoint);

    cv::Rect2f expanded = predictedBox;
    const float occlusionExpansion = configFloat("occlusion.expansion");
    expanded.x -= predictedBox.width * occlusionExpansion * 0.5f;
    expanded.y -= predictedBox.height * occlusionExpansion * 0.5f;
    expanded.width *= 1.0f + occlusionExpansion;
    expanded.height *= 1.0f + occlusionExpansion;

    Candidate *best = nullptr;
    float bestDistance = std::numeric_limits<float>::infinity();
    bool anyPending = false;
    for (auto &candidate : candidates) {
        if (!candidate.selectionVisible) continue;
        if (candidate.trackletId == m_selectedTrackletId) continue;
        const auto trackletIt = std::find_if(m_tracklets.begin(), m_tracklets.end(),
                                             [&](const CandidateTracklet &tracklet) {
                                                 return tracklet.id == candidate.trackletId;
                                             });
        if (trackletIt == m_tracklets.end()) continue;

        const float selectedArea = std::max(1.0f, predictedBox.area());
        const float areaRatio = candidate.box.area() / selectedArea;
        const bool insideExpanded = expanded.contains(candidate.aimPoint);
        const float overlap = computeIoU(predictedBox, candidate.box);
        const float currentDistance = std::hypot(candidate.aimPoint.x - predictedAimPoint.x,
                                                 candidate.aimPoint.y - predictedAimPoint.y);
        const float previousDistance = std::hypot(
            trackletIt->previousAimPoint.x - m_lastAimPoint.x,
            trackletIt->previousAimPoint.y - m_lastAimPoint.y);
        const bool approaching = !selectedVisible ||
                                 currentDistance + 1.0f < previousDistance;
        const bool spatialEvidence =
            areaRatio >= configFloat("occlusion.minimum_area_ratio") &&
            (insideExpanded || overlap >= configFloat("occlusion.iou_limit"));
        if (spatialEvidence && approaching) {
            ++trackletIt->occlusionFrames;
            anyPending = true;
        } else {
            trackletIt->occlusionFrames = 0;
            continue;
        }

        const int confirmFrames = static_cast<int>(
            configCapacity("occlusion.confirm_frames"));
        const int requiredFrames = selectedVisible
            ? confirmFrames
            : (trackletIt->observations >= 2 ? 1 : confirmFrames);
        if (trackletIt->occlusionFrames < requiredFrames) continue;
        if (currentDistance < bestDistance) {
            bestDistance = currentDistance;
            best = &candidate;
        }
    }
    if (best || anyPending) {
        m_selectionState = TargetSelectionState::OcclusionPending;
    } else if (selectedVisible) {
        m_selectionState = TargetSelectionState::LockedClear;
    }
    return best;
}

TargetTracker::Candidate *TargetTracker::selectSuccessor(
    std::vector<Candidate> &candidates,
    const cv::Point2f &anchor,
    float &distancePx) const {
    Candidate *best = nullptr;
    distancePx = std::numeric_limits<float>::infinity();
    for (auto &candidate : candidates) {
        if (!candidate.selectionVisible ||
            candidate.trackletId == m_selectedTrackletId ||
            candidate.trackletObservations < 2) {
            continue;
        }
        const float distance = std::hypot(candidate.aimPoint.x - anchor.x,
                                          candidate.aimPoint.y - anchor.y);
        const float tieDistance =
            configFloat("association.successor_tie_distance");
        const bool clearlyCloser = distance + tieDistance < distancePx;
        const bool tied = std::abs(distance - distancePx) <= tieDistance;
        const bool betterTie = tied && best &&
            (candidate.trackletObservations > best->trackletObservations ||
             (candidate.trackletObservations == best->trackletObservations &&
              (candidate.matchCost < best->matchCost ||
               (candidate.matchCost == best->matchCost &&
                candidate.confidence > best->confidence))));
        if (!best || clearlyCloser || betterTie) {
            best = &candidate;
            distancePx = distance;
        }
    }
    return best;
}

void TargetTracker::startNewTrack(const Candidate &candidate,
                                  const int targetClassId,
                                  const bool countSwitch) {
    initializeKalmanFromBox(candidate.box);

    m_hasTrack = true;
    m_hasEverLocked = true;
    m_classId = targetClassId;
    m_trackId = m_nextTrackId++;
    m_age = 1;
    m_trackAgeSeconds = 0.0;
    m_observedFrames = 1;
    m_missedFrames = 0;
    m_missedSeconds = 0.0;
    m_lockState = LockState::Locked;
    m_lastAssociationScore = candidate.score;
    m_lastBox = candidate.box;
    m_lastAimPoint = candidate.aimPoint;
    m_hasLastAimPoint = true;
    m_aimAtHead = candidate.aimAtHead;
    m_aimRegionState = candidate.aimAtHead
        ? AimRegionState::HeadFallback
        : AimRegionState::Body;
    m_activeAimRegionClassId = candidate.classId;
    m_bodyMissingHeadHighFrames = 0;
    m_bodyRecoveryHighFrames = 0;
    m_pendingAimRegionBox = {};
    m_hasPendingAimRegionBox = false;
    m_selectedTrackletId = candidate.trackletId;
    m_selectionState = TargetSelectionState::LockedClear;
    m_successorAnchor = {};
    m_hasSuccessorAnchor = false;
    m_successorAnchorAgeSeconds = 0.0;
    m_pendingObservationIntervals.clear();
    saveObservedKalmanState(candidate.box);
    ++m_aimAnchorRevision;
    if (countSwitch) ++m_trackSwitchCount;
}

void TargetTracker::populateAimRegionDiagnostics(
    UpdateResult &result,
    const bool switchedThisFrame) const {
    result.aimRegionState = result.hasTarget
        ? m_aimRegionState
        : AimRegionState::Searching;
    result.aimRegionSwitchCount = m_aimRegionSwitchCount;
    result.aimAnchorRevision = m_aimAnchorRevision;
    result.aimRegionSwitched = switchedThisFrame;
    result.selectedAimRegionClassId = result.hasTarget
        ? m_activeAimRegionClassId
        : -1;
}

TargetTracker::UpdateResult TargetTracker::update(
    const Detector::Detection &detection,
    const int targetClassId,
    const bool aimAtHead,
    const double dtSeconds) {
    UpdateResult result = updateInternal(
        detection, targetClassId, aimAtHead, dtSeconds, nullptr);
    populateAimRegionDiagnostics(result, false);
    result.aimRegionSwitchReason = result.hasTarget
        ? AimRegionSwitchReason::LegacyExact
        : AimRegionSwitchReason::None;
    int roleCandidateCount = 0;
    for (const int index : detection.valid) {
        if (index < 0 ||
            static_cast<std::size_t>(index) >= detection.label_id.size()) {
            continue;
        }
        if (detection.label_id[static_cast<std::size_t>(index)] ==
            targetClassId) {
            ++roleCandidateCount;
        }
    }
    if (aimAtHead) {
        result.headCandidateCount = roleCandidateCount;
    } else {
        result.bodyCandidateCount = roleCandidateCount;
    }
    for (TargetCandidateDiagnostic &candidate : result.candidateDiagnostics) {
        candidate.detectionRole = aimAtHead
            ? aimer::DetectionRole::Head
            : aimer::DetectionRole::Body;
        candidate.personTrackletId = candidate.trackletId;
        candidate.activeRegionCandidate =
            result.hasTarget && candidate.candidateValid &&
            candidate.classId == result.selectedAimRegionClassId;
    }
    return result;
}

TargetTracker::UpdateResult TargetTracker::update(
    const Detector::Detection &detection,
    const aimer::AimRegionPolicy &policy,
    const aimer::TrackingConfigSnapshot &config,
    const double dtSeconds) {
    if (!policy.bodyFirstHeadFallbackEnabled) {
        return update(
            detection,
            policy.requestedClassId,
            policy.requestedRegion == aimer::RequestedAimRegion::Head,
            dtSeconds);
    }

    const int trackIdBeforeUpdate = m_trackId;
    const AimRegionState regionBeforeUpdate = m_aimRegionState;
    const PersonObservationFusionResult fusion = fusePersonObservations(
        detection, policy, config);
    const auto observationKey = [](const RoleObservation &observation) {
        return std::pair<int, int>{
            observation.classId, observation.sourceIndex};
    };
    const auto feasibleBodyHead = [](const cv::Rect2f &body,
                                     const cv::Rect2f &head) {
        if (!(head.width < body.width) || !(head.height < body.height)) {
            return false;
        }
        const float headCenterX = head.x + head.width * 0.5f;
        const float headCenterY = head.y + head.height * 0.5f;
        return headCenterX >= body.x - head.width * 0.5f &&
               headCenterX <= body.x + body.width + head.width * 0.5f &&
               headCenterY >= body.y - head.height &&
               headCenterY <= body.y + body.height * 0.5f;
    };
    const auto bodyHeadCost = [](const cv::Rect2f &body,
                                 const cv::Rect2f &head) {
        const float headCenterX = head.x + head.width * 0.5f;
        const float headCenterY = head.y + head.height * 0.5f;
        const float bodyCenterX = body.x + body.width * 0.5f;
        return 0.5f * (
            std::abs(headCenterX - bodyCenterX) /
                std::max(body.width, 1.0f) +
            std::abs(headCenterY - body.y) /
                std::max(body.height, 1.0f));
    };
    const auto sameRoleObservation = [&](const cv::Rect2f &left,
                                         const cv::Rect2f &right) {
        const cv::Point2f leftCenter{
            left.x + left.width * 0.5f,
            left.y + left.height * 0.5f};
        const cv::Point2f rightCenter{
            right.x + right.width * 0.5f,
            right.y + right.height * 0.5f};
        const float gate = std::max(
            associationDistanceLimit(left, m_frameWidth, m_frameHeight),
            associationDistanceLimit(right, m_frameWidth, m_frameHeight));
        return std::hypot(
                   leftCenter.x - rightCenter.x,
                   leftCenter.y - rightCenter.y) <= gate &&
               sizePenalty(left, right) < 1.0f;
    };
    const auto matchesCurrentRegion = [&](const RoleObservation &observation,
                                          const bool aimAtHead) {
        if (!observation.isHigh() && !observation.isLow()) return false;
        const cv::Point2f aimPoint = aimPointForBox(
            observation.box, aimAtHead);
        const float gate = std::max(
            associationDistanceLimit(m_lastBox, m_frameWidth, m_frameHeight),
            associationDistanceLimit(
                observation.box, m_frameWidth, m_frameHeight));
        return std::hypot(
                   aimPoint.x - m_lastAimPoint.x,
                   aimPoint.y - m_lastAimPoint.y) <= gate ||
               computeIoU(m_lastBox, observation.box) >=
                   configFloat("association.iou_limit");
    };
    const auto nearestCurrentRole = [&](const std::vector<RoleObservation> &roles,
                                        const bool aimAtHead)
        -> const RoleObservation * {
        const RoleObservation *best = nullptr;
        float bestDistance = std::numeric_limits<float>::infinity();
        for (const RoleObservation &observation : roles) {
            if (!matchesCurrentRegion(observation, aimAtHead)) continue;
            const cv::Point2f aimPoint = aimPointForBox(
                observation.box, aimAtHead);
            const float distance = std::hypot(
                aimPoint.x - m_lastAimPoint.x,
                aimPoint.y - m_lastAimPoint.y);
            if (distance < bestDistance ||
                (distance == bestDistance && best != nullptr &&
                 observationKey(observation) < observationKey(*best))) {
                best = &observation;
                bestDistance = distance;
            }
        }
        return best;
    };
    const auto isAmbiguousHead = [&](const RoleObservation &head) {
        return std::any_of(
            fusion.ambiguousHeadObservations.begin(),
            fusion.ambiguousHeadObservations.end(),
            [&](const RoleObservation &ambiguous) {
                return observationKey(ambiguous) == observationKey(head);
            });
    };

    struct PreparedObservation {
        RoleObservation observation;
        bool aimAtHead{false};
    };
    std::vector<PreparedObservation> prepared;
    std::set<std::pair<int, int>> preparedKeys;
    const auto addPrepared = [&](const RoleObservation &observation,
                                 const bool aimAtHead) {
        if (!observation.isHigh() && !observation.isLow()) return;
        if (preparedKeys.emplace(observationKey(observation)).second) {
            prepared.push_back({observation, aimAtHead});
        }
    };

    bool switchedThisFrame = false;
    bool ambiguousPairHeld = false;
    std::set<std::pair<int, int>> skipDefaultKeys;
    const RoleObservation *activeObservation = nullptr;

    if (!m_hasTrack || m_aimRegionState == AimRegionState::Searching) {
        const bool hasHighBody = std::any_of(
            fusion.bodyObservations.begin(), fusion.bodyObservations.end(),
            [](const RoleObservation &body) { return body.isHigh(); });
        for (const RoleObservation &body : fusion.bodyObservations) {
            addPrepared(body, false);
        }
        if (!hasHighBody) {
            for (const PersonObservation &person : fusion.persons) {
                if (!person.body.has_value() && person.head.has_value()) {
                    addPrepared(*person.head, true);
                }
            }
        }
        m_bodyMissingHeadHighFrames = 0;
        m_bodyRecoveryHighFrames = 0;
        m_hasPendingAimRegionBox = false;
    } else if (m_aimRegionState == AimRegionState::Body) {
        const RoleObservation *currentBody = nearestCurrentRole(
            fusion.bodyObservations, false);
        const RoleObservation *fallbackHead = nullptr;
        float fallbackCost = std::numeric_limits<float>::infinity();

        if (currentBody != nullptr) {
            activeObservation = currentBody;
            skipDefaultKeys.emplace(observationKey(*currentBody));
            m_bodyMissingHeadHighFrames = 0;
            m_hasPendingAimRegionBox = false;
        } else {
            for (const RoleObservation &head : fusion.headObservations) {
                if (feasibleBodyHead(m_lastBox, head.box)) {
                    skipDefaultKeys.emplace(observationKey(head));
                }
            }
            for (const PersonObservation &person : fusion.persons) {
                if (person.body.has_value() || !person.head.has_value() ||
                    !person.head->isHigh() ||
                    !feasibleBodyHead(m_lastBox, person.head->box)) {
                    continue;
                }
                const float cost = bodyHeadCost(m_lastBox, person.head->box);
                if (cost < fallbackCost ||
                    (cost == fallbackCost && fallbackHead != nullptr &&
                     observationKey(*person.head) <
                         observationKey(*fallbackHead))) {
                    fallbackHead = &(*person.head);
                    fallbackCost = cost;
                }
            }
            if (fallbackHead != nullptr) {
                skipDefaultKeys.emplace(observationKey(*fallbackHead));
                if (m_hasPendingAimRegionBox &&
                    sameRoleObservation(
                        m_pendingAimRegionBox, fallbackHead->box)) {
                    ++m_bodyMissingHeadHighFrames;
                } else {
                    m_bodyMissingHeadHighFrames = 1;
                }
                m_pendingAimRegionBox = fallbackHead->box;
                m_hasPendingAimRegionBox = true;
                if (m_bodyMissingHeadHighFrames >= 2) {
                    switchSelectedAimRegion(
                        *fallbackHead, AimRegionState::HeadFallback);
                    activeObservation = fallbackHead;
                    switchedThisFrame = true;
                    m_bodyMissingHeadHighFrames = 0;
                    m_hasPendingAimRegionBox = false;
                }
            } else {
                m_bodyMissingHeadHighFrames = 0;
                m_hasPendingAimRegionBox = false;
            }
        }
        m_bodyRecoveryHighFrames = 0;
    } else {
        const RoleObservation *currentHead = nearestCurrentRole(
            fusion.headObservations, true);
        const bool currentHeadAmbiguous =
            currentHead != nullptr && isAmbiguousHead(*currentHead);
        const RoleObservation *recoveryBody = nullptr;
        float recoveryCost = std::numeric_limits<float>::infinity();

        if (currentHead != nullptr) {
            activeObservation = currentHead;
            skipDefaultKeys.emplace(observationKey(*currentHead));
        }
        for (const PersonObservation &person : fusion.persons) {
            if (!person.body.has_value() || !person.body->isHigh()) continue;
            bool samePerson = false;
            if (currentHead != nullptr && person.head.has_value()) {
                samePerson = observationKey(*person.head) ==
                    observationKey(*currentHead);
            }
            const cv::Rect2f referenceHead = currentHead != nullptr
                ? currentHead->box
                : m_lastBox;
            samePerson = samePerson ||
                feasibleBodyHead(person.body->box, referenceHead);
            if (!samePerson) continue;
            const float cost = bodyHeadCost(
                person.body->box, referenceHead);
            if (cost < recoveryCost ||
                (cost == recoveryCost && recoveryBody != nullptr &&
                 observationKey(*person.body) <
                     observationKey(*recoveryBody))) {
                recoveryBody = &(*person.body);
                recoveryCost = cost;
            }
        }
        if (recoveryBody == nullptr) {
            const cv::Rect2f referenceHead = currentHead != nullptr
                ? currentHead->box
                : m_lastBox;
            for (const RoleObservation &body : fusion.bodyObservations) {
                if (!body.isHigh() ||
                    !feasibleBodyHead(body.box, referenceHead)) {
                    continue;
                }
                const float cost = bodyHeadCost(body.box, referenceHead);
                if (cost < recoveryCost ||
                    (cost == recoveryCost && recoveryBody != nullptr &&
                     observationKey(body) < observationKey(*recoveryBody))) {
                    recoveryBody = &body;
                    recoveryCost = cost;
                }
            }
        }
        const cv::Rect2f currentHeadBox = currentHead != nullptr
            ? currentHead->box
            : m_lastBox;
        for (const RoleObservation &body : fusion.bodyObservations) {
            if (feasibleBodyHead(body.box, currentHeadBox)) {
                skipDefaultKeys.emplace(observationKey(body));
            }
        }
        if (recoveryBody != nullptr) {
            skipDefaultKeys.emplace(observationKey(*recoveryBody));
        }

        if (recoveryBody != nullptr && !currentHeadAmbiguous) {
            if (m_hasPendingAimRegionBox &&
                sameRoleObservation(
                    m_pendingAimRegionBox, recoveryBody->box)) {
                ++m_bodyRecoveryHighFrames;
            } else {
                m_bodyRecoveryHighFrames = 1;
            }
            m_pendingAimRegionBox = recoveryBody->box;
            m_hasPendingAimRegionBox = true;
            if (m_bodyRecoveryHighFrames >= 2) {
                switchSelectedAimRegion(
                    *recoveryBody, AimRegionState::Body);
                activeObservation = recoveryBody;
                switchedThisFrame = true;
                m_bodyRecoveryHighFrames = 0;
                m_hasPendingAimRegionBox = false;
            }
        } else {
            ambiguousPairHeld = recoveryBody != nullptr &&
                currentHeadAmbiguous;
            m_bodyRecoveryHighFrames = 0;
            m_hasPendingAimRegionBox = false;
        }
        m_bodyMissingHeadHighFrames = 0;
    }

    if (m_hasTrack && m_aimRegionState != AimRegionState::Searching) {
        for (const PersonObservation &person : fusion.persons) {
            const RoleObservation *defaultObservation = person.body.has_value()
                ? &(*person.body)
                : person.head.has_value() ? &(*person.head) : nullptr;
            if (defaultObservation == nullptr ||
                skipDefaultKeys.contains(observationKey(*defaultObservation))) {
                continue;
            }
            addPrepared(
                *defaultObservation,
                defaultObservation->role == aimer::DetectionRole::Head);
        }
        if (activeObservation != nullptr) {
            addPrepared(
                *activeObservation,
                m_aimRegionState == AimRegionState::HeadFallback);
        }
    }

    std::sort(
        prepared.begin(), prepared.end(),
        [&](const PreparedObservation &left,
            const PreparedObservation &right) {
            return observationKey(left.observation) <
                observationKey(right.observation);
        });

    Detector::Detection personDetection;
    personDetection.decodeConfidenceThreshold =
        detection.decodeConfidenceThreshold;
    personDetection.highConfidenceThreshold =
        detection.highConfidenceThreshold;
    personDetection.rawCandidateCount = detection.rawCandidateCount;
    personDetection.allowedClassMask = policy.allowedClassMask;
    personDetection.preferredClassId = policy.requestedClassId;
    personDetection.bodyClassId = policy.bodyClassId;
    personDetection.headClassId = policy.headClassId;
    personDetection.candidateOverflowCount = detection.candidateOverflowCount;
    CandidateOverrides overrides;
    personDetection.boxes.reserve(prepared.size());
    personDetection.label_id.reserve(prepared.size());
    personDetection.confidences.reserve(prepared.size());
    personDetection.sourceIndices.reserve(prepared.size());
    personDetection.valid.reserve(prepared.size());
    overrides.aimAtHead.reserve(prepared.size());
    overrides.classIds.reserve(prepared.size());
    for (std::size_t index = 0; index < prepared.size(); ++index) {
        const PreparedObservation &candidate = prepared[index];
        personDetection.boxes.push_back(candidate.observation.box);
        personDetection.label_id.push_back(policy.bodyClassId);
        personDetection.confidences.push_back(candidate.observation.confidence);
        personDetection.sourceIndices.push_back(
            candidate.observation.sourceIndex);
        personDetection.valid.push_back(static_cast<int>(index));
        overrides.aimAtHead.push_back(candidate.aimAtHead ? 1U : 0U);
        overrides.classIds.push_back(candidate.observation.classId);
    }

    UpdateResult result = updateInternal(
        personDetection,
        policy.bodyClassId,
        false,
        dtSeconds,
        &overrides);
    populateAimRegionDiagnostics(result, switchedThisFrame);
    result.bodyCandidateCount = static_cast<int>(
        fusion.bodyObservations.size());
    result.headCandidateCount = static_cast<int>(
        fusion.headObservations.size());
    result.pairedPersonCount = fusion.pairedPersonCount;
    result.ambiguousPairCount = fusion.ambiguousPairCount;
    if (switchedThisFrame) {
        result.aimRegionSwitchReason =
            regionBeforeUpdate == AimRegionState::Body
            ? AimRegionSwitchReason::BodyMissing
            : AimRegionSwitchReason::BodyRecovered;
    } else if (result.hasTarget && result.trackId != trackIdBeforeUpdate) {
        result.aimRegionSwitchReason =
            result.aimRegionState == AimRegionState::Body
            ? AimRegionSwitchReason::InitialBody
            : AimRegionSwitchReason::InitialHeadOnly;
    } else if (ambiguousPairHeld) {
        result.aimRegionSwitchReason =
            AimRegionSwitchReason::AmbiguousPairHold;
    }

    const auto sameObservation = [](const RoleObservation &observation,
                                    const TargetCandidateDiagnostic &candidate) {
        return observation.classId == candidate.classId &&
            cv::norm(observation.box.tl() - candidate.box.tl()) < 0.001f &&
            std::abs(observation.box.width - candidate.box.width) < 0.001f &&
            std::abs(observation.box.height - candidate.box.height) < 0.001f;
    };
    for (TargetCandidateDiagnostic &candidate : result.candidateDiagnostics) {
        candidate.detectionRole = aimer::isHeadClass(policy, candidate.classId)
            ? aimer::DetectionRole::Head
            : aimer::DetectionRole::Body;
        candidate.personTrackletId = candidate.trackletId;
        candidate.activeRegionCandidate =
            result.hasTarget && candidate.candidateValid &&
            candidate.classId == result.selectedAimRegionClassId;
        if (!candidate.candidateValid) continue;

        for (const PersonObservation &person : fusion.persons) {
            const std::optional<RoleObservation> &role =
                candidate.detectionRole == aimer::DetectionRole::Body
                ? person.body
                : person.head;
            if (!role.has_value() || !sameObservation(*role, candidate)) {
                continue;
            }
            candidate.paired = person.paired;
            candidate.pairCost = person.pairCost;
            break;
        }
        if (candidate.detectionRole == aimer::DetectionRole::Head) {
            candidate.pairAmbiguous = std::any_of(
                fusion.ambiguousHeadObservations.begin(),
                fusion.ambiguousHeadObservations.end(),
                [&](const RoleObservation &head) {
                    return sameObservation(head, candidate);
                });
        } else {
            candidate.pairAmbiguous = std::any_of(
                fusion.ambiguousHeadObservations.begin(),
                fusion.ambiguousHeadObservations.end(),
                [&](const RoleObservation &head) {
                    return feasibleBodyHead(candidate.box, head.box);
                });
        }
    }
    return result;
}

TargetTracker::UpdateResult TargetTracker::updateInternal(
    const Detector::Detection &detection,
    const int targetClassId,
    const bool aimAtHead,
    const double dtSeconds,
    const CandidateOverrides *overrides) {
    const double dt = validFrameDt(dtSeconds);
    m_handoffCooldownSeconds = std::max(0.0, m_handoffCooldownSeconds - dt);
    if (dt > configSeconds("tracking.maximum_retained_missed")) {
        resetTrackState();
    }

    UpdateResult result;
    result.lockState = m_lockState;
    result.missedFrames = m_missedFrames;
    result.trackId = m_trackId;
    result.trackSwitchCount = m_trackSwitchCount;
    result.candidateOverflowCount = detection.candidateOverflowCount;

    if (targetClassId < 0) {
        resetTrackState();
        return result;
    }
    if (m_classId >= 0 && targetClassId != m_classId) {
        resetTrackState();
        result = {};
        result.lockState = m_lockState;
        result.trackSwitchCount = m_trackSwitchCount;
    }
    m_trackerTimeSeconds += dt;

    const size_t detectionCount = std::min({detection.boxes.size(),
                                            detection.label_id.size(),
                                            detection.confidences.size()});
    std::vector<Candidate> candidates;
    candidates.reserve(detection.valid.size());

    const float initialLockLimit = scaledDistance(
        configDistance("association.initial_lock_distance", 2.0f),
        m_frameWidth, m_frameHeight);
    const float highConfidenceThreshold = std::clamp(
        detection.highConfidenceThreshold,
        configFloat("confidence.low"), 1.0f);
    for (const int validIndex : detection.valid) {
        if (validIndex < 0 || static_cast<size_t>(validIndex) >= detectionCount) continue;
        if (detection.label_id[static_cast<size_t>(validIndex)] != targetClassId) continue;

        cv::Rect2f box = clampBox(detection.boxes[static_cast<size_t>(validIndex)]);
        if (box.width <= 0.0f || box.height <= 0.0f) continue;
        box.x = std::clamp(box.x, 0.0f, std::max(0.0f, m_frameWidth - 1.0f));
        box.y = std::clamp(box.y, 0.0f, std::max(0.0f, m_frameHeight - 1.0f));
        box.width = std::clamp(box.width, 1.0f, std::max(1.0f, m_frameWidth - box.x));
        box.height = std::clamp(box.height, 1.0f, std::max(1.0f, m_frameHeight - box.y));

        Candidate candidate;
        candidate.box = box;
        candidate.aimAtHead = overrides != nullptr &&
                static_cast<size_t>(validIndex) < overrides->aimAtHead.size()
            ? overrides->aimAtHead[static_cast<size_t>(validIndex)] != 0
            : aimAtHead;
        candidate.aimPoint = aimPointForBox(box, candidate.aimAtHead);
        candidate.classId = overrides != nullptr &&
                static_cast<size_t>(validIndex) < overrides->classIds.size()
            ? overrides->classIds[static_cast<size_t>(validIndex)]
            : targetClassId;
        candidate.confidence = std::clamp(
            detection.confidences[static_cast<size_t>(validIndex)], 0.0f, 1.0f);
        if (candidate.confidence >= highConfidenceThreshold) {
            candidate.selectionVisible = true;
            candidate.measurementQuality = MeasurementQuality::High;
            ++result.highCandidateCount;
        } else if (candidate.confidence >= configFloat("confidence.low")) {
            candidate.selectionVisible = false;
            candidate.measurementQuality = MeasurementQuality::Low;
            ++result.lowCandidateCount;
        } else if (candidate.confidence >=
                   configFloat("confidence.shadow_low")) {
            ++result.shadowLowCandidateCount;
            continue;
        } else {
            continue;
        }
        candidate.frameCenterDistance = std::hypot(
            candidate.aimPoint.x - m_frameCenterX,
            candidate.aimPoint.y - m_frameCenterY);
        candidate.centerDistance = candidate.frameCenterDistance;
        candidate.appliedGatePx = initialLockLimit;
        candidate.centerDistanceNorm = normalizedDistance(
            candidate.centerDistance, initialLockLimit);
        candidate.edgePenalty = edgePenaltyFor(candidate);
        candidate.edgeBiased = candidate.edgePenalty > 0.0f;
        candidate.score = candidate.centerDistanceNorm +
                          configFloat("selection.edge_score_penalty") *
                              candidate.edgePenalty +
                          configFloat("selection.score_confidence_weight") *
                              (1.0f - candidate.confidence);
        candidates.push_back(candidate);
    }
    updateTracklets(candidates, dt);
    result.candidateCount = result.highCandidateCount;
    result.lowMatchRejectReason = m_lastLowMatchRejectReason;
    result.visibleTrackletCount = static_cast<int>(std::count_if(
        m_tracklets.begin(), m_tracklets.end(),
        [](const CandidateTracklet &tracklet) { return tracklet.visible; }));
    result.retainedTrackletCount = static_cast<int>(m_tracklets.size());

    const auto candidateRejectionReason = [&](const Candidate &candidate) {
        if (result.identityAmbiguous && candidate.selectionVisible) {
            return std::string("identity_ambiguous");
        }
        if (result.initialLockRadiusRejected && candidate.selectionVisible &&
            candidate.frameCenterDistance > initialLockLimit) {
            return std::string("initial_lock_radius");
        }
        if (result.successorGateRejected && candidate.selectionVisible) {
            return std::string("successor_gate");
        }
        if (candidate.rejectionReason != TrackingRejectReason::None) {
            return toString(candidate.rejectionReason);
        }
        if (candidate.lowMatchRejectReason != TrackingRejectReason::None) {
            return toString(candidate.lowMatchRejectReason);
        }
        return std::string("none");
    };

    const auto fillCandidateFields = [&](TargetCandidateDiagnostic &diagnostic,
                                         const Candidate &candidate) {
        diagnostic.candidateValid = true;
        diagnostic.classId = candidate.classId;
        diagnostic.box = candidate.box;
        diagnostic.aimPoint = candidate.aimPoint;
        diagnostic.confidence = candidate.confidence;
        diagnostic.centerDistancePx = candidate.frameCenterDistance;
        diagnostic.appliedGatePx = candidate.appliedGatePx > 0.0f
            ? candidate.appliedGatePx
            : initialLockLimit;
        diagnostic.rejectionReason = candidateRejectionReason(candidate);
    };

    const auto fillSelectionDiagnostics = [&](const TargetSelectionReason reason,
                                              const std::uint64_t previousTrackletId,
                                              const std::uint64_t occluderTrackletId,
                                              const float successorDistancePx) {
        result.selectedTrackletId = m_selectedTrackletId;
        result.previousTrackletId = previousTrackletId;
        result.selectionState = m_selectionState;
        result.selectionReason = reason;
        result.selectedTargetVisible =
            findVisibleCandidate(candidates, m_selectedTrackletId) != nullptr;
        result.occlusionDetected =
            reason == TargetSelectionReason::OcclusionHandoff ||
            m_selectionState == TargetSelectionState::OcclusionPending;
        result.occluderTrackletId = occluderTrackletId;
        result.successorAnchor = m_hasSuccessorAnchor ? m_successorAnchor : cv::Point2f{};
        result.successorDistancePx = std::isfinite(successorDistancePx)
            ? successorDistancePx
            : 0.0f;
        result.trackAgeMs = static_cast<float>(
            std::max(0.0, m_trackAgeSeconds) * 1000.0);
        result.candidateDiagnostics.clear();
        result.candidateDiagnostics.reserve(m_tracklets.size() + candidates.size());
        const auto selectedTracklet = std::find_if(
            m_tracklets.begin(), m_tracklets.end(),
            [&](const CandidateTracklet &tracklet) {
                return tracklet.id == m_selectedTrackletId;
            });
        for (const auto &tracklet : m_tracklets) {
            TargetCandidateDiagnostic diagnostic;
            diagnostic.trackletId = tracklet.id;
            diagnostic.box = tracklet.box;
            diagnostic.classId = targetClassId;
            diagnostic.aimPoint = tracklet.aimPoint;
            diagnostic.centerDistancePx = std::hypot(
                tracklet.aimPoint.x - m_frameCenterX,
                tracklet.aimPoint.y - m_frameCenterY);
            diagnostic.appliedGatePx = associationDistanceLimit(
                tracklet.box, m_frameWidth, m_frameHeight);
            diagnostic.rejectionReason = tracklet.lowMatchRejectReason !=
                TrackingRejectReason::None
                ? toString(tracklet.lowMatchRejectReason)
                : (result.identityAmbiguous ? "identity_ambiguous" : "none");
            diagnostic.confidence = tracklet.confidence;
            diagnostic.observations = tracklet.observations;
            diagnostic.matchCost = tracklet.lastMatchCost;
            diagnostic.visible = tracklet.visible;
            diagnostic.associationVisible = tracklet.associationVisible;
            diagnostic.selectionVisible = tracklet.visible;
            diagnostic.measurementQuality = tracklet.measurementQuality;
            diagnostic.associationStage = tracklet.measurementQuality == MeasurementQuality::High
                ? AssociationStage::HighConfidence
                : tracklet.measurementQuality == MeasurementQuality::Low
                    ? AssociationStage::LowConfidence
                    : AssociationStage::None;
            diagnostic.selected = tracklet.id == m_selectedTrackletId;
            diagnostic.lastHighAgeMs = static_cast<float>(std::max(
                0.0, m_trackerTimeSeconds - tracklet.lastHighObservationSeconds) * 1000.0);
            diagnostic.trackAgeMs = static_cast<float>(std::max(
                0.0, m_trackerTimeSeconds - tracklet.createdTimestampSeconds) * 1000.0);
            diagnostic.trackConfirmed = tracklet.observations >= 2;
            diagnostic.missedFrames = tracklet.missedFrames;
            diagnostic.lowMatchRejectReason = tracklet.lowMatchRejectReason;
            const Candidate *associatedCandidate = nullptr;
            for (const auto &candidate : candidates) {
                if (candidate.trackletId == tracklet.id) {
                    associatedCandidate = &candidate;
                    break;
                }
            }
            if (associatedCandidate) {
                fillCandidateFields(diagnostic, *associatedCandidate);
                diagnostic.secondBestMargin = associatedCandidate->secondBestMargin;
                if (associatedCandidate->lowMatchRejectReason !=
                    TrackingRejectReason::None) {
                    diagnostic.lowMatchRejectReason =
                        associatedCandidate->lowMatchRejectReason;
                }
            }
            if (selectedTracklet != m_tracklets.end()) {
                diagnostic.distanceToSelectedPx = std::hypot(
                    tracklet.aimPoint.x - selectedTracklet->aimPoint.x,
                    tracklet.aimPoint.y - selectedTracklet->aimPoint.y);
            diagnostic.iouWithSelected = computeIoU(
                    tracklet.box, selectedTracklet->box);
            }
            diagnostic.ocmVelocityPxS = tracklet.velocity;
            diagnostic.ocmHorizonMs = tracklet.ocmHorizonMs;
            diagnostic.ocmActualDtMs = tracklet.ocmActualDtMs;
            diagnostic.ocmPredictionDtMs = tracklet.ocmPredictionDtMs;
            diagnostic.ocmVelocityTrusted = tracklet.velocityTrusted;
            if (m_hasSuccessorAnchor) {
                diagnostic.distanceToSuccessorAnchorPx = std::hypot(
                    tracklet.aimPoint.x - m_successorAnchor.x,
                    tracklet.aimPoint.y - m_successorAnchor.y);
            }
            result.candidateDiagnostics.push_back(diagnostic);
        }
        for (const auto &candidate : candidates) {
            const bool alreadyRepresented = candidate.trackletId != 0 &&
                std::any_of(
                    result.candidateDiagnostics.begin(),
                    result.candidateDiagnostics.end(),
                    [&](const TargetCandidateDiagnostic &diagnostic) {
                        return diagnostic.candidateValid &&
                               diagnostic.trackletId == candidate.trackletId;
                    });
            if (alreadyRepresented) continue;
            TargetCandidateDiagnostic diagnostic;
            diagnostic.trackletId = candidate.trackletId;
            diagnostic.selectionVisible = candidate.selectionVisible;
            diagnostic.visible = candidate.selectionVisible;
            diagnostic.associationVisible = false;
            diagnostic.measurementQuality = candidate.measurementQuality;
            diagnostic.associationStage = candidate.associationStage;
            diagnostic.matchCost = candidate.matchCost;
            diagnostic.secondBestMargin = candidate.secondBestMargin;
            diagnostic.lowMatchRejectReason = candidate.lowMatchRejectReason;
            fillCandidateFields(diagnostic, candidate);
            result.candidateDiagnostics.push_back(std::move(diagnostic));
        }
        if (selectedTracklet != m_tracklets.end()) {
            result.ocmVelocityPxS = selectedTracklet->velocity;
            result.ocmHorizonMs = selectedTracklet->ocmHorizonMs;
            result.ocmActualDtMs = selectedTracklet->ocmActualDtMs;
            result.ocmPredictionDtMs = selectedTracklet->ocmPredictionDtMs;
            result.ocmVelocityTrusted = selectedTracklet->velocityTrusted;
            result.associationVisible = selectedTracklet->associationVisible;
            result.selectionVisible = selectedTracklet->visible;
            result.measurementQuality = selectedTracklet->measurementQuality;
            result.associationStage = selectedTracklet->measurementQuality == MeasurementQuality::High
                ? AssociationStage::HighConfidence
                : selectedTracklet->measurementQuality == MeasurementQuality::Low
                    ? AssociationStage::LowConfidence
                    : AssociationStage::None;
            result.lowConfidenceMatch =
                selectedTracklet->measurementQuality == MeasurementQuality::Low;
            result.associationCost = selectedTracklet->lastMatchCost;
            result.lastHighAgeMs = static_cast<float>(std::max(
                0.0, m_trackerTimeSeconds -
                         selectedTracklet->lastHighObservationSeconds) * 1000.0);
            result.trackConfirmed = selectedTracklet->observations >= 2;
            result.trackMissedFrames = selectedTracklet->missedFrames;
            if (selectedTracklet->lowMatchRejectReason !=
                TrackingRejectReason::None) {
                result.lowMatchRejectReason =
                    selectedTracklet->lowMatchRejectReason;
            }
        }
    };

    if (!m_hasTrack) {
        if (m_hasSuccessorAnchor) {
            m_successorAnchorAgeSeconds += dt;
            if (m_successorAnchorAgeSeconds >
                configSeconds("successor.anchor_retain")) {
                m_hasSuccessorAnchor = false;
                m_successorAnchor = {};
                m_selectedTrackletId = 0;
                m_selectionState = TargetSelectionState::Searching;
            }
        }

        const bool hasSelectionCandidate = std::any_of(
            candidates.begin(), candidates.end(),
            [](const Candidate &candidate) { return candidate.selectionVisible; });
        if (!hasSelectionCandidate) {
            if (!m_hasSuccessorAnchor) m_lockState = LockState::Searching;
            result.lockState = m_lockState;
            fillSelectionDiagnostics(TargetSelectionReason::None, 0, 0, 0.0f);
            return result;
        }

        Candidate *best = nullptr;
        TargetSelectionReason reason = TargetSelectionReason::InitialAcquire;
        float successorDistance = 0.0f;
        if (m_hasSuccessorAnchor) {
            best = selectSuccessor(candidates, m_successorAnchor, successorDistance);
            reason = TargetSelectionReason::TargetDisappearedSuccessor;
            m_selectionState = TargetSelectionState::SuccessorPending;
            if (!best) {
                result.successorGateRejected = true;
                result.lockState = m_lockState;
                fillSelectionDiagnostics(TargetSelectionReason::None, 0, 0, successorDistance);
                return result;
            }
        } else {
            auto initial = candidates.end();
            for (auto it = candidates.begin(); it != candidates.end(); ++it) {
                if (!it->selectionVisible) continue;
                if (initial == candidates.end() || it->score < initial->score) initial = it;
            }
            if (initial == candidates.end() || initial->centerDistance > initialLockLimit) {
                result.initialLockRadiusRejected = true;
                m_lockState = LockState::Searching;
                result.lockState = m_lockState;
                fillSelectionDiagnostics(TargetSelectionReason::None, 0, 0, 0.0f);
                return result;
            }
            best = &(*initial);
        }

        const std::uint64_t previousTrackletId = m_selectedTrackletId;
        startNewTrack(*best, targetClassId, m_hasEverLocked);
        result.hasTarget = true;
        result.observedThisFrame = true;
        result.trackId = m_trackId;
        result.lockState = m_lockState;
        result.box = best->box;
        result.rawBox = best->box;
        result.aimPoint = best->aimPoint;
        result.rawAimPoint = best->aimPoint;
        result.predictedAimPoint = best->aimPoint;
        result.detectionConfidence = best->confidence;
        result.associationScore = best->score;
        result.trackObservations = m_observedFrames;
        result.missedSeconds = 0.0;
        result.trackSwitchCount = m_trackSwitchCount;
        fillSelectionDiagnostics(reason, previousTrackletId, 0, successorDistance);
        return result;
    }

    ++m_age;
    m_trackAgeSeconds += dt;
    const cv::Rect2f predictedBox = predict(dt);
    const cv::Point2f predictedAimPoint = aimPointForBox(
        predictedBox, m_aimAtHead);
    const cv::Point2f lastAimPoint = m_hasLastAimPoint ? m_lastAimPoint : predictedAimPoint;
    const cv::Point2f predictedVelocity = limitedVelocity({
        m_kalman.statePre.at<float>(4, 0),
        m_kalman.statePre.at<float>(5, 0)
    });
    const float gateDistance = associationDistanceLimit(predictedBox, m_frameWidth, m_frameHeight);

    for (auto &candidate : candidates) {
        candidate.iou = computeIoU(predictedBox, candidate.box);
        const float predictedDistance = std::hypot(candidate.aimPoint.x - predictedAimPoint.x,
                                                   candidate.aimPoint.y - predictedAimPoint.y);
        candidate.frameCenterDistance = std::hypot(
            candidate.aimPoint.x - m_frameCenterX,
            candidate.aimPoint.y - m_frameCenterY);
        candidate.appliedGatePx = gateDistance;
        candidate.centerDistanceNorm = normalizedDistance(
            predictedDistance, gateDistance);
        const cv::Point2f motion{candidate.aimPoint.x - lastAimPoint.x,
                                 candidate.aimPoint.y - lastAimPoint.y};
        candidate.score =
            configFloat("selection.score_distance_weight") *
                candidate.centerDistanceNorm +
            configFloat("selection.score_iou_weight") * (1.0f - candidate.iou) +
            configFloat("selection.score_confidence_weight") *
                (1.0f - candidate.confidence) +
            configFloat("selection.score_direction_weight") *
                directionPenalty(predictedVelocity, motion) +
            configFloat("selection.score_size_weight") *
                sizePenalty(predictedBox, candidate.box) +
            configFloat("selection.edge_score_penalty") * candidate.edgePenalty;
    }

    Candidate *selected = findVisibleCandidate(candidates, m_selectedTrackletId);
    Candidate *associated = findAssociatedCandidate(candidates, m_selectedTrackletId);
    bool identityAmbiguous = false;
    Candidate *occluder = selected != nullptr
        ? selectOccluder(
              candidates, predictedBox, predictedAimPoint, true, identityAmbiguous)
        : nullptr;
    result.identityAmbiguous = identityAmbiguous;
    const bool crowdMode = isCrowded(candidates, selected, lastAimPoint);
    result.crowdMode = crowdMode;

    if (occluder) {
        const std::uint64_t previousTrackletId = m_selectedTrackletId;
        const std::uint64_t occluderTrackletId = occluder->trackletId;
        startNewTrack(*occluder, targetClassId, true);
        m_handoffCooldownSeconds = configSeconds("handoff.cooldown");
        result.hasTarget = true;
        result.observedThisFrame = true;
        result.trackId = m_trackId;
        result.lockState = m_lockState;
        result.box = occluder->box;
        result.rawBox = occluder->box;
        result.aimPoint = occluder->aimPoint;
        result.rawAimPoint = occluder->aimPoint;
        result.predictedAimPoint = occluder->aimPoint;
        result.detectionConfidence = occluder->confidence;
        result.associationScore = occluder->score;
        result.crowdMode = crowdMode;
        result.trackSwitchCount = m_trackSwitchCount;
        result.trackObservations = m_observedFrames;
        result.missedSeconds = 0.0;
        fillSelectionDiagnostics(TargetSelectionReason::OcclusionHandoff,
                                 previousTrackletId,
                                 occluderTrackletId,
                                 0.0f);
        return result;
    }

    Candidate *best = identityAmbiguous ? nullptr : associated;
    if (identityAmbiguous) {
        m_selectionState = TargetSelectionState::IdentityAmbiguous;
    } else if (selected && m_selectionState != TargetSelectionState::OcclusionPending) {
        m_selectionState = TargetSelectionState::LockedClear;
    } else if (!associated && m_selectionState != TargetSelectionState::OcclusionPending) {
        m_selectionState = TargetSelectionState::SuccessorPending;
    }

    if (!best) {
        result.oruRejectReason = identityAmbiguous
            ? OruRejectReason::IdentityAmbiguous
            : OruRejectReason::NoReobservation;
        ++m_missedFrames;
        m_missedSeconds += dt;
        m_pendingObservationIntervals.push_back(dt);
        result.missedFrames = m_missedFrames;
        if (!m_hasSuccessorAnchor) {
            m_successorAnchor = m_hasLastAimPoint ? m_lastAimPoint : predictedAimPoint;
            m_hasSuccessorAnchor = true;
            m_successorAnchorAgeSeconds = 0.0;
        }
        if (m_missedSeconds <= configSeconds("successor.prediction")) {
            m_successorAnchor = predictedAimPoint;
        }

        if (m_missedSeconds <=
            configSeconds("tracking.maximum_retained_missed")) {
            m_lockState = LockState::Locked;
            result.hasTarget = true;
            result.observedThisFrame = false;
            result.trackId = m_trackId;
            result.lockState = m_lockState;
            result.box = predictedBox;
            result.aimPoint = predictedAimPoint;
            result.predictedAimPoint = predictedAimPoint;
            result.targetVelocityPxS = predictedVelocity;
            result.targetSpeedPxS = std::hypot(predictedVelocity.x, predictedVelocity.y);
            result.associationScore = m_lastAssociationScore;
            result.crowdMode = crowdMode;
            result.trackSwitchCount = m_trackSwitchCount;
            result.trackObservations = m_observedFrames;
            result.missedSeconds = m_missedSeconds;
            fillSelectionDiagnostics(TargetSelectionReason::None, 0, 0, 0.0f);
            return result;
        }

        float successorDistance = 0.0f;
        Candidate *successor = selectSuccessor(candidates, m_successorAnchor, successorDistance);
        if (successor) {
            const std::uint64_t previousTrackletId = m_selectedTrackletId;
            startNewTrack(*successor, targetClassId, true);
            result.hasTarget = true;
            result.observedThisFrame = true;
            result.trackId = m_trackId;
            result.lockState = m_lockState;
            result.box = successor->box;
            result.rawBox = successor->box;
            result.aimPoint = successor->aimPoint;
            result.rawAimPoint = successor->aimPoint;
            result.predictedAimPoint = successor->aimPoint;
            result.detectionConfidence = successor->confidence;
            result.associationScore = successor->score;
            result.crowdMode = crowdMode;
            result.trackSwitchCount = m_trackSwitchCount;
            result.trackObservations = m_observedFrames;
            result.missedSeconds = 0.0;
            fillSelectionDiagnostics(TargetSelectionReason::TargetDisappearedSuccessor,
                                     previousTrackletId,
                                     0,
                                     successorDistance);
            return result;
        }

        result.successorGateRejected = std::any_of(
            candidates.begin(), candidates.end(),
            [](const Candidate &candidate) {
                return candidate.selectionVisible;
            });
        m_hasTrack = false;
        m_lockState = LockState::Lost;
        m_selectionState = TargetSelectionState::SuccessorPending;
        m_successorAnchorAgeSeconds = 0.0;
        result.trackId = m_trackId;
        result.lockState = m_lockState;
        result.box = predictedBox;
        result.aimPoint = predictedAimPoint;
        result.predictedAimPoint = predictedAimPoint;
        result.associationScore = m_lastAssociationScore;
        result.crowdMode = crowdMode;
        result.trackSwitchCount = m_trackSwitchCount;
        result.trackObservations = m_observedFrames;
        result.missedSeconds = m_missedSeconds;
        fillSelectionDiagnostics(TargetSelectionReason::None, 0, 0, successorDistance);
        return result;
    }

    m_hasSuccessorAnchor = false;
    m_successorAnchor = {};
    m_successorAnchorAgeSeconds = 0.0;

    const float measurementResidual = std::hypot(best->aimPoint.x - predictedAimPoint.x,
                                                 best->aimPoint.y - predictedAimPoint.y);
    const cv::Point2f measuredCenter{
        best->box.x + best->box.width * 0.5f,
        best->box.y + best->box.height * 0.5f
    };
    const cv::Point2f predictedCenter{
        predictedBox.x + predictedBox.width * 0.5f,
        predictedBox.y + predictedBox.height * 0.5f
    };
    const cv::Point2f positionInnovation{
        measuredCenter.x - predictedCenter.x,
        measuredCenter.y - predictedCenter.y
    };
    const float positionNis =
        positionNormalizedInnovationSquared(m_kalman, positionInnovation);
    int oruSteps = 0;
    float oruGapMs = 0.0f;
    OruRejectReason oruRejectReason = OruRejectReason::None;
    const bool highQualityMeasurement =
        best->measurementQuality == MeasurementQuality::High;
    const bool reobservedAfterMiss = highQualityMeasurement && m_missedFrames > 0;
    bool oruApplied = false;
    if (!highQualityMeasurement) {
        oruRejectReason = OruRejectReason::NotHighConfidence;
    } else if (!reobservedAfterMiss) {
        oruRejectReason = OruRejectReason::NoExplicitMiss;
    } else {
        oruApplied = applyObservedReUpdate(
            best->box, dt, oruSteps, oruGapMs, oruRejectReason);
    }
    if (!oruApplied) {
        correct(best->box);
    }
    const cv::Rect2f estimatedBox = stateToBox(m_kalman.statePost);
    const cv::Point2f estimatedAimPoint = aimPointForBox(
        estimatedBox, m_aimAtHead);
    const cv::Point2f filteredVelocity =
        highQualityMeasurement && !reobservedAfterMiss
        ? limitedVelocity(cv::Point2f{
              m_kalman.statePost.at<float>(4, 0),
              m_kalman.statePost.at<float>(5, 0)
          })
        : cv::Point2f{};

    if (highQualityMeasurement) {
        m_lastBox = best->box;
        m_lastAimPoint = best->aimPoint;
        m_hasLastAimPoint = true;
        m_lastAssociationScore = best->score;
    }
    m_missedFrames = 0;
    const auto selectedTracklet = std::find_if(
        m_tracklets.begin(), m_tracklets.end(),
        [&](const CandidateTracklet &tracklet) {
            return tracklet.id == m_selectedTrackletId;
        });
    m_missedSeconds = highQualityMeasurement || selectedTracklet == m_tracklets.end()
        ? 0.0
        : std::max(
              0.0, m_trackerTimeSeconds - selectedTracklet->lastHighObservationSeconds);
    m_pendingObservationIntervals.clear();
    if (highQualityMeasurement) {
        saveObservedKalmanState(best->box);
        ++m_observedFrames;
    }
    m_lockState = LockState::Locked;

    result.hasTarget = true;
    result.observedThisFrame = true;
    result.trackId = m_trackId;
    result.lockState = m_lockState;
    result.box = estimatedBox;
    result.rawBox = best->box;
    result.aimPoint = estimatedAimPoint;
    result.rawAimPoint = best->aimPoint;
    result.predictedAimPoint = predictedAimPoint;
    result.targetVelocityPxS = filteredVelocity;
    result.targetSpeedPxS = std::hypot(filteredVelocity.x, filteredVelocity.y);
    result.measurementResidualPx = measurementResidual;
    result.detectionConfidence = best->confidence;
    result.innovation = positionInnovation;
    result.positionNis = positionNis;
    result.oruApplied = oruApplied;
    result.oruSteps = oruSteps;
    result.oruGapMs = oruGapMs;
    result.oruRejectReason = oruRejectReason;
    result.associationScore = best->score;
    result.associationVisible = true;
    result.selectionVisible = best->selectionVisible;
    result.measurementQuality = best->measurementQuality;
    result.associationStage = best->associationStage;
    result.lowConfidenceMatch = !highQualityMeasurement;
    result.associationCost = best->matchCost;
    result.associationSecondBestMargin = best->secondBestMargin;
    result.crowdMode = crowdMode;
    result.trackSwitchCount = m_trackSwitchCount;
    result.trackObservations = m_observedFrames;
    result.missedSeconds = m_missedSeconds;
    fillSelectionDiagnostics(TargetSelectionReason::None, 0, 0, 0.0f);
    return result;
}

std::string toString(const LockState lockState) {
    switch (lockState) {
        case LockState::Searching: return "searching";
        case LockState::Locked: return "locked";
        case LockState::Lost: return "lost";
        default: return "searching";
    }
}

std::string toString(const AimRegionState state) {
    switch (state) {
        case AimRegionState::Searching: return "searching";
        case AimRegionState::Body: return "body";
        case AimRegionState::HeadFallback: return "head_fallback";
        default: return "searching";
    }
}

std::string activeAimRegionName(const AimRegionState state) {
    switch (state) {
        case AimRegionState::Body: return "body";
        case AimRegionState::HeadFallback: return "head";
        case AimRegionState::Searching:
        default: return "none";
    }
}

std::string toString(const AimRegionSwitchReason reason) {
    switch (reason) {
        case AimRegionSwitchReason::LegacyExact: return "legacy_exact";
        case AimRegionSwitchReason::InitialBody: return "initial_body";
        case AimRegionSwitchReason::InitialHeadOnly: return "initial_head_only";
        case AimRegionSwitchReason::BodyMissing: return "body_missing";
        case AimRegionSwitchReason::BodyRecovered: return "body_recovered";
        case AimRegionSwitchReason::AmbiguousPairHold:
            return "ambiguous_pair_hold";
        case AimRegionSwitchReason::TargetChanged: return "target_changed";
        case AimRegionSwitchReason::ConfigChanged: return "config_changed";
        case AimRegionSwitchReason::None:
        default: return "none";
    }
}

std::string toString(const AssistState assistState) {
    switch (assistState) {
        case AssistState::Idle: return "idle";
        case AssistState::Active: return "active";
        case AssistState::Coasting: return "coasting";
        case AssistState::Stale: return "stale";
        case AssistState::Unstable: return "unstable";
        default: return "idle";
    }
}

std::string toString(const TargetSelectionState state) {
    switch (state) {
        case TargetSelectionState::Searching: return "searching";
        case TargetSelectionState::LockedClear: return "locked_clear";
        case TargetSelectionState::OcclusionPending: return "occlusion_pending";
        case TargetSelectionState::SuccessorPending: return "successor_pending";
        case TargetSelectionState::IdentityAmbiguous: return "identity_ambiguous";
        default: return "searching";
    }
}

std::string toString(const TargetSelectionReason reason) {
    switch (reason) {
        case TargetSelectionReason::None: return "none";
        case TargetSelectionReason::InitialAcquire: return "initial_acquire";
        case TargetSelectionReason::OcclusionHandoff: return "occlusion_handoff";
        case TargetSelectionReason::TargetDisappearedSuccessor:
            return "target_disappeared_successor";
        default: return "none";
    }
}

std::string toString(const ObserverMeasurementStatus status) {
    switch (status) {
        case ObserverMeasurementStatus::Initialized: return "initialized";
        case ObserverMeasurementStatus::Accepted: return "accepted";
        case ObserverMeasurementStatus::InvalidInput: return "invalid_input";
        case ObserverMeasurementStatus::NonMonotonicTimestamp:
            return "non_monotonic_timestamp";
        case ObserverMeasurementStatus::GeometryRejected:
            return "geometry_rejected";
        default: return "uninitialized";
    }
}

std::string toString(const MeasurementQuality quality) {
    switch (quality) {
        case MeasurementQuality::High: return "high";
        case MeasurementQuality::Low: return "low";
        case MeasurementQuality::Predicted: return "predicted";
        default: return "predicted";
    }
}

std::string toString(const AssociationStage stage) {
    switch (stage) {
        case AssociationStage::HighConfidence: return "high_confidence";
        case AssociationStage::LowConfidence: return "low_confidence";
        case AssociationStage::None: return "none";
        default: return "none";
    }
}

std::string toString(const TrackingRejectReason reason) {
    switch (reason) {
        case TrackingRejectReason::CostTooHigh: return "cost_too_high";
        case TrackingRejectReason::MarginTooSmall: return "margin_too_small";
        case TrackingRejectReason::TrackUnconfirmed: return "track_unconfirmed";
        case TrackingRejectReason::LastHighTooOld: return "last_high_too_old";
        case TrackingRejectReason::CandidateAlreadyUsed:
            return "candidate_already_used";
        case TrackingRejectReason::IdentityAmbiguous:
            return "identity_ambiguous";
        case TrackingRejectReason::OutsideSpatialGate:
            return "outside_spatial_gate";
        case TrackingRejectReason::OutsideSizeGate:
            return "outside_size_gate";
        case TrackingRejectReason::LowCandidateForbiddenAction:
            return "low_candidate_forbidden_action";
        case TrackingRejectReason::None: return "none";
        default: return "none";
    }
}

std::string toString(const OruRejectReason reason) {
    switch (reason) {
        case OruRejectReason::NoReobservation: return "no_reobservation";
        case OruRejectReason::NoExplicitMiss: return "no_explicit_miss";
        case OruRejectReason::NotHighConfidence: return "not_high_confidence";
        case OruRejectReason::GapTooLarge: return "gap_too_large";
        case OruRejectReason::IdentityAmbiguous: return "identity_ambiguous";
        case OruRejectReason::GeometryRejected: return "geometry_rejected";
        case OruRejectReason::StateUnavailable: return "state_unavailable";
        case OruRejectReason::InvalidTimeSequence:
            return "invalid_time_sequence";
        case OruRejectReason::ReplayFailed: return "replay_failed";
        case OruRejectReason::None: return "none";
        default: return "none";
    }
}

AssistDecision decideAssist(const double targetAgeMs,
                            const double targetErrorPx,
                            const bool hasTarget,
                            const bool observedThisFrame,
                            const int missedFrames,
                            const float targetSpeedPxS,
                            const bool observerMeasurementAccepted,
                            const bool signFlip,
                            const std::string &backend) {
    (void)signFlip;
    if (!hasTarget || !std::isfinite(targetAgeMs) || !std::isfinite(targetErrorPx)) return {};

    const bool gpuBackend = backend == "gpu";
    const float speedFactor = nonnegativeRatio(
        targetSpeedPxS, configFloat("motion.fast_target_speed"));
    const double normalLimit = gpuBackend
        ? configFloat("control.stale_gpu")
        : configFloat("control.stale_cpu");
    const double fastLimit = gpuBackend
        ? configFloat("control.fast_stale_gpu")
        : configFloat("control.fast_stale_cpu");
    const double staleLimit = normalLimit + (fastLimit - normalLimit) * speedFactor;
    if (targetAgeMs < 0.0 || targetAgeMs > staleLimit) {
        return {AssistState::Stale, false, false, true, false};
    }

    if (!observedThisFrame || missedFrames > 0 ||
        !observerMeasurementAccepted) {
        return {AssistState::Unstable, false, false, false, true};
    }

    return {AssistState::Active, true, false, false, false};
}

float computePredictionHorizonMs(const double targetAgeMs) {
    if (!std::isfinite(targetAgeMs)) return 0.0f;
    return std::clamp(
        static_cast<float>(
            targetAgeMs + configFloat("prediction.actuation_delay")),
        0.0f,
        configFloat("prediction.maximum_horizon"));
}

float computeGmcVelocityWeight(const bool valid, const float residualPx) {
    if (!valid || !std::isfinite(residualPx)) return 0.0f;
    const float fullResidual = configFloat("gmc.velocity_full_residual");
    const float zeroResidual = configFloat("gmc.velocity_zero_residual");
    if (residualPx <= fullResidual) return 1.0f;
    if (residualPx >= zeroResidual) return 0.0f;
    if (!(zeroResidual > fullResidual)) return 0.0f;
    return (zeroResidual - residualPx) /
           (zeroResidual - fullResidual);
}

ControllerGainDecision resolveControllerGainDecision(
    const bool snapshotCurrent,
    const bool allowMouse,
    const bool hasTarget,
    const bool associationVisible,
    const bool selectionVisible,
    const MeasurementQuality measurementQuality,
    const bool identityAmbiguous,
    const bool observerMeasurementAccepted,
    const double targetErrorPx,
    const float trackAgeMs,
    const bool gmcValid,
    const float gmcResidualPx) {
    ControllerGainDecision result;
    result.gmcVelocityWeight = computeGmcVelocityWeight(
        gmcValid, gmcResidualPx);
    result.highMeasurementEligible =
        snapshotCurrent && allowMouse && hasTarget && associationVisible &&
        selectionVisible && measurementQuality == MeasurementQuality::High &&
        !identityAmbiguous && observerMeasurementAccepted;
    const bool largeError =
        std::isfinite(targetErrorPx) && targetErrorPx > 100.0;
    const bool youngTrack =
        std::isfinite(trackAgeMs) && trackAgeMs >= 0.0f && trackAgeMs < 120.0f;
    result.reacquireGainEnabled =
        result.highMeasurementEligible && (largeError || youngTrack);
    result.fireGainEligible =
        result.highMeasurementEligible && result.gmcVelocityWeight > 0.0f;
    return result;
}

bool shouldResetControlForTrack(const int cachedTrackId,
                                const int incomingTrackId) {
    return incomingTrackId > 0 && incomingTrackId != cachedTrackId;
}

bool consumeAimAnchorRevision(
    const std::uint64_t incomingRevision,
    std::uint64_t &consumedRevision) noexcept {
    if (incomingRevision == 0 || incomingRevision <= consumedRevision) {
        return false;
    }
    consumedRevision = incomingRevision;
    return true;
}

bool isInferenceGenerationCurrent(
    const std::uint64_t inferenceGeneration,
    const std::uint64_t currentGeneration,
    const bool paused,
    const bool shutdownRequested) {
    return inferenceGeneration == currentGeneration &&
           !paused &&
           !shutdownRequested;
}

bool isAimSnapshotGenerationCurrent(
    const AimSnapshot &snapshot,
    const std::uint64_t currentGeneration) {
    return snapshot.resetToken == currentGeneration;
}
