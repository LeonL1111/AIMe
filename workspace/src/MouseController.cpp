/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "MouseController.hpp"

#include <Windows.h>

#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
[[nodiscard]] std::filesystem::path executableDirectory() {
    std::wstring buffer(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(),
                                           static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size()) return {};
    buffer.resize(length);
    return std::filesystem::path(buffer).parent_path();
}

[[nodiscard]] std::filesystem::path sharedDirectory() {
    std::wstring buffer(32768, L'\0');
    const DWORD length = GetEnvironmentVariableW(L"AIME_SHARED_ROOT",
                                                  buffer.data(),
                                                  static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size()) return {};
    buffer.resize(length);
    return std::filesystem::path(buffer);
}
} // namespace

MouseController &MouseController::getInstance() {
    static MouseController instance;
    return instance;
}

MouseController::MouseController() {
    if (!loadDll()) {
        throw std::runtime_error("failed to load IbInputSimulator.dll or required movement exports");
    }
    if (!selectDriver()) {
        if (IbSendDestroy_ptr) IbSendDestroy_ptr();
        FreeLibrary(hMouseDll);
        hMouseDll = nullptr;
        throw std::runtime_error("failed to initialize an available mouse movement driver");
    }
}

MouseController::~MouseController() {
    if (!hMouseDll) return;
    if (IbSendDestroy_ptr) IbSendDestroy_ptr();
    FreeLibrary(hMouseDll);
    hMouseDll = nullptr;
}

bool MouseController::MoveRelative(const int dx, const int dy) const {
    if (dx == 0 && dy == 0) return true;
    if (!IbSendMouseMove_ptr) return false;
    return IbSendMouseMove_ptr(dx, dy, Send::MoveMode::Relative);
}

void MouseController::fire() const {
    // Intentionally disabled: this project does not implement automatic firing.
}

bool MouseController::loadDll() {
    const std::filesystem::path exeDir = executableDirectory();
    const std::filesystem::path sharedDir = sharedDirectory();

    std::vector<std::filesystem::path> candidates;
    if (!exeDir.empty()) candidates.push_back(exeDir / L"IbInputSimulator.dll");
    if (!sharedDir.empty() && sharedDir != exeDir) {
        candidates.push_back(sharedDir / L"IbInputSimulator.dll");
    }
    candidates.emplace_back(L"IbInputSimulator.dll");

    for (const auto &candidate : candidates) {
        if (candidate.has_parent_path()) {
            hMouseDll = LoadLibraryExW(candidate.c_str(), nullptr,
                                       LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR |
                                       LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
            if (!hMouseDll) hMouseDll = LoadLibraryW(candidate.c_str());
        } else {
            hMouseDll = LoadLibraryW(candidate.c_str());
        }
        if (hMouseDll) break;
    }
    if (!hMouseDll) return false;

    IbSendInit_ptr = reinterpret_cast<pIbSendInit>(GetProcAddress(hMouseDll, "IbSendInit"));
    IbSendDestroy_ptr = reinterpret_cast<pIbSendDestroy>(GetProcAddress(hMouseDll, "IbSendDestroy"));
    IbSendMouseMove_ptr = reinterpret_cast<pIbSendMouseMove>(GetProcAddress(hMouseDll, "IbSendMouseMove"));

    // Deliberately do not resolve IbSendMouseClick.
    IbSendMouseClick_ptr = nullptr;

    if (!IbSendInit_ptr || !IbSendDestroy_ptr || !IbSendMouseMove_ptr) {
        FreeLibrary(hMouseDll);
        hMouseDll = nullptr;
        IbSendInit_ptr = nullptr;
        IbSendDestroy_ptr = nullptr;
        IbSendMouseMove_ptr = nullptr;
        return false;
    }
    return true;
}

bool MouseController::selectDriver() {
    const std::vector<std::pair<Send::SendType, const char *>> drivers{
        {Send::SendType::Logitech, "Logitech Gaming Software"},
        {Send::SendType::Razer, "Razer Gaming Software"},
        {Send::SendType::AnyDriver, "Any Driver"},
        {Send::SendType::SendInput, "Windows Standard Input"},
        {Send::SendType::DD, "Direct Input"},
        {Send::SendType::MouClassInputInjection, "Mouse Class Input Injection"},
    };

    for (const auto &[type, name] : drivers) {
        if (IbSendInit_ptr(type, 0, nullptr) == Send::Error::Success) {
            m_activeDriverName = name;
            std::cout << "MouseController: using " << name << std::endl;
            return true;
        }
    }
    return false;
}

const std::string &MouseController::getActiveDriverName() const {
    return m_activeDriverName;
}
