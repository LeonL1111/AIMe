/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once

#include <Windows.h>

#include <string>
#include <filesystem>
#include <string_view>
#include <mutex>
#include <optional>
#include <stdexcept>

#include "InputSimulator.hpp"
#include "ErrorCode.hpp"

struct MouseInitializationResult {
    bool ok = false;
    aime::runtime::InputBackend backend = aime::runtime::InputBackend::None;
    std::string code;
    aime::runtime::NativeErrorDomain native_domain = aime::runtime::NativeErrorDomain::None;
    std::optional<std::int64_t> native_value;
};

class MouseLibraryError : public std::runtime_error {
public:
    MouseLibraryError(const char *code, aime::runtime::NativeErrorDomain domain,
                      std::optional<std::int64_t> value = std::nullopt)
        : std::runtime_error(code), native_domain(domain), native_value(value) {}
    const aime::runtime::NativeErrorDomain native_domain;
    const std::optional<std::int64_t> native_value;
};

class MouseController {
public:
    [[nodiscard]] static MouseController &getInstance(const std::filesystem::path &dllFile = {},
                                                    std::string_view expectedSha256 = {});
    void close() noexcept;
    [[nodiscard]] MouseInitializationResult initialize(aime::runtime::InputBackend backend);
    [[nodiscard]] MouseInitializationResult getInitializationResult() const;
    [[nodiscard]] aime::runtime::InputBackend getActiveBackend() const;

    MouseController(const MouseController &) = delete;
    MouseController &operator=(const MouseController &) = delete;
    MouseController(MouseController &&) = delete;
    MouseController &operator=(MouseController &&) = delete;

    [[nodiscard]] bool MoveRelative(int dx, int dy) const;

    // Compatibility entry point only. The implementation is intentionally disabled.
    void fire() const;

    [[nodiscard]] std::string getActiveDriverName() const;

private:
    using pIbSendInit = Send::Error (__stdcall *)(Send::SendType,
                                                  Send::InitFlags,
                                                  void *);
    using pIbSendDestroy = void (__stdcall *)();
    using pIbSendMouseMove = bool (__stdcall *)(int, int, Send::MoveMode);

    MouseController(const std::filesystem::path &dllFile, std::string_view expectedSha256);
    ~MouseController();

    void loadDll();
    void destroyDriver() noexcept;
#ifdef AIME_MOUSE_CONTROLLER_TESTING
    friend struct MouseControllerTestAccess;
    MouseController(pIbSendInit init, pIbSendDestroy destroy, pIbSendMouseMove move);
    static inline auto m_moduleFileNameForTest = &GetModuleFileNameW;
#endif

    mutable std::mutex m_mutex;
    bool m_loaded = false;
    bool m_driverNeedsDestroy = false;
    HMODULE hMouseDll{nullptr};
    pIbSendInit IbSendInit_ptr{nullptr};
    pIbSendDestroy IbSendDestroy_ptr{nullptr};
    pIbSendMouseMove IbSendMouseMove_ptr{nullptr};
    aime::runtime::InputBackend m_activeBackend = aime::runtime::InputBackend::None;
    MouseInitializationResult m_initialization;
    std::string m_activeDriverName;
    std::filesystem::path m_dllFile;
};
