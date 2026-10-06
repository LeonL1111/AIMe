/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "PathService.hpp"
#include "WindowsChildProcess.hpp"
#include "CoreInstance.hpp"
#include "JsonSupport.hpp"
#include <charconv>
#include <limits>
#include <stdexcept>
#include <utility>

namespace aime::desktop {
PathService::PathService(runtime::RuntimeContext context) : context_(std::move(context)) {}

PathService PathService::load(const QString &contextFile, const runtime::LoadOptions &options) {
    return PathService(runtime::loadRuntimeContext(std::filesystem::path(contextFile.toStdWString()), options));
}

QString PathService::selectReleaseContext(const runtime::RuntimeContext &fresh, const runtime::LoadOptions &options) {
    if (fresh.mode != "release" || fresh.artifact_origin != "candidate" || fresh.namespace_id != "default")
        throw std::runtime_error("STATE_RELEASE_CONTEXT_REQUIRED");
    const auto directory = runtime::checkedAbsolutePath(fresh.state_root.parent_path());
    std::optional<runtime::fs::path> selected = std::nullopt;
    for (const auto &entry : runtime::fs::directory_iterator(runtime::fs::path(runtime::detail::windowsApiPath(directory)))) {
        const auto instanceDirectory = runtime::checkedAbsolutePath(runtime::fs::path(runtime::detail::ordinaryWindowsPath(entry.path())));
        if (!entry.is_directory()) continue;
        const auto identityFile = instanceDirectory / "instance.json";
        if (!runtime::fs::exists(runtime::fs::path(runtime::detail::windowsApiPath(identityFile)))) continue;
        const auto identity = runtime::detail::objectFromFile(runtime::checkedAbsolutePath(identityFile));
        if (!identity.at("core_pid").is_number_unsigned()
                || identity.at("core_pid").get<std::uint64_t>() > (std::numeric_limits<std::uint32_t>::max)())
            throw std::runtime_error("STATE_RELEASE_PROCESS_IDENTITY");
        const auto creation = identity.at("process_creation_filetime").get<std::string>();
        std::uint64_t creationTime = 0;
        const auto parsed = std::from_chars(creation.data(), creation.data() + creation.size(), creationTime);
        const auto pid = identity.at("core_pid").get<std::uint32_t>();
        if (!pid || !creationTime || parsed.ec != std::errc{} || parsed.ptr != creation.data() + creation.size())
            throw std::runtime_error("STATE_RELEASE_PROCESS_IDENTITY");
        std::optional<WindowsChildProcess> peer = std::nullopt;
        try { peer = WindowsChildProcess::observePeer({pid, creationTime, fresh.core_exe}); }
        catch (const std::runtime_error &error) {
            // A reused PID is a stale record. Access/observation errors remain explicit failures.
            if (std::string_view(error.what()).starts_with("PROCESS_PEER_IDENTITY:")) continue;
            throw;
        }
        if (!peer || peer->exitCode()) continue;
        const auto contextFile = instanceDirectory / "launch-context.json";
        const auto candidate = runtime::loadRuntimeContext(contextFile, options);
        if (candidate.mode != fresh.mode || candidate.artifact_origin != fresh.artifact_origin
                || candidate.namespace_id != fresh.namespace_id || candidate.release_id != fresh.release_id
                || candidate.build_id != fresh.build_id || candidate.package_root != fresh.package_root
                || candidate.data_root != fresh.data_root || candidate.state_root != instanceDirectory)
            throw std::runtime_error("STATE_RELEASE_PEER_SCOPE");
        if (identity.at("stage") != "ready") throw std::runtime_error("STATE_RELEASE_CORE_NOT_READY");
        runtime::verifyCoreIdentityJson(identity.dump(), candidate);
        if (selected) throw std::runtime_error("STATE_RELEASE_MULTIPLE_ACTIVE_CORES");
        selected = contextFile;
    }
    return QString::fromStdWString(selected.value_or(fresh.state_root / "context.json").native());
}

const runtime::RuntimeContext &PathService::context() const noexcept { return context_; }
QString PathService::dataRoot() const { return QString::fromStdWString(context_.data_root.native()); }
QString PathService::stateRoot() const { return QString::fromStdWString(context_.state_root.native()); }

QString PathService::checkedWritePath(const QString &path) const {
    const auto native = std::filesystem::path(path.toStdWString());
    runtime::requireWritablePath(context_, native);
    return QString::fromStdWString(runtime::checkedAbsolutePath(native).native());
}
}
