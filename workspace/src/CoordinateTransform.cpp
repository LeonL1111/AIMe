/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "CoordinateTransform.hpp"

#include "ModelContract.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

CoordinateTransform::CoordinateTransform(const int desktopRegionLeft,
                                         const int desktopRegionTop,
                                         const int regionWidth,
                                         const int regionHeight)
    : m_desktopRegionLeft(desktopRegionLeft),
      m_desktopRegionTop(desktopRegionTop),
      m_regionWidth(regionWidth),
      m_regionHeight(regionHeight) {
    requireValid();
}

bool CoordinateTransform::valid() const noexcept {
    return m_regionWidth == aimer::model_contract::inputWidth &&
           m_regionHeight == aimer::model_contract::inputHeight;
}

void CoordinateTransform::requireValid() const {
    if (!valid()) {
        throw std::runtime_error(
            "coordinate transform requires a native 320x320 model region");
    }
}

ModelPixelPoint CoordinateTransform::modelCenter() const noexcept {
    return {aimer::model_contract::inputWidth * 0.5f,
            aimer::model_contract::inputHeight * 0.5f};
}

DesktopPixelPoint CoordinateTransform::modelToDesktop(
    const ModelPixelPoint point) const {
    requireValid();
    if (!std::isfinite(point.x) || !std::isfinite(point.y)) {
        throw std::runtime_error("model pixel point must be finite");
    }
    return {static_cast<float>(m_desktopRegionLeft) + point.x,
            static_cast<float>(m_desktopRegionTop) + point.y};
}

ModelPixelPoint CoordinateTransform::desktopToModel(
    const DesktopPixelPoint point) const {
    requireValid();
    if (!std::isfinite(point.x) || !std::isfinite(point.y)) {
        throw std::runtime_error("desktop pixel point must be finite");
    }
    return {point.x - static_cast<float>(m_desktopRegionLeft),
            point.y - static_cast<float>(m_desktopRegionTop)};
}

DesktopPixelDelta CoordinateTransform::modelDeltaToDesktop(
    const ModelPixelDelta delta) const {
    requireValid();
    if (!std::isfinite(delta.x) || !std::isfinite(delta.y)) {
        throw std::runtime_error("model pixel delta must be finite");
    }
    return {delta.x, delta.y};
}

void CoordinateTransform::requireNativeFrame(const cv::Mat &frame) const {
    requireValid();
    if (frame.empty() || frame.type() != CV_8UC3 ||
        frame.cols != m_regionWidth || frame.rows != m_regionHeight) {
        throw std::runtime_error("capture frame must be native CV_8UC3 320x320");
    }
}

cv::Rect CoordinateTransform::centeredNativeRegion(
    const cv::Rect &outputDesktopBounds,
    const cv::Rect &sourceDesktopBounds) {
    constexpr int width = aimer::model_contract::inputWidth;
    constexpr int height = aimer::model_contract::inputHeight;
    if (outputDesktopBounds.width < width || outputDesktopBounds.height < height ||
        sourceDesktopBounds.width <= 0 || sourceDesktopBounds.height <= 0) {
        throw std::runtime_error("desktop bounds cannot contain a native 320x320 crop");
    }
    const int centerX = sourceDesktopBounds.x + sourceDesktopBounds.width / 2;
    const int centerY = sourceDesktopBounds.y + sourceDesktopBounds.height / 2;
    const int minimumLeft = outputDesktopBounds.x;
    const int minimumTop = outputDesktopBounds.y;
    const int maximumLeft = outputDesktopBounds.x + outputDesktopBounds.width - width;
    const int maximumTop = outputDesktopBounds.y + outputDesktopBounds.height - height;
    return {
        std::clamp(centerX - width / 2, minimumLeft, maximumLeft),
        std::clamp(centerY - height / 2, minimumTop, maximumTop),
        width,
        height
    };
}

cv::Mat CoordinateTransform::extractNativeCrop(
    const cv::Mat &source,
    const cv::Rect &region) {
    if (source.empty() || source.type() != CV_8UC3 ||
        region.width != aimer::model_contract::inputWidth ||
        region.height != aimer::model_contract::inputHeight ||
        region.x < 0 || region.y < 0 ||
        region.x + region.width > source.cols ||
        region.y + region.height > source.rows) {
        throw std::runtime_error("invalid native 320x320 crop request");
    }
    return source(region).clone();
}
