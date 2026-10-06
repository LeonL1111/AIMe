/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "RuntimeContext.hpp"
#include <QString>

namespace aime::desktop {
class PathService final {
public:
    static PathService load(const QString &contextFile, const runtime::LoadOptions &options);
    static QString selectReleaseContext(const runtime::RuntimeContext &fresh, const runtime::LoadOptions &options);
    const runtime::RuntimeContext &context() const noexcept;
    QString dataRoot() const;
    QString stateRoot() const;
    QString checkedWritePath(const QString &path) const;
private:
    explicit PathService(runtime::RuntimeContext context);
    runtime::RuntimeContext context_;
};
}
