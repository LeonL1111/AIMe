#include <Windows.h>
#include <iostream>
#include "../../../workspace/deps/IbInputSimulator/InputSimulator.hpp"
#include <filesystem>

using pIbSendInit = Send::Error (__stdcall*)(Send::SendType, Send::InitFlags, void*);
using pIbSendDestroy = void (__stdcall*)();

const char* errorName(Send::Error e) {
    switch (e) {
    case Send::Error::Success: return "Success";
    case Send::Error::InvalidArgument: return "InvalidArgument";
    case Send::Error::LibraryNotFound: return "LibraryNotFound";
    case Send::Error::LibraryLoadFailed: return "LibraryLoadFailed";
    case Send::Error::LibraryError: return "LibraryError";
    case Send::Error::DeviceCreateFailed: return "DeviceCreateFailed";
    case Send::Error::DeviceNotFound: return "DeviceNotFound";
    case Send::Error::DeviceOpenFailed: return "DeviceOpenFailed";
    default: return "Unknown";
    }
}

int main() {
    wchar_t executable[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr, executable, MAX_PATH)) return 1;
    const auto library = std::filesystem::path(executable).parent_path().parent_path() / L"IbInputSimulator.dll";
    HMODULE dll = LoadLibraryW(library.c_str());
    if (!dll) { std::cout << "LoadLibrary failed " << GetLastError() << "\n"; return 1; }
    auto init = reinterpret_cast<pIbSendInit>(GetProcAddress(dll, "IbSendInit"));
    auto destroy = reinterpret_cast<pIbSendDestroy>(GetProcAddress(dll, "IbSendDestroy"));
    if (!init || !destroy) { std::cout << "GetProcAddress failed\n"; return 1; }
    struct Item { Send::SendType type; const char* name; } items[] = {
        {Send::SendType::Logitech, "Logitech"},
        {Send::SendType::LogitechGHubNew, "LogitechGHubNew"},
        {Send::SendType::AnyDriver, "AnyDriver"},
        {Send::SendType::SendInput, "SendInput"},
        {Send::SendType::Razer, "Razer"},
        {Send::SendType::DD, "DD"},
        {Send::SendType::MouClassInputInjection, "MouClassInputInjection"},
    };
    for (auto item : items) {
        auto error = init(item.type, 0, nullptr);
        std::cout << item.name << "=" << static_cast<unsigned>(error) << " " << errorName(error) << "\n";
        if (error == Send::Error::Success) destroy();
    }
    FreeLibrary(dll);
    return 0;
}
