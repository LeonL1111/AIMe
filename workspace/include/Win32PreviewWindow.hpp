/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "DesktopRect.hpp"

struct PreviewFitRect {
    int x{0};
    int y{0};
    int width{0};
    int height{0};
};

struct PreviewOutputSafety {
    DesktopRect windowRect{};
    bool visible{false};
    bool dragging{false};
    bool captureKnown{false};
    bool overlapsCapture{false};
    std::uint32_t dpi{96};

    [[nodiscard]] bool safe() const noexcept {
        return !visible || (captureKnown && !dragging && !overlapsCapture);
    }
};

class Win32PreviewWindow {
public:
    Win32PreviewWindow();
    ~Win32PreviewWindow();
    Win32PreviewWindow(const Win32PreviewWindow &) = delete;
    Win32PreviewWindow &operator=(const Win32PreviewWindow &) = delete;

    [[nodiscard]] bool create(const std::wstring &title,
                              cv::Size initialClientSize,
                              bool visible = true);
    [[nodiscard]] bool ensureOutsideCapture(
        DesktopRect captureRegion,
        bool preferOrderedPlacement = false);
    void setOutputSafetyCallback(
        std::function<void(const PreviewOutputSafety &)> callback,
        std::function<DesktopRect()> captureRegionProvider = {});
    void updateCaptureRegion(DesktopRect captureRegion) noexcept;
    void showNoActivate() noexcept;
    void present(const cv::Mat &bgrImage);
    void processEvents();
    void close() noexcept;

    [[nodiscard]] bool isOpen() const noexcept;
    [[nodiscard]] bool consumeUserCloseRequest() noexcept;
    [[nodiscard]] std::string lastPlacementError() const;

    [[nodiscard]] static PreviewFitRect fitImageToClient(
        cv::Size imageSize, cv::Size clientSize) noexcept;
    [[nodiscard]] static std::uint32_t windowStyleForTesting() noexcept;
    [[nodiscard]] static std::uint32_t windowExStyleForTesting() noexcept;
    [[nodiscard]] static std::uint32_t bufferCountForTesting() noexcept;
    [[nodiscard]] static std::uint32_t dibBitDepthForTesting() noexcept;
    [[nodiscard]] static bool hasCaptureClearance(
        DesktopRect windowRect, DesktopRect captureRegion) noexcept;
    [[nodiscard]] static std::optional<DesktopRect> chooseSafePlacementForTesting(
        DesktopRect captureRegion,
        DesktopRect currentWindowRect,
        const std::vector<DesktopRect> &orderedWorkAreas,
        bool preferOrderedPlacement) noexcept;
    [[nodiscard]] static DesktopRect restoreReachablePlacementForTesting(
        DesktopRect windowRect, std::uint32_t dpi,
        const std::vector<DesktopRect> &workAreas,
        bool monitorRemoved = false) noexcept;
    [[nodiscard]] std::uint64_t presentGenerationForTesting() const noexcept;
    [[nodiscard]] std::uint32_t frontPixelForTesting(int x, int y) const noexcept;
    [[nodiscard]] void *nativeHandleForTesting() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
