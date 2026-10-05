/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include <string>
#include <string_view>

namespace aime::runtime {
// Only complete machine codes (with an optional numeric native status) cross the UI boundary.
inline std::string stableErrorCode(std::string_view text, std::string_view fallback) {
    if (text.empty() || text.size() > 128) return std::string(fallback);
    const auto colon = text.find(':');
    const auto code = text.substr(0, colon);
    if (code.size() < 4 || code.size() > 80 || code.front() < 'A' || code.front() > 'Z'
            || code.find('_') == std::string_view::npos)
        return std::string(fallback);
    for (const auto ch : code)
        if ((ch < 'A' || ch > 'Z') && (ch < '0' || ch > '9') && ch != '_') return std::string(fallback);
    if (colon != std::string_view::npos) {
        const auto native = text.substr(colon + 1);
        if (native.empty() || native.size() > 10) return std::string(fallback);
        for (const auto ch : native) if (ch < '0' || ch > '9') return std::string(fallback);
    }
    return std::string(text);
}
}
