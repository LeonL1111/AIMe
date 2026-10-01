/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "PathService.hpp"
#include <utility>

namespace aime::desktop {
PathService::PathService(runtime::RuntimeContext context) : context_(std::move(context)) {}

PathService PathService::load(const QString &contextFile, const runtime::LoadOptions &options) {
    return PathService(runtime::loadRuntimeContext(std::filesystem::path(contextFile.toStdWString()), options));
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
