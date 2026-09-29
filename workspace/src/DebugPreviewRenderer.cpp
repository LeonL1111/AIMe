/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "DebugPreviewRenderer.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <opencv2/imgproc.hpp>

namespace {
constexpr wchar_t WINDOW_NAME[] = L"AIMe - Real-time Preview";
const cv::Scalar COLOR_DETECTION{80, 220, 80};
const cv::Scalar COLOR_ACTIVE{0, 220, 255};
const cv::Scalar COLOR_CENTER{255, 80, 255};
const cv::Scalar COLOR_RAW{40, 40, 255};
const cv::Scalar COLOR_ESTIMATED{255, 220, 40};
const cv::Scalar COLOR_PREDICTED{40, 220, 255};
const cv::Scalar COLOR_RANGE{255, 160, 40};
const cv::Scalar COLOR_BENCH_ACTIVE{80, 255, 255};
const cv::Scalar COLOR_BENCH_IDLE{80, 180, 255};

[[nodiscard]] std::string lockName(const LockState state) {
    switch (state) {
        case LockState::Searching: return "searching";
        case LockState::Locked: return "locked";
        case LockState::Lost: return "lost";
    }
    return "unknown";
}

[[nodiscard]] cv::Point clampPoint(const cv::Point2f point, const cv::Size size) {
    return {
        std::clamp(static_cast<int>(std::lround(point.x)), 0, std::max(0, size.width - 1)),
        std::clamp(static_cast<int>(std::lround(point.y)), 0, std::max(0, size.height - 1))};
}

void drawVector(cv::Mat &image, const cv::Point2f center, const cv::Point2f point,
                const cv::Scalar color) {
    cv::arrowedLine(image, clampPoint(center, image.size()), clampPoint(point, image.size()),
                    color, 1, cv::LINE_AA, 0, 0.18);
    cv::circle(image, clampPoint(point, image.size()), 3, color, -1, cv::LINE_AA);
}

void drawLabel(cv::Mat &image, const std::string &text, const cv::Point origin,
               const cv::Scalar color = {235, 235, 235}) {
    cv::putText(image, text, origin, cv::FONT_HERSHEY_PLAIN, 0.72, {0, 0, 0}, 2,
                cv::LINE_AA);
    cv::putText(image, text, origin, cv::FONT_HERSHEY_PLAIN, 0.72, color, 1,
                cv::LINE_AA);
}

[[nodiscard]] std::string number(const double value, const int precision = 1) {
    std::ostringstream stream;
    stream << std::fixed << std::setprecision(precision) << value;
    return stream.str();
}
} // namespace

std::array<std::string, 2> formatBenchmarkTimestampLines(
    const DebugPreviewSnapshot &snapshot) {
    if (!snapshot.benchmarkTraceActive) return {"BENCH IDLE", ""};
    return {
        "BENCH SID " + std::to_string(snapshot.benchmarkSessionId) +
            " | SEQ " + std::to_string(snapshot.sequenceId),
        "CAP " + std::to_string(snapshot.captureSequence) +
            " | PTS " + number(snapshot.presentationTimeMs, 3) + " ms"
    };
}

std::string formatAimRegionPreviewLabel(const AimSnapshot &snapshot) {
    if (!snapshot.hasTarget) return {};
    switch (snapshot.aimRegionState) {
        case AimRegionState::Body: return "BODY";
        case AimRegionState::HeadFallback: return "HEAD FALLBACK";
        case AimRegionState::Searching: return {};
    }
    return {};
}

cv::Mat renderDebugPreviewFrame(DebugPreviewSnapshot snapshot,
                                const DebugPreviewSettings &settings) {
    cv::Mat image = std::move(snapshot.frame);
    if (image.empty()) return image;
    if (image.channels() == 4) {
        cv::cvtColor(image, image, cv::COLOR_BGRA2BGR);
    } else if (image.channels() == 1) {
        cv::cvtColor(image, image, cv::COLOR_GRAY2BGR);
    }
    if (image.type() != CV_8UC3) image.convertTo(image, CV_8UC3);

    const cv::Point2f center = snapshot.modelCenter;
    if (settings.showDetections) {
        for (const DebugPreviewDetection &detection : snapshot.detections) {
            cv::rectangle(image, detection.box, COLOR_DETECTION, 1, cv::LINE_AA);
            const cv::Point labelPoint{
                std::max(0, static_cast<int>(detection.box.x)),
                std::max(11, static_cast<int>(detection.box.y) - 2)};
            drawLabel(image, "det#" + std::to_string(detection.frameIndex) + " " +
                               detection.className + " " + number(detection.confidence, 2),
                      labelPoint, COLOR_DETECTION);
        }
    }
    if (settings.showActiveTrack && snapshot.aim.trackId > 0 &&
        snapshot.aim.filteredTargetBox.area() > 0.0f) {
        cv::rectangle(image, snapshot.aim.filteredTargetBox, COLOR_ACTIVE, 2, cv::LINE_AA);
        const std::string aimRegionLabel =
            formatAimRegionPreviewLabel(snapshot.aim);
        drawLabel(image, "track#" + std::to_string(snapshot.aim.trackId) +
                           (aimRegionLabel.empty()
                                ? std::string{}
                                : " " + aimRegionLabel),
                  {std::max(0, static_cast<int>(snapshot.aim.filteredTargetBox.x)),
                   std::max(12, static_cast<int>(snapshot.aim.filteredTargetBox.y) + 12)},
                  COLOR_ACTIVE);
    }
    cv::circle(image, clampPoint(center, image.size()), 2, COLOR_CENTER, -1, cv::LINE_AA);
    if (snapshot.aim.hasTarget && settings.showRawAimVector) {
        drawVector(image, center, snapshot.aim.rawAimPoint, COLOR_RAW);
    }
    if (snapshot.aim.hasTarget && settings.showEstimatedAimVector) {
        drawVector(image, center,
                   {center.x + snapshot.aim.pixelDx, center.y + snapshot.aim.pixelDy},
                   COLOR_ESTIMATED);
    }
    if (snapshot.aim.hasTarget && settings.showPredictedAimVector) {
        drawVector(image, center,
                   {center.x + snapshot.aim.predictedPixelDx,
                    center.y + snapshot.aim.predictedPixelDy}, COLOR_PREDICTED);
    }
    if (settings.showAcquisitionRange && snapshot.initialAcquisitionRadiusPx > 0.0f) {
        cv::circle(image, clampPoint(center, image.size()),
                   std::max(1, static_cast<int>(std::lround(snapshot.initialAcquisitionRadiusPx))),
                   COLOR_RANGE, 1, cv::LINE_AA);
    }

    if (settings.showPerformance) {
        const std::vector<std::string> lines{
            "End-to-End + confidence filter, external NMS=off",
            "cap " + number(snapshot.captureFps) + "  inf " + number(snapshot.inferenceFps) +
                "  ctl " + number(snapshot.controlHz, 0) + "Hz",
            "lock " + lockName(snapshot.aim.lockState) + "  track " +
                std::to_string(snapshot.aim.trackId) + "  cand " +
                std::to_string(snapshot.aim.candidateCount),
            "target " + snapshot.aim.targetName + " age " + number(snapshot.aim.trackAgeMs) +
                "ms miss " + std::to_string(snapshot.aim.missedFrames),
            "d " + number(snapshot.aim.pixelDx) + "," + number(snapshot.aim.pixelDy) +
                " v " + number(snapshot.aim.targetSpeedPxS) + "px/s",
            "assoc " + number(snapshot.aim.associationScore, 2) +
                " NIS " + number(snapshot.aim.positionNis, 2) +
                " det " + std::to_string(snapshot.detections.size()),
            "seq " + std::to_string(snapshot.sequenceId) +
                " cap# " + std::to_string(snapshot.captureSequence) +
                (snapshot.paused ? "  PAUSED" : "")};
        int y = 14;
        for (const std::string &line : lines) {
            drawLabel(image, line, {4, y});
            y += 13;
        }
    }
    if (settings.showBenchmarkTimestamp) {
        const int barHeight = std::min(30, image.rows);
        const int barTop = image.rows - barHeight;
        cv::rectangle(image, {0, barTop, image.cols, barHeight},
                      {0, 0, 0}, cv::FILLED);
        const auto lines = formatBenchmarkTimestampLines(snapshot);
        const cv::Scalar color = snapshot.benchmarkTraceActive
            ? COLOR_BENCH_ACTIVE
            : COLOR_BENCH_IDLE;
        if (lines[1].empty()) {
            drawLabel(image, lines[0], {4, barTop + 19}, color);
        } else {
            drawLabel(image, lines[0], {4, barTop + 12}, color);
            drawLabel(image, lines[1], {4, barTop + 26}, color);
        }
    }
    return image;
}

DebugPreviewRenderer::DebugPreviewRenderer(LatestPreviewSlot &slot,
                                           DebugPreviewRendererHooks hooks)
    : m_slot(slot), m_hooks(std::move(hooks)) {}

void DebugPreviewRenderer::destroyWindowIfOpen() {
    m_window.close();
}

bool DebugPreviewRenderer::enforceCaptureExclusion(
    const bool preferOrderedPlacement, std::string &error) {
    if (!m_window.isOpen()) {
        error = "无法显示实时预览：预览窗口已意外关闭。";
        return false;
    }
    const DesktopRect captureRegion = m_hooks.captureRegion
        ? m_hooks.captureRegion()
        : DesktopRect{};
    if (!captureRegion.valid()) {
        error = "无法显示实时预览：尚未获得有效的桌面捕获区域。";
        return false;
    }
    if (!m_window.ensureOutsideCapture(captureRegion, preferOrderedPlacement)) {
        error = "无法显示实时预览：所有显示器都没有避开捕获区域的合法位置。" +
                m_window.lastPlacementError();
        return false;
    }
    return true;
}

void DebugPreviewRenderer::reportState(
    const DebugPreviewLifecycleState state, const std::string &error) {
    if (m_hooks.reportState) m_hooks.reportState(state, error);
}

void DebugPreviewRenderer::failPreview(const std::string &error) {
    destroyWindowIfOpen();
    if (m_hooks.reportFps) m_hooks.reportFps(0.0);
    if (m_hooks.disablePreview) m_hooks.disablePreview();
    reportState(DebugPreviewLifecycleState::Error, error);
    if (m_hooks.reportError) m_hooks.reportError(error);
}

void DebugPreviewRenderer::notifyWindowClosed() {
    destroyWindowIfOpen();
    if (m_hooks.reportFps) m_hooks.reportFps(0.0);
    if (m_hooks.disablePreview) m_hooks.disablePreview();
    reportState(DebugPreviewLifecycleState::Disabled);
}

void DebugPreviewRenderer::run(const std::stop_token stopToken) {
    std::optional<DebugPreviewSnapshot> pending;
    PreviewFrameScheduler scheduler;
    scheduler.reset(PreviewFrameScheduler::Clock::now());
    std::optional<std::chrono::steady_clock::time_point> captureRegionWaitStarted;
    auto lastRendered = std::chrono::steady_clock::time_point{};
    std::deque<std::chrono::steady_clock::time_point> renders;
    bool hasRenderedFrame = false;
    try {
        while (!stopToken.stop_requested()) {
            const DebugPreviewSettings settings = m_hooks.settings ? m_hooks.settings()
                                                                     : DebugPreviewSettings{};
            if (!settings.enabled) {
                const bool hadOpenWindow = m_window.isOpen();
                pending.reset();
                m_slot.clear();
                destroyWindowIfOpen();
                scheduler.reset(PreviewFrameScheduler::Clock::now());
                captureRegionWaitStarted.reset();
                lastRendered = std::chrono::steady_clock::time_point{};
                renders.clear();
                hasRenderedFrame = false;
                if (m_hooks.reportFps) m_hooks.reportFps(0.0);
                if (hadOpenWindow) {
                    reportState(DebugPreviewLifecycleState::Disabled);
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                continue;
            }

            if (!m_window.isOpen()) {
                reportState(DebugPreviewLifecycleState::Opening);
                const DesktopRect captureRegion = m_hooks.captureRegion
                    ? m_hooks.captureRegion()
                    : DesktopRect{};
                if (!captureRegion.valid()) {
                    const auto now = std::chrono::steady_clock::now();
                    if (!captureRegionWaitStarted.has_value()) {
                        captureRegionWaitStarted = now;
                    }
                    if (now - *captureRegionWaitStarted < std::chrono::seconds(1)) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(10));
                        continue;
                    }
                    failPreview("无法显示实时预览：尚未获得有效的桌面捕获区域。");
                    captureRegionWaitStarted.reset();
                    pending.reset();
                    continue;
                }
                captureRegionWaitStarted.reset();
                const bool created = m_hooks.createWindow
                    ? m_hooks.createWindow(m_window, WINDOW_NAME, {640, 640}, false)
                    : m_window.create(WINDOW_NAME, {640, 640}, false);
                if (!created) {
                    failPreview("无法显示实时预览：创建 640x640 Win32 预览窗口失败。");
                    pending.reset();
                    continue;
                }
                std::string placementError;
                if (!enforceCaptureExclusion(true, placementError)) {
                    failPreview(placementError);
                    pending.reset();
                    continue;
                }
                m_window.showNoActivate();
                m_window.processEvents();
                if (m_window.consumeUserCloseRequest()) {
                    notifyWindowClosed();
                    pending.reset();
                    continue;
                }
                scheduler.reset(PreviewFrameScheduler::Clock::now());
                lastRendered = std::chrono::steady_clock::time_point{};
                renders.clear();
                hasRenderedFrame = false;
                if (m_hooks.reportFps) m_hooks.reportFps(0.0);
                reportState(DebugPreviewLifecycleState::WaitingFrame);
            }

            const auto wait = m_slot.waitAndPop(
                stopToken,
                scheduler.waitTimeout(PreviewFrameScheduler::Clock::now(),
                                       std::chrono::milliseconds(20)));
            if (wait.status == LatestPreviewSlot::WaitStatus::Stopped ||
                wait.status == LatestPreviewSlot::WaitStatus::Closed) break;
            if (wait.snapshot.has_value()) {
                pending = std::move(wait.snapshot);
            }

            m_window.processEvents();
            if (m_window.consumeUserCloseRequest()) {
                notifyWindowClosed();
                pending.reset();
                continue;
            }
            std::string placementError;
            if (!enforceCaptureExclusion(false, placementError)) {
                failPreview(placementError);
                pending.reset();
                continue;
            }
            if (!pending.has_value()) {
                m_window.processEvents();
                if (m_window.consumeUserCloseRequest()) {
                    notifyWindowClosed();
                }
                const auto idleNow = std::chrono::steady_clock::now();
                if (lastRendered != std::chrono::steady_clock::time_point{} &&
                    idleNow - lastRendered > std::chrono::seconds(1) &&
                    m_hooks.reportFps) {
                    m_hooks.reportFps(0.0);
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            const auto now = std::chrono::steady_clock::now();
            if (!scheduler.due(now)) continue;

            try {
                cv::Mat image = renderDebugPreviewFrame(std::move(*pending), settings);
                pending.reset();
                if (image.empty()) {
                    throw std::runtime_error("无法显示实时预览：预览快照不包含有效图像。");
                }
                m_window.present(image);
                m_window.processEvents();
                if (m_window.consumeUserCloseRequest()) {
                    notifyWindowClosed();
                    continue;
                }
                placementError.clear();
                if (!enforceCaptureExclusion(false, placementError)) {
                    throw std::runtime_error(placementError);
                }
            } catch (const std::exception &ex) {
                pending.reset();
                failPreview(ex.what());
                continue;
            }
            if (m_window.consumeUserCloseRequest()) {
                notifyWindowClosed();
                continue;
            }
            const auto rendered = std::chrono::steady_clock::now();
            lastRendered = rendered;
            renders.push_back(rendered);
            while (!renders.empty() && rendered - renders.front() > std::chrono::seconds(1)) {
                renders.pop_front();
            }
            if (!hasRenderedFrame) {
                hasRenderedFrame = true;
                reportState(DebugPreviewLifecycleState::Rendering);
            }
            if (m_hooks.reportFps) m_hooks.reportFps(static_cast<double>(renders.size()));
            scheduler.markPresented(rendered);
        }
    } catch (const std::exception &ex) {
        failPreview(ex.what());
    }
    destroyWindowIfOpen();
}
