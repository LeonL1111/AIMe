#include "BuildInfo.hpp"
/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "GeneratedProjectConfig.hpp"
namespace aime::build {
std::string_view applicationId() noexcept { return "AIMe2"; }
std::string_view version() noexcept { return aime::project::version; }
std::string_view runtime() noexcept { return aime::project::runtime; }
}
