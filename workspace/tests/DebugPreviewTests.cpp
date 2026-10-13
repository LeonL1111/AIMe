/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "DebugPreviewRenderer.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <opencv2/imgproc.hpp>

#include <Windows.h>

namespace {
constexpr wchar_t PREVIEW_WINDOW_TITLE[] = L"AIMe - Real-time Preview";

BOOL CALLBACK collectMonitorRect(HMONITOR, HDC, LPRECT rectangle, LPARAM context) {
    if (rectangle == nullptr || context == 0) return TRUE;
    auto *rectangles = reinterpret_cast<std::vector<RECT> *>(context);
    rectangles->push_back(*rectangle);
    return TRUE;
}

BOOL CALLBACK findProcessPreviewWindow(HWND window, LPARAM context) {
    DWORD processId = 0;
    (void)GetWindowThreadProcessId(window, &processId);
    if (processId != GetCurrentProcessId()) return TRUE;
    wchar_t title[128]{};
    (void)GetWindowTextW(window, title, static_cast<int>(std::size(title)));
    if (std::wstring(title) != PREVIEW_WINDOW_TITLE) return TRUE;
    *reinterpret_cast<HWND *>(context) = window;
    return FALSE;
}

[[nodiscard]] HWND currentProcessPreviewWindow() {
    HWND result = nullptr;
    (void)EnumWindows(findProcessPreviewWindow, reinterpret_cast<LPARAM>(&result));
    return result;
}

template <typename Predicate>
[[nodiscard]] bool waitUntil(Predicate predicate,
                             const std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return predicate();
}

void require(const bool condition, const std::string &message) {
    if (!condition) throw std::runtime_error(message);
}

Detector::Detection sampleDetection() {
    Detector::Detection detection;
    detection.boxes = {{10.25f, 20.5f, 30.75f, 40.5f},
                       {120.5f, 80.25f, 20.0f, 35.0f}};
    detection.label_id = {1, 3};
    detection.confidences = {0.81f, 0.62f};
    detection.valid = {0, 1};
    return detection;
}

AimSnapshot sampleAim() {
    AimSnapshot aim;
    aim.timestamp = std::chrono::steady_clock::time_point(
        std::chrono::milliseconds(123456789));
    aim.sequenceId = 42;
    aim.captureSequence = 7;
    aim.hasTarget = true;
    aim.trackId = 11;
    aim.requestedTargetClassId = 1;
    aim.selectedClassId = 1;
    aim.aimRegionState = AimRegionState::HeadFallback;
    aim.candidateCount = 2;
    aim.lockState = LockState::Locked;
    aim.filteredTargetBox = {10.0f, 20.0f, 31.0f, 41.0f};
    aim.rawAimPoint = {25.5f, 30.5f};
    aim.pixelDx = -130.25f;
    aim.pixelDy = -129.5f;
    aim.predictedPixelDx = -126.0f;
    aim.predictedPixelDy = -127.0f;
    aim.targetName = "ct_head";
    aim.trackAgeMs = 75.0f;
    aim.targetSpeedPxS = 340.0f;
    aim.associationScore = 0.22f;
    aim.positionNis = 1.4f;
    return aim;
}

DebugPreviewSnapshot makeSnapshot(const std::uint64_t sequence) {
    cv::Mat frame(320, 320, CV_8UC3, cv::Scalar(12, 18, 24));
    AimSnapshot aim = sampleAim();
    aim.sequenceId = sequence;
    aim.captureSequence = sequence + 100;
    auto snapshot = makeDebugPreviewSnapshot(
        true, frame, sampleDetection(), aim,
        {"ct", "ct_head", "t", "t_head"}, {160.0f, 160.0f},
        110.0f, 80.0, 79.0, 500.0, false, false, 0);
    require(snapshot.has_value(), "enabled preview must build a snapshot");
    return std::move(*snapshot);
}

void testSnapshotConsistencyOwnershipAndDisabledClone() {
    cv::Mat source(320, 320, CV_8UC3, cv::Scalar(7, 11, 13));
    std::atomic<std::uint64_t> clones{0};
    const AimSnapshot aim = sampleAim();
    const Detector::Detection detection = sampleDetection();
    const std::vector<std::string> classes{"ct", "ct_head", "t", "t_head"};

    const auto disabled = makeDebugPreviewSnapshot(
        false, source, detection, aim, classes, {160.0f, 160.0f},
        110.0f, 80.0, 80.0, 500.0, false, false, 0, &clones);
    require(!disabled.has_value() && clones.load() == 0,
            "disabled preview must return before cloning the source frame");

    auto enabled = makeDebugPreviewSnapshot(
        true, source, detection, aim, classes, {160.0f, 160.0f},
        110.0f, 80.0, 80.0, 500.0, false, true, 42, &clones);
    require(enabled.has_value() && clones.load() == 1,
            "enabled preview must own exactly one frame clone");
    require(enabled->sequenceId == aim.sequenceId &&
                enabled->captureSequence == aim.captureSequence &&
                enabled->aim.sequenceId == enabled->sequenceId &&
                enabled->aim.captureSequence == enabled->captureSequence &&
                enabled->aim.selectedClassId == aim.selectedClassId &&
                enabled->aim.aimRegionState == aim.aimRegionState,
            "image, detections and tracking must retain one sequence identity");
    const double tracePresentationTimeMs =
        std::chrono::duration<double, std::milli>(
            aim.timestamp.time_since_epoch()).count();
    require(enabled->benchmarkTraceActive && enabled->benchmarkSessionId == 42 &&
                enabled->sequenceId == aim.sequenceId &&
                enabled->captureSequence == aim.captureSequence &&
                enabled->presentationTimeMs == tracePresentationTimeMs,
            "preview Benchmark identity must exactly match tracking_trace.csv fields");

    auto idle = makeDebugPreviewSnapshot(
        true, enabled->frame, detection, aim, classes, {160.0f, 160.0f},
        110.0f, 80.0, 80.0, 500.0, false, false, 42);
    require(idle.has_value() && !idle->benchmarkTraceActive &&
                idle->benchmarkSessionId == 0,
            "inactive Trace state must not expose a stale Benchmark session id");
    require(enabled->detections.size() == 2 &&
                enabled->detections[0].frameIndex == 1 &&
                enabled->detections[1].frameIndex == 2 &&
                enabled->detections[0].className == "ct_head" &&
                enabled->detections[1].className == "t_head",
            "all filtered candidates must use frame-local det numbers and mapped names");
    const uchar ownedPixel = enabled->frame.at<cv::Vec3b>(0, 0)[0];
    source.setTo(cv::Scalar(250, 250, 250));
    source.release();
    require(enabled->frame.at<cv::Vec3b>(0, 0)[0] == ownedPixel,
            "preview frame must outlive and remain independent from the capture frame");
}

void testLatestSlotCapacityOneAndNonBlockingProducer() {
    LatestPreviewSlot slot;
    require(slot.publish(makeSnapshot(1)), "first preview publish must succeed");
    require(slot.publish(makeSnapshot(2)), "replacement preview publish must succeed");
    const std::uint64_t initialPublishCount = slot.publishCount();
    const std::uint64_t initialOverwriteCount = slot.overwriteCount();
    require(initialPublishCount == 2 && initialOverwriteCount == 1,
            "preview slot must count one overwrite at capacity one; publish=" +
                std::to_string(initialPublishCount) + ", overwrite=" +
                std::to_string(initialOverwriteCount));
    std::stop_source stop;
    auto result = slot.waitAndPop(stop.get_token(), std::chrono::milliseconds(10));
    require(result.status == LatestPreviewSlot::WaitStatus::Snapshot &&
                result.snapshot.has_value() && result.snapshot->sequenceId == 2,
            "consumer must receive only the newest preview snapshot");

    std::atomic<bool> consumerSleeping{false};
    std::jthread slowConsumer([&](const std::stop_token token) {
        const auto first = slot.waitAndPop(token, std::chrono::milliseconds(100));
        if (first.snapshot.has_value()) {
            consumerSleeping.store(true, std::memory_order_release);
            std::this_thread::sleep_for(std::chrono::milliseconds(80));
        }
    });
    require(slot.publish(makeSnapshot(3)), "slow-consumer seed publish must succeed");
    for (int spin = 0; spin < 100 && !consumerSleeping.load(std::memory_order_acquire); ++spin) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const auto begin = std::chrono::steady_clock::now();
    for (std::uint64_t sequence = 4; sequence < 104; ++sequence) {
        require(slot.publish(makeSnapshot(sequence)), "producer publish must remain available");
    }
    const double producerMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - begin).count();
    require(producerMs < 50.0,
            "a slow preview consumer must not block the inference producer");
    slowConsumer.request_stop();
    if (slowConsumer.joinable()) slowConsumer.join();

    slot.close();
    require(slot.isClosed() && !slot.publish(makeSnapshot(200)),
            "closed preview slot must reject later publications");
    const auto closed = slot.waitAndPop(stop.get_token(), std::chrono::milliseconds(1));
    require(closed.status == LatestPreviewSlot::WaitStatus::Closed,
            "closed slot must release a waiting renderer");
}

void testPureRendererAndWindowCloseHook() {
    DebugPreviewSnapshot snapshot = makeSnapshot(8);
    const cv::Mat before = snapshot.frame.clone();
    DebugPreviewSettings settings;
    settings.enabled = true;
    cv::Mat rendered = renderDebugPreviewFrame(std::move(snapshot), settings);
    require(!rendered.empty() && rendered.size() == cv::Size(320, 320),
            "pure preview drawing must return the native 320 frame");
    cv::Mat difference;
    cv::absdiff(before, rendered, difference);
    cv::cvtColor(difference, difference, cv::COLOR_BGR2GRAY);
    require(cv::countNonZero(difference) > 0,
            "pure preview drawing must render boxes, vectors and telemetry without a window");

    LatestPreviewSlot slot;
    std::atomic<int> disabled{0};
    DebugPreviewRenderer renderer(
        slot,
        DebugPreviewRendererHooks{
            [] { return DebugPreviewSettings{}; },
            {},
            {},
            [&] { disabled.fetch_add(1, std::memory_order_relaxed); },
            {}});
    renderer.notifyWindowClosed();
    require(disabled.load() == 1,
            "closing the preview window must only invoke the preview-disable hook");

    std::atomic<int> fpsReports{0};
    DebugPreviewRenderer disabledRenderer(
        slot,
        DebugPreviewRendererHooks{
            [] { return DebugPreviewSettings{}; },
            {},
            [&](double) { fpsReports.fetch_add(1, std::memory_order_relaxed); },
            {},
            {}});
    std::jthread thread([&](const std::stop_token token) { disabledRenderer.run(token); });
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
    slot.close();
    thread.request_stop();
    if (thread.joinable()) thread.join();
    require(fpsReports.load() > 0,
            "disabled renderer must remain stoppable without opening a window");
}

void testAimRegionPreviewTruthLabel() {
    AimSnapshot body = sampleAim();
    body.requestedTargetClassId = 1;
    body.selectedClassId = 0;
    body.aimRegionState = AimRegionState::Body;
    require(formatAimRegionPreviewLabel(body) == "BODY",
            "body-source preview must use the short BODY label");

    AimSnapshot head = body;
    head.selectedClassId = 1;
    head.aimRegionState = AimRegionState::HeadFallback;
    require(formatAimRegionPreviewLabel(head) == "HEAD FALLBACK",
            "head-source preview must use the short HEAD FALLBACK label");

    AimSnapshot searching = head;
    searching.hasTarget = false;
    searching.selectedClassId = -1;
    searching.aimRegionState = AimRegionState::Searching;
    require(formatAimRegionPreviewLabel(searching).empty(),
            "Searching preview must not display a stale region label");

    DebugPreviewSettings settings;
    settings.showDetections = false;
    settings.showActiveTrack = true;
    settings.showRawAimVector = false;
    settings.showEstimatedAimVector = false;
    settings.showPredictedAimVector = false;
    settings.showAcquisitionRange = false;
    settings.showPerformance = false;
    settings.showBenchmarkTimestamp = false;
    DebugPreviewSnapshot bodySnapshot = makeSnapshot(501);
    bodySnapshot.aim = body;
    DebugPreviewSnapshot headSnapshot = bodySnapshot;
    headSnapshot.frame = bodySnapshot.frame.clone();
    headSnapshot.aim = head;
    cv::Mat bodyFrame = renderDebugPreviewFrame(
        std::move(bodySnapshot), settings);
    cv::Mat headFrame = renderDebugPreviewFrame(
        std::move(headSnapshot), settings);
    cv::Mat difference;
    cv::absdiff(bodyFrame, headFrame, difference);
    require(cv::countNonZero(difference.reshape(1)) > 0,
            "BODY and HEAD FALLBACK must render distinguishable labels");
    require(cv::countNonZero(
                difference(cv::Rect(0, 55, 320, 265)).reshape(1)) == 0,
            "aim-region label must remain a compact track annotation, not a large overlay");
}

void testRendererLifecycleWaitingRenderingCloseAndReopen() {
    LatestPreviewSlot slot;
    std::atomic<bool> enabled{true};
    std::atomic<DebugPreviewLifecycleState> lifecycle{
        DebugPreviewLifecycleState::Disabled};
    std::atomic<bool> lifecycleErrorText{false};
    std::atomic<bool> reportedErrorText{false};
    const DesktopRect captureRegion{800, 380, 320, 320};
    DebugPreviewRenderer renderer(
        slot,
        DebugPreviewRendererHooks{
            [&] {
                DebugPreviewSettings settings;
                settings.enabled = enabled.load(std::memory_order_acquire);
                return settings;
            },
            [=] { return captureRegion; },
            {},
            [&] { enabled.store(false, std::memory_order_release); },
            [&](const std::string &error) {
                reportedErrorText.store(!error.empty(), std::memory_order_release);
            },
            [&](const DebugPreviewLifecycleState state, const std::string &error) {
                lifecycleErrorText.store(!error.empty(), std::memory_order_relaxed);
                lifecycle.store(state, std::memory_order_release);
            },
            {}});
    std::jthread thread([&](const std::stop_token token) { renderer.run(token); });

    require(waitUntil(
                [&] {
                    return lifecycle.load(std::memory_order_acquire) ==
                           DebugPreviewLifecycleState::WaitingFrame;
                },
                std::chrono::seconds(1)),
            "enabled renderer must enter waiting_frame without a snapshot");
    HWND window = currentProcessPreviewWindow();
    require(window != nullptr && IsWindowVisible(window) != FALSE,
            "waiting_frame must keep the standard preview window visible");
    RECT client{};
    require(GetClientRect(window, &client) != FALSE &&
                client.right - client.left == 640 &&
                client.bottom - client.top == 640,
            "waiting_frame window must have a 640x640 client area");
    HDC deviceContext = GetDC(window);
    const COLORREF waitingPixel = deviceContext == nullptr
        ? CLR_INVALID
        : GetPixel(deviceContext, 320, 320);
    if (deviceContext != nullptr) (void)ReleaseDC(window, deviceContext);
    require(waitingPixel != CLR_INVALID && GetRValue(waitingPixel) == 0 &&
                GetGValue(waitingPixel) == 0 && GetBValue(waitingPixel) == 0,
            "waiting_frame must paint a black client area before the first snapshot");
    require(slot.publish(makeSnapshot(301)),
            "delayed first preview snapshot must be accepted");
    require(waitUntil(
                [&] {
                    return lifecycle.load(std::memory_order_acquire) ==
                           DebugPreviewLifecycleState::Rendering;
                },
                std::chrono::seconds(1)),
            "the first valid snapshot must transition preview to rendering");

    DWORD_PTR closeResult = 0;
    require(SendMessageTimeoutW(
                window, WM_CLOSE, 0, 0,
                SMTO_ABORTIFHUNG | SMTO_BLOCK, 2000, &closeResult) != 0,
            "test must synchronously deliver the normal user-close message");
    require(waitUntil(
                [&] {
                    return !enabled.load(std::memory_order_acquire) &&
                           lifecycle.load(std::memory_order_acquire) ==
                               DebugPreviewLifecycleState::Disabled &&
                           currentProcessPreviewWindow() == nullptr;
                },
                std::chrono::seconds(2)),
            "user close must disable only the preview and destroy its window");

    enabled.store(true, std::memory_order_release);
    require(waitUntil(
                [&] {
                    return lifecycle.load(std::memory_order_acquire) ==
                               DebugPreviewLifecycleState::WaitingFrame &&
                           currentProcessPreviewWindow() != nullptr;
                },
                std::chrono::seconds(1)),
            "a user-closed preview must reopen and return to waiting_frame");
    DebugPreviewSnapshot pausedSnapshot = makeSnapshot(302);
    pausedSnapshot.paused = true;
    require(slot.publish(std::move(pausedSnapshot)),
            "paused-state snapshot must remain non-blocking");
    require(waitUntil(
                [&] {
                    return lifecycle.load(std::memory_order_acquire) ==
                           DebugPreviewLifecycleState::Rendering;
                },
                std::chrono::seconds(1)),
            "a valid paused-state snapshot must resume rendering");
    require(!lifecycleErrorText.load(std::memory_order_acquire) &&
                !reportedErrorText.load(std::memory_order_acquire),
            "normal waiting, rendering, close, and reopen must not report errors");

    enabled.store(false, std::memory_order_release);
    thread.request_stop();
    slot.close();
    if (thread.joinable()) thread.join();
}

void testRendererPositionStableWithoutSafePlacement() {
    LatestPreviewSlot slot;
    std::atomic<bool> enabled{true};
    std::atomic<int> captureMode{0};
    std::atomic<bool> visible{false};
    std::atomic<bool> safe{true};
    std::atomic<bool> dragging{false};
    std::atomic<bool> overlap{false};
    std::atomic<bool> known{false};
    std::atomic<bool> error{false};
    std::atomic<unsigned> reports{0};
    std::atomic<DebugPreviewLifecycleState> lifecycle{DebugPreviewLifecycleState::Disabled};
    DebugPreviewRenderer renderer(slot, DebugPreviewRendererHooks{
        [&] { DebugPreviewSettings settings; settings.enabled = enabled.load(); return settings; },
        [&] {
            if (captureMode.load() == 1) return DesktopRect{};
            if (captureMode.load() == 2) return DesktopRect{1000000, 1000000, 100, 100};
            return DesktopRect{-100000, -100000, 200000, 200000};
        }, {}, [&] { enabled.store(false); }, [&](const std::string &) { error.store(true); },
        [&](DebugPreviewLifecycleState state, const std::string &) { lifecycle.store(state); }, {},
        [&](const PreviewOutputSafety &state) {
            visible.store(state.visible);
            safe.store(state.safe());
            dragging.store(state.dragging);
            overlap.store(state.overlapsCapture);
            known.store(state.captureKnown);
            reports.fetch_add(1);
        }});
    std::jthread thread([&](std::stop_token token) { renderer.run(token); });
    require(waitUntil([&] { return lifecycle.load() == DebugPreviewLifecycleState::WaitingFrame; },
        std::chrono::seconds(2)), "no initial safe candidate must retain an enabled waiting preview");
    const HWND handle = currentProcessPreviewWindow();
    require(handle != nullptr && visible.load() && overlap.load() && !safe.load() &&
                enabled.load() && !error.load(),
            "initial overlap must report output blocking while preserving preview display");
    RECT before{};
    GetWindowRect(handle, &before);
    unsigned baseline = reports.load();
    require(waitUntil([&] { return reports.load() >= baseline + 3; }, std::chrono::seconds(1)),
            "no-frame loop must continue capture protection refreshes");
    RECT after{};
    GetWindowRect(handle, &after);
    require(EqualRect(&before, &after), "no-frame capture protection must preserve position and size");
    require(slot.publish(makeSnapshot(303)), "stable renderer fixture must accept a normal frame");
    require(waitUntil([&] { return lifecycle.load() == DebugPreviewLifecycleState::Rendering; },
        std::chrono::seconds(1)), "overlapping preview must keep rendering normally");
    GetWindowRect(handle, &after);
    require(EqualRect(&before, &after) && !error.load(),
            "normal-frame capture protection must preserve position and size");
    captureMode.store(1);
    require(waitUntil([&] { return !known.load() && !safe.load() && !overlap.load(); },
        std::chrono::seconds(1)), "unknown capture must revoke safety without failing an open preview");
    captureMode.store(2);
    require(waitUntil([&] { return known.load() && safe.load(); }, std::chrono::seconds(1)),
            "capture change without a new frame must immediately refresh output safety");
    DWORD_PTR result = 0;
    require(SendMessageTimeoutW(handle, WM_ENTERSIZEMOVE, 0, 0,
        SMTO_ABORTIFHUNG | SMTO_BLOCK, 2000, &result), "test must deliver drag-start message");
    require(dragging.load() && !safe.load() && !overlap.load(),
            "drag-start event must report a distinct immediate safety withdrawal");
    require(SendMessageTimeoutW(handle, WM_EXITSIZEMOVE, 0, 0,
        SMTO_ABORTIFHUNG | SMTO_BLOCK, 2000, &result), "test must deliver drag-end message");
    require(!dragging.load() && safe.load(), "drag end must recheck output safety without a new frame");
    thread.request_stop();
    slot.close();
    if (thread.joinable()) thread.join();
    require(!visible.load() && safe.load(), "renderer shutdown must clear output blocking");
}

void testRendererWaitsForInitialCaptureRegion() {
    LatestPreviewSlot slot;
    std::atomic<bool> enabled{true};
    std::atomic<bool> captureRegionReady{false};
    std::atomic<DebugPreviewLifecycleState> lifecycle{
        DebugPreviewLifecycleState::Disabled};
    std::atomic<bool> errorReported{false};
    DebugPreviewRenderer renderer(
        slot,
        DebugPreviewRendererHooks{
            [&] {
                DebugPreviewSettings settings;
                settings.enabled = enabled.load(std::memory_order_acquire);
                return settings;
            },
            [&] {
                return captureRegionReady.load(std::memory_order_acquire)
                    ? DesktopRect{800, 380, 320, 320}
                    : DesktopRect{};
            },
            {},
            [&] { enabled.store(false, std::memory_order_release); },
            [&](const std::string &) {
                errorReported.store(true, std::memory_order_release);
            },
            [&](const DebugPreviewLifecycleState state, const std::string &) {
                lifecycle.store(state, std::memory_order_release);
            },
            {}});
    std::jthread thread([&](const std::stop_token token) { renderer.run(token); });

    require(waitUntil(
                [&] {
                    return lifecycle.load(std::memory_order_acquire) ==
                           DebugPreviewLifecycleState::Opening;
                },
                std::chrono::milliseconds(250)),
            "preview must remain opening while the initial capture region is pending");
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    require(enabled.load(std::memory_order_acquire) &&
                currentProcessPreviewWindow() == nullptr &&
                !errorReported.load(std::memory_order_acquire),
            "a transient missing capture region must not disable or expose the preview");

    captureRegionReady.store(true, std::memory_order_release);
    require(waitUntil(
                [&] {
                    return lifecycle.load(std::memory_order_acquire) ==
                               DebugPreviewLifecycleState::WaitingFrame &&
                           currentProcessPreviewWindow() != nullptr;
                },
                std::chrono::seconds(1)),
            "preview must open after the initial capture region becomes valid");

    enabled.store(false, std::memory_order_release);
    thread.request_stop();
    slot.close();
    if (thread.joinable()) thread.join();
}

void testRendererLifecycleFailuresAreExplicit() {
    {
        LatestPreviewSlot slot;
        std::atomic<bool> enabled{true};
        std::atomic<DebugPreviewLifecycleState> lifecycle{
            DebugPreviewLifecycleState::Disabled};
        std::atomic<bool> stateHasError{false};
        std::atomic<bool> errorReported{false};
        DebugPreviewRenderer renderer(
            slot,
            DebugPreviewRendererHooks{
                [&] {
                    DebugPreviewSettings settings;
                    settings.enabled = enabled.load(std::memory_order_acquire);
                    return settings;
                },
                [] { return DesktopRect{800, 380, 320, 320}; },
                {},
                [&] { enabled.store(false, std::memory_order_release); },
                [&](const std::string &error) {
                    errorReported.store(!error.empty(), std::memory_order_release);
                },
                [&](const DebugPreviewLifecycleState state,
                    const std::string &error) {
                    stateHasError.store(!error.empty(), std::memory_order_relaxed);
                    lifecycle.store(state, std::memory_order_release);
                },
                [](Win32PreviewWindow &, const std::wstring &, cv::Size, bool) {
                    return false;
                }});
        std::jthread thread([&](const std::stop_token token) { renderer.run(token); });
        require(waitUntil(
                    [&] {
                        return lifecycle.load(std::memory_order_acquire) ==
                                   DebugPreviewLifecycleState::Error &&
                               !enabled.load(std::memory_order_acquire) &&
                               stateHasError.load(std::memory_order_acquire) &&
                               errorReported.load(std::memory_order_acquire);
                    },
                    std::chrono::seconds(1)),
                "window creation failure must disable preview and publish explicit error");
        thread.request_stop();
        slot.close();
        if (thread.joinable()) thread.join();
    }

    {
        LatestPreviewSlot slot;
        std::atomic<bool> enabled{true};
        std::atomic<DebugPreviewLifecycleState> lifecycle{
            DebugPreviewLifecycleState::Disabled};
        std::atomic<bool> stateHasError{false};
        DebugPreviewRenderer renderer(
            slot,
            DebugPreviewRendererHooks{
                [&] {
                    DebugPreviewSettings settings;
                    settings.enabled = enabled.load(std::memory_order_acquire);
                    return settings;
                },
                [] { return DesktopRect{}; },
                {},
                [&] { enabled.store(false, std::memory_order_release); },
                {},
                [&](const DebugPreviewLifecycleState state,
                    const std::string &error) {
                    stateHasError.store(!error.empty(), std::memory_order_relaxed);
                    lifecycle.store(state, std::memory_order_release);
                },
                {}});
        std::jthread thread([&](const std::stop_token token) { renderer.run(token); });
        require(waitUntil(
                    [&] {
                        return lifecycle.load(std::memory_order_acquire) ==
                               DebugPreviewLifecycleState::Error;
                    },
                    std::chrono::seconds(2)) &&
                    stateHasError.load(std::memory_order_acquire),
                "capture region that remains unavailable must publish explicit error");
        thread.request_stop();
        slot.close();
        if (thread.joinable()) thread.join();
    }

    {
        LatestPreviewSlot slot;
        std::atomic<bool> enabled{true};
        std::atomic<DebugPreviewLifecycleState> lifecycle{
            DebugPreviewLifecycleState::Disabled};
        std::atomic<bool> stateHasError{false};
        DebugPreviewRenderer renderer(
            slot,
            DebugPreviewRendererHooks{
                [&] {
                    DebugPreviewSettings settings;
                    settings.enabled = enabled.load(std::memory_order_acquire);
                    return settings;
                },
                [] { return DesktopRect{800, 380, 320, 320}; },
                {},
                [&] { enabled.store(false, std::memory_order_release); },
                {},
                [&](const DebugPreviewLifecycleState state,
                    const std::string &error) {
                    stateHasError.store(!error.empty(), std::memory_order_relaxed);
                    lifecycle.store(state, std::memory_order_release);
                },
                {}});
        std::jthread thread([&](const std::stop_token token) { renderer.run(token); });
        require(waitUntil(
                    [&] {
                        return lifecycle.load(std::memory_order_acquire) ==
                               DebugPreviewLifecycleState::WaitingFrame;
                    },
                    std::chrono::seconds(1)),
                "draw-failure fixture must first open the waiting window");
        DebugPreviewSnapshot invalid = makeSnapshot(401);
        invalid.frame = cv::Mat(320, 320, CV_8UC2, cv::Scalar(1, 2));
        require(slot.publish(std::move(invalid)),
                "draw-failure snapshot must enter the capacity-one slot");
        require(waitUntil(
                    [&] {
                        return lifecycle.load(std::memory_order_acquire) ==
                               DebugPreviewLifecycleState::Error;
                    },
                    std::chrono::seconds(1)) &&
                    !enabled.load(std::memory_order_acquire) &&
                    stateHasError.load(std::memory_order_acquire),
                "drawing or presenting an invalid snapshot must publish explicit error");
        thread.request_stop();
        slot.close();
        if (thread.joinable()) thread.join();
    }
}

void testBenchmarkTimestampRendering() {
    DebugPreviewSnapshot active = makeSnapshot(34567);
    active.benchmarkTraceActive = true;
    active.benchmarkSessionId = 12;
    active.captureSequence = 8910;
    active.presentationTimeMs = 123456789.123;
    active.aim.captureSequence = active.captureSequence;
    const auto activeLines = formatBenchmarkTimestampLines(active);
    require(activeLines[0] == "BENCH SID 12 | SEQ 34567" &&
                activeLines[1] == "CAP 8910 | PTS 123456789.123 ms",
            "active Benchmark overlay must expose exact CSV identity fields");

    DebugPreviewSnapshot idle = active;
    idle.benchmarkTraceActive = false;
    idle.benchmarkSessionId = 0;
    const auto idleLines = formatBenchmarkTimestampLines(idle);
    require(idleLines[0] == "BENCH IDLE" && idleLines[1].empty(),
            "inactive Benchmark overlay must display BENCH IDLE only");

    DebugPreviewSettings off;
    off.showDetections = false;
    off.showActiveTrack = false;
    off.showRawAimVector = false;
    off.showEstimatedAimVector = false;
    off.showPredictedAimVector = false;
    off.showAcquisitionRange = false;
    off.showPerformance = false;
    off.showBenchmarkTimestamp = false;
    DebugPreviewSettings on = off;
    on.showBenchmarkTimestamp = true;

    DebugPreviewSnapshot withoutSnapshot = active;
    withoutSnapshot.frame = active.frame.clone();
    DebugPreviewSnapshot withSnapshot = active;
    withSnapshot.frame = active.frame.clone();
    cv::Mat withoutOverlay = renderDebugPreviewFrame(
        std::move(withoutSnapshot), off);
    cv::Mat withOverlay = renderDebugPreviewFrame(
        std::move(withSnapshot), on);
    require(withoutOverlay.size() == cv::Size(320, 320) &&
                withOverlay.size() == cv::Size(320, 320),
            "Benchmark timestamp must not change the native preview dimensions");
    cv::Mat upperDifference;
    cv::absdiff(withoutOverlay(cv::Rect(0, 0, 320, 290)),
                withOverlay(cv::Rect(0, 0, 320, 290)), upperDifference);
    require(cv::countNonZero(upperDifference.reshape(1)) == 0,
            "Benchmark timestamp bar must not cover the upper preview or telemetry area");
    cv::Mat barDifference;
    cv::absdiff(withoutOverlay(cv::Rect(0, 290, 320, 30)),
                withOverlay(cv::Rect(0, 290, 320, 30)), barDifference);
    require(cv::countNonZero(barDifference.reshape(1)) > 0,
            "enabled Benchmark timestamp must render a visible high-contrast bottom bar");
}

void testAbsolutePreviewFrameScheduler() {
    using Clock = PreviewFrameScheduler::Clock;
    const Clock::time_point origin{};
    const auto period = PreviewFrameScheduler::framePeriod();

    const auto simulate = [&](const std::vector<std::chrono::nanoseconds> &inputPeriods,
                              const int inputFrameCount) {
        PreviewFrameScheduler scheduler;
        scheduler.reset(origin);
        std::vector<Clock::time_point> rendered;
        rendered.reserve(1900);
        Clock::time_point now = origin;
        for (int frame = 0; frame < inputFrameCount; ++frame) {
            now += inputPeriods[static_cast<std::size_t>(frame) % inputPeriods.size()];
            if (scheduler.due(now)) {
                rendered.push_back(now);
                scheduler.markPresented(now);
            }
        }
        return std::pair{std::move(rendered), scheduler.nextDeadline()};
    };

    const auto at50 = simulate({std::chrono::milliseconds(20)}, 3000);
    const auto at60 = simulate({std::chrono::nanoseconds(16666666),
                                std::chrono::nanoseconds(16666667)}, 3600);
    const auto jitter = simulate({std::chrono::milliseconds(17),
                                  std::chrono::milliseconds(23),
                                  std::chrono::milliseconds(19),
                                  std::chrono::milliseconds(21)}, 3000);
    for (const auto &result : {at50, at60, jitter}) {
        require(result.first.size() >= 1790 && result.first.size() <= 1810,
                "absolute 30 FPS scheduler must remain stable across input cadence");
        const auto drift = result.second -
            (origin + period * static_cast<std::int64_t>(result.first.size() + 1));
        require(drift <= period && drift >= -period,
                "absolute deadline drift must stay within one frame period");
    }

    PreviewFrameScheduler pauseScheduler;
    pauseScheduler.reset(origin);
    require(pauseScheduler.due(origin), "scheduler must render at the initial deadline");
    pauseScheduler.markPresented(origin);
    const auto pausedAt = origin + std::chrono::milliseconds(500);
    require(pauseScheduler.due(pausedAt), "a long pause must make one deadline due");
    pauseScheduler.markPresented(pausedAt);
    require(pauseScheduler.nextDeadline() > pausedAt &&
                pauseScheduler.nextDeadline() <= pausedAt + period,
            "a pause longer than four periods must reset to one future deadline");
    require(!pauseScheduler.due(pauseScheduler.nextDeadline() -
                                std::chrono::nanoseconds(1)),
            "pause recovery must not schedule a burst of historical frames");
}

void testCaptureExclusionPlacement() {
    const DesktopRect primaryWorkArea{0, 0, 1920, 1080};
    const DesktopRect captureRegion{800, 380, 320, 320};
    const DesktopRect overlappingWindow{850, 450, 420, 440};
    const auto ordered = Win32PreviewWindow::chooseSafePlacementForTesting(
        captureRegion, overlappingWindow, {primaryWorkArea}, true);
    require(ordered.has_value() && ordered->left == 1132 && ordered->top == 450,
            "initial preview placement must prefer the capture display right side");
    require(Win32PreviewWindow::hasCaptureClearance(
                *ordered, captureRegion),
            "ordered preview placement must preserve the full 12 px clearance");

    const DesktopRect legalUserPlacement{20, 20, 420, 440};
    const auto preserved = Win32PreviewWindow::chooseSafePlacementForTesting(
        captureRegion, legalUserPlacement, {primaryWorkArea}, false);
    require(preserved.has_value() && preserved->left == legalUserPlacement.left &&
                preserved->top == legalUserPlacement.top,
            "a user-selected legal preview position must remain unchanged");

    const DesktopRect exactClearance{368, 450, 420, 440};
    const DesktopRect insufficientClearance{369, 450, 420, 440};
    require(Win32PreviewWindow::hasCaptureClearance(
                exactClearance, captureRegion) &&
                !Win32PreviewWindow::hasCaptureClearance(
                    insufficientClearance, captureRegion),
            "capture exclusion must accept exactly 12 px and reject 11 px");

    const DesktopRect compactPrimary{0, 0, 800, 600};
    const DesktopRect secondaryWorkArea{800, 0, 1920, 1080};
    const DesktopRect compactCapture{200, 140, 400, 320};
    const DesktopRect largeWindow{220, 160, 640, 640};
    const auto secondary = Win32PreviewWindow::chooseSafePlacementForTesting(
        compactCapture, largeWindow,
        {compactPrimary, secondaryWorkArea}, true);
    require(secondary.has_value() && secondary->left == secondaryWorkArea.left &&
                secondary->top == secondaryWorkArea.top,
            "preview placement must fall back to another display's top-left corner");

    const auto unavailable = Win32PreviewWindow::chooseSafePlacementForTesting(
        compactCapture, largeWindow, {compactPrimary}, true);
    require(!unavailable.has_value(),
            "preview placement must reject display layouts with no legal full-window position");

    for (const DesktopRect modeRegion : {
             DesktopRect{800, 380, 320, 320},
             DesktopRect{960, 440, 320, 320}}) {
        const auto placement = Win32PreviewWindow::chooseSafePlacementForTesting(
            modeRegion, overlappingWindow, {primaryWorkArea}, false);
        require(placement.has_value() &&
                    Win32PreviewWindow::hasCaptureClearance(
                        *placement, modeRegion),
                "cs2-window and primary-center regions must use the same exclusion rule");
    }
}

void testReachablePreviewGeometry() {
    const std::vector<DesktopRect> areas{{0, 0, 1920, 1080}, {-1920, -100, 1920, 1080}};
    const auto same = [](const DesktopRect a, const DesktopRect b) {
        return a.left == b.left && a.top == b.top && a.width == b.width && a.height == b.height;
    };
    for (const std::uint32_t dpi : {96U, 144U, 192U}) {
        for (const DesktopRect geometry : {
            DesktopRect{-400, 50, 640, 640}, DesktopRect{-1850, 20, 640, 640},
            DesktopRect{-2000, 50, 640, 640}, DesktopRect{1850, 50, 640, 640},
            DesktopRect{100, -10, 640, 640}, DesktopRect{100, 950, 640, 640}}) {
            require(same(geometry, Win32PreviewWindow::restoreReachablePlacementForTesting(
                geometry, dpi, areas)),
                "reachable title bars must preserve seams, negative coordinates and all four edge overflows");
        }
        const DesktopRect stranded{-1800, 50, 640, 640};
        const auto recovered = Win32PreviewWindow::restoreReachablePlacementForTesting(
            stranded, dpi, {areas.front()}, true);
        require(recovered.left == 0 && recovered.top == stranded.top &&
                    recovered.width == stranded.width && recovered.height == stranded.height,
                "removed monitor must restore title-bar reachability once without resizing");
        require(same(recovered, Win32PreviewWindow::restoreReachablePlacementForTesting(
            recovered, dpi, {areas.front()})),
                "recovered geometry must remain stable on subsequent checks");
        const DesktopRect above{100, -2000, 640, 640};
        const auto accessible = Win32PreviewWindow::restoreReachablePlacementForTesting(
            above, dpi, areas);
        require(accessible.top >= -100 && accessible.width == above.width &&
                    same(accessible, Win32PreviewWindow::restoreReachablePlacementForTesting(
                        accessible, dpi, areas)),
                "fully unreachable title bar must recover an operative origin");
    }
}

void testPreviewSafetyAndNormalPlacement() {
    DesktopRect capture{0, 0, 100000, 100000};
    PreviewOutputSafety safety;
    std::uint64_t reports = 0;
    Win32PreviewWindow window;
    window.setOutputSafetyCallback([&](const PreviewOutputSafety &state) {
        safety = state;
        ++reports;
        (void)window.presentGenerationForTesting();
    }, [&] { return capture; });
    require(window.create(L"AIMe preview geometry test", {160, 160}, false),
            "normal-placement fixture must create a hidden window");
    const HWND handle = static_cast<HWND>(window.nativeHandleForTesting());
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    require(GetMonitorInfoW(MonitorFromWindow(handle, MONITOR_DEFAULTTONEAREST), &info),
            "geometry fixture requires its own monitor work area");
    const RECT normal{info.rcWork.left + 30, info.rcWork.top + 40,
                      info.rcWork.left + 330, info.rcWork.top + 350};
    require(MoveWindow(handle, normal.left, normal.top, normal.right - normal.left,
        normal.bottom - normal.top, FALSE), "test window must accept its normal rectangle");
    capture = {normal.left, normal.top, 300, 310};
    window.showNoActivate();
    require(safety.overlapsCapture && !safety.safe(),
            "visible overlap must synchronously block before any frame arrives");
    capture = {normal.right + 12, normal.top, 100, 100};
    const auto beforeCaptureChange = reports;
    WINDOWPOS position{handle, nullptr, normal.left, normal.top, 300, 310, SWP_NOMOVE | SWP_NOSIZE};
    SendMessageW(handle, WM_WINDOWPOSCHANGED, 0, reinterpret_cast<LPARAM>(&position));
    require(reports > beforeCaptureChange && safety.safe() && !safety.overlapsCapture,
            "geometry messages must read the latest capture region and allow exactly twelve pixels");
    SendMessageW(handle, WM_ENTERSIZEMOVE, 0, 0);
    require(safety.dragging && !safety.overlapsCapture && !safety.safe(),
            "safe-region dragging must be reported distinctly from overlap");
    SendMessageW(handle, WM_EXITSIZEMOVE, 0, 0);
    require(safety.safe() && !safety.dragging, "drag end must immediately reevaluate safety");
    capture = {};
    window.updateCaptureRegion(capture);
    require(!safety.captureKnown && !safety.overlapsCapture && !safety.safe(),
            "unknown capture must revoke safety without claiming an overlap");
    ShowWindow(handle, SW_HIDE);
    require(!safety.visible && safety.safe(), "hiding must immediately clear output blocking");
    for (const int state : {SW_MINIMIZE, SW_SHOWMAXIMIZED}) {
        ShowWindow(static_cast<HWND>(window.nativeHandleForTesting()), state);
        window.close();
        require(safety.safe() && !safety.visible, "closing any state must clear safety blocking");
        require(window.create(L"AIMe preview geometry reopen", {160, 160}, false),
                "minimized and maximized preview must reopen normally");
        RECT actual{};
        GetWindowRect(static_cast<HWND>(window.nativeHandleForTesting()), &actual);
        require(EqualRect(&actual, &normal),
                "minimized/maximized close must restore the prior normal physical rectangle");
    }
    const HWND reopened = static_cast<HWND>(window.nativeHandleForTesting());
    const auto beforeTopology = reports;
    SendMessageW(reopened, WM_DISPLAYCHANGE, 32, MAKELONG(1920, 1080));
    RECT afterTopology{};
    GetWindowRect(reopened, &afterTopology);
    require(reports > beforeTopology && EqualRect(&afterTopology, &normal),
            "topology notification must refresh protection and preserve reachable geometry");
    require(MoveWindow(reopened, -100000, -100000, 300, 310, FALSE),
            "fixture must request an unreachable origin only for its own window");
    GetWindowRect(reopened, &afterTopology);
    require(afterTopology.left != -100000 && afterTopology.top != -100000,
            "a completely unreachable title bar must recover once on position change");
    window.setOutputSafetyCallback([](const PreviewOutputSafety &state) {
        if (state.dragging) throw std::runtime_error("preview safety callback test failure");
    });
    SendMessageW(reopened, WM_ENTERSIZEMOVE, 0, 0);
    bool surfaced = false;
    try { window.processEvents(); }
    catch (const std::runtime_error &error) {
        surfaced = std::string(error.what()) == "preview safety callback test failure";
    }
    require(surfaced, "callback failures must surface outside the native window procedure");
    window.setOutputSafetyCallback({});
    window.close();
}

void testWin32WindowContract() {
    const std::uint32_t style = Win32PreviewWindow::windowStyleForTesting();
    const std::uint32_t exStyle = Win32PreviewWindow::windowExStyleForTesting();
    require(Win32PreviewWindow::bufferCountForTesting() == 2 &&
                Win32PreviewWindow::dibBitDepthForTesting() == 32,
            "preview must use two persistent 32-bit DIB buffers");
    require((style & WS_OVERLAPPEDWINDOW) == WS_OVERLAPPEDWINDOW,
            "preview must use a standard movable and resizable overlapped window");
    require((exStyle & WS_EX_TOPMOST) != 0 &&
                (exStyle & WS_EX_NOACTIVATE) != 0 &&
                (style & WS_CHILD) == 0,
            "preview must be topmost and non-activating without becoming a child window");

    const PreviewFitRect wide = Win32PreviewWindow::fitImageToClient(
        {320, 320}, {800, 600});
    require(wide.x == 100 && wide.y == 0 && wide.width == 600 && wide.height == 600,
            "wide clients must letterbox without distorting the diagnostic image");
    const PreviewFitRect tall = Win32PreviewWindow::fitImageToClient(
        {320, 320}, {500, 700});
    require(tall.x == 0 && tall.y == 100 && tall.width == 500 && tall.height == 500,
            "tall clients must letterbox without distorting the diagnostic image");

    PreviewOutputSafety safety;
    Win32PreviewWindow window;
    window.setOutputSafetyCallback([&](const PreviewOutputSafety &value) { safety = value; });
    require(window.create(L"AIMe preview contract test", {320, 320}, false),
            "hidden Win32 preview test window must be created");
    require(window.presentGenerationForTesting() == 0 &&
                (window.frontPixelForTesting(160, 160) & 0x00FFFFFFU) == 0,
            "a newly created preview window must initialize a black front buffer");
    const HWND handle = static_cast<HWND>(window.nativeHandleForTesting());
    require(handle != nullptr && IsWindow(handle), "native preview handle must be valid");

    MONITORINFO primaryInfo{};
    primaryInfo.cbSize = sizeof(primaryInfo);
    const HMONITOR primaryMonitor = MonitorFromWindow(
        handle, MONITOR_DEFAULTTOPRIMARY);
    require(primaryMonitor != nullptr &&
                GetMonitorInfoW(primaryMonitor, &primaryInfo) != FALSE,
            "primary monitor work area must be available");
    const DesktopRect primaryWorkArea{
        primaryInfo.rcWork.left,
        primaryInfo.rcWork.top,
        primaryInfo.rcWork.right - primaryInfo.rcWork.left,
        primaryInfo.rcWork.bottom - primaryInfo.rcWork.top};
    const DesktopRect captureRegion{
        primaryWorkArea.left + (primaryWorkArea.width - 320) / 2,
        primaryWorkArea.top + (primaryWorkArea.height - 320) / 2,
        320, 320};
    require(window.ensureOutsideCapture(captureRegion, true),
            "preview must find an initial position outside the actual capture region");
    RECT safelyPlaced{};
    GetWindowRect(handle, &safelyPlaced);
    require(Win32PreviewWindow::hasCaptureClearance(
                {safelyPlaced.left, safelyPlaced.top,
                 safelyPlaced.right - safelyPlaced.left,
                 safelyPlaced.bottom - safelyPlaced.top},
                captureRegion),
            "the entire preview window must remain outside capture with 12 px clearance");

    const HWND foregroundBeforeShow = GetForegroundWindow();
    window.showNoActivate();
    window.processEvents();
    require(SendMessageW(handle, WM_MOUSEACTIVATE, 0, 0) == MA_NOACTIVATE,
            "mouse interaction must not activate the preview window");
    if (foregroundBeforeShow != nullptr) {
        require(GetForegroundWindow() == foregroundBeforeShow,
                "showing the topmost preview must preserve the foreground window");
    }
    DWORD displayAffinity = std::numeric_limits<DWORD>::max();
    require(GetWindowDisplayAffinity(handle, &displayAffinity) != FALSE &&
                displayAffinity == WDA_NONE,
            "preview must remain visible to Bandicam and other external recorders");
    ShowWindow(handle, SW_HIDE);

    require(MoveWindow(handle, captureRegion.left, captureRegion.top,
                       420, 440, TRUE) != FALSE,
            "preview must accept user-selected geometry");
    window.processEvents();
    window.updateCaptureRegion(captureRegion);
    RECT moved{};
    GetWindowRect(handle, &moved);
    require(moved.left == captureRegion.left && moved.top == captureRegion.top &&
                safety.safe() && !safety.visible,
            "hidden overlapping preview must keep its geometry and clear output blocking");
    window.showNoActivate();
    require(safety.visible && safety.captureKnown && safety.overlapsCapture && !safety.safe(),
            "showing an overlapping preview must synchronously revoke output safety");
    SendMessageW(handle, WM_ENTERSIZEMOVE, 0, 0);
    require(safety.dragging && !safety.safe(),
            "enter-size-move must revoke safety before the next preview frame");
    SendMessageW(handle, WM_EXITSIZEMOVE, 0, 0);
    require(!safety.dragging && !safety.safe(),
            "drag end must recheck overlap without relocating the window");
    ShowWindow(handle, SW_HIDE);

    cv::Mat firstFrame(320, 320, CV_8UC3, cv::Scalar(10, 20, 30));
    window.present(firstFrame);
    require(window.presentGenerationForTesting() == 1,
            "first frame must atomically publish one front-buffer generation");
    window.processEvents();
    cv::Mat secondFrame(320, 320, CV_8UC3, cv::Scalar(40, 50, 60));
    window.present(secondFrame);
    require(window.presentGenerationForTesting() == 2,
            "second frame must swap buffers without resetting the presentation history");
    window.processEvents();
    RECT frameClient{};
    GetClientRect(handle, &frameClient);
    const std::uint32_t expectedCenterPixel = 0xFF3C3228U;
    const auto centerPixel = [&] {
        return window.frontPixelForTesting((frameClient.right - frameClient.left) / 2,
                                           (frameClient.bottom - frameClient.top) / 2);
    };
    require((centerPixel() & 0x00FFFFFFU) == (expectedCenterPixel & 0x00FFFFFFU),
            "front DIB must contain the complete latest frame after the atomic swap");

    ShowWindow(handle, SW_MINIMIZE);
    window.processEvents();
    ShowWindow(handle, SW_RESTORE);
    window.processEvents();
    GetClientRect(handle, &frameClient);
    for (int repaint = 0; repaint < 20; ++repaint) {
        InvalidateRect(handle, nullptr, FALSE);
        UpdateWindow(handle);
    }
    require(window.presentGenerationForTesting() == 2 &&
                (centerPixel() & 0x00FFFFFFU) == (expectedCenterPixel & 0x00FFFFFFU),
            "minimize, restore and repeated paint must retain the last complete front buffer");

    std::vector<RECT> monitors;
    EnumDisplayMonitors(nullptr, nullptr, collectMonitorRect,
                        reinterpret_cast<LPARAM>(&monitors));
    require(!monitors.empty(), "at least one desktop monitor must be available");
    for (const RECT &monitor : monitors) {
        const int x = monitor.left + 40;
        const int y = monitor.top + 40;
        require(MoveWindow(handle, x, y, 420, 440, TRUE) != FALSE,
                "preview must move into every enumerated monitor work area");
        window.processEvents();
        window.updateCaptureRegion(captureRegion);
        RECT actual{};
        GetWindowRect(handle, &actual);
        require(actual.left == x && actual.top == y,
                "cross-monitor movement must retain the requested physical origin");
    }

    RECT dpiSuggested{primaryWorkArea.left + 120, primaryWorkArea.top + 130,
                      primaryWorkArea.left + 620, primaryWorkArea.top + 650};
    RECT dpiAdjusted{};
    for (const UINT dpi : {96U, 144U, 192U}) {
        SendMessageW(handle, WM_DPICHANGED, MAKELONG(dpi, dpi),
                     reinterpret_cast<LPARAM>(&dpiSuggested));
        GetWindowRect(handle, &dpiAdjusted);
        require(EqualRect(&dpiAdjusted, &dpiSuggested) && safety.dpi == dpi,
                "100/150/200 percent DPI must apply the complete suggested physical rectangle");
    }

    PostMessageW(handle, WM_CLOSE, 0, 0);
    window.processEvents();
    require(window.consumeUserCloseRequest() && !window.isOpen(),
            "WM_CLOSE must close only the preview window and report a user close");

    require(window.create(L"AIMe preview programmatic close test", {320, 320}, false),
            "preview window must be restartable after a user close");
    RECT reopened{};
    GetWindowRect(static_cast<HWND>(window.nativeHandleForTesting()), &reopened);
    require(EqualRect(&reopened, &dpiAdjusted),
            "same-object reopen must restore the saved normal physical rectangle");
    window.close();
    require(!window.consumeUserCloseRequest() && !window.isOpen(),
            "programmatic preview shutdown must not be reported as a user close");

    const DWORD gdiBefore = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    for (int iteration = 0; iteration < 12; ++iteration) {
        require(window.create(L"AIMe preview resource cycle", {320, 320}, false),
                "preview resource cycle must create a window");
        window.updateCaptureRegion(captureRegion);
        window.present(secondFrame);
        window.processEvents();
        window.close();
    }
    const DWORD gdiAfter = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    require(gdiAfter <= gdiBefore + 2,
            "repeated preview create/present/close must release GDI resources");
}

double testDisabledOverheadP95() {
    cv::Mat frame(320, 320, CV_8UC3, cv::Scalar(1, 2, 3));
    const Detector::Detection detection = sampleDetection();
    const AimSnapshot aim = sampleAim();
    const std::vector<std::string> classes{"ct", "ct_head", "t", "t_head"};
    std::atomic<std::uint64_t> clones{0};
    std::vector<double> samples;
    samples.reserve(10000);
    for (int iteration = 0; iteration < 10000; ++iteration) {
        const auto begin = std::chrono::steady_clock::now();
        const auto result = makeDebugPreviewSnapshot(
            false, frame, detection, aim, classes, {160.0f, 160.0f},
            110.0f, 80.0, 80.0, 500.0, false, false, 0, &clones);
        const auto end = std::chrono::steady_clock::now();
        require(!result.has_value(), "disabled builder must never return a snapshot");
        samples.push_back(std::chrono::duration<double, std::milli>(end - begin).count());
    }
    std::sort(samples.begin(), samples.end());
    const double p95 = samples[static_cast<std::size_t>(samples.size() * 0.95)];
    require(clones.load() == 0 && p95 <= 0.5,
            "preview-disabled builder overhead P95 must stay at or below 0.5 ms");
    return p95;
}
} // namespace

int main() {
    try {
        const auto run = [](const char *name, const auto &test) {
            std::cerr << "[ RUN      ] " << name << std::endl;
            test();
        };
#define RUN_TEST(test) run(#test, test)
        RUN_TEST(testSnapshotConsistencyOwnershipAndDisabledClone);
        RUN_TEST(testLatestSlotCapacityOneAndNonBlockingProducer);
        RUN_TEST(testPureRendererAndWindowCloseHook);
        RUN_TEST(testAimRegionPreviewTruthLabel);
        RUN_TEST(testRendererLifecycleWaitingRenderingCloseAndReopen);
        RUN_TEST(testRendererPositionStableWithoutSafePlacement);
        RUN_TEST(testRendererWaitsForInitialCaptureRegion);
        RUN_TEST(testRendererLifecycleFailuresAreExplicit);
        RUN_TEST(testBenchmarkTimestampRendering);
        RUN_TEST(testAbsolutePreviewFrameScheduler);
        RUN_TEST(testCaptureExclusionPlacement);
        RUN_TEST(testReachablePreviewGeometry);
        RUN_TEST(testPreviewSafetyAndNormalPlacement);
        RUN_TEST(testWin32WindowContract);
        const double disabledP95 = testDisabledOverheadP95();
#undef RUN_TEST
        std::cout << "DebugPreviewTests passed disabled_p95_ms=" << disabledP95 << std::endl;
        return 0;
    } catch (const std::exception &ex) {
        std::cerr << "DebugPreviewTests failed: " << ex.what() << std::endl;
        return 1;
    }
}
