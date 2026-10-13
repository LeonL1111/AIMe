/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "ScreenCapture.hpp"
#include "CoordinateTransform.hpp"

#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cwctype>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <vector>
#include <utility>
#include <opencv2/imgproc.hpp>

namespace {
[[nodiscard]] double elapsedMs(
    const std::chrono::steady_clock::time_point start,
    const std::chrono::steady_clock::time_point end) {
    return std::chrono::duration<double, std::milli>(end - start).count();
}

[[nodiscard]] int rectWidth(const RECT &rect) noexcept {
    return static_cast<int>(rect.right - rect.left);
}

[[nodiscard]] int rectHeight(const RECT &rect) noexcept {
    return static_cast<int>(rect.bottom - rect.top);
}

[[nodiscard]] std::string hrMessage(const char *operation, const HRESULT hr) {
    std::ostringstream stream;
    stream << operation << " failed, HRESULT=0x"
           << std::hex << std::uppercase << static_cast<unsigned long>(hr);
    return stream.str();
}

void requireSuccess(const HRESULT hr, const char *operation) {
    if (FAILED(hr)) throw std::runtime_error(hrMessage(operation, hr));
}

[[nodiscard]] std::wstring basenameLower(const std::wstring &path) {
    const size_t separator = path.find_last_of(L"\\/");
    std::wstring name = separator == std::wstring::npos ? path : path.substr(separator + 1);
    std::transform(name.begin(), name.end(), name.begin(), [](const wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return name;
}

[[nodiscard]] bool processIsCs2(const DWORD processId) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (!process) return false;

    std::wstring path(32768, L'\0');
    DWORD size = static_cast<DWORD>(path.size());
    const BOOL ok = QueryFullProcessImageNameW(process, 0, path.data(), &size);
    CloseHandle(process);
    if (!ok) return false;
    path.resize(size);
    return basenameLower(path) == L"cs2.exe";
}

HWND g_cachedCs2Window = nullptr;

struct InspectedCs2Window {
    HWND window{nullptr};
    CaptureWindowCandidate candidate{};
};

[[nodiscard]] bool inspectCs2Window(
    const HWND window,
    InspectedCs2Window &inspection) {
    if (!window || !IsWindow(window)) return false;

    DWORD processId = 0;
    GetWindowThreadProcessId(window, &processId);
    if (processId == 0 || !processIsCs2(processId)) return false;

    inspection = {};
    inspection.window = window;
    inspection.candidate.processWindowFound = true;
    inspection.candidate.processId = processId;
    inspection.candidate.windowHandle = reinterpret_cast<std::uintptr_t>(window);
    if (!IsWindowVisible(window) || IsIconic(window)) return true;

    RECT client{};
    if (!GetClientRect(window, &client) ||
        rectWidth(client) < 320 || rectHeight(client) < 240) {
        return true;
    }

    POINT topLeft{client.left, client.top};
    POINT bottomRight{client.right, client.bottom};
    if (!ClientToScreen(window, &topLeft) ||
        !ClientToScreen(window, &bottomRight)) {
        return true;
    }

    inspection.candidate.clientRectValid = true;
    inspection.candidate.clientRect = {
        topLeft.x,
        topLeft.y,
        bottomRight.x - topLeft.x,
        bottomRight.y - topLeft.y,
    };
    return true;
}

struct Cs2WindowSearch {
    InspectedCs2Window selected{};
    bool found{false};
};

BOOL CALLBACK enumCs2Windows(const HWND window, const LPARAM parameter) {
    auto *search = reinterpret_cast<Cs2WindowSearch *>(parameter);
    InspectedCs2Window inspection;
    if (!inspectCs2Window(window, inspection)) return TRUE;
    if (!search->found || inspection.candidate.clientRectValid) {
        search->selected = inspection;
        search->found = true;
    }
    return inspection.candidate.clientRectValid ? FALSE : TRUE;
}

[[nodiscard]] CaptureWindowCandidate findCs2WindowCandidate() {
    InspectedCs2Window cached;
    if (inspectCs2Window(g_cachedCs2Window, cached) &&
        cached.candidate.clientRectValid) {
        return cached.candidate;
    }

    Cs2WindowSearch search;
    EnumWindows(enumCs2Windows, reinterpret_cast<LPARAM>(&search));
    if (!search.found) {
        g_cachedCs2Window = nullptr;
        return {};
    }
    g_cachedCs2Window = search.selected.window;
    return search.selected.candidate;
}

class AcquiredFrameGuard {
public:
    explicit AcquiredFrameGuard(IDXGIOutputDuplication *duplication) noexcept
        : m_duplication(duplication) {
    }

    AcquiredFrameGuard(const AcquiredFrameGuard &) = delete;
    AcquiredFrameGuard &operator=(const AcquiredFrameGuard &) = delete;

    ~AcquiredFrameGuard() {
        if (m_duplication) m_duplication->ReleaseFrame();
    }

private:
    IDXGIOutputDuplication *m_duplication;
};

class MappedTextureGuard {
public:
    MappedTextureGuard(ID3D11DeviceContext *context, ID3D11Texture2D *texture) noexcept
        : m_context(context), m_texture(texture) {
    }

    MappedTextureGuard(const MappedTextureGuard &) = delete;
    MappedTextureGuard &operator=(const MappedTextureGuard &) = delete;

    ~MappedTextureGuard() {
        if (m_context && m_texture) m_context->Unmap(m_texture, 0);
    }

private:
    ID3D11DeviceContext *m_context;
    ID3D11Texture2D *m_texture;
};
} // namespace

const char *captureModeName(const CaptureMode mode) noexcept {
    return mode == CaptureMode::Cs2Window ? "cs2-window" : "primary-center";
}

const char *captureFallbackReasonName(
    const CaptureFallbackReason reason) noexcept {
    switch (reason) {
    case CaptureFallbackReason::None:
        return "none";
    case CaptureFallbackReason::Cs2WindowNotFoundOrInvalid:
        return "cs2_window_not_found_or_invalid";
    case CaptureFallbackReason::Cs2WindowOffSelectedOutput:
        return "cs2_window_off_selected_output";
    }
    return "cs2_window_not_found_or_invalid";
}

CaptureSelection resolveCaptureSelection(
    const CaptureMode requestedMode,
    const CaptureWindowCandidate &windowCandidate,
    const DesktopRect selectedOutput) noexcept {
    CaptureSelection selection;
    selection.requestedMode = requestedMode;
    selection.effectiveMode = CaptureMode::PrimaryCenter;
    selection.sourceRect = selectedOutput;

    if (requestedMode == CaptureMode::PrimaryCenter) {
        selection.outputMatch = selectedOutput.valid();
        selection.fallbackReason = CaptureFallbackReason::None;
        selection.configValid = selectedOutput.valid();
        return selection;
    }

    selection.windowPid = windowCandidate.processWindowFound
        ? windowCandidate.processId
        : 0;
    selection.windowFound = windowCandidate.processWindowFound &&
                            windowCandidate.clientRectValid &&
                            windowCandidate.clientRect.valid();
    if (!selection.windowFound) {
        selection.fallbackReason =
            CaptureFallbackReason::Cs2WindowNotFoundOrInvalid;
        return selection;
    }

    const int centerX = windowCandidate.clientRect.left +
                        windowCandidate.clientRect.width / 2;
    const int centerY = windowCandidate.clientRect.top +
                        windowCandidate.clientRect.height / 2;
    selection.outputMatch = selectedOutput.valid() &&
                            centerX >= selectedOutput.left &&
                            centerX < selectedOutput.right() &&
                            centerY >= selectedOutput.top &&
                            centerY < selectedOutput.bottom();
    if (!selection.outputMatch) {
        selection.fallbackReason =
            CaptureFallbackReason::Cs2WindowOffSelectedOutput;
        return selection;
    }

    selection.effectiveMode = CaptureMode::Cs2Window;
    selection.fallbackReason = CaptureFallbackReason::None;
    selection.configValid = true;
    selection.sourceRect = windowCandidate.clientRect;
    return selection;
}

DesktopPresentClock::DesktopPresentClock() {
    LARGE_INTEGER frequency{};
    LARGE_INTEGER counter{};
    if (!QueryPerformanceFrequency(&frequency) || frequency.QuadPart <= 0) {
        throw std::runtime_error("QueryPerformanceCounter initialization failed");
    }
    m_anchorSteady = std::chrono::steady_clock::now();
    if (!QueryPerformanceCounter(&counter)) {
        throw std::runtime_error("QueryPerformanceCounter initialization failed");
    }
    m_qpcFrequency = frequency.QuadPart;
    m_anchorQpc = counter.QuadPart;
}

DesktopPresentClock::DesktopPresentClock(
    const std::int64_t qpcFrequency,
    const std::int64_t anchorQpc,
    const std::chrono::steady_clock::time_point anchorSteady)
    : m_qpcFrequency(qpcFrequency),
      m_anchorQpc(anchorQpc),
      m_anchorSteady(anchorSteady) {
    if (m_qpcFrequency <= 0) {
        throw std::invalid_argument("QPC frequency must be positive");
    }
}

PresentTimestampStatus DesktopPresentClock::convertAndValidate(
    const std::int64_t lastPresentQpc,
    const std::chrono::steady_clock::time_point acquireReturnTime,
    std::chrono::steady_clock::time_point &presentationTime) {
    if (lastPresentQpc == 0) return PresentTimestampStatus::Zero;
    if (lastPresentQpc < 0 || m_qpcFrequency <= 0) {
        return PresentTimestampStatus::Invalid;
    }

    const long double deltaSeconds =
        (static_cast<long double>(lastPresentQpc) -
         static_cast<long double>(m_anchorQpc)) /
        static_cast<long double>(m_qpcFrequency);
    const long double deltaNanoseconds = deltaSeconds * 1'000'000'000.0L;
    if (!std::isfinite(deltaNanoseconds) ||
        deltaNanoseconds < static_cast<long double>(std::numeric_limits<std::int64_t>::min()) ||
        deltaNanoseconds > static_cast<long double>(std::numeric_limits<std::int64_t>::max())) {
        return PresentTimestampStatus::Invalid;
    }

    const auto converted = m_anchorSteady +
        std::chrono::nanoseconds(static_cast<std::int64_t>(std::llround(deltaNanoseconds)));
    if (converted > acquireReturnTime) return PresentTimestampStatus::Future;
    if (m_hasLastPresentationTime && converted <= m_lastPresentationTime) {
        return PresentTimestampStatus::NonMonotonic;
    }

    presentationTime = converted;
    m_lastPresentationTime = converted;
    m_hasLastPresentationTime = true;
    return PresentTimestampStatus::Valid;
}

ScreenCapture &ScreenCapture::getInstance(const int outputIndex,
                                          const CaptureMode captureMode) {
    static std::unique_ptr<ScreenCapture> instance;
    if (!instance ||
        instance->m_outputIndex != outputIndex ||
        instance->m_captureMode != captureMode) {
        instance.reset(new ScreenCapture(outputIndex, captureMode));
    }
    return *instance;
}

ScreenCapture::ScreenCapture(const int outputIndex,
                             const CaptureMode captureMode)
    : m_outputIndex(outputIndex),
      m_captureMode(captureMode) {
    if (outputIndex < 0) {
        throw std::invalid_argument("invalid screen capture configuration");
    }
    initDXGI();
}

CaptureResult ScreenCapture::captureFrame() {
    CaptureResult result;
    const auto captureStart = std::chrono::steady_clock::now();
    if (!m_duplication.get() || !m_context.get() || !m_texture.get()) {
        initDXGI();
    }
    updateCaptureRegion(false);

    DXGI_OUTDUPL_FRAME_INFO frameInfo{};
    DXGIPtr<IDXGIResource> desktopResource;
    const HRESULT acquireHr = m_duplication->AcquireNextFrame(
        10, &frameInfo, desktopResource.ptrAddress());
    result.acquireReturnTime = std::chrono::steady_clock::now();
    result.lastPresentQpc = frameInfo.LastPresentTime.QuadPart;
    result.accumulatedFrames = frameInfo.AccumulatedFrames;

    if (acquireHr == DXGI_ERROR_WAIT_TIMEOUT) {
        result.status = CaptureStatus::Timeout;
        result.captureMs = elapsedMs(captureStart, result.acquireReturnTime);
        return result;
    }
    if (acquireHr == DXGI_ERROR_ACCESS_LOST || acquireHr == DXGI_ERROR_INVALID_CALL) {
        initDXGI();
        result.status = CaptureStatus::Reinitialized;
        result.captureMs = elapsedMs(captureStart, std::chrono::steady_clock::now());
        return result;
    }
    if (FAILED(acquireHr)) {
        throw std::runtime_error(hrMessage("AcquireNextFrame", acquireHr));
    }
    AcquiredFrameGuard frameGuard(m_duplication.get());

    const PresentTimestampStatus timestampStatus = m_presentClock.convertAndValidate(
        result.lastPresentQpc, result.acquireReturnTime, result.presentationTime);
    if (timestampStatus == PresentTimestampStatus::Zero) {
        result.status = CaptureStatus::NoDesktopUpdate;
        result.captureMs = elapsedMs(captureStart, std::chrono::steady_clock::now());
        return result;
    }
    if (timestampStatus != PresentTimestampStatus::Valid) {
        result.status = CaptureStatus::TimestampInvalid;
        result.captureMs = elapsedMs(captureStart, std::chrono::steady_clock::now());
        return result;
    }

    DXGIPtr<ID3D11Texture2D> desktopTexture;
    const HRESULT queryHr = desktopResource->QueryInterface(
        __uuidof(ID3D11Texture2D), desktopTexture.voidPtrAddress());
    if (FAILED(queryHr)) {
        result.status = CaptureStatus::CopyFailed;
        result.captureMs = elapsedMs(captureStart, std::chrono::steady_clock::now());
        return result;
    }

    m_context->CopySubresourceRegion(m_texture.getAddress(), 0, 0, 0, 0,
                                     desktopTexture.getAddress(), 0, &m_region);

    D3D11_MAPPED_SUBRESOURCE mapped{};
    const HRESULT mapHr = m_context->Map(m_texture.getAddress(), 0,
                                         D3D11_MAP_READ, 0, &mapped);
    if (FAILED(mapHr)) {
        result.status = CaptureStatus::CopyFailed;
        result.captureMs = elapsedMs(captureStart, std::chrono::steady_clock::now());
        return result;
    }
    MappedTextureGuard mappedGuard(m_context.getAddress(), m_texture.getAddress());

    const cv::Mat bgra(m_regionHeight, m_regionWidth,
                       CV_8UC4, mapped.pData, mapped.RowPitch);
    cv::cvtColor(bgra, result.frame, cv::COLOR_BGRA2BGR);
    result.info = getCaptureInfo();
    CoordinateTransform(result.info.regionLeft,
                        result.info.regionTop,
                        result.info.regionWidth,
                        result.info.regionHeight)
        .requireNativeFrame(result.frame);
    result.status = result.frame.empty()
                        ? CaptureStatus::CopyFailed
                        : CaptureStatus::FrameReady;
    result.captureMs = elapsedMs(captureStart, std::chrono::steady_clock::now());
    return result;
}

CaptureInfo ScreenCapture::getCaptureInfo() const {
    std::scoped_lock lock(m_infoMutex);
    return m_info;
}

DesktopRect ScreenCapture::getCaptureRegion() const {
    return getCaptureInfo().desktopRegion();
}

void ScreenCapture::initDXGI() {
    m_output.release();
    m_device.release();
    m_output1.release();
    m_factory.release();
    m_adapter.release();
    m_texture.release();
    m_context.release();
    m_duplication.release();

    requireSuccess(CreateDXGIFactory1(__uuidof(IDXGIFactory1), m_factory.voidPtrAddress()),
                   "CreateDXGIFactory1");

    struct OutputCandidate {
        UINT rawIndex{0};
        bool primary{false};
    };
    std::vector<OutputCandidate> candidates;

    UINT rawIndex = 0;
    for (UINT adapterIndex = 0;; ++adapterIndex) {
        DXGIPtr<IDXGIAdapter1> adapter;
        const HRESULT adapterHr = m_factory->EnumAdapters1(adapterIndex, adapter.ptrAddress());
        if (adapterHr == DXGI_ERROR_NOT_FOUND) break;
        requireSuccess(adapterHr, "EnumAdapters1");

        for (UINT outputIndex = 0;; ++outputIndex) {
            DXGIPtr<IDXGIOutput> output;
            const HRESULT outputHr = adapter->EnumOutputs(outputIndex, output.ptrAddress());
            if (outputHr == DXGI_ERROR_NOT_FOUND) break;
            requireSuccess(outputHr, "EnumOutputs");

            DXGI_OUTPUT_DESC desc{};
            requireSuccess(output->GetDesc(&desc), "IDXGIOutput::GetDesc");
            MONITORINFO info{};
            info.cbSize = sizeof(info);
            const bool primary = GetMonitorInfoW(desc.Monitor, &info) != FALSE &&
                                 (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
            candidates.push_back({rawIndex++, primary});
        }
    }

    if (candidates.empty()) throw std::runtime_error("no desktop output is available");

    UINT selectedRawIndex = candidates.front().rawIndex;
    if (m_outputIndex == 0) {
        const auto primary = std::find_if(candidates.begin(), candidates.end(),
                                          [](const OutputCandidate &item) { return item.primary; });
        if (primary != candidates.end()) selectedRawIndex = primary->rawIndex;
    } else {
        int nonPrimaryOrdinal = 0;
        bool found = false;
        for (const auto &candidate : candidates) {
            if (candidate.primary) continue;
            if (++nonPrimaryOrdinal == m_outputIndex) {
                selectedRawIndex = candidate.rawIndex;
                found = true;
                break;
            }
        }
        if (!found) throw std::runtime_error("requested desktop output is unavailable");
    }

    UINT currentRawIndex = 0;
    bool selected = false;
    for (UINT adapterIndex = 0; !selected; ++adapterIndex) {
        m_adapter.release();
        const HRESULT adapterHr = m_factory->EnumAdapters1(adapterIndex, m_adapter.ptrAddress());
        if (adapterHr == DXGI_ERROR_NOT_FOUND) break;
        requireSuccess(adapterHr, "EnumAdapters1(select)");

        for (UINT outputIndex = 0;; ++outputIndex) {
            m_output.release();
            const HRESULT outputHr = m_adapter->EnumOutputs(outputIndex, m_output.ptrAddress());
            if (outputHr == DXGI_ERROR_NOT_FOUND) break;
            requireSuccess(outputHr, "EnumOutputs(select)");

            if (currentRawIndex++ == selectedRawIndex) {
                selected = true;
                break;
            }
        }
    }
    if (!selected) throw std::runtime_error("failed to select desktop output");

    constexpr UINT deviceFlags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    requireSuccess(D3D11CreateDevice(m_adapter.getAddress(), D3D_DRIVER_TYPE_UNKNOWN,
                                     nullptr, deviceFlags, nullptr, 0,
                                     D3D11_SDK_VERSION, m_device.ptrAddress(),
                                     nullptr, m_context.ptrAddress()),
                   "D3D11CreateDevice");
    requireSuccess(m_output->QueryInterface(__uuidof(IDXGIOutput1), m_output1.voidPtrAddress()),
                   "QueryInterface(IDXGIOutput1)");
    requireSuccess(m_output1->DuplicateOutput(m_device.getAddress(), m_duplication.ptrAddress()),
                   "DuplicateOutput");

    DXGI_OUTPUT_DESC outputDesc{};
    requireSuccess(m_output->GetDesc(&outputDesc), "IDXGIOutput::GetDesc");
    m_outputDesktopRect = outputDesc.DesktopCoordinates;
    m_screenWidth = rectWidth(m_outputDesktopRect);
    m_screenHeight = rectHeight(m_outputDesktopRect);

    if (m_regionWidth > m_screenWidth || m_regionHeight > m_screenHeight) {
        throw std::runtime_error("capture crop is larger than the selected desktop output");
    }

    updateCaptureRegion(true);

    D3D11_TEXTURE2D_DESC textureDesc{};
    textureDesc.Width = static_cast<UINT>(m_regionWidth);
    textureDesc.Height = static_cast<UINT>(m_regionHeight);
    textureDesc.MipLevels = 1;
    textureDesc.ArraySize = 1;
    textureDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    textureDesc.SampleDesc.Count = 1;
    textureDesc.Usage = D3D11_USAGE_STAGING;
    textureDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    requireSuccess(m_device->CreateTexture2D(&textureDesc, nullptr, m_texture.ptrAddress()),
                   "CreateTexture2D(staging)");

    MONITORINFO monitorInfo{};
    monitorInfo.cbSize = sizeof(monitorInfo);
    const bool primary = GetMonitorInfoW(outputDesc.Monitor, &monitorInfo) != FALSE &&
                         (monitorInfo.dwFlags & MONITORINFOF_PRIMARY) != 0;
    std::cout << "ScreenCapture: output=" << m_outputIndex
              << " raw=" << selectedRawIndex
              << " primary=" << (primary ? "true" : "false")
              << " size=" << m_screenWidth << 'x' << m_screenHeight
              << " mode=" << captureModeName(m_captureMode) << std::endl;
}

void ScreenCapture::updateCaptureRegion(const bool force) {
    const auto now = std::chrono::steady_clock::now();
    if (!force && now - m_lastRegionRefresh < std::chrono::milliseconds(250)) return;
    m_lastRegionRefresh = now;

    const DesktopRect selectedOutput{
        m_outputDesktopRect.left,
        m_outputDesktopRect.top,
        m_screenWidth,
        m_screenHeight,
    };
    const CaptureWindowCandidate windowCandidate =
        m_captureMode == CaptureMode::Cs2Window
            ? findCs2WindowCandidate()
            : CaptureWindowCandidate{};
    const CaptureSelection selection = resolveCaptureSelection(
        m_captureMode, windowCandidate, selectedOutput);
    const RECT sourceRect{
        selection.sourceRect.left,
        selection.sourceRect.top,
        selection.sourceRect.right(),
        selection.sourceRect.bottom(),
    };

    const cv::Rect outputBounds(
        m_outputDesktopRect.left,
        m_outputDesktopRect.top,
        m_screenWidth,
        m_screenHeight);
    const cv::Rect sourceBounds(
        sourceRect.left,
        sourceRect.top,
        rectWidth(sourceRect),
        rectHeight(sourceRect));
    const cv::Rect desktopRegion = CoordinateTransform::centeredNativeRegion(
        outputBounds, sourceBounds);
    const int regionLeft = desktopRegion.x - m_outputDesktopRect.left;
    const int regionTop = desktopRegion.y - m_outputDesktopRect.top;

    m_region.left = static_cast<UINT>(regionLeft);
    m_region.top = static_cast<UINT>(regionTop);
    m_region.right = static_cast<UINT>(regionLeft + m_regionWidth);
    m_region.bottom = static_cast<UINT>(regionTop + m_regionHeight);
    m_region.front = 0;
    m_region.back = 1;

    CaptureInfo info;
    info.requestedMode = captureModeName(selection.requestedMode);
    info.effectiveMode = captureModeName(selection.effectiveMode);
    info.mode = info.effectiveMode;
    info.windowFound = selection.windowFound;
    info.windowPid = selection.windowPid;
    info.windowHandle = selection.windowFound ? windowCandidate.windowHandle : 0;
    info.outputDesktopRegion = selectedOutput;
    info.outputMatch = selection.outputMatch;
    info.fallbackReason = selection.fallbackReason;
    info.configValid = selection.configValid;
    info.captureLeft = sourceRect.left;
    info.captureTop = sourceRect.top;
    info.captureWidth = rectWidth(sourceRect);
    info.captureHeight = rectHeight(sourceRect);
    info.regionLeft = desktopRegion.x;
    info.regionTop = desktopRegion.y;
    info.regionWidth = desktopRegion.width;
    info.regionHeight = desktopRegion.height;

    std::scoped_lock lock(m_infoMutex);
    m_info = std::move(info);
}
