/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include <filesystem>
#include <stdexcept>
#include <string>

namespace aime::runtime::detail {
inline std::wstring windowsApiPath(const std::filesystem::path &path) {
    if (!path.is_absolute()) throw std::runtime_error("CTX_ABSOLUTE_PATH");
    auto preferred = path;
    preferred.make_preferred();
    const auto value = preferred.native();
    if (value.starts_with(L"\\\\?\\") || value.starts_with(L"\\\\.\\"))
        throw std::runtime_error("CTX_DEVICE_PATH");
    if (value.starts_with(L"\\\\")) return L"\\\\?\\UNC\\" + value.substr(2);
    return L"\\\\?\\" + value;
}
inline std::filesystem::path ordinaryWindowsPath(const std::filesystem::path &path) {
    const auto &value = path.native();
    if (value.starts_with(L"\\\\?\\UNC\\")) return std::filesystem::path(L"\\\\" + value.substr(8));
    if (value.starts_with(L"\\\\?\\")) return std::filesystem::path(value.substr(4));
    return path;
}
}
