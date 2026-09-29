#include "CoordinateTransform.hpp"
#include "FramePipeline.hpp"
#include "ModelContract.hpp"

#include <chrono>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void require(const bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

template <typename Function>
void requireThrows(Function &&function, const char *message) {
    try {
        function();
    } catch (const std::exception &) {
        return;
    }
    throw std::runtime_error(message);
}

bool samePixel(const cv::Vec3b &left, const cv::Vec3b &right) {
    return left == right;
}
} // namespace

int main() {
    try {
        require(aimer::model_contract::inputWidth == 320 &&
                    aimer::model_contract::inputHeight == 320,
                "native model dimensions changed");
        const cv::Rect outputBounds(100, 50, 800, 600);
        const cv::Rect sourceBounds(200, 100, 400, 300);
        const cv::Rect region = CoordinateTransform::centeredNativeRegion(
            outputBounds, sourceBounds);
        require(region == cv::Rect(240, 90, 320, 320),
                "central crop geometry mismatch");
        const cv::Rect edgeRegion = CoordinateTransform::centeredNativeRegion(
            outputBounds, cv::Rect(90, 40, 40, 40));
        require(edgeRegion == cv::Rect(100, 50, 320, 320),
                "central crop must clamp to the selected output");

        cv::Mat source(600, 800, CV_8UC3, cv::Scalar(1, 2, 3));
        const cv::Rect localRegion(region.x - outputBounds.x,
                                   region.y - outputBounds.y,
                                   region.width,
                                   region.height);
        source.at<cv::Vec3b>(localRegion.y, localRegion.x) = {11, 22, 33};
        source.at<cv::Vec3b>(localRegion.y + 160,
                             localRegion.x + 160) = {44, 55, 66};
        source.at<cv::Vec3b>(localRegion.y + 319,
                             localRegion.x + 319) = {77, 88, 99};
        const cv::Mat crop = CoordinateTransform::extractNativeCrop(source, localRegion);
        require(crop.rows == 320 && crop.cols == 320 && crop.type() == CV_8UC3,
                "native crop dimensions or type changed");
        require(samePixel(crop.at<cv::Vec3b>(0, 0), {11, 22, 33}) &&
                    samePixel(crop.at<cv::Vec3b>(160, 160), {44, 55, 66}) &&
                    samePixel(crop.at<cv::Vec3b>(319, 319), {77, 88, 99}),
                "marked pixels moved during native crop extraction");

        const CoordinateTransform transform(region.x, region.y,
                                            region.width, region.height);
        const ModelPixelPoint center = transform.modelCenter();
        require(center.x == 160.0f && center.y == 160.0f,
                "model center must be (160,160)");
        const DesktopPixelPoint desktop = transform.modelToDesktop({12.5f, 30.25f});
        require(desktop.x == 252.5f && desktop.y == 120.25f,
                "model-to-desktop point transform mismatch");
        const ModelPixelPoint roundTrip = transform.desktopToModel(desktop);
        require(roundTrip.x == 12.5f && roundTrip.y == 30.25f,
                "desktop-to-model point transform mismatch");
        const DesktopPixelDelta desktopDelta =
            transform.modelDeltaToDesktop({-17.25f, 8.5f});
        require(desktopDelta.x == -17.25f && desktopDelta.y == 8.5f,
                "model and desktop deltas must remain 1:1");

        CaptureResult result;
        result.status = CaptureStatus::FrameReady;
        result.frame = crop.clone();
        result.presentationTime = std::chrono::steady_clock::now();
        result.acquireReturnTime = result.presentationTime;
        result.info.regionLeft = region.x;
        result.info.regionTop = region.y;
        result.info.regionWidth = region.width;
        result.info.regionHeight = region.height;
        std::uint64_t sequence = 0;
        auto packet = makeFramePacket(std::move(result), sequence);
        require(packet.has_value() && packet->captureSequence == 1 &&
                    packet->coordinates.valid(),
                "FramePacket must carry a valid coordinate transform");
        require(packet->coordinates.modelToDesktop({160.0f, 160.0f}).x == 400.0f &&
                    packet->coordinates.modelToDesktop({160.0f, 160.0f}).y == 250.0f,
                "FramePacket transform must match the captured region");

        requireThrows([] {
            CoordinateTransform invalid(0, 0, 640, 640);
            (void)invalid;
        }, "non-native transform dimensions must fail");
        requireThrows([&] {
            cv::Mat wrongSize(640, 640, CV_8UC3);
            transform.requireNativeFrame(wrongSize);
        }, "non-native frame dimensions must fail");
        requireThrows([&] {
            (void)CoordinateTransform::extractNativeCrop(
                source, cv::Rect(0, 0, 319, 320));
        }, "resized or partial crop requests must fail");

        std::cout << "CoordinateTransformTests passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
