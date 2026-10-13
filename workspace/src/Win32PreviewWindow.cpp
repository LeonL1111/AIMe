/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "Win32PreviewWindow.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <limits>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

#include <Windows.h>

namespace {
constexpr wchar_t WINDOW_CLASS_NAME[] = L"AIMeV121DebugPreviewWindow";
constexpr DWORD WINDOW_STYLE = WS_OVERLAPPEDWINDOW;
constexpr DWORD WINDOW_EX_STYLE = WS_EX_TOPMOST | WS_EX_NOACTIVATE;
constexpr UINT WM_PREVIEW_FRAME_READY = WM_APP + 0x21;
constexpr int CAPTURE_CLEARANCE_PX = 12;

[[nodiscard]] DesktopRect desktopRect(const RECT &rectangle) noexcept {
    return {rectangle.left,
            rectangle.top,
            static_cast<int>(rectangle.right - rectangle.left),
            static_cast<int>(rectangle.bottom - rectangle.top)};
}

[[nodiscard]] RECT win32Rect(const DesktopRect rectangle) noexcept {
    return {rectangle.left, rectangle.top, rectangle.right(), rectangle.bottom()};
}

[[nodiscard]] bool fitsInside(const DesktopRect rectangle,
                              const DesktopRect workArea) noexcept {
    return rectangle.valid() && workArea.valid() &&
           rectangle.left >= workArea.left && rectangle.top >= workArea.top &&
           rectangle.right() <= workArea.right() &&
           rectangle.bottom() <= workArea.bottom();
}

[[nodiscard]] bool hasCaptureClearance(const DesktopRect windowRect,
                                       const DesktopRect captureRegion) noexcept {
    if (!windowRect.valid() || !captureRegion.valid()) return false;
    return windowRect.right() <= captureRegion.left - CAPTURE_CLEARANCE_PX ||
           windowRect.left >= captureRegion.right() + CAPTURE_CLEARANCE_PX ||
           windowRect.bottom() <= captureRegion.top - CAPTURE_CLEARANCE_PX ||
           windowRect.top >= captureRegion.bottom() + CAPTURE_CLEARANCE_PX;
}

[[nodiscard]] std::string desktopRectText(const DesktopRect rectangle) {
    std::ostringstream stream;
    stream << rectangle.left << ',' << rectangle.top << ','
           << rectangle.width << 'x' << rectangle.height;
    return stream.str();
}

[[nodiscard]] long long placementDistanceSquared(
    const DesktopRect lhs, const DesktopRect rhs) noexcept {
    const long long dx = static_cast<long long>(lhs.left) - rhs.left;
    const long long dy = static_cast<long long>(lhs.top) - rhs.top;
    return dx * dx + dy * dy;
}

struct MonitorWorkArea {
    HMONITOR monitor{nullptr};
    DesktopRect workArea{};
};

BOOL CALLBACK collectMonitorWorkArea(HMONITOR monitor, HDC, LPRECT,
                                     LPARAM parameter) {
    auto *areas = reinterpret_cast<std::vector<MonitorWorkArea> *>(parameter);
    if (areas == nullptr) return FALSE;
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(monitor, &info) != FALSE) {
        areas->push_back({monitor, desktopRect(info.rcWork)});
    }
    return TRUE;
}

[[nodiscard]] std::vector<DesktopRect> orderedMonitorWorkAreas(
    const DesktopRect captureRegion) {
    std::vector<MonitorWorkArea> monitors;
    (void)EnumDisplayMonitors(nullptr, nullptr, collectMonitorWorkArea,
                              reinterpret_cast<LPARAM>(&monitors));
    if (monitors.empty()) return {};

    RECT captureRect = win32Rect(captureRegion);
    const HMONITOR captureMonitor = MonitorFromRect(
        &captureRect, MONITOR_DEFAULTTONEAREST);
    std::vector<DesktopRect> result;
    result.reserve(monitors.size());
    const auto current = std::find_if(
        monitors.begin(), monitors.end(),
        [captureMonitor](const MonitorWorkArea &item) {
            return item.monitor == captureMonitor;
        });
    if (current != monitors.end()) result.push_back(current->workArea);
    for (const MonitorWorkArea &monitor : monitors) {
        if (monitor.monitor != captureMonitor) result.push_back(monitor.workArea);
    }
    return result;
}

[[nodiscard]] UINT windowDpi(const HWND window) noexcept {
    using GetDpiForWindowFn = UINT(WINAPI *)(HWND);
    const HMODULE user32 = GetModuleHandleW(L"user32.dll");
    const auto getDpiForWindow = user32 == nullptr ? nullptr
        : reinterpret_cast<GetDpiForWindowFn>(GetProcAddress(user32, "GetDpiForWindow"));
    return getDpiForWindow == nullptr ? 96U : std::max(96U, getDpiForWindow(window));
}

RECT adjustedWindowRect(const cv::Size clientSize, const UINT dpi) noexcept {
    RECT rectangle{0, 0, std::max(1, clientSize.width), std::max(1, clientSize.height)};
    using AdjustWindowRectExForDpiFn = BOOL(WINAPI *)(LPRECT, DWORD, BOOL, DWORD, UINT);
    const HMODULE user32 = GetModuleHandleW(L"user32.dll");
    const auto adjustForDpi = user32 == nullptr ? nullptr
        : reinterpret_cast<AdjustWindowRectExForDpiFn>(
            GetProcAddress(user32, "AdjustWindowRectExForDpi"));
    if (adjustForDpi != nullptr) {
        (void)adjustForDpi(&rectangle, WINDOW_STYLE, FALSE, WINDOW_EX_STYLE, dpi);
    } else {
        (void)AdjustWindowRectEx(&rectangle, WINDOW_STYLE, FALSE, WINDOW_EX_STYLE);
    }
    return rectangle;
}

struct DibBuffer {
    HDC deviceContext{nullptr};
    HBITMAP bitmap{nullptr};
    HGDIOBJ previousBitmap{nullptr};
    std::uint32_t *pixels{nullptr};
    int width{0};
    int height{0};

    DibBuffer() = default;
    DibBuffer(const DibBuffer &) = delete;
    DibBuffer &operator=(const DibBuffer &) = delete;

    DibBuffer(DibBuffer &&other) noexcept {
        swap(other);
    }

    DibBuffer &operator=(DibBuffer &&other) noexcept {
        if (this != &other) {
            reset();
            swap(other);
        }
        return *this;
    }

    ~DibBuffer() {
        reset();
    }

    void swap(DibBuffer &other) noexcept {
        using std::swap;
        swap(deviceContext, other.deviceContext);
        swap(bitmap, other.bitmap);
        swap(previousBitmap, other.previousBitmap);
        swap(pixels, other.pixels);
        swap(width, other.width);
        swap(height, other.height);
    }

    void reset() noexcept {
        if (deviceContext != nullptr && previousBitmap != nullptr) {
            (void)SelectObject(deviceContext, previousBitmap);
        }
        if (bitmap != nullptr) {
            (void)DeleteObject(bitmap);
        }
        if (deviceContext != nullptr) {
            (void)DeleteDC(deviceContext);
        }
        deviceContext = nullptr;
        bitmap = nullptr;
        previousBitmap = nullptr;
        pixels = nullptr;
        width = 0;
        height = 0;
    }

    [[nodiscard]] bool valid() const noexcept {
        return deviceContext != nullptr && bitmap != nullptr && pixels != nullptr &&
               width > 0 && height > 0;
    }
};

[[nodiscard]] DibBuffer createDibBuffer(const cv::Size size) {
    DibBuffer result;
    result.width = std::max(1, size.width);
    result.height = std::max(1, size.height);

    BITMAPINFO bitmapInfo{};
    bitmapInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bitmapInfo.bmiHeader.biWidth = result.width;
    bitmapInfo.bmiHeader.biHeight = -result.height;
    bitmapInfo.bmiHeader.biPlanes = 1;
    bitmapInfo.bmiHeader.biBitCount = 32;
    bitmapInfo.bmiHeader.biCompression = BI_RGB;

    void *bits = nullptr;
    result.bitmap = CreateDIBSection(nullptr, &bitmapInfo, DIB_RGB_COLORS,
                                     &bits, nullptr, 0);
    if (result.bitmap == nullptr || bits == nullptr) {
        result.reset();
        throw std::runtime_error("CreateDIBSection failed");
    }
    result.deviceContext = CreateCompatibleDC(nullptr);
    if (result.deviceContext == nullptr) {
        result.reset();
        throw std::runtime_error("CreateCompatibleDC failed");
    }
    result.previousBitmap = SelectObject(result.deviceContext, result.bitmap);
    if (result.previousBitmap == nullptr || result.previousBitmap == HGDI_ERROR) {
        result.reset();
        throw std::runtime_error("SelectObject failed for preview DIBSection");
    }
    result.pixels = static_cast<std::uint32_t *>(bits);
    return result;
}

void fillBlack(DibBuffer &buffer) noexcept {
    if (!buffer.valid()) return;
    const std::size_t pixelCount = static_cast<std::size_t>(buffer.width) *
                                   static_cast<std::size_t>(buffer.height);
    std::fill_n(buffer.pixels, pixelCount, 0xFF000000U);
}

void copyBgrToCanvas(DibBuffer &buffer,
                     const std::vector<unsigned char> &sourceBytes,
                     const cv::Size sourceSize,
                     const std::size_t sourceStride,
                     const cv::Size canvasSize) {
    fillBlack(buffer);
    if (sourceBytes.empty() || sourceSize.width <= 0 || sourceSize.height <= 0) return;

    const PreviewFitRect destination = Win32PreviewWindow::fitImageToClient(
        sourceSize, canvasSize);
    BITMAPINFO sourceInfo{};
    sourceInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    sourceInfo.bmiHeader.biWidth = sourceSize.width;
    sourceInfo.bmiHeader.biHeight = -sourceSize.height;
    sourceInfo.bmiHeader.biPlanes = 1;
    sourceInfo.bmiHeader.biBitCount = 24;
    sourceInfo.bmiHeader.biCompression = BI_RGB;
    sourceInfo.bmiHeader.biSizeImage = static_cast<DWORD>(
        sourceStride * static_cast<std::size_t>(sourceSize.height));
    SetStretchBltMode(buffer.deviceContext, HALFTONE);
    SetBrushOrgEx(buffer.deviceContext, 0, 0, nullptr);
    const int copiedLines = StretchDIBits(
        buffer.deviceContext,
        destination.x, destination.y, destination.width, destination.height,
        0, 0, sourceSize.width, sourceSize.height,
        sourceBytes.data(), &sourceInfo, DIB_RGB_COLORS, SRCCOPY);
    if (copiedLines == GDI_ERROR) {
        throw std::runtime_error("StretchDIBits failed for preview back buffer");
    }
}
}  // namespace

struct Win32PreviewWindow::Impl {
    HWND window{nullptr};
    mutable std::mutex bufferMutex;
    std::array<DibBuffer, 2> buffers{};
    int frontIndex{0};
    int backIndex{1};
    cv::Size canvasSize{};
    std::vector<unsigned char> lastBgr;
    std::size_t lastBgrStride{0};
    cv::Size lastImageSize{};
    bool hasFrame{false};
    bool userCloseRequested{false};
    std::uint64_t presentGeneration{0};
    std::string placementError;
    std::optional<DesktopRect> normalRect;
    UINT normalDpi{96};
    UINT dpi{96};
    HMONITOR normalMonitor{nullptr};
    bool creating{false};
    bool initialPlacementPending{false};
    bool dragging{false};
    DesktopRect captureRegion{};
    std::function<DesktopRect()> captureRegionProvider;
    std::function<void(const PreviewOutputSafety &)> outputSafetyCallback;
    std::exception_ptr callbackError;

    void saveNormalPlacement() noexcept {
        if (creating || window == nullptr || IsIconic(window) || IsZoomed(window)) return;
        RECT rectangle{};
        if (GetWindowRect(window, &rectangle) && desktopRect(rectangle).valid()) {
            normalRect = desktopRect(rectangle);
            normalDpi = dpi;
            normalMonitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
        }
    }

    void reportSafety() noexcept {
        try {
            if (captureRegionProvider) captureRegion = captureRegionProvider();
            PreviewOutputSafety state;
            state.dragging = dragging;
            state.captureKnown = captureRegion.valid();
            state.dpi = dpi;
            RECT rectangle{};
            if (window != nullptr) {
                state.visible = IsWindowVisible(window) && !IsIconic(window);
                if (GetWindowRect(window, &rectangle)) {
                    state.windowRect = desktopRect(rectangle);
                    state.overlapsCapture = state.captureKnown &&
                        !hasCaptureClearance(state.windowRect, captureRegion);
                } else {
                    state.captureKnown = false;
                }
            }
            if (outputSafetyCallback) outputSafetyCallback(state);
        } catch (...) {
            // Exceptions cannot unwind through USER32; processEvents reports them.
            if (!callbackError) callbackError = std::current_exception();
        }
    }

    void restoreReachablePlacement(const bool topologyChanged) noexcept {
        try {
            if (window == nullptr || dragging || IsIconic(window) || IsZoomed(window)) return;
            RECT rectangle{};
            if (!GetWindowRect(window, &rectangle)) return;
            const auto workAreas = orderedMonitorWorkAreas(desktopRect(rectangle));
            MONITORINFO info{};
            info.cbSize = sizeof(info);
            const bool monitorRemoved = topologyChanged && normalMonitor != nullptr &&
                !GetMonitorInfoW(normalMonitor, &info);
            const DesktopRect current = desktopRect(rectangle);
            const DesktopRect restored = Win32PreviewWindow::restoreReachablePlacementForTesting(
                current, dpi, workAreas, monitorRemoved);
            if ((current.left != restored.left || current.top != restored.top) &&
                !SetWindowPos(window, HWND_TOPMOST, restored.left, restored.top, 0, 0,
                    SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER)) {
                throw std::runtime_error("preview position recovery failed error=" +
                    std::to_string(GetLastError()));
            }
        } catch (...) {
            if (!callbackError) callbackError = std::current_exception();
        }
    }

    [[nodiscard]] bool ensureCanvasLocked(const cv::Size requestedSize) {
        const cv::Size size{std::max(1, requestedSize.width),
                            std::max(1, requestedSize.height)};
        if (canvasSize == size && buffers[0].valid() && buffers[1].valid()) return true;

        try {
            std::array<DibBuffer, 2> replacement;
            replacement[0] = createDibBuffer(size);
            replacement[1] = createDibBuffer(size);
            buffers = std::move(replacement);
        } catch (const std::exception &) {
            return false;
        }
        canvasSize = size;
        frontIndex = 0;
        backIndex = 1;
        if (hasFrame) {
            copyBgrToCanvas(buffers[frontIndex], lastBgr, lastImageSize,
                            lastBgrStride, canvasSize);
            copyBgrToCanvas(buffers[backIndex], lastBgr, lastImageSize,
                            lastBgrStride, canvasSize);
        } else {
            fillBlack(buffers[frontIndex]);
            fillBlack(buffers[backIndex]);
        }
        return true;
    }

    static LRESULT CALLBACK windowProcedure(HWND window, UINT message,
                                            WPARAM wParam, LPARAM lParam) {
        Impl *self = reinterpret_cast<Impl *>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            const auto *create = reinterpret_cast<CREATESTRUCTW *>(lParam);
            self = static_cast<Impl *>(create->lpCreateParams);
            SetWindowLongPtrW(window, GWLP_USERDATA,
                              reinterpret_cast<LONG_PTR>(self));
            self->window = window;
        }
        if (self == nullptr) return DefWindowProcW(window, message, wParam, lParam);

        switch (message) {
            case WM_CLOSE:
                self->saveNormalPlacement();
                self->userCloseRequested = true;
                DestroyWindow(window);
                return 0;
            case WM_NCDESTROY:
                self->window = nullptr;
                self->dragging = false;
                self->reportSafety();
                SetWindowLongPtrW(window, GWLP_USERDATA, 0);
                return DefWindowProcW(window, message, wParam, lParam);
            case WM_ERASEBKGND:
                return 1;
            case WM_MOUSEACTIVATE:
                return MA_NOACTIVATE;
            case WM_ENTERSIZEMOVE:
                self->dragging = true;
                self->reportSafety();
                return 0;
            case WM_EXITSIZEMOVE:
                self->dragging = false;
                self->restoreReachablePlacement(false);
                self->saveNormalPlacement();
                self->reportSafety();
                return 0;
            case WM_WINDOWPOSCHANGED: {
                const LRESULT result = DefWindowProcW(window, message, wParam, lParam);
                if (!self->creating) self->restoreReachablePlacement(false);
                self->saveNormalPlacement();
                self->reportSafety();
                return result;
            }
            case WM_SHOWWINDOW:
                self->reportSafety();
                return DefWindowProcW(window, message, wParam, lParam);
            case WM_DISPLAYCHANGE:
                self->restoreReachablePlacement(true);
                self->saveNormalPlacement();
                self->reportSafety();
                return 0;
            case WM_SIZE: {
                const cv::Size clientSize{std::max(1, static_cast<int>(LOWORD(lParam))),
                                          std::max(1, static_cast<int>(HIWORD(lParam)))};
                try {
                    std::lock_guard lock(self->bufferMutex);
                    (void)self->ensureCanvasLocked(clientSize);
                } catch (const std::exception &) {
                    // Keep the last valid front buffer if a resize allocation fails.
                }
                self->saveNormalPlacement();
                self->reportSafety();
                return 0;
            }
            case WM_PREVIEW_FRAME_READY:
                (void)InvalidateRect(window, nullptr, FALSE);
                return 0;
            case WM_DPICHANGED: {
                self->dpi = std::max(96U, static_cast<UINT>(HIWORD(wParam)));
                const RECT *suggested = reinterpret_cast<const RECT *>(lParam);
                if (suggested != nullptr) {
                    SetWindowPos(window, HWND_TOPMOST, suggested->left, suggested->top,
                                 suggested->right - suggested->left,
                                 suggested->bottom - suggested->top,
                                 SWP_NOACTIVATE | SWP_NOOWNERZORDER);
                }
                self->saveNormalPlacement();
                self->reportSafety();
                return 0;
            }
            case WM_PAINT:
                self->paint();
                return 0;
            default:
                return DefWindowProcW(window, message, wParam, lParam);
        }
    }

    void paint() noexcept {
        if (window == nullptr) return;
        PAINTSTRUCT paintStruct{};
        HDC deviceContext = BeginPaint(window, &paintStruct);
        if (deviceContext == nullptr) return;

        RECT client{};
        GetClientRect(window, &client);
        const int clientWidth = client.right - client.left;
        const int clientHeight = client.bottom - client.top;
        {
            std::lock_guard lock(bufferMutex);
            if (clientWidth > 0 && clientHeight > 0 &&
                buffers[frontIndex].valid()) {
                DibBuffer &front = buffers[frontIndex];
                if (front.width == clientWidth && front.height == clientHeight) {
                    (void)BitBlt(deviceContext, 0, 0, clientWidth, clientHeight,
                                 front.deviceContext, 0, 0, SRCCOPY);
                } else {
                    SetStretchBltMode(deviceContext, HALFTONE);
                    SetBrushOrgEx(deviceContext, 0, 0, nullptr);
                    (void)StretchBlt(deviceContext, 0, 0, clientWidth, clientHeight,
                                     front.deviceContext, 0, 0, front.width, front.height,
                                     SRCCOPY);
                }
            }
        }
        EndPaint(window, &paintStruct);
    }
};

Win32PreviewWindow::Win32PreviewWindow() : m_impl(std::make_unique<Impl>()) {}

Win32PreviewWindow::~Win32PreviewWindow() {
    close();
}

bool Win32PreviewWindow::create(const std::wstring &title,
                                const cv::Size initialClientSize,
                                const bool visible) {
    if (m_impl->window != nullptr) return true;
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_HREDRAW | CS_VREDRAW | CS_OWNDC;
    windowClass.lpfnWndProc = Impl::windowProcedure;
    windowClass.hInstance = GetModuleHandleW(nullptr);
    windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    windowClass.hbrBackground = nullptr;
    windowClass.lpszClassName = WINDOW_CLASS_NAME;
    SetLastError(ERROR_SUCCESS);
    const ATOM atom = RegisterClassExW(&windowClass);
    if (atom == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;

    const auto saved = m_impl->normalRect;
    const RECT rectangle = adjustedWindowRect(initialClientSize, m_impl->normalDpi);
    m_impl->userCloseRequested = false;
    m_impl->creating = true;
    m_impl->initialPlacementPending = !saved.has_value();
    const HWND window = CreateWindowExW(
        WINDOW_EX_STYLE, WINDOW_CLASS_NAME, title.c_str(), WINDOW_STYLE,
        saved ? saved->left : CW_USEDEFAULT, saved ? saved->top : CW_USEDEFAULT,
        saved ? saved->width : rectangle.right - rectangle.left,
        saved ? saved->height : rectangle.bottom - rectangle.top,
        nullptr, nullptr, GetModuleHandleW(nullptr), m_impl.get());
    m_impl->creating = false;
    if (window == nullptr) return false;

    const UINT dpi = windowDpi(window);
    m_impl->dpi = dpi;
    if (!saved && dpi != 96U) {
        const RECT dpiRectangle = adjustedWindowRect(initialClientSize, dpi);
        SetWindowPos(window, nullptr, 0, 0,
                     dpiRectangle.right - dpiRectangle.left,
                     dpiRectangle.bottom - dpiRectangle.top,
                     SWP_NOMOVE | SWP_NOACTIVATE | SWP_NOZORDER);
    }
    m_impl->restoreReachablePlacement(true);
    m_impl->saveNormalPlacement();

    RECT client{};
    GetClientRect(window, &client);
    bool canvasReady = false;
    {
        std::lock_guard lock(m_impl->bufferMutex);
        canvasReady = m_impl->ensureCanvasLocked({client.right - client.left,
                                                client.bottom - client.top});
    }
    if (!canvasReady) {
        DestroyWindow(window);
        return false;
    }
    if (visible) {
        showNoActivate();
    }
    m_impl->reportSafety();
    return true;
}

bool Win32PreviewWindow::ensureOutsideCapture(
    const DesktopRect captureRegion,
    const bool preferOrderedPlacement) {
    const HWND window = m_impl->window;
    m_impl->placementError.clear();
    updateCaptureRegion(captureRegion);
    if (!m_impl->initialPlacementPending) {
        RECT rectangle{};
        return window != nullptr && GetWindowRect(window, &rectangle) &&
            hasCaptureClearance(desktopRect(rectangle), captureRegion);
    }
    m_impl->initialPlacementPending = false;
    if (window == nullptr || !captureRegion.valid()) {
        m_impl->placementError = "invalid window or capture region=" +
            desktopRectText(captureRegion);
        return false;
    }
    const std::vector<DesktopRect> workAreas =
        orderedMonitorWorkAreas(captureRegion);

    RECT currentRect{};
    if (GetWindowRect(window, &currentRect) == FALSE) {
        m_impl->placementError = "GetWindowRect failed error=" + std::to_string(GetLastError());
        return false;
    }
    const DesktopRect current = desktopRect(currentRect);
    const auto placement = chooseSafePlacementForTesting(
        captureRegion, current, workAreas, preferOrderedPlacement);
    if (!placement) {
        m_impl->placementError = "no candidate current=" + desktopRectText(current) +
            " capture=" + desktopRectText(captureRegion);
        return false;
    }
    UINT flags = SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
    if (placement->left == current.left && placement->top == current.top) flags |= SWP_NOMOVE;
    if (!SetWindowPos(window, HWND_TOPMOST, placement->left, placement->top, 0, 0, flags)) {
        m_impl->placementError = "SetWindowPos failed error=" + std::to_string(GetLastError());
        return false;
    }
    RECT appliedRect{};
    if (!GetWindowRect(window, &appliedRect)) {
        m_impl->placementError = "GetWindowRect after placement failed error=" +
            std::to_string(GetLastError());
        return false;
    }
    const bool clear = hasCaptureClearance(desktopRect(appliedRect), captureRegion);
    if (!clear) m_impl->placementError = "applied placement overlaps capture=" +
        desktopRectText(captureRegion);
    return clear;
}

void Win32PreviewWindow::setOutputSafetyCallback(
    std::function<void(const PreviewOutputSafety &)> callback,
    std::function<DesktopRect()> captureRegionProvider) {
    m_impl->outputSafetyCallback = std::move(callback);
    m_impl->captureRegionProvider = std::move(captureRegionProvider);
    m_impl->reportSafety();
}

void Win32PreviewWindow::updateCaptureRegion(const DesktopRect captureRegion) noexcept {
    m_impl->captureRegion = captureRegion;
    m_impl->reportSafety();
}

void Win32PreviewWindow::showNoActivate() noexcept {
    const HWND window = m_impl->window;
    if (window == nullptr) return;
    (void)SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0,
                       SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE |
                           SWP_NOOWNERZORDER);
    (void)ShowWindow(window, SW_SHOWNOACTIVATE);
    (void)InvalidateRect(window, nullptr, FALSE);
    m_impl->reportSafety();
}

void Win32PreviewWindow::present(const cv::Mat &bgrImage) {
    const HWND window = m_impl->window;
    if (window == nullptr) throw std::runtime_error("preview window is not open");
    if (bgrImage.empty() || bgrImage.type() != CV_8UC3) {
        throw std::invalid_argument("preview image must be a non-empty CV_8UC3 matrix");
    }

    RECT client{};
    GetClientRect(window, &client);
    const cv::Size requestedClient{client.right - client.left, client.bottom - client.top};
    const cv::Mat contiguous = bgrImage.isContinuous() ? bgrImage : bgrImage.clone();
    const std::size_t rowBytes = static_cast<std::size_t>(contiguous.cols) * 3U;
    const std::size_t sourceStride = (rowBytes + 3U) & ~std::size_t{3U};
    const std::size_t bytes = sourceStride * static_cast<std::size_t>(contiguous.rows);
    {
        std::lock_guard lock(m_impl->bufferMutex);
        m_impl->lastBgr.assign(bytes, 0);
        for (int row = 0; row < contiguous.rows; ++row) {
            std::memcpy(m_impl->lastBgr.data() +
                            static_cast<std::size_t>(row) * sourceStride,
                        contiguous.ptr(row), rowBytes);
        }
        m_impl->lastBgrStride = sourceStride;
        m_impl->lastImageSize = contiguous.size();
        m_impl->hasFrame = true;
        if (!m_impl->ensureCanvasLocked(requestedClient.width > 0 &&
                                            requestedClient.height > 0
                                            ? requestedClient
                                            : contiguous.size())) {
            throw std::runtime_error("preview DIBSection allocation failed");
        }
        copyBgrToCanvas(m_impl->buffers[m_impl->backIndex], m_impl->lastBgr,
                        m_impl->lastImageSize, m_impl->lastBgrStride,
                        m_impl->canvasSize);
        std::swap(m_impl->frontIndex, m_impl->backIndex);
        ++m_impl->presentGeneration;
    }
    (void)PostMessageW(window, WM_PREVIEW_FRAME_READY, 0, 0);
}

void Win32PreviewWindow::processEvents() {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (m_impl->callbackError) {
        std::rethrow_exception(std::exchange(m_impl->callbackError, {}));
    }
}

void Win32PreviewWindow::close() noexcept {
    const HWND window = m_impl->window;
    if (window != nullptr) {
        m_impl->saveNormalPlacement();
        DestroyWindow(window);
    }
    m_impl->window = nullptr;
    m_impl->dragging = false;
    m_impl->reportSafety();
    std::lock_guard lock(m_impl->bufferMutex);
    m_impl->buffers = {};
    m_impl->frontIndex = 0;
    m_impl->backIndex = 1;
    m_impl->canvasSize = {};
    m_impl->lastBgr.clear();
    m_impl->lastBgrStride = 0;
    m_impl->lastImageSize = {};
    m_impl->hasFrame = false;
    m_impl->presentGeneration = 0;
}

bool Win32PreviewWindow::isOpen() const noexcept {
    const HWND window = m_impl->window;
    return window != nullptr && IsWindow(window) != FALSE;
}

bool Win32PreviewWindow::consumeUserCloseRequest() noexcept {
    const bool requested = m_impl->userCloseRequested;
    m_impl->userCloseRequested = false;
    return requested;
}

std::string Win32PreviewWindow::lastPlacementError() const {
    return m_impl->placementError;
}

PreviewFitRect Win32PreviewWindow::fitImageToClient(
    const cv::Size imageSize, const cv::Size clientSize) noexcept {
    if (imageSize.width <= 0 || imageSize.height <= 0 ||
        clientSize.width <= 0 || clientSize.height <= 0) {
        return {};
    }
    const double scale = std::min(
        static_cast<double>(clientSize.width) / imageSize.width,
        static_cast<double>(clientSize.height) / imageSize.height);
    const int width = std::max(1, static_cast<int>(std::lround(imageSize.width * scale)));
    const int height = std::max(1, static_cast<int>(std::lround(imageSize.height * scale)));
    return {(clientSize.width - width) / 2,
            (clientSize.height - height) / 2,
            width, height};
}

std::uint32_t Win32PreviewWindow::windowStyleForTesting() noexcept {
    return WINDOW_STYLE;
}

std::uint32_t Win32PreviewWindow::windowExStyleForTesting() noexcept {
    return WINDOW_EX_STYLE;
}

std::uint32_t Win32PreviewWindow::bufferCountForTesting() noexcept {
    return 2;
}

std::uint32_t Win32PreviewWindow::dibBitDepthForTesting() noexcept {
    return 32;
}

bool Win32PreviewWindow::hasCaptureClearance(
    const DesktopRect windowRect, const DesktopRect captureRegion) noexcept {
    return ::hasCaptureClearance(windowRect, captureRegion);
}

std::optional<DesktopRect> Win32PreviewWindow::chooseSafePlacementForTesting(
    const DesktopRect captureRegion,
    const DesktopRect currentWindowRect,
    const std::vector<DesktopRect> &orderedWorkAreas,
    const bool preferOrderedPlacement) noexcept {
    if (!captureRegion.valid() || !currentWindowRect.valid() ||
        orderedWorkAreas.empty()) {
        return std::nullopt;
    }

    if (!preferOrderedPlacement && hasCaptureClearance(currentWindowRect, captureRegion)) {
        const bool currentFits = std::any_of(
            orderedWorkAreas.begin(), orderedWorkAreas.end(),
            [currentWindowRect](const DesktopRect workArea) {
                return fitsInside(currentWindowRect, workArea);
            });
        if (currentFits) return currentWindowRect;
    }

    const DesktopRect primary = orderedWorkAreas.front();
    const int width = currentWindowRect.width;
    const int height = currentWindowRect.height;
    if (width <= 0 || height <= 0) return std::nullopt;
    std::vector<DesktopRect> candidates;
    candidates.reserve(4 + orderedWorkAreas.size());

    const auto clampedTop = [&] {
        const int maximum = primary.bottom() - height;
        return maximum < primary.top
            ? primary.top
            : std::clamp(currentWindowRect.top, primary.top, maximum);
    };
    const auto clampedLeft = [&] {
        const int maximum = primary.right() - width;
        return maximum < primary.left
            ? primary.left
            : std::clamp(currentWindowRect.left, primary.left, maximum);
    };
    candidates.push_back(
        {captureRegion.right() + CAPTURE_CLEARANCE_PX,
         clampedTop(), width, height});
    candidates.push_back(
        {captureRegion.left - CAPTURE_CLEARANCE_PX - width,
         clampedTop(), width, height});
    candidates.push_back(
        {clampedLeft(), captureRegion.top - CAPTURE_CLEARANCE_PX - height,
         width, height});
    candidates.push_back(
        {clampedLeft(), captureRegion.bottom() + CAPTURE_CLEARANCE_PX,
         width, height});
    for (std::size_t index = 1; index < orderedWorkAreas.size(); ++index) {
        const DesktopRect workArea = orderedWorkAreas[index];
        candidates.push_back({workArea.left, workArea.top, width, height});
    }

    std::optional<DesktopRect> selected;
    long long selectedDistance = std::numeric_limits<long long>::max();
    for (const DesktopRect candidate : candidates) {
        const bool fitsWorkArea = std::any_of(
            orderedWorkAreas.begin(), orderedWorkAreas.end(),
            [candidate](const DesktopRect workArea) {
                return fitsInside(candidate, workArea);
            });
        if (!fitsWorkArea || !hasCaptureClearance(candidate, captureRegion)) continue;
        if (preferOrderedPlacement) return candidate;
        const long long distance = placementDistanceSquared(
            candidate, currentWindowRect);
        if (!selected.has_value() || distance < selectedDistance) {
            selected = candidate;
            selectedDistance = distance;
        }
    }
    return selected;
}

std::uint64_t Win32PreviewWindow::presentGenerationForTesting() const noexcept {
    std::lock_guard lock(m_impl->bufferMutex);
    return m_impl->presentGeneration;
}

DesktopRect Win32PreviewWindow::restoreReachablePlacementForTesting(
    const DesktopRect windowRect, const std::uint32_t dpi,
    const std::vector<DesktopRect> &workAreas, const bool monitorRemoved) noexcept {
    if (!windowRect.valid() || workAreas.empty()) return windowRect;
    const int titleHeight = std::min(windowRect.height,
        std::max(1, MulDiv(32, static_cast<int>(dpi), 96)));
    const int reachableWidth = std::min(windowRect.width,
        std::max(1, MulDiv(32, static_cast<int>(dpi), 96)));
    const int reachableHeight = std::min(titleHeight,
        std::max(1, MulDiv(16, static_cast<int>(dpi), 96)));
    if (!monitorRemoved && std::any_of(workAreas.begin(), workAreas.end(),
        [&](const DesktopRect area) {
            return area.valid() &&
                std::min(windowRect.right(), area.right()) -
                    std::max(windowRect.left, area.left) >= reachableWidth &&
                std::min(windowRect.top + titleHeight, area.bottom()) -
                    std::max(windowRect.top, area.top) >= reachableHeight;
        })) return windowRect;

    const DesktopRect *nearest = nullptr;
    long long bestDistance = std::numeric_limits<long long>::max();
    DesktopRect result = windowRect;
    for (const DesktopRect &area : workAreas) {
        if (!area.valid()) continue;
        DesktopRect candidate = windowRect;
        candidate.left = std::clamp(windowRect.left, area.left,
            std::max(area.left, area.right() - reachableWidth));
        candidate.top = std::clamp(windowRect.top, area.top,
            std::max(area.top, area.bottom() - titleHeight));
        const auto distance = placementDistanceSquared(candidate, windowRect);
        if (nearest == nullptr || distance < bestDistance) {
            nearest = &area;
            bestDistance = distance;
            result = candidate;
        }
    }
    return result;
}

std::uint32_t Win32PreviewWindow::frontPixelForTesting(const int x,
                                                       const int y) const noexcept {
    std::lock_guard lock(m_impl->bufferMutex);
    const DibBuffer &front = m_impl->buffers[m_impl->frontIndex];
    if (!front.valid() || x < 0 || y < 0 || x >= front.width || y >= front.height) {
        return 0;
    }
    return front.pixels[static_cast<std::size_t>(y) *
                            static_cast<std::size_t>(front.width) + x];
}

void *Win32PreviewWindow::nativeHandleForTesting() const noexcept {
    return m_impl->window;
}
