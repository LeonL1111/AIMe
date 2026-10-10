/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "GeneratedTrackingConfig.hpp"
#include "ProfileCodec.hpp"
#include <nlohmann/json.hpp>
#include <fstream>
#include <iostream>
#include <limits>
#include <algorithm>
#include <cctype>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
using Json = nlohmann::json;
void require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}
std::string read(const char *path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error(std::string("Cannot open fixture: ") + path);
    std::ostringstream content; content << input.rdbuf();
    if (!input.good() && !input.eof()) throw std::runtime_error("Fixture read failed");
    return content.str();
}
std::string expectError(std::string_view bytes, const aimer::TrackingConfig &config) {
    try { static_cast<void>(aimer::ProfileCodec::decode(bytes, config)); }
    catch (const std::invalid_argument &error) { return error.what(); }
    throw std::runtime_error("ProfileCodec accepted a rejected fixture");
}
void testDefaultGolden(aimer::TrackingConfig &config, const Json &fixture, const Json &vectors) {
    const auto bytes = read(AIME_PROFILE_DEFAULT_FIXTURE);
    const auto profile = aimer::ProfileCodec::decode(bytes, config, "  Golden fixture  ");
    require(profile.schema == aimer::trackingProfileSchema, "profile schema drifted");
    require(profile.version == aimer::trackingProfileVersion, "profile format version drifted");
    require(profile.sourceName == "Golden fixture", "source name normalization changed");
    require(profile.parameters.size() == 133, "profile must contain all 133 parameters");
    require(profile.manifestSha256 == aimer::generated_tracking_config::manifestSha256,
            "current manifest SHA differs from generated contract");
    require(profile.manifestSha256 == vectors.at("manifest_sha256").get<std::string>(),
            "current manifest SHA differs from golden");
    require(profile.profileSha256 == fixture.at("profile_sha256").get<std::string>(),
            "current canonical profile SHA differs from template");
    require(profile.profileSha256 == vectors.at("default_profile_sha256").get<std::string>(),
            "current default canonical SHA differs from golden");
    require(config.canonicalProfile(profile.parameters) ==
                read(AIME_PROFILE_CANONICAL_FIXTURE) + vectors.at("canonical_suffix").get<std::string>(),
            "current canonical must preserve all A01 defaults and append four axis defaults");
    const auto encoded = aimer::ProfileCodec::encode(profile, config);
    const auto roundTrip = aimer::ProfileCodec::decode(encoded, config);
    require(roundTrip.profileSha256 == profile.profileSha256 && roundTrip.parameters == profile.parameters,
            "profile round-trip changed canonical values");
    const auto encodedJson = Json::parse(encoded);
    require(encodedJson == fixture, "encoded profile business document differs from current template");
    const auto defaults = aimer::ProfileCodec::defaults(config, "2026-10-01T00:00:00Z");
    require(defaults.profileSha256 == fixture.at("profile_sha256").get<std::string>(),
            "native default profile SHA differs from current golden");
    require(expectError(read(AIME_PROFILE_LEGACY_FIXTURE), config).find("PROFILE_MANIFEST_HASH_MISMATCH") != std::string::npos,
            "legacy Profile must require explicit conversion before current apply");
}
Json vectorDocument(const Json &fixture, const Json &vector) {
    auto document = fixture;
    const auto changes = vector.value("changes", Json::object());
    for (const auto &[name, value] : changes.items())
        document["parameters"][name] = value;
    for (const auto &name : vector.value("remove", Json::array()))
        document["parameters"].erase(name.get<std::string>());
    return document;
}
void testPythonVectors(const Json &vectors, const Json &fixture, const aimer::TrackingConfig &config) {
    for (const auto &vector : vectors.at("positive")) {
        auto document = vectorDocument(fixture, vector);
        document["profile_sha256"] = vector.at("expected_profile_sha256");
        const auto profile = aimer::ProfileCodec::decode(document.dump(), config);
        require(profile.profileSha256 == vector.at("expected_profile_sha256").get<std::string>(),
                "Python positive golden profile SHA differs");
        require(config.profileSha256(profile.parameters) == profile.profileSha256,
                "profile canonical SHA API differs from decoded SHA");
    }
    for (const auto &vector : vectors.at("negative")) {
        const auto error = expectError(vectorDocument(fixture, vector).dump(), config);
        auto expectedCode = vector.at("expected_error_code").get<std::string>();
        std::transform(expectedCode.begin(), expectedCode.end(), expectedCode.begin(), [](unsigned char c) {
            return static_cast<char>(std::toupper(c));
        });
        const auto expected = std::string("PROFILE_") + expectedCode;
        require(error.find(expected) != std::string::npos, ("Python rejection vector error category changed: " + vector.at("id").get<std::string>() + " expected=" + expected + " actual=" + error).c_str());
    }
}
void testStrictBoundaries(aimer::TrackingConfig &config, const Json &fixture) {
    auto value = fixture;
    value["created_at"] = "2024-02-29T23:59:59.123456789-07:30";
    value["source_name"] = "unknown fields are forbidden";
    require(expectError(value.dump(), config).find("PROFILE_FIELDS") != std::string::npos,
            "unknown top-level fields must be rejected");
    value.erase("source_name");
    value["version"] = "v2.0";
    require(expectError(value.dump(), config).find("PROFILE_VERSION_MISMATCH") != std::string::npos,
            "business profile version must remain explicit and unchanged");
    value = fixture; value["created_at"] = "2023-02-29T00:00:00Z";
    require(expectError(value.dump(), config).find("PROFILE_INVALID_CREATED_AT") != std::string::npos,
            "invalid calendar dates must be rejected");
    value = fixture; value["created_at"] = "2026-10-01T00:00:00";
    require(expectError(value.dump(), config).find("PROFILE_INVALID_CREATED_AT") != std::string::npos,
            "timezone-free timestamps must be rejected");
    value = fixture; value["parameters"]["model.width"] = (std::numeric_limits<std::int64_t>::max)();
    const auto overflow = expectError(value.dump(), config);
    require(overflow.find("PROFILE_OUT_OF_RANGE") != std::string::npos,
            "int64 boundary values must be validated without floating conversion");
    value = fixture; value["parameters"]["model.center_x"] = 160;
    require(expectError(value.dump(), config).find("PROFILE_TYPE_MISMATCH") != std::string::npos,
            "integer JSON token must not be accepted as float");
    value = fixture; value["parameters"]["model.width"] = 321;
    require(expectError(value.dump(), config).find("PROFILE_READ_ONLY_CHANGED") != std::string::npos,
            "fixed contract parameters must remain read-only");
    value = fixture; value["parameters"]["control.bandwidth_min"] = 21.0;
    require(expectError(value.dump(), config).find("PROFILE_READ_ONLY_CHANGED") != std::string::npos,
            "read-only values without a derivation rule must be rejected");
    value = fixture;
    auto derivedValues = config.defaultValues();
    derivedValues["gmc.grid_size"] = std::int64_t{5};
    derivedValues["gmc.max_features"] = std::int64_t{250};
    value["parameters"]["gmc.grid_size"] = 5;
    value["parameters"]["gmc.max_features"] = 250;
    value["profile_sha256"] = config.profileSha256(derivedValues);
    const auto derived = aimer::ProfileCodec::decode(value.dump(), config);
    require(derived.parameters.at("gmc.max_features") == aimer::TrackingParameterValue(std::int64_t{250}),
            "manifest-derived read-only values must follow their derivation constraint");
    value = fixture; value["manifest_sha256"] = std::string(64, '0');
    require(expectError(value.dump(), config).find("PROFILE_MANIFEST_HASH_MISMATCH") != std::string::npos,
            "manifest identity mismatch must be rejected before values are used");
    value = fixture; value["profile_sha256"] = std::string(64, '0');
    require(expectError(value.dump(), config).find("PROFILE_PROFILE_HASH_MISMATCH") != std::string::npos,
            "canonical profile digest mismatch must be rejected");
    value = fixture; value["parameters"]["motion.ocm_history_capacity"] = (std::numeric_limits<std::int64_t>::min)();
    require(expectError(value.dump(), config).find("PROFILE_OUT_OF_RANGE") != std::string::npos,
            "signed int64 minimum must remain exact and range checked");
    value = fixture; value["parameters"]["motion.ocm_history_capacity"] = (std::numeric_limits<std::int64_t>::max)();
    require(expectError(value.dump(), config).find("PROFILE_OUT_OF_RANGE") != std::string::npos,
            "signed int64 maximum must remain exact and range checked");
    const std::string duplicate = R"({"schema":"aimer.v1.23.tracking-profile.v1","schema":"aimer.v1.23.tracking-profile.v1"})";
    require(expectError(duplicate, config).find("PROFILE_DUPLICATE_FIELD") != std::string::npos,
            "duplicate JSON fields must be rejected");
    require(expectError(R"({"value":NaN})", config).find("PROFILE_INVALID_JSON") != std::string::npos,
            "non-standard NaN JSON tokens must be rejected");
    require(expectError(R"({"value":Infinity})", config).find("PROFILE_INVALID_JSON") != std::string::npos,
            "non-standard infinity JSON tokens must be rejected");
    require(expectError(std::string(aimer::maximumTrackingProfileBytes + 1, ' '), config).find("PROFILE_JSON_SIZE") != std::string::npos,
            "oversized profile JSON must be rejected");
    const auto oldHash = config.snapshot()->profileSha256();
    auto changed = config.defaultValues(); changed["model.width"] = std::int64_t{321};
    require(!config.validate(changed).ok(), "read-only model defaults must remain immutable");
    require(config.snapshot()->profileSha256() == oldHash, "codec validation must never mutate active runtime state");
}
}
int main() {
    try {
        aimer::TrackingConfig config;
        const auto defaultFixture = Json::parse(read(AIME_PROFILE_DEFAULT_FIXTURE));
        const auto vectors = Json::parse(read(AIME_PROFILE_VECTORS_FIXTURE));
        testDefaultGolden(config, defaultFixture, vectors);
        testPythonVectors(vectors, defaultFixture, config);
        testStrictBoundaries(config, defaultFixture);
        std::cout << "ProfileCodecTests passed: current golden, frozen defaults, axis vectors, strict bounds\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << "ProfileCodecTests failed: " << error.what() << '\n';
        return 1;
    }
}
