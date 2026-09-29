#pragma once

#include <Windows.h>
#include <array>
#include <filesystem>
#include <stdexcept>
#include <string>
#include "GeneratedProjectConfig.hpp"

namespace aime::paths {
inline std::filesystem::path executableDirectory() {
    std::array<wchar_t, 32768> buffer{};
    const DWORD count = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (count == 0 || count >= buffer.size()) throw std::runtime_error("Cannot locate AIMe executable");
    return std::filesystem::path(std::wstring(buffer.data(), count)).parent_path();
}
inline std::filesystem::path root() {
    auto directory = executableDirectory();
    while (!directory.empty()) {
        if (std::filesystem::is_regular_file(directory / "AIMe.json")) return directory;
        const auto parent = directory.parent_path();
        if (parent == directory) break;
        directory = parent;
    }
    throw std::runtime_error("AIMe.json not found above executable");
}
inline std::filesystem::path versionRoot() {
    auto directory = executableDirectory();
    const auto projectRoot = root();
    while (directory != projectRoot) {
        if (std::filesystem::is_regular_file(directory / "VERSION.json")) return directory;
        directory = directory.parent_path();
    }
    return projectRoot / "build" / "dev" / std::string(project::version);
}
inline std::filesystem::path runtimeRoot() {
    return root() / "shared" / "runtime" / std::string(project::runtime);
}
}
