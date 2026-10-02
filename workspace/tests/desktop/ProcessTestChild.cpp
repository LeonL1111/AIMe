/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "WindowsChildProcess.hpp"
#include "JsonSupport.hpp"
#include <windows.h>
#include <array>
#include <fstream>
#include <iostream>

using Json = aime::runtime::detail::Json;
namespace rt = aime::runtime;
int wmain(int argc, wchar_t **argv) {
    try {
        if (argc >= 3 && std::wstring_view(argv[1]) == L"--host-detach") {
            const auto report = rt::checkedAbsolutePath(argv[2]);
            aime::desktop::ChildProcessLaunch options;
            options.executable = rt::currentExecutable(); options.working_directory = report.parent_path();
            options.context.package_root = options.executable.parent_path();
            options.context.data_root = report.parent_path(); options.context.logs_root = report.parent_path();
            options.arguments = {L"--sleep", L"1200", L"--exit", L"17"};
            std::array<wchar_t, 32768> system{};
            GetEnvironmentVariableW(L"SystemRoot", system.data(), static_cast<DWORD>(system.size()));
            options.environment[L"SystemRoot"] = system.data();
            auto child = aime::desktop::WindowsChildProcess::launch(options);
            const auto &id = child.identity();
            std::ofstream stream(report, std::ios::binary);
            stream << Json({{"pid", id.pid}, {"creation_filetime", std::to_string(id.creation_filetime)},
                {"executable", rt::pathToUtf8(id.executable)}}).dump();
            return stream ? 0 : 98;
        }
        DWORD sleep = 0, exit = 0;
        rt::fs::path report;
        std::uintptr_t probe = 0;
        Json arguments = Json::array();
        for (int index = 1; index < argc; ++index) {
            const std::wstring value = argv[index];
            if (value == L"--sleep" && index + 1 < argc) sleep = static_cast<DWORD>(std::stoul(argv[++index]));
            else if (value == L"--exit" && index + 1 < argc) exit = static_cast<DWORD>(std::stoul(argv[++index]));
            else if (value == L"--report" && index + 1 < argc) report = rt::checkedAbsolutePath(argv[++index]);
            else if (value == L"--probe" && index + 1 < argc) probe = std::stoull(argv[++index]);
            else arguments.push_back(value.empty() ? std::string{} : rt::pathToUtf8(rt::fs::path(value)));
        }
        std::array<wchar_t, 32768> directory{}, environment{}, sentinel{};
        GetCurrentDirectoryW(static_cast<DWORD>(directory.size()), directory.data());
        GetEnvironmentVariableW(L"A11_VALUE", environment.data(), static_cast<DWORD>(environment.size()));
        GetEnvironmentVariableW(L"A11_PARENT_SENTINEL", sentinel.data(), static_cast<DWORD>(sentinel.size()));
        std::array<char, 64> secret{};
        DWORD bytes = 0;
        const bool inherited = probe && ReadFile(reinterpret_cast<HANDLE>(probe), secret.data(), static_cast<DWORD>(secret.size()), &bytes, nullptr)
            && std::string_view(secret.data(), bytes) == "A11_PRIVATE_HANDLE_FIXTURE";
        if (!report.empty()) {
            std::ofstream stream(report, std::ios::binary);
            stream << Json({{"arguments", arguments}, {"cwd", rt::pathToUtf8(rt::fs::path(directory.data()))},
                {"environment", rt::pathToUtf8(rt::fs::path(environment.data()))}, {"parent_sentinel", sentinel[0] != 0},
                {"unexpected_handle", inherited}, {"console_window", GetConsoleWindow() != nullptr}}).dump();
            if (!stream) return 99;
        }
        if (sleep > 10000) return 97;
        std::cout << "A11 controlled stdout\n";
        std::cerr << "A11 controlled stderr\n";
        Sleep(sleep);
        return static_cast<int>(exit);
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 96; }
}
