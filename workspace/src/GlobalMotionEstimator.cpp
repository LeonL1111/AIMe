/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "GlobalMotionEstimator.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <utility>

#include <opencv2/calib3d.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/video/tracking.hpp>

namespace {
constexpr int PROCESS_SIZE = aimer::global_motion_contract::processSize;
constexpr int SOURCE_SIZE = aimer::global_motion_contract::sourceSize;
constexpr float PROCESS_SCALE = aimer::global_motion_contract::processScale;
constexpr float SOURCE_SCALE = aimer::global_motion_contract::sourceScale;
constexpr int GRID_SIZE = 4;
constexpr int FEATURES_PER_CELL = 10;
constexpr int MAX_FEATURES = GRID_SIZE * GRID_SIZE * FEATURES_PER_CELL;
constexpr int MIN_INLIERS = 24;
constexpr float MIN_INLIER_RATIO = 0.55f;
constexpr int MIN_COVERED_CELLS = 6;
constexpr float MAX_MEDIAN_RESIDUAL_PX = 1.5f;
constexpr float MAX_P90_RESIDUAL_PX = 3.0f;
constexpr float MAX_FB_ERROR_PROCESS_PX =
    aimer::global_motion_contract::maxForwardBackwardErrorProcessPx;
constexpr float MAX_ROTATION_DEGREES = 2.0f;
constexpr float MIN_SCALE = 0.98f;
constexpr float MAX_SCALE = 1.02f;
constexpr float MAX_REFERENCE_MOTION_PX = 160.0f;
constexpr double MAX_PAIR_INTERVAL_SECONDS = 0.075;

struct GmcTuning {
    int sourceSize{SOURCE_SIZE};
    int processSize{PROCESS_SIZE};
    float processScale{PROCESS_SCALE};
    float sourceScale{SOURCE_SCALE};
    int gridSize{GRID_SIZE};
    int featuresPerCell{FEATURES_PER_CELL};
    int maxFeatures{MAX_FEATURES};
    int minimumInliers{MIN_INLIERS};
    float minimumInlierRatio{MIN_INLIER_RATIO};
    int minimumCoveredGridCells{MIN_COVERED_CELLS};
    float maxMedianResidual{MAX_MEDIAN_RESIDUAL_PX};
    float maxP90Residual{MAX_P90_RESIDUAL_PX};
    float maxForwardBackwardError{MAX_FB_ERROR_PROCESS_PX};
    float maxRotation{MAX_ROTATION_DEGREES};
    float minScale{MIN_SCALE};
    float maxScale{MAX_SCALE};
    float maximumReferenceMotion{MAX_REFERENCE_MOTION_PX};
    double maximumPairIntervalSeconds{MAX_PAIR_INTERVAL_SECONDS};
    float ransacReprojectionThreshold{1.5f};
};

[[nodiscard]] GmcTuning currentGmcTuning() {
    const auto &config = aimer::activeTrackingConfig();
    GmcTuning tuning;
    tuning.sourceSize = static_cast<int>(config.integer("gmc.source_size"));
    tuning.processSize = static_cast<int>(config.integer("gmc.process_size"));
    tuning.processScale = static_cast<float>(config.floating("gmc.process_scale"));
    tuning.sourceScale = static_cast<float>(config.floating("gmc.source_scale"));
    tuning.gridSize = static_cast<int>(config.integer("gmc.grid_size"));
    tuning.featuresPerCell = static_cast<int>(config.integer("gmc.features_per_cell"));
    tuning.maxFeatures = static_cast<int>(config.integer("gmc.max_features"));
    tuning.minimumInliers = static_cast<int>(config.integer("gmc.minimum_inliers"));
    tuning.minimumInlierRatio = static_cast<float>(config.floating("gmc.minimum_inlier_ratio"));
    tuning.minimumCoveredGridCells = static_cast<int>(
        config.integer("gmc.minimum_covered_grid_cells"));
    tuning.maxMedianResidual = static_cast<float>(
        config.floating("gmc.max_median_residual"));
    tuning.maxP90Residual = static_cast<float>(config.floating("gmc.max_p90_residual"));
    tuning.maxForwardBackwardError = static_cast<float>(
        config.floating("gmc.max_forward_backward_error"));
    tuning.maxRotation = static_cast<float>(config.floating("gmc.max_rotation"));
    tuning.minScale = static_cast<float>(config.floating("gmc.min_scale"));
    tuning.maxScale = static_cast<float>(config.floating("gmc.max_scale"));
    tuning.maximumReferenceMotion = static_cast<float>(
        config.floating("gmc.maximum_reference_motion"));
    tuning.maximumPairIntervalSeconds =
        config.floating("gmc.maximum_pair_interval") / 1000.0;
    tuning.ransacReprojectionThreshold = static_cast<float>(
        config.floating("gmc.ransac_reprojection_threshold"));

    if (tuning.sourceSize != SOURCE_SIZE || tuning.processSize != PROCESS_SIZE ||
        std::abs(tuning.processScale - PROCESS_SCALE) > 1.0e-6f ||
        std::abs(tuning.sourceScale - SOURCE_SCALE) > 1.0e-6f) {
        throw std::runtime_error("GMC fixed contract differs from the native model contract");
    }
    if (tuning.gridSize < 0 || tuning.featuresPerCell < 0 ||
        tuning.maxFeatures < 0 ||
        tuning.maxFeatures != tuning.gridSize * tuning.gridSize * tuning.featuresPerCell) {
        throw std::runtime_error("invalid runtime GMC feature capacity");
    }
    return tuning;
}

[[nodiscard]] double elapsedMilliseconds(
    const std::chrono::steady_clock::time_point begin,
    const std::chrono::steady_clock::time_point end) {
    return std::chrono::duration<double, std::milli>(end - begin).count();
}

[[nodiscard]] cv::Rect expandedBox(const cv::Rect2f &box,
                                   const GmcTuning &tuning) {
    const float expansion = std::max(12.0f, std::max(box.width, box.height) * 0.15f);
    const float left = std::clamp((box.x - expansion) * tuning.processScale,
                                  0.0f, static_cast<float>(tuning.processSize));
    const float top = std::clamp((box.y - expansion) * tuning.processScale,
                                 0.0f, static_cast<float>(tuning.processSize));
    const float right = std::clamp((box.x + box.width + expansion) * tuning.processScale,
                                   0.0f, static_cast<float>(tuning.processSize));
    const float bottom = std::clamp((box.y + box.height + expansion) * tuning.processScale,
                                    0.0f, static_cast<float>(tuning.processSize));
    const int x = static_cast<int>(std::floor(left));
    const int y = static_cast<int>(std::floor(top));
    const int width = std::max(0, static_cast<int>(std::ceil(right)) - x);
    const int height = std::max(0, static_cast<int>(std::ceil(bottom)) - y);
    return {x, y, width, height};
}

void excludeBoxes(cv::Mat &mask, const std::vector<cv::Rect2f> &boxes,
                  const GmcTuning &tuning) {
    for (const cv::Rect2f &box : boxes) {
        const cv::Rect region = expandedBox(box, tuning) &
            cv::Rect(0, 0, mask.cols, mask.rows);
        if (region.area() > 0) mask(region).setTo(0);
    }
}

[[nodiscard]] bool pointInExpandedBox(
    const cv::Point2f &sourcePoint,
    const std::vector<cv::Rect2f> &boxes,
    const GmcTuning &tuning) {
    const cv::Point2f point = sourcePoint * tuning.processScale;
    for (const cv::Rect2f &box : boxes) {
        if (expandedBox(box, tuning).contains(point)) return true;
    }
    return false;
}

[[nodiscard]] float percentile(std::vector<float> values, const float fraction) {
    if (values.empty()) return 0.0f;
    const std::size_t index = std::min(
        values.size() - 1,
        static_cast<std::size_t>(std::floor(
            std::clamp(fraction, 0.0f, 1.0f) *
            static_cast<float>(values.size() - 1))));
    std::nth_element(values.begin(), values.begin() + index, values.end());
    return values[index];
}

[[nodiscard]] float robustVariance(const std::vector<float> &residuals) {
    if (residuals.empty()) return 1.0f;
    const float median = percentile(residuals, 0.5f);
    std::vector<float> deviations;
    deviations.reserve(residuals.size());
    for (const float residual : residuals) {
        deviations.push_back(std::abs(residual - median));
    }
    const float sigma = 1.4826f * percentile(std::move(deviations), 0.5f);
    return std::max(0.25f, sigma * sigma);
}

[[nodiscard]] cv::Point2f transformPoint(const cv::Matx23f &transform,
                                         const cv::Point2f &point) {
    return {
        transform(0, 0) * point.x + transform(0, 1) * point.y + transform(0, 2),
        transform(1, 0) * point.x + transform(1, 1) * point.y + transform(1, 2)
    };
}

struct TransformQuality {
    std::vector<unsigned char> inlierMask;
    std::vector<float> residuals;
    std::vector<float> residualX;
    std::vector<float> residualY;
    int coveredCells{0};
};

[[nodiscard]] TransformQuality evaluateTransform(
    const std::vector<cv::Point2f> &referencePoints,
    const std::vector<cv::Point2f> &currentPoints,
    const cv::Matx23f &transform,
    std::vector<unsigned char> inlierMask,
    const GmcTuning &tuning) {
    TransformQuality quality;
    quality.inlierMask = std::move(inlierMask);
    std::vector<bool> covered(static_cast<std::size_t>(
        tuning.gridSize * tuning.gridSize), false);
    for (std::size_t index = 0; index < referencePoints.size(); ++index) {
        if (index >= quality.inlierMask.size() || quality.inlierMask[index] == 0) continue;
        const cv::Point2f predicted = transformPoint(transform, referencePoints[index]);
        const cv::Point2f residual = currentPoints[index] - predicted;
        quality.residuals.push_back(std::hypot(residual.x, residual.y));
        quality.residualX.push_back(residual.x);
        quality.residualY.push_back(residual.y);
        const int cellX = std::clamp(
            static_cast<int>(referencePoints[index].x * tuning.gridSize /
                             tuning.sourceSize),
            0, tuning.gridSize - 1);
        const int cellY = std::clamp(
            static_cast<int>(referencePoints[index].y * tuning.gridSize /
                             tuning.sourceSize),
            0, tuning.gridSize - 1);
        covered[static_cast<std::size_t>(cellY * tuning.gridSize + cellX)] = true;
    }
    quality.coveredCells = static_cast<int>(std::count(covered.begin(), covered.end(), true));
    return quality;
}

[[nodiscard]] bool qualityPasses(const GlobalMotionResult &result,
                                 const GmcTuning &tuning) {
    return result.inlierCount >= tuning.minimumInliers &&
           result.inlierRatio >= tuning.minimumInlierRatio &&
           result.coveredGridCells >= tuning.minimumCoveredGridCells &&
           result.medianResidualPx <= tuning.maxMedianResidual &&
           result.p90ResidualPx <= tuning.maxP90Residual &&
           std::abs(result.rotationDegrees) <= tuning.maxRotation &&
           result.scale >= tuning.minScale && result.scale <= tuning.maxScale &&
           std::hypot(result.motionAtReference.x, result.motionAtReference.y) <=
               tuning.maximumReferenceMotion;
}

void fillQuality(GlobalMotionResult &result,
                 const TransformQuality &quality,
                 const std::size_t totalPoints,
                 const GmcTuning &tuning) {
    result.inlierCount = static_cast<int>(quality.residuals.size());
    result.inlierRatio = totalPoints > 0
        ? static_cast<float>(result.inlierCount) / static_cast<float>(totalPoints)
        : 0.0f;
    result.coveredGridCells = quality.coveredCells;
    result.coverageRatio = static_cast<float>(quality.coveredCells) /
                           static_cast<float>(tuning.gridSize * tuning.gridSize);
    result.medianResidualPx = percentile(quality.residuals, 0.5f);
    result.p90ResidualPx = percentile(quality.residuals, 0.9f);
    result.motionVarianceX = robustVariance(quality.residualX);
    result.motionVarianceY = robustVariance(quality.residualY);
}
} // namespace

void GlobalMotionEstimator::reset() {
    m_previousGray.release();
    m_previousSequence = 0;
    m_previousTime = {};
    m_previousSignature = {};
    m_hasPrevious = false;
}

PreparedGlobalMotion GlobalMotionEstimator::prepare(
    const cv::Mat &frame,
    const std::uint64_t captureSequence,
    const std::chrono::steady_clock::time_point captureTime,
    const GlobalMotionFrameSignature &signature,
    const std::vector<cv::Rect2f> &referenceTargetBoxes) {
    const auto begin = std::chrono::steady_clock::now();
    const GmcTuning tuning = currentGmcTuning();
    PreparedGlobalMotion prepared;
    prepared.referenceSequence = m_previousSequence;
    prepared.captureSequence = captureSequence;
    prepared.referenceTime = m_previousTime;
    prepared.captureTime = captureTime;

    if (frame.empty() || frame.cols != tuning.sourceSize ||
        frame.rows != tuning.sourceSize) {
        reset();
        prepared.preparationMs = elapsedMilliseconds(begin, std::chrono::steady_clock::now());
        return prepared;
    }

    cv::Mat gray;
    cv::cvtColor(frame, gray, cv::COLOR_BGR2GRAY);

    const bool featureExtractionEnabled =
        tuning.gridSize > 0 && tuning.featuresPerCell > 0 &&
        tuning.maxFeatures > 0;
    const bool pairValid = featureExtractionEnabled && m_hasPrevious &&
        captureSequence == m_previousSequence + 1 &&
        captureTime > m_previousTime &&
        std::chrono::duration<double>(captureTime - m_previousTime).count() <=
            tuning.maximumPairIntervalSeconds &&
        signature == m_previousSignature;

    if (pairValid) {
        cv::Mat mask(tuning.processSize, tuning.processSize, CV_8UC1, cv::Scalar(255));
        mask(cv::Rect(0, static_cast<int>(tuning.processSize * 0.72f),
                      tuning.processSize,
                      tuning.processSize - static_cast<int>(tuning.processSize * 0.72f)))
            .setTo(0);
        excludeBoxes(mask, referenceTargetBoxes, tuning);

        std::vector<cv::Point2f> referenceProcess;
        referenceProcess.reserve(static_cast<std::size_t>(tuning.maxFeatures));
        const int cellSize = std::max(1, tuning.processSize / tuning.gridSize);
        for (int gridY = 0; gridY < tuning.gridSize; ++gridY) {
            for (int gridX = 0; gridX < tuning.gridSize; ++gridX) {
                const cv::Rect cell(gridX * cellSize, gridY * cellSize,
                                    std::min(cellSize, tuning.processSize - gridX * cellSize),
                                    std::min(cellSize, tuning.processSize - gridY * cellSize));
                if (cell.width <= 0 || cell.height <= 0) continue;
                std::vector<cv::Point2f> cellPoints;
                cv::goodFeaturesToTrack(
                    m_previousGray(cell), cellPoints, tuning.featuresPerCell,
                    0.01, 7.0, mask(cell));
                for (cv::Point2f point : cellPoints) {
                    point.x += static_cast<float>(cell.x);
                    point.y += static_cast<float>(cell.y);
                    referenceProcess.push_back(point);
                }
            }
        }

        const std::size_t requiredInliers = static_cast<std::size_t>(
            std::max(1, tuning.minimumInliers));
        if (referenceProcess.size() >= requiredInliers) {
            std::vector<cv::Point2f> currentProcess;
            std::vector<unsigned char> forwardStatus;
            std::vector<float> forwardError;
            cv::calcOpticalFlowPyrLK(
                m_previousGray, gray, referenceProcess, currentProcess,
                forwardStatus, forwardError, cv::Size(21, 21), 3,
                cv::TermCriteria(cv::TermCriteria::COUNT | cv::TermCriteria::EPS,
                                 30, 0.01));

            std::vector<cv::Point2f> reverseProcess;
            std::vector<unsigned char> reverseStatus;
            std::vector<float> reverseError;
            cv::calcOpticalFlowPyrLK(
                gray, m_previousGray, currentProcess, reverseProcess,
                reverseStatus, reverseError, cv::Size(21, 21), 3,
                cv::TermCriteria(cv::TermCriteria::COUNT | cv::TermCriteria::EPS,
                                 30, 0.01));

            for (std::size_t index = 0; index < referenceProcess.size(); ++index) {
                if (index >= forwardStatus.size() || index >= reverseStatus.size() ||
                    forwardStatus[index] == 0 || reverseStatus[index] == 0) {
                    continue;
                }
                if (cv::norm(referenceProcess[index] - reverseProcess[index]) >
                    tuning.maxForwardBackwardError) {
                    continue;
                }
                const cv::Point2f reference = referenceProcess[index] * tuning.sourceScale;
                const cv::Point2f current = currentProcess[index] * tuning.sourceScale;
                if (!std::isfinite(current.x) || !std::isfinite(current.y) ||
                    current.x < 0.0f || current.x >= tuning.sourceSize ||
                    current.y < 0.0f || current.y >= tuning.sourceSize) {
                    continue;
                }
                prepared.referencePoints.push_back(reference);
                prepared.currentPoints.push_back(current);
            }
            prepared.pairValid = prepared.referencePoints.size() >= requiredInliers;
        }
    }

    m_previousGray = std::move(gray);
    m_previousSequence = captureSequence;
    m_previousTime = captureTime;
    m_previousSignature = signature;
    m_hasPrevious = true;
    prepared.preparationMs = elapsedMilliseconds(begin, std::chrono::steady_clock::now());
    return prepared;
}

GlobalMotionResult GlobalMotionEstimator::finalize(
    PreparedGlobalMotion prepared,
    const std::vector<cv::Rect2f> &currentTargetBoxes,
    const cv::Point2f &referenceTargetPoint) {
    const auto begin = std::chrono::steady_clock::now();
    const GmcTuning tuning = currentGmcTuning();
    GlobalMotionResult result;
    result.referenceSequence = prepared.referenceSequence;
    result.captureSequence = prepared.captureSequence;
    if (!prepared.pairValid) {
        result.elapsedMs = prepared.preparationMs +
            elapsedMilliseconds(begin, std::chrono::steady_clock::now());
        return result;
    }

    std::vector<cv::Point2f> referencePoints;
    std::vector<cv::Point2f> currentPoints;
    referencePoints.reserve(prepared.referencePoints.size());
    currentPoints.reserve(prepared.currentPoints.size());
    for (std::size_t index = 0; index < prepared.referencePoints.size(); ++index) {
        if (pointInExpandedBox(prepared.currentPoints[index], currentTargetBoxes, tuning)) continue;
        if (prepared.currentPoints[index].y >= tuning.sourceSize * 0.72f) continue;
        referencePoints.push_back(prepared.referencePoints[index]);
        currentPoints.push_back(prepared.currentPoints[index]);
    }
    const std::size_t requiredInliers = static_cast<std::size_t>(
        std::max(1, tuning.minimumInliers));
    if (referencePoints.size() < requiredInliers) {
        result.elapsedMs = prepared.preparationMs +
            elapsedMilliseconds(begin, std::chrono::steady_clock::now());
        return result;
    }

    cv::Mat ransacMask;
    const cv::Mat affine = cv::estimateAffinePartial2D(
        referencePoints, currentPoints, ransacMask, cv::RANSAC,
        std::max(tuning.ransacReprojectionThreshold, 1.0e-6f),
        2000, 0.995, 10);
    if (!affine.empty() && affine.rows == 2 && affine.cols == 3) {
        cv::Mat affineFloat;
        affine.convertTo(affineFloat, CV_32F);
        result.transform = {
            affineFloat.at<float>(0, 0), affineFloat.at<float>(0, 1),
            affineFloat.at<float>(0, 2), affineFloat.at<float>(1, 0),
            affineFloat.at<float>(1, 1), affineFloat.at<float>(1, 2)
        };
        std::vector<unsigned char> mask(referencePoints.size(), 0);
        for (std::size_t index = 0; index < mask.size(); ++index) {
            mask[index] = ransacMask.at<unsigned char>(static_cast<int>(index), 0);
        }
        const TransformQuality quality = evaluateTransform(
            referencePoints, currentPoints, result.transform, std::move(mask), tuning);
        result.mode = GlobalMotionMode::PartialAffine;
        result.scale = std::hypot(result.transform(0, 0), result.transform(1, 0));
        result.rotationDegrees = std::atan2(
            result.transform(1, 0), result.transform(0, 0)) *
            180.0f / std::numbers::pi_v<float>;
        result.motionAtReference =
            transformPoint(result.transform, referenceTargetPoint) - referenceTargetPoint;
        fillQuality(result, quality, referencePoints.size(), tuning);
        result.valid = qualityPasses(result, tuning);
    }

    if (!result.valid) {
        std::vector<float> deltaX;
        std::vector<float> deltaY;
        deltaX.reserve(referencePoints.size());
        deltaY.reserve(referencePoints.size());
        for (std::size_t index = 0; index < referencePoints.size(); ++index) {
            deltaX.push_back(currentPoints[index].x - referencePoints[index].x);
            deltaY.push_back(currentPoints[index].y - referencePoints[index].y);
        }
        const float medianX = percentile(deltaX, 0.5f);
        const float medianY = percentile(deltaY, 0.5f);
        const cv::Matx23f translation{
            1.0f, 0.0f, medianX,
            0.0f, 1.0f, medianY
        };
        std::vector<unsigned char> mask(referencePoints.size(), 0);
        for (std::size_t index = 0; index < referencePoints.size(); ++index) {
            const cv::Point2f residual = currentPoints[index] -
                transformPoint(translation, referencePoints[index]);
            mask[index] = std::hypot(residual.x, residual.y) <=
                          tuning.maxP90Residual ? 1 : 0;
        }
        const TransformQuality quality = evaluateTransform(
            referencePoints, currentPoints, translation, std::move(mask), tuning);
        result.transform = translation;
        result.mode = GlobalMotionMode::MedianTranslation;
        result.scale = 1.0f;
        result.rotationDegrees = 0.0f;
        result.motionAtReference = {medianX, medianY};
        fillQuality(result, quality, referencePoints.size(), tuning);
        result.valid = qualityPasses(result, tuning);
    }

    if (!result.valid) result.mode = GlobalMotionMode::Invalid;
    result.elapsedMs = prepared.preparationMs +
        elapsedMilliseconds(begin, std::chrono::steady_clock::now());
    return result;
}

GlobalMotionWorker::GlobalMotionWorker()
    : m_thread([this](const std::stop_token stopToken) { run(stopToken); }) {}

GlobalMotionWorker::~GlobalMotionWorker() {
    m_thread.request_stop();
    m_condition.notify_all();
}

void GlobalMotionWorker::reset() {
    std::scoped_lock lock(m_mutex);
    if (m_task.has_value()) {
        throw std::logic_error("cannot reset global motion worker with an active task");
    }
    m_completed.reset();
    m_resetBeforeNext = true;
}

void GlobalMotionWorker::submit(
    const cv::Mat &frame,
    const std::uint64_t captureSequence,
    const std::chrono::steady_clock::time_point captureTime,
    const GlobalMotionFrameSignature &signature,
    std::vector<cv::Rect2f> referenceTargetBoxes,
    aimer::TrackingConfigSnapshotPtr configSnapshot) {
    std::scoped_lock lock(m_mutex);
    if (m_task.has_value() || m_completed.has_value()) {
        throw std::logic_error("global motion worker accepts only one in-flight frame");
    }
    Task task;
    task.frame = frame;
    task.captureSequence = captureSequence;
    task.captureTime = captureTime;
    task.signature = signature;
    task.referenceTargetBoxes = std::move(referenceTargetBoxes);
    task.configSnapshot = configSnapshot ? std::move(configSnapshot)
                                         : aimer::activeTrackingConfigSnapshot();
    task.resetBefore = std::exchange(m_resetBeforeNext, false);
    m_task = std::move(task);
    m_condition.notify_all();
}

PreparedGlobalMotion GlobalMotionWorker::wait(const std::uint64_t captureSequence) {
    std::unique_lock lock(m_mutex);
    m_condition.wait(lock, m_thread.get_stop_token(), [&] {
        return m_completed.has_value();
    });
    if (!m_completed.has_value()) {
        throw std::runtime_error("global motion worker stopped before producing a result");
    }
    Completed completed = std::move(*m_completed);
    m_completed.reset();
    if (completed.captureSequence != captureSequence) {
        throw std::runtime_error("global motion worker returned an unexpected frame sequence");
    }
    if (completed.error) std::rethrow_exception(completed.error);
    return std::move(completed.prepared);
}

void GlobalMotionWorker::run(const std::stop_token stopToken) {
    GlobalMotionEstimator estimator;
    while (!stopToken.stop_requested()) {
        Task task;
        {
            std::unique_lock lock(m_mutex);
            m_condition.wait(lock, stopToken, [&] { return m_task.has_value(); });
            if (stopToken.stop_requested()) break;
            task = std::move(*m_task);
            m_task.reset();
        }

        Completed completed;
        completed.captureSequence = task.captureSequence;
        try {
            aimer::TrackingConfigScope configScope(std::move(task.configSnapshot));
            if (task.resetBefore) estimator.reset();
            completed.prepared = estimator.prepare(
                task.frame, task.captureSequence, task.captureTime,
                task.signature, task.referenceTargetBoxes);
        } catch (...) {
            completed.error = std::current_exception();
        }

        {
            std::scoped_lock lock(m_mutex);
            m_completed = std::move(completed);
        }
        m_condition.notify_all();
    }
}

std::string toString(const GlobalMotionMode mode) {
    switch (mode) {
        case GlobalMotionMode::PartialAffine: return "partial_affine";
        case GlobalMotionMode::MedianTranslation: return "median_translation";
        default: return "invalid";
    }
}
