/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "RuntimeContext.hpp"
#include <string>
#include <vector>

namespace aime::core {
struct CoreHardwareIdentity {
    std::string gpu_uuid;
    std::string driver_version;
    std::string nvml_version;
    unsigned compute_major = 0;
    unsigned compute_minor = 0;
    unsigned driver_api_version = 0;
    std::string driver_sha256;
    std::vector<runtime::LoadedSystemModuleIdentity> driver_modules;
};
CoreHardwareIdentity queryCoreHardware();
}
