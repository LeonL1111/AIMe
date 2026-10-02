/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "RuntimeContext.hpp"
#include "WindowsPath.hpp"
#include <nlohmann/json.hpp>
#include <fstream>
#include <set>
#include <stdexcept>
#include <vector>

namespace aime::runtime::detail {
using Json = nlohmann::json;

inline Json objectFromJson(std::string_view bytes, std::string_view errorNamespace = "DATA") {
    const auto fail = [errorNamespace](const char *suffix) {
        throw std::runtime_error(std::string(errorNamespace) + suffix);
    };
    if (bytes.size() > 1024 * 1024) fail("_JSON_SIZE");
    std::vector<std::set<std::string>> keys;
    const auto callback = [&keys, &fail](int depth, Json::parse_event_t event, Json &value) {
        if (depth > 32) fail("_JSON_DEPTH");
        if (event == Json::parse_event_t::object_start) keys.emplace_back();
        else if (event == Json::parse_event_t::key) {
            if (keys.empty() || !keys.back().insert(value.get<std::string>()).second)
                fail("_JSON_DUPLICATE_KEY");
        } else if (event == Json::parse_event_t::object_end) keys.pop_back();
        return true;
    };
    try {
        auto value = Json::parse(bytes, callback);
        if (!value.is_object()) fail("_JSON_OBJECT");
        return value;
    } catch (const Json::exception &) { fail("_JSON_INVALID"); }
    throw std::runtime_error("DATA_JSON_INVALID");
}

inline Json objectFromFile(const fs::path &file) {
    const auto path = checkedAbsolutePath(file);
    std::error_code error;
    const auto size = fs::file_size(fs::path(windowsApiPath(path)), error);
    if (error || size > 1024 * 1024) throw std::runtime_error("DATA_JSON_SIZE");
    std::ifstream stream(fs::path(windowsApiPath(path)), std::ios::binary);
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!stream || (!bytes.empty() && !stream.read(bytes.data(), static_cast<std::streamsize>(bytes.size())))
            || stream.peek() != std::char_traits<char>::eof()) throw std::runtime_error("DATA_JSON_READ");
    return objectFromJson(bytes);
}

inline void keysExactly(const Json &object, const std::set<std::string> &expected) {
    if (!object.is_object() || object.size() != expected.size()) throw std::runtime_error("DATA_FIELDS");
    for (const auto &[key, value] : object.items())
        if (!expected.contains(key)) throw std::runtime_error("DATA_FIELDS");
}
}
