/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "RuntimeContext.hpp"
#include <memory>

namespace aime::runtime {
inline constexpr std::string_view controlProtocolSchema = "aime.v2.control.v1";
struct AuthorizedRequest {
    std::string request_id;
    std::string payload_json;
};
class CoreInstance final {
public:
    CoreInstance(RuntimeContext context, std::string_view adoptedCoreComponentId,
                 std::string_view captureCapabilitiesJson);
    ~CoreInstance();
    CoreInstance(const CoreInstance &) = delete;
    CoreInstance &operator=(const CoreInstance &) = delete;
    void publish(std::string_view stage, unsigned short port = 0, std::string_view errorCode = {});
    std::string identityJson() const;
    AuthorizedRequest authorize(std::string_view request) const;
    std::string response(std::string_view requestId, std::string_view payload,
                         std::size_t maximumBytes = 1024 * 1024) const;
private:
    struct State;
    std::unique_ptr<State> state_;
};
void verifyCoreIdentityJson(std::string_view identity, const RuntimeContext &expected);
}
