/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#include <opencv2/core.hpp>

#include "TrackingConfig.hpp"

namespace aimer::global_motion_contract {
inline constexpr int sourceSize = 320;
inline constexpr int processSize = 320;
inline constexpr float processScale = 1.0f;
inline constexpr float sourceScale = 1.0f;
inline constexpr float maxForwardBackwardErrorProcessPx = 2.0f;
}

enum class GlobalMotionMode {
    Invalid,
    PartialAffine,
    MedianTranslation
};

struct GlobalMotionFrameSignature {
    int captureLeft{0};
    int captureTop{0};
    int captureWidth{0};
    int captureHeight{0};
    int regionLeft{0};
    int regionTop{0};
    int regionWidth{0};
    int regionHeight{0};

    [[nodiscard]] bool operator==(const GlobalMotionFrameSignature &) const = default;
};

struct PreparedGlobalMotion {
    std::uint64_t referenceSequence{0};
    std::uint64_t captureSequence{0};
    std::chrono::steady_clock::time_point referenceTime{};
    std::chrono::steady_clock::time_point captureTime{};
    std::vector<cv::Point2f> referencePoints;
    std::vector<cv::Point2f> currentPoints;
    bool pairValid{false};
    double preparationMs{0.0};
};

struct GlobalMotionResult {
    bool valid{false};
    GlobalMotionMode mode{GlobalMotionMode::Invalid};
    std::uint64_t referenceSequence{0};
    std::uint64_t captureSequence{0};
    cv::Matx23f transform{1.0f, 0.0f, 0.0f,
                         0.0f, 1.0f, 0.0f};
    cv::Point2f motionAtReference{};
    float rotationDegrees{0.0f};
    float scale{1.0f};
    int inlierCount{0};
    float inlierRatio{0.0f};
    int coveredGridCells{0};
    float coverageRatio{0.0f};
    float medianResidualPx{0.0f};
    float p90ResidualPx{0.0f};
    float motionVarianceX{0.0f};
    float motionVarianceY{0.0f};
    double elapsedMs{0.0};
};

class GlobalMotionEstimator {
public:
    void reset();

    [[nodiscard]] PreparedGlobalMotion prepare(
        const cv::Mat &frame,
        std::uint64_t captureSequence,
        std::chrono::steady_clock::time_point captureTime,
        const GlobalMotionFrameSignature &signature,
        const std::vector<cv::Rect2f> &referenceTargetBoxes);

    [[nodiscard]] static GlobalMotionResult finalize(
        PreparedGlobalMotion prepared,
        const std::vector<cv::Rect2f> &currentTargetBoxes,
        const cv::Point2f &referenceTargetPoint);

private:
    cv::Mat m_previousGray;
    std::uint64_t m_previousSequence{0};
    std::chrono::steady_clock::time_point m_previousTime{};
    GlobalMotionFrameSignature m_previousSignature{};
    bool m_hasPrevious{false};
};

class GlobalMotionWorker {
public:
    GlobalMotionWorker();
    ~GlobalMotionWorker();

    GlobalMotionWorker(const GlobalMotionWorker &) = delete;
    GlobalMotionWorker &operator=(const GlobalMotionWorker &) = delete;

    void reset();
    void submit(const cv::Mat &frame,
                std::uint64_t captureSequence,
                std::chrono::steady_clock::time_point captureTime,
                const GlobalMotionFrameSignature &signature,
                std::vector<cv::Rect2f> referenceTargetBoxes,
                aimer::TrackingConfigSnapshotPtr configSnapshot = {});
    [[nodiscard]] PreparedGlobalMotion wait(std::uint64_t captureSequence);

private:
    struct Task {
        cv::Mat frame;
        std::uint64_t captureSequence{0};
        std::chrono::steady_clock::time_point captureTime{};
        GlobalMotionFrameSignature signature{};
        std::vector<cv::Rect2f> referenceTargetBoxes;
        aimer::TrackingConfigSnapshotPtr configSnapshot;
        bool resetBefore{false};
    };

    struct Completed {
        std::uint64_t captureSequence{0};
        PreparedGlobalMotion prepared;
        std::exception_ptr error;
    };

    void run(std::stop_token stopToken);

    std::mutex m_mutex;
    std::condition_variable_any m_condition;
    std::optional<Task> m_task;
    std::optional<Completed> m_completed;
    bool m_resetBeforeNext{true};
    std::jthread m_thread;
};

[[nodiscard]] std::string toString(GlobalMotionMode mode);
