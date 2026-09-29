/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once

#include <opencv2/core.hpp>

struct ModelPixelPoint {
    float x{0.0f};
    float y{0.0f};
};

struct DesktopPixelPoint {
    float x{0.0f};
    float y{0.0f};
};

struct ModelPixelDelta {
    float x{0.0f};
    float y{0.0f};
};

struct DesktopPixelDelta {
    float x{0.0f};
    float y{0.0f};
};

class CoordinateTransform final {
public:
    CoordinateTransform() = default;
    CoordinateTransform(int desktopRegionLeft,
                        int desktopRegionTop,
                        int regionWidth,
                        int regionHeight);

    [[nodiscard]] bool valid() const noexcept;
    [[nodiscard]] ModelPixelPoint modelCenter() const noexcept;
    [[nodiscard]] DesktopPixelPoint modelToDesktop(ModelPixelPoint point) const;
    [[nodiscard]] ModelPixelPoint desktopToModel(DesktopPixelPoint point) const;
    [[nodiscard]] DesktopPixelDelta modelDeltaToDesktop(ModelPixelDelta delta) const;
    void requireNativeFrame(const cv::Mat &frame) const;

    [[nodiscard]] int desktopRegionLeft() const noexcept { return m_desktopRegionLeft; }
    [[nodiscard]] int desktopRegionTop() const noexcept { return m_desktopRegionTop; }
    [[nodiscard]] int regionWidth() const noexcept { return m_regionWidth; }
    [[nodiscard]] int regionHeight() const noexcept { return m_regionHeight; }

    [[nodiscard]] static cv::Rect centeredNativeRegion(
        const cv::Rect &outputDesktopBounds,
        const cv::Rect &sourceDesktopBounds);
    [[nodiscard]] static cv::Mat extractNativeCrop(
        const cv::Mat &source,
        const cv::Rect &region);

private:
    void requireValid() const;

    int m_desktopRegionLeft{0};
    int m_desktopRegionTop{0};
    int m_regionWidth{0};
    int m_regionHeight{0};
};
