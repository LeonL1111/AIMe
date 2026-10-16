/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "MouseController.hpp"
#include "RuntimeContext.hpp"
#include "WindowsPath.hpp"

#include <Windows.h>

#include <filesystem>
#include <array>
#include <iostream>
#include <stdexcept>
#include <vector>

MouseController &MouseController::getInstance(const std::filesystem::path &dllFile, std::string_view expectedSha256) {
    static MouseController instance(dllFile, expectedSha256);
    if (!instance.hMouseDll) throw std::runtime_error("CORE_INPUT_CLOSED");
    if (!dllFile.empty() && (!aime::runtime::isWithin(dllFile, instance.m_dllFile)
            || !aime::runtime::isWithin(instance.m_dllFile, dllFile))) throw std::runtime_error("CORE_INPUT_CONTEXT_CHANGED");
    return instance;
}

MouseController::MouseController(const std::filesystem::path &dllFile, std::string_view expectedSha256) {
    if (dllFile.empty() || expectedSha256.empty()) throw std::runtime_error("CORE_INPUT_CONTEXT_REQUIRED");
    m_dllFile = aime::runtime::checkedAbsolutePath(dllFile);
    if (aime::runtime::sha256File(m_dllFile) != expectedSha256) throw std::runtime_error("CORE_INPUT_LIBRARY_SHA256");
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
    close();
}

void MouseController::close() noexcept {
    if (!hMouseDll) return;
    if (IbSendDestroy_ptr) IbSendDestroy_ptr();
    FreeLibrary(hMouseDll);
    hMouseDll = nullptr;
    IbSendInit_ptr = nullptr;
    IbSendDestroy_ptr = nullptr;
    IbSendMouseMove_ptr = nullptr;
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
    hMouseDll = LoadLibraryExW(m_dllFile.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_USER_DIRS);
    if (!hMouseDll) return false;
    std::array<wchar_t, 32768> loaded{};
    const auto count = GetModuleFileNameW(hMouseDll, loaded.data(), static_cast<DWORD>(loaded.size()));
    if (!count || count >= loaded.size()) { close(); return false; }
    const auto path = aime::runtime::detail::ordinaryWindowsPath(std::filesystem::path(std::wstring(loaded.data(), count)));
    if (!aime::runtime::isWithin(path, m_dllFile) || !aime::runtime::isWithin(m_dllFile, path)) { close(); return false; }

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
        // Legacy virtual drivers can acknowledge movement without delivering input.
        {Send::SendType::SendInput, "Windows Standard Input"},
        {Send::SendType::Logitech, "Logitech Gaming Software"},
        {Send::SendType::Razer, "Razer Gaming Software"},
        {Send::SendType::AnyDriver, "Any Driver"},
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
