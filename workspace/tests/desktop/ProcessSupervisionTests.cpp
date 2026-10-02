/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "CoreSupervisor.hpp"
#include "JsonSupport.hpp"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QSignalSpy>
#include <QTest>
#include <windows.h>
#include <objbase.h>
#include <fstream>
#include <iostream>

namespace rt = aime::runtime;
namespace dt = aime::desktop;
using Json = rt::detail::Json;
class ProcessSupervisionTests final : public QObject {
    Q_OBJECT
private:
    dt::ChildProcessLaunch options_;
    rt::fs::path root_;
    std::uint32_t waitExit(dt::WindowsChildProcess &process) {
        QElapsedTimer timer; timer.start();
        while (!process.exitCode() && timer.elapsed() < 10000) QTest::qWait(10);
        const auto result = process.exitCode();
        if (!result) { process.terminateOwned(95); throw std::runtime_error("Child test deadline expired"); }
        return *result;
    }
private slots:
    void initTestCase() {
        GUID id; QVERIFY(SUCCEEDED(CoCreateGuid(&id)));
        wchar_t uuid[40]; QVERIFY(StringFromGUID2(id, uuid, 40));
        root_ = rt::pathFromUtf8(AIME_PROCESS_FIXTURE_ROOT) / std::wstring(uuid + 1, 36);
        rt::fs::create_directories(root_ / L"中文 工作目录");
        options_.executable = rt::pathFromUtf8(AIME_PROCESS_TEST_CHILD);
        options_.working_directory = root_ / L"中文 工作目录";
        options_.context.package_root = options_.executable.parent_path();
        options_.context.data_root = root_; options_.context.logs_root = root_;
        options_.context.core_exe = options_.executable;
        options_.context.components["core"] = {rt::sha256Text("controlled child"), rt::sha256File(options_.executable), options_.executable};
        std::array<wchar_t, 32768> system{};
        QVERIFY(GetEnvironmentVariableW(L"SystemRoot", system.data(), static_cast<DWORD>(system.size())));
        options_.environment[L"SystemRoot"] = system.data();
        options_.environment[L"A11_VALUE"] = L"显式 环境值";
    }
    void quotingEnvironmentAndHandles() {
        auto options = options_;
        options.stdout_file = root_ / "stdout.txt";
        options.stderr_file = root_ / "stderr.txt";
        const auto report = root_ / "arguments.json";
        const auto secretFile = root_ / "private-handle.bin";
        { std::ofstream stream(secretFile, std::ios::binary); stream << "A11_PRIVATE_HANDLE_FIXTURE"; QVERIFY(stream); }
        SECURITY_ATTRIBUTES attributes = {sizeof(attributes), nullptr, TRUE};
        HANDLE secret = CreateFileW(secretFile.c_str(), GENERIC_READ, FILE_SHARE_READ, &attributes, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        QVERIFY(secret != INVALID_HANDLE_VALUE);
        QVERIFY(SetEnvironmentVariableW(L"A11_PARENT_SENTINEL", L"must-not-inherit"));
        const std::vector<std::wstring> arguments = {L"", L"中文 空格", L"quote\"inside", L"tail\\", L"slash\\\"quote", L"line\tvalue"};
        options.arguments = {L"--report", report.native(), L"--probe", std::to_wstring(reinterpret_cast<std::uintptr_t>(secret))};
        options.arguments.insert(options.arguments.end(), arguments.begin(), arguments.end());
        auto child = dt::WindowsChildProcess::launch(options);
        CloseHandle(secret); QVERIFY(SetEnvironmentVariableW(L"A11_PARENT_SENTINEL", nullptr));
        QCOMPARE(waitExit(child), 0U);
        const auto value = rt::detail::objectFromFile(report);
        Json expected = Json::array();
        for (const auto &argument : arguments) expected.push_back(argument.empty() ? std::string{} : rt::pathToUtf8(rt::fs::path(argument)));
        QVERIFY(value.at("arguments") == expected);
        QVERIFY(value.at("environment") == "显式 环境值");
        const auto actualDirectory = rt::pathFromUtf8(value.at("cwd").get<std::string>());
        QVERIFY(rt::isWithin(actualDirectory, options.working_directory) && rt::isWithin(options.working_directory, actualDirectory));
        QVERIFY(value.at("parent_sentinel") == false && value.at("unexpected_handle") == false);
        QVERIFY(value.at("console_window") == false);
        std::ifstream output(options.stdout_file, std::ios::binary), error(options.stderr_file, std::ios::binary);
        const std::string stdoutBytes((std::istreambuf_iterator<char>(output)), std::istreambuf_iterator<char>());
        const std::string stderrBytes((std::istreambuf_iterator<char>(error)), std::istreambuf_iterator<char>());
        QVERIFY(stdoutBytes.find("A11 controlled stdout") != std::string::npos);
        QVERIFY(stderrBytes.find("A11 controlled stderr") != std::string::npos);
    }
    void launchFailuresAndPeerOwnership() {
        auto missing = options_; missing.executable = options_.executable.parent_path() / "missing-child.exe";
        QVERIFY_EXCEPTION_THROWN(dt::WindowsChildProcess::launch(missing), std::runtime_error);
        auto invalid = options_; invalid.environment[L"systemroot"] = L"duplicate";
        QVERIFY_EXCEPTION_THROWN(dt::WindowsChildProcess::launch(invalid), std::runtime_error);
        invalid = options_; invalid.arguments = {std::wstring(32767, L'x')};
        QVERIFY_EXCEPTION_THROWN(dt::WindowsChildProcess::launch(invalid), std::runtime_error);
        auto options = options_; options.arguments = {L"--sleep", L"1000"};
        auto child = dt::WindowsChildProcess::launch(options);
        auto bad = child.identity(); ++bad.creation_filetime;
        QVERIFY_EXCEPTION_THROWN(dt::WindowsChildProcess::openPeer(bad), std::runtime_error);
        auto peer = dt::WindowsChildProcess::openPeer(child.identity());
        QVERIFY(!peer.isOwned());
        QVERIFY_EXCEPTION_THROWN(peer.terminateOwned(42), std::runtime_error);
        QVERIFY(!child.exitCode()); child.terminateOwned(42); QCOMPARE(waitExit(child), 42U);
    }
    void notifierExitCancelAndDeadline() {
        dt::CoreSupervisor supervisor;
        QSignalSpy exited(&supervisor, &dt::CoreSupervisor::processExited);
        QSignalSpy failed(&supervisor, &dt::CoreSupervisor::operationFailed);
        auto options = options_; options.arguments = {L"--exit", L"259"};
        QVERIFY(supervisor.start(options));
        QTRY_COMPARE_WITH_TIMEOUT(exited.size(), 1, 3000);
        QCOMPARE(exited.at(0).at(0).toUInt(), 259U);
        QVERIFY(!supervisor.hasProcess()); QTest::qWait(100); QCOMPARE(exited.size(), 1);
        options.arguments = {L"--sleep", L"5000"};
        QVERIFY(supervisor.start(options)); QVERIFY(supervisor.terminateOwnedAfter(100, 71));
        QTRY_COMPARE_WITH_TIMEOUT(exited.size(), 2, 3000);
        QCOMPARE(exited.at(1).at(0).toUInt(), 71U);
        QVERIFY(supervisor.start(options)); QVERIFY(supervisor.cancelOwned(72));
        QTRY_COMPARE_WITH_TIMEOUT(exited.size(), 3, 3000);
        QCOMPARE(exited.at(2).at(0).toUInt(), 72U); QCOMPARE(failed.size(), 0);
        auto invalid = options_; invalid.context.components["core"].artifact_sha256 = rt::sha256Text("wrong child");
        QVERIFY(!supervisor.start(invalid)); QCOMPARE(failed.size(), 1);
    }
    void detachAndParentExitPreserveChild() {
        auto options = options_; options.arguments = {L"--sleep", L"1000", L"--exit", L"16"};
        dt::ChildProcessIdentity identity;
        {
            dt::CoreSupervisor supervisor;
            QVERIFY(supervisor.start(options)); identity = *supervisor.identity();
        }
        auto survivor = dt::WindowsChildProcess::openPeer(identity);
        QCOMPARE(waitExit(survivor), 16U);
        options.arguments = {L"--host-detach", (root_ / "survivor.json").native()};
        auto host = dt::WindowsChildProcess::launch(options); QCOMPARE(waitExit(host), 0U);
        const auto record = rt::detail::objectFromFile(root_ / "survivor.json");
        const dt::ChildProcessIdentity grandchild = {record.at("pid").get<std::uint32_t>(),
            std::stoull(record.at("creation_filetime").get<std::string>()), rt::pathFromUtf8(record.at("executable").get<std::string>())};
        auto live = dt::WindowsChildProcess::openPeer(grandchild); QCOMPARE(waitExit(live), 17U);
    }
    void handlesRemainBounded() {
        DWORD before = 0; QVERIFY(GetProcessHandleCount(GetCurrentProcess(), &before));
        for (int index = 0; index < 20; ++index) {
            auto child = dt::WindowsChildProcess::launch(options_); QCOMPARE(waitExit(child), 0U);
        }
        DWORD after = 0; QVERIFY(GetProcessHandleCount(GetCurrentProcess(), &after));
        QVERIFY(after <= before + 2);
    }
};
int main(int argc, char **argv) {
    QCoreApplication application(argc, argv);
    ProcessSupervisionTests tests;
    try { return QTest::qExec(&tests, argc, argv); }
    catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
#include "ProcessSupervisionTests.moc"
