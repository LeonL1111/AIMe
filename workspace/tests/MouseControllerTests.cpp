/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "MouseController.hpp"
#include "RuntimeContext.hpp"

#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

void require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

int main(int argc, char **argv) {
    HWND window = nullptr;
    POINT original{};
    bool restoreCursor = false;
    try {
        const auto library = std::filesystem::path(AIME_TEST_INPUT_LIBRARY);
        try {
            (void)MouseController::getInstance(library, std::string(64, '0'));
            throw std::runtime_error("Invalid input library hash accepted");
        } catch (const std::runtime_error &error) {
            require(std::string_view(error.what()) == "CORE_INPUT_LIBRARY_SHA256",
                    "Unexpected input library rejection");
        }
        auto &mouse = MouseController::getInstance(library, aime::runtime::sha256File(library));
        require(mouse.getActiveDriverName() == "Windows Standard Input",
                "Standard input must precede unverified virtual drivers");
        require(mouse.MoveRelative(0, 0), "Zero movement rejected");
        if (argc == 2 && std::string_view(argv[1]) == "--movement-smoke") {
            window = CreateWindowExW(0, L"STATIC", L"AIMe input diagnostics", WS_OVERLAPPEDWINDOW,
                300, 250, 450, 220, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
            require(window != nullptr, "Diagnostic window creation failed");
            ShowWindow(window, SW_SHOW);
            SetForegroundWindow(window);
            Sleep(250);
            require(GetForegroundWindow() == window, "No input: diagnostic window lacks foreground");
            for (const int key : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2}) {
                require((GetAsyncKeyState(key) & 0x8000) == 0, "No input: mouse button held");
            }
            require(GetCursorPos(&original), "Cursor position unavailable");
            restoreCursor = true;
            for (const auto delta : {POINT{32, 0}, POINT{0, 32}}) {
                require(GetForegroundWindow() == window, "Foreground changed; stop input test");
                POINT before{}, after{};
                require(GetCursorPos(&before), "Cursor position unavailable");
                require(mouse.MoveRelative(delta.x, delta.y), "Input dispatch rejected");
                Sleep(120);
                require(GetCursorPos(&after), "Cursor position unavailable");
                require(GetForegroundWindow() == window, "Foreground changed; result invalid");
                require(delta.x ? after.x != before.x : after.y != before.y,
                        "Successful dispatch produced no observed cursor movement");
                std::cout << "Observed cursor delta: " << after.x - before.x << ","
                          << after.y - before.y << '\n';
            }
        } else {
            require(argc == 1, "Unsupported test argument");
        }
        mouse.close();
        require(!mouse.MoveRelative(1, 1), "Closed input library accepted movement");
        if (restoreCursor && GetForegroundWindow() == window) {
            require(SetCursorPos(original.x, original.y), "Cursor restoration failed");
            restoreCursor = false;
        }
        if (window) DestroyWindow(window);
        std::cout << "MouseController tests passed\n";
        return 0;
    } catch (const std::exception &error) {
        if (restoreCursor && GetForegroundWindow() == window) SetCursorPos(original.x, original.y);
        if (window) DestroyWindow(window);
        std::cerr << error.what() << '\n';
        return 1;
    }
}
