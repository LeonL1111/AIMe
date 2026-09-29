/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once

struct DesktopRect {
    int left{0};
    int top{0};
    int width{0};
    int height{0};

    [[nodiscard]] constexpr bool valid() const noexcept {
        return width > 0 && height > 0;
    }

    [[nodiscard]] constexpr int right() const noexcept {
        return left + width;
    }

    [[nodiscard]] constexpr int bottom() const noexcept {
        return top + height;
    }
};
