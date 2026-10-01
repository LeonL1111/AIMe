#pragma once
/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include <string_view>
namespace aime::build {
std::string_view applicationId() noexcept;
std::string_view version() noexcept;
std::string_view runtime() noexcept;
}
