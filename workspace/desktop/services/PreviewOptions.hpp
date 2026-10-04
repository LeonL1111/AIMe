/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include <array>
#include <string_view>
namespace aime::desktop {
struct PreviewOption {
    const char *field;
    const char *command;
    const char *label;
};
inline constexpr std::array<PreviewOption, 9> previewOptions = {{
    {"preview_enabled", "set_preview_enabled", "启用实时预览"},
    {"preview_show_detections", "set_preview_show_detections", "检测框与类别"},
    {"preview_show_active_track", "set_preview_show_active_track", "当前活动轨迹"},
    {"preview_show_raw_aim", "set_preview_show_raw_aim", "原始瞄准向量"},
    {"preview_show_estimated_aim", "set_preview_show_estimated_aim", "估计瞄准向量"},
    {"preview_show_predicted_aim", "set_preview_show_predicted_aim", "预测瞄准向量"},
    {"preview_show_acquisition_range", "set_preview_show_acquisition_range", "首次捕获范围"},
    {"preview_show_performance", "set_preview_show_performance", "性能指标"},
    {"preview_show_benchmark_timestamp", "set_preview_show_benchmark_timestamp", "Benchmark 时间戳"},
}};
inline const PreviewOption *previewOption(std::string_view command) {
    for (const auto &option : previewOptions) if (command == option.command) return &option;
    return nullptr;
}
}
