/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "CoreHardwareIdentity.hpp"
#include <nlohmann/json.hpp>
#include <iostream>

int main() {
    try {
        const auto identity = aime::core::queryCoreHardware();
        nlohmann::json modules = nlohmann::json::array();
        for (const auto &module : identity.driver_modules)
            modules.push_back({{"file", aime::runtime::pathToUtf8(module.file)}, {"sha256", module.sha256}});
        std::cout << nlohmann::json{{"gpu_uuid", identity.gpu_uuid}, {"compute_major", identity.compute_major},
            {"compute_minor", identity.compute_minor}, {"driver_version", identity.driver_version},
            {"driver_api_version", identity.driver_api_version}, {"nvml_version", identity.nvml_version},
            {"driver_sha256", identity.driver_sha256}, {"driver_modules", modules}}.dump() << '\n';
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
