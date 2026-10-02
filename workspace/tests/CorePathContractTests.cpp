/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "ModelContract.hpp"
#include "RuntimeContext.hpp"
#include "WindowsPath.hpp"
#include <nlohmann/json.hpp>
#include <windows.h>
#include <objbase.h>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace rt = aime::runtime;
namespace mc = aimer::model_contract;
namespace fs = std::filesystem;
void require(bool condition, const char *message) { if (!condition) throw std::runtime_error(message); }
template<class F> void rejects(F operation, std::string_view code) {
    try { operation(); }
    catch (const std::runtime_error &error) {
        require(std::string_view(error.what()).starts_with(code), "Unexpected model-path rejection"); return;
    }
    throw std::runtime_error("Invalid model-path operation accepted");
}
int main() {
    try {
        const auto input = mc::fixedModelPath();
        const auto inputHash = rt::sha256File(input);
        GUID id;
        require(SUCCEEDED(CoCreateGuid(&id)), "Fixture UUID failed");
        wchar_t uuid[40]; require(StringFromGUID2(id, uuid, 40) > 0, "Fixture UUID format failed");
        const auto root = rt::pathFromUtf8(AIME_CORE_PATH_FIXTURE_ROOT) / std::wstring(uuid + 1, 36);
        rt::RuntimeContext context;
        context.data_root = root;
        context.package_root = root.parent_path() / "synthetic-program";
        context.protected_roots = {fs::path(L"D:/AIMe")};
        const auto model = root / L"移动 载荷/固定 模型.onnx";
        const auto copy = root / L"其他 模型.onnx";
        rt::requireWritablePath(context, model); rt::requireWritablePath(context, copy);
        fs::create_directories(fs::path(rt::detail::windowsApiPath(model.parent_path())));
        rt::checkedAbsolutePath(model.parent_path());
        fs::copy_file(fs::path(rt::detail::windowsApiPath(input)), fs::path(rt::detail::windowsApiPath(model)));
        fs::copy_file(fs::path(rt::detail::windowsApiPath(input)), fs::path(rt::detail::windowsApiPath(copy)));
        mc::validateModelFile(model, model);
        require(rt::sha256File(model) == inputHash, "Relocation changed model bytes");
        rejects([&] { mc::validateModelFile(copy, model); }, "CORE_MODEL_CONTEXT_PATH");
        {
            std::fstream stream(fs::path(rt::detail::windowsApiPath(copy)), std::ios::in | std::ios::out | std::ios::binary);
            require(static_cast<bool>(stream), "Corruption fixture open failed");
            stream.put('\0'); stream.flush();
            require(static_cast<bool>(stream), "Corruption fixture write failed");
        }
        rejects([&] { mc::validateModelFile(copy, copy); }, "CORE_MODEL_SHA256");
        const auto cache = root / L"独立 缓存/rtx";
        const auto fields = mc::runtimeStatusJsonFields(model, cache);
        const auto status = nlohmann::json::parse("{" + fields.substr(1) + "}");
        require(status.at("model_path").get<std::string>() == rt::pathToUtf8(rt::checkedAbsolutePath(model)), "Unicode model path failed round-trip");
        require(status.at("model_runtime_cache_path").get<std::string>() == rt::pathToUtf8(rt::checkedAbsolutePath(cache)), "Unicode cache path failed round-trip");
        require(status.at("model_input_shape") == nlohmann::json::array({1,3,320,320})
            && status.at("model_output_shape") == nlohmann::json::array({1,300,6})
            && status.at("model_external_nms") == false, "Relocation changed model semantics");
        require(rt::sha256File(input) == inputHash, "Original model changed");
        std::cout << "Core path contracts passed: moved Unicode model, exact location/bytes, UTF-8 JSON and unchanged model semantics.\n";
        return 0;
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
