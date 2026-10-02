/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "CacheCompatibility.hpp"
#include "GeneratedInferenceInputs.hpp"
#include "JsonSupport.hpp"
#include <iostream>

int main() {
    try {
        const auto root = aime::runtime::pathFromUtf8(AIME_INFERENCE_WORKSPACE);
        if (aime::runtime::inferenceSourceId(root) != aime::core::adopted::inferenceSourceId)
            throw std::runtime_error("Adopted inference sources differ from configured inputs");
        const auto options = aime::runtime::detail::objectFromJson(aime::core::adopted::compilerOptions);
        if (options.at("cxx_standard") != "20" || options.at("cuda_standard") != "17" || options.at("cuda_architectures") != "89")
            throw std::runtime_error("Inference compiler contract changed");
        const auto libraries = aime::runtime::detail::objectFromJson(aime::core::adopted::libraries);
        for (const auto &[role, record] : libraries.items()) {
            const auto path = aime::runtime::pathFromUtf8(AIME_INFERENCE_RUNTIME) / record.at("path").get<std::string>();
            if (aime::runtime::sha256File(path, 2ULL * 1024 * 1024 * 1024) != record.at("sha256").get<std::string>())
                throw std::runtime_error("Adopted inference library changed");
        }
        std::cout << "Adopted inference source ID and eight library bytes verified.\n";
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
