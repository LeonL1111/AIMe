/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "CacheCompatibility.hpp"
#include <memory>
#include <string>

namespace aime::core {
class CoreRuntime final {
public:
    explicit CoreRuntime(runtime::RuntimeContext context);
    ~CoreRuntime();
    CoreRuntime(const CoreRuntime &) = delete;
    CoreRuntime &operator=(const CoreRuntime &) = delete;
    const runtime::RuntimeContext &context() const noexcept;
    runtime::CacheLease takeCacheLease();
    const std::string &descriptorJson() const noexcept;
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
