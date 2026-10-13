/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "MouseController.hpp"
#include "RuntimeContext.hpp"
#include "WindowsPath.hpp"

#include <array>

using aime::runtime::InputBackend;
using aime::runtime::NativeErrorDomain;

MouseController &MouseController::getInstance(const std::filesystem::path &dllFile, std::string_view expectedSha256) {
    static MouseController instance(dllFile, expectedSha256);
    std::lock_guard lock(instance.m_mutex);
    if (!instance.m_loaded) throw std::runtime_error("CORE_INPUT_CLOSED");
    if (!dllFile.empty() && (!aime::runtime::isWithin(dllFile, instance.m_dllFile)
            || !aime::runtime::isWithin(instance.m_dllFile, dllFile))) throw std::runtime_error("CORE_INPUT_CONTEXT_CHANGED");
    return instance;
}

MouseController::MouseController(const std::filesystem::path &dllFile, std::string_view expectedSha256) {
    if (dllFile.empty() || expectedSha256.empty()) throw std::runtime_error("CORE_INPUT_CONTEXT_REQUIRED");
    m_dllFile = aime::runtime::checkedAbsolutePath(dllFile);
    if (aime::runtime::sha256File(m_dllFile) != expectedSha256) throw std::runtime_error("CORE_INPUT_LIBRARY_SHA256");
    try {
        loadDll();
    } catch (...) {
        close();
        throw;
    }
}

#ifdef AIME_MOUSE_CONTROLLER_TESTING
MouseController::MouseController(pIbSendInit init, pIbSendDestroy destroy, pIbSendMouseMove move)
    : m_loaded(true), IbSendInit_ptr(init), IbSendDestroy_ptr(destroy), IbSendMouseMove_ptr(move) {
    if (!init || !destroy || !move) throw std::invalid_argument("INPUT_EXPORT_MISSING");
}
#endif

MouseController::~MouseController() {
    close();
}

void MouseController::destroyDriver() noexcept {
    if (m_driverNeedsDestroy) IbSendDestroy_ptr();
    m_driverNeedsDestroy = false;
    m_activeBackend = InputBackend::None;
    m_activeDriverName.clear();
}

void MouseController::close() noexcept {
    std::lock_guard lock(m_mutex);
    destroyDriver();
    if (hMouseDll) FreeLibrary(hMouseDll);
    hMouseDll = nullptr;
    m_loaded = false;
    IbSendInit_ptr = nullptr;
    IbSendDestroy_ptr = nullptr;
    IbSendMouseMove_ptr = nullptr;
    m_initialization.ok = false;
    m_initialization.backend = InputBackend::None;
    m_initialization.code.clear();
    m_initialization.native_domain = NativeErrorDomain::None;
    m_initialization.native_value.reset();
}

MouseInitializationResult MouseController::initialize(InputBackend backend) {
    std::lock_guard lock(m_mutex);
    if (!m_loaded) return {false, backend, "CORE_INPUT_CLOSED", NativeErrorDomain::None, std::nullopt};
    if (backend != InputBackend::Logitech && backend != InputBackend::Windows)
        return {false, backend, "INPUT_BACKEND_SWITCH_REJECTED", NativeErrorDomain::None, std::nullopt};
    destroyDriver();
    // Even a failed initialization may own partially created driver resources.
    m_driverNeedsDestroy = true;
    const auto error = IbSendInit_ptr(backend == InputBackend::Logitech
        ? Send::SendType::Logitech : Send::SendType::SendInput, 0, nullptr);
    const char *code = "INPUT_BACKEND_INIT_FAILED";
    switch (error) {
    case Send::Error::Success: code = ""; break;
    case Send::Error::DeviceNotFound: code = "INPUT_DEVICE_NOT_FOUND"; break;
    case Send::Error::DeviceOpenFailed: code = "INPUT_DEVICE_OPEN_FAILED"; break;
    case Send::Error::LibraryNotFound:
    case Send::Error::LibraryLoadFailed:
    case Send::Error::LibraryError: code = "INPUT_LIBRARY_LOAD_FAILED"; break;
    default: break;
    }
    m_initialization = {error == Send::Error::Success, backend, code,
        NativeErrorDomain::IbInputSimulator, static_cast<std::int64_t>(error)};
    if (m_initialization.ok) {
        m_activeBackend = backend;
        m_activeDriverName = backend == InputBackend::Logitech
            ? "Logitech Gaming Software" : "Windows Standard Input";
    }
    return m_initialization;
}

bool MouseController::MoveRelative(const int dx, const int dy) const {
    std::unique_lock lock(m_mutex, std::try_to_lock);
    if (!lock || !m_loaded || m_activeBackend == InputBackend::None) return false;
    if (dx == 0 && dy == 0) return true;
    return IbSendMouseMove_ptr(dx, dy, Send::MoveMode::Relative);
}

void MouseController::fire() const {
    // Intentionally disabled: this project does not implement automatic firing.
}

void MouseController::loadDll() {
    hMouseDll = LoadLibraryExW(m_dllFile.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_USER_DIRS);
    if (!hMouseDll) {
        const auto error = GetLastError();
        throw MouseLibraryError("INPUT_LIBRARY_LOAD_FAILED", NativeErrorDomain::Win32, error);
    }
    std::array<wchar_t, 32768> loaded{};
#ifdef AIME_MOUSE_CONTROLLER_TESTING
    const auto count = m_moduleFileNameForTest(hMouseDll, loaded.data(), static_cast<DWORD>(loaded.size()));
#else
    const auto count = GetModuleFileNameW(hMouseDll, loaded.data(), static_cast<DWORD>(loaded.size()));
#endif
    if (!count || count >= loaded.size()) {
        const auto error = GetLastError();
        throw MouseLibraryError("INPUT_LIBRARY_LOAD_FAILED", NativeErrorDomain::Win32, error);
    }
    const auto path = aime::runtime::detail::ordinaryWindowsPath(std::filesystem::path(std::wstring(loaded.data(), count)));
    if (!aime::runtime::isWithin(path, m_dllFile) || !aime::runtime::isWithin(m_dllFile, path))
        throw MouseLibraryError("CORE_INPUT_MODULE_ORIGIN", NativeErrorDomain::None);
    const auto resolve = [this](const char *name) {
        const auto address = GetProcAddress(hMouseDll, name);
        if (!address) {
            const auto error = GetLastError();
            throw MouseLibraryError("INPUT_EXPORT_MISSING", NativeErrorDomain::Win32, error);
        }
        return address;
    };
    IbSendInit_ptr = reinterpret_cast<pIbSendInit>(resolve("IbSendInit"));
    IbSendDestroy_ptr = reinterpret_cast<pIbSendDestroy>(resolve("IbSendDestroy"));
    IbSendMouseMove_ptr = reinterpret_cast<pIbSendMouseMove>(resolve("IbSendMouseMove"));
    m_loaded = true;
}

std::string MouseController::getActiveDriverName() const {
    std::lock_guard lock(m_mutex);
    return m_activeDriverName;
}

InputBackend MouseController::getActiveBackend() const {
    std::lock_guard lock(m_mutex);
    return m_activeBackend;
}

MouseInitializationResult MouseController::getInitializationResult() const {
    std::lock_guard lock(m_mutex);
    return m_initialization;
}
