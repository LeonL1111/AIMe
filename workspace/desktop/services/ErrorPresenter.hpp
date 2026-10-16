/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include <QString>
#include <string>
#include <vector>
#include "ErrorCode.hpp"

namespace aime::desktop {
struct PresentedError {
    QString eventId, code, stage, reason, action, instanceId, requestId, operationId;
    QString nativeDomain, nativeCode;
    std::optional<runtime::ErrorEvent> event;
};
class ErrorPresenter final {
public:
    static PresentedError describe(const QString &code, const QString &stage,
        const QString &instance = {}, const QString &request = {}, const QString &operation = {});
    static PresentedError describe(const runtime::ErrorEvent &event, const QString &instance = {});
    static QString text(const PresentedError &error);
    static QString identifier(const QString &value);
    static QString redact(const QString &value, const std::vector<std::string> &secrets = {});
};
}
