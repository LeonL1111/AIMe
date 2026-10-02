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

#include "InputSimulator.hpp"

class MouseController {
public:
    [[nodiscard]] static MouseController &getInstance(const std::filesystem::path &dllFile = {},
                                                    std::string_view expectedSha256 = {});
    void close() noexcept;

    MouseController(const MouseController &) = delete;
    MouseController &operator=(const MouseController &) = delete;
    MouseController(MouseController &&) = delete;
    MouseController &operator=(MouseController &&) = delete;

    [[nodiscard]] bool MoveRelative(int dx, int dy) const;

    // Compatibility entry point only. The implementation is intentionally disabled.
    void fire() const;

    [[nodiscard]] const std::string &getActiveDriverName() const;

private:
    using pIbSendInit = Send::Error (__stdcall *)(Send::SendType,
                                                  Send::InitFlags,
                                                  void *);
    using pIbSendDestroy = void (__stdcall *)();
    using pIbSendMouseMove = bool (__stdcall *)(int, int, Send::MoveMode);
    using pIbSendMouseClick = bool (__stdcall *)(Send::MouseButton);

    MouseController(const std::filesystem::path &dllFile, std::string_view expectedSha256);
    ~MouseController();

    [[nodiscard]] bool loadDll();
    [[nodiscard]] bool selectDriver();

    HMODULE hMouseDll{nullptr};
    pIbSendInit IbSendInit_ptr{nullptr};
    pIbSendDestroy IbSendDestroy_ptr{nullptr};
    pIbSendMouseMove IbSendMouseMove_ptr{nullptr};
    pIbSendMouseClick IbSendMouseClick_ptr{nullptr};
    std::string m_activeDriverName;
    std::filesystem::path m_dllFile;
};
