/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

#include <Windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <opencv2/core.hpp>

#include "DesktopRect.hpp"
#include "ModelContract.hpp"

enum class CaptureMode {
    Cs2Window,
    PrimaryCenter
};

enum class CaptureFallbackReason {
    None,
    Cs2WindowNotFoundOrInvalid,
    Cs2WindowOffSelectedOutput
};

[[nodiscard]] const char *captureModeName(CaptureMode mode) noexcept;
[[nodiscard]] const char *captureFallbackReasonName(
    CaptureFallbackReason reason) noexcept;

struct CaptureWindowCandidate {
    bool processWindowFound{false};
    bool clientRectValid{false};
    std::uint32_t processId{0};
    DesktopRect clientRect{};
    std::uintptr_t windowHandle{0};
};

struct CaptureSelection {
    CaptureMode requestedMode{CaptureMode::Cs2Window};
    CaptureMode effectiveMode{CaptureMode::PrimaryCenter};
    bool windowFound{false};
    std::uint32_t windowPid{0};
    bool outputMatch{false};
    CaptureFallbackReason fallbackReason{
        CaptureFallbackReason::Cs2WindowNotFoundOrInvalid};
    bool configValid{false};
    DesktopRect sourceRect{};
};

[[nodiscard]] CaptureSelection resolveCaptureSelection(
    CaptureMode requestedMode,
    const CaptureWindowCandidate &windowCandidate,
    DesktopRect selectedOutput) noexcept;

struct CaptureInfo {
    std::string requestedMode{"cs2-window"};
    std::string effectiveMode{"primary-center"};
    std::string mode{"primary-center"};
    bool windowFound{false};
    std::uint32_t windowPid{0};
    bool outputMatch{false};
    CaptureFallbackReason fallbackReason{
        CaptureFallbackReason::Cs2WindowNotFoundOrInvalid};
    bool configValid{false};
    int captureLeft{0};
    int captureTop{0};
    int captureWidth{0};
    int captureHeight{0};
    int regionLeft{0};
    int regionTop{0};
    int regionWidth{0};
    int regionHeight{0};
    std::uintptr_t windowHandle{0};
    DesktopRect outputDesktopRegion{};

    [[nodiscard]] DesktopRect desktopRegion() const noexcept {
        return {regionLeft, regionTop, regionWidth, regionHeight};
    }
};

enum class CaptureStatus {
    FrameReady,
    Timeout,
    NoDesktopUpdate,
    Reinitialized,
    TimestampInvalid,
    CopyFailed
};

enum class PresentTimestampStatus {
    Valid,
    Zero,
    Invalid,
    NonMonotonic,
    Future
};

class DesktopPresentClock {
public:
    DesktopPresentClock();
    DesktopPresentClock(std::int64_t qpcFrequency,
                        std::int64_t anchorQpc,
                        std::chrono::steady_clock::time_point anchorSteady);

    [[nodiscard]] PresentTimestampStatus convertAndValidate(
        std::int64_t lastPresentQpc,
        std::chrono::steady_clock::time_point acquireReturnTime,
        std::chrono::steady_clock::time_point &presentationTime);

private:
    std::int64_t m_qpcFrequency{0};
    std::int64_t m_anchorQpc{0};
    std::chrono::steady_clock::time_point m_anchorSteady{};
    std::chrono::steady_clock::time_point m_lastPresentationTime{};
    bool m_hasLastPresentationTime{false};
};

struct CaptureResult {
    CaptureResult() = default;
    CaptureResult(const CaptureResult &) = delete;
    CaptureResult &operator=(const CaptureResult &) = delete;
    CaptureResult(CaptureResult &&) noexcept = default;
    CaptureResult &operator=(CaptureResult &&) noexcept = default;

    CaptureStatus status{CaptureStatus::Timeout};
    cv::Mat frame;
    std::chrono::steady_clock::time_point presentationTime{};
    std::chrono::steady_clock::time_point acquireReturnTime{};
    std::int64_t lastPresentQpc{0};
    std::uint32_t accumulatedFrames{0};
    CaptureInfo info{};
    double captureMs{0.0};
};

template <typename T>
class DXGIPtr {
public:
    DXGIPtr() noexcept = default;

    ~DXGIPtr() { release(); }

    DXGIPtr(const DXGIPtr &) = delete;
    DXGIPtr &operator=(const DXGIPtr &) = delete;

    DXGIPtr(DXGIPtr &&other) noexcept
        : m_ptr(std::exchange(other.m_ptr, nullptr)) {
    }

    DXGIPtr &operator=(DXGIPtr &&other) noexcept {
        if (this == &other) return *this;
        release();
        m_ptr = std::exchange(other.m_ptr, nullptr);
        return *this;
    }

    [[nodiscard]] T *get() const noexcept { return m_ptr; }
    [[nodiscard]] T *getAddress() const noexcept { return m_ptr; }

    // Releases an existing object before exposing the storage to a COM out-parameter.
    [[nodiscard]] T **ptrAddress() noexcept {
        release();
        return &m_ptr;
    }

    [[nodiscard]] void **voidPtrAddress() noexcept {
        release();
        return reinterpret_cast<void **>(&m_ptr);
    }

    void release() noexcept {
        if (!m_ptr) return;
        m_ptr->Release();
        m_ptr = nullptr;
    }

    [[nodiscard]] T *operator->() const noexcept { return m_ptr; }
    [[nodiscard]] explicit operator bool() const noexcept { return m_ptr != nullptr; }

private:
    T *m_ptr{nullptr};
};

class ScreenCapture {
public:
    [[nodiscard]] static ScreenCapture &getInstance(
        int outputIndex = 0,
        CaptureMode captureMode = CaptureMode::Cs2Window);

    ScreenCapture(const ScreenCapture &) = delete;
    ScreenCapture &operator=(const ScreenCapture &) = delete;
    ScreenCapture(ScreenCapture &&) = delete;
    ScreenCapture &operator=(ScreenCapture &&) = delete;

    [[nodiscard]] CaptureResult captureFrame();
    [[nodiscard]] CaptureInfo getCaptureInfo() const;
    [[nodiscard]] DesktopRect getCaptureRegion() const;

    ~ScreenCapture() = default;

private:
    ScreenCapture(int outputIndex,
                  CaptureMode captureMode);

    void initDXGI();
    void updateCaptureRegion(bool force);

    int m_screenWidth{0};
    int m_screenHeight{0};
    int m_regionWidth{aimer::model_contract::inputWidth};
    int m_regionHeight{aimer::model_contract::inputHeight};
    int m_outputIndex{0};
    CaptureMode m_captureMode{CaptureMode::Cs2Window};

    D3D11_BOX m_region{};
    RECT m_outputDesktopRect{};
    CaptureInfo m_info{};
    mutable std::mutex m_infoMutex;
    std::chrono::steady_clock::time_point m_lastRegionRefresh{};
    DesktopPresentClock m_presentClock;

    DXGIPtr<IDXGIOutput> m_output;
    DXGIPtr<ID3D11Device> m_device;
    DXGIPtr<IDXGIOutput1> m_output1;
    DXGIPtr<IDXGIFactory1> m_factory;
    DXGIPtr<IDXGIAdapter1> m_adapter;
    DXGIPtr<ID3D11Texture2D> m_texture;
    DXGIPtr<ID3D11DeviceContext> m_context;
    DXGIPtr<IDXGIOutputDuplication> m_duplication;
};
