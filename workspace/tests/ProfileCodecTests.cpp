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
std::string expectError(std::string_view bytes, const aimer::TrackingConfig &config,
                        const bool compatible = false) {
    try {
        if (compatible) static_cast<void>(aimer::ProfileCodec::decodeCompatible(bytes, config));
        else static_cast<void>(aimer::ProfileCodec::decode(bytes, config));
    }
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
void testLegacyIdentityAndExplicitConversion(const aimer::TrackingConfig &config) {
    const auto bytes = read(AIME_PROFILE_LEGACY_FIXTURE);
    const auto fixture = Json::parse(bytes);
    const auto initial = config.snapshot();
    const auto legacyManifest = Json::parse(read(AIME_PROFILE_LEGACY_MANIFEST));
    const auto currentManifest = Json::parse(read(AIME_PROFILE_CURRENT_MANIFEST));
    require(aimer::TrackingConfig::canonicalProfileSha256(read(AIME_PROFILE_LEGACY_MANIFEST)) ==
                aimer::legacyTrackingManifestSha256,
            "legacy manifest whitelist must bind the frozen bytes");
    require(legacyManifest.at("parameter_entries").size() == 129 &&
                currentManifest.at("parameter_entries").size() == 133,
            "compatibility must be limited to the approved four-field extension");
    for (std::size_t i = 0; i < 129; ++i)
        require(legacyManifest.at("parameter_entries").at(i) ==
                    currentManifest.at("parameter_entries").at(i),
                "legacy definitions, order and validation rules must match the frozen source");
    auto oldMetadata = legacyManifest;
    auto newMetadata = currentManifest;
    for (const auto *name : {"parameter_count", "parameter_entries"}) {
        oldMetadata.erase(name);
        newMetadata.erase(name);
    }
    require(oldMetadata == newMetadata,
            "legacy cross-field constraints must remain identical");
    const auto legacy = aimer::ProfileCodec::decodeCompatible(bytes, config, " Legacy source ");
    require(legacy.parameters.size() == 129 &&
                legacy.manifestSha256 == aimer::legacyTrackingManifestSha256 &&
                legacy.profileSha256 == fixture.at("profile_sha256").get<std::string>() &&
                legacy.createdAt == fixture.at("created_at").get<std::string>() &&
                legacy.sourceName == "Legacy source",
            "compatible reads must retain the original identity and parameter set");
    require(aimer::TrackingConfig::canonicalProfileSha256(read(AIME_PROFILE_CANONICAL_FIXTURE)) ==
                legacy.profileSha256,
            "legacy canonical hashing must match the frozen text");
    const auto converted = aimer::ProfileCodec::convertForApplication(
        bytes, config, "2026-10-10T08:00:00Z", "Legacy source");
    require(converted.parameters == config.defaultValues() &&
                converted.manifestSha256 == initial->manifestSha256() &&
                converted.profileSha256 == initial->profileSha256() &&
                converted.createdAt == "2026-10-10T08:00:00Z",
            "explicit conversion must add exactly four current defaults");
    const auto roundTrip = aimer::ProfileCodec::decode(
        aimer::ProfileCodec::encode(converted, config), config);
    require(roundTrip.parameters == converted.parameters &&
                roundTrip.profileSha256 == converted.profileSha256,
            "converted current profile must independently round-trip");
    bool rejectedLegacyWrite = false;
    try { static_cast<void>(aimer::ProfileCodec::encode(legacy, config)); }
    catch (const std::invalid_argument &) { rejectedLegacyWrite = true; }
    require(rejectedLegacyWrite, "new writes must not publish legacy parameter sets");
    const auto vectors = Json::parse(read(AIME_PROFILE_LEGACY_VECTORS));
    const auto checkConversion = [&](const Json &input) {
        const auto source = aimer::ProfileCodec::decodeCompatible(input.dump(), config);
        auto expected = source.parameters;
        const auto defaults = config.defaultValues();
        for (const auto *name : {"control.x_enabled", "control.y_enabled",
                                "control.x_tracking_ratio", "control.y_tracking_ratio"})
            expected.emplace(name, defaults.at(name));
        const auto target = aimer::ProfileCodec::convertForApplication(
            input.dump(), config, "2026-10-10T08:00:00Z");
        require(source.parameters.size() == 129 &&
                    source.profileSha256 == input.at("profile_sha256").get<std::string>() &&
                    target.parameters == expected &&
                    target.manifestSha256 == initial->manifestSha256() &&
                    target.profileSha256 == config.profileSha256(expected),
                "conversion must preserve every validated legacy value");
        require(aimer::ProfileCodec::decode(aimer::ProfileCodec::encode(target, config), config)
                    .parameters == expected,
                "non-default conversions must remain valid current profiles");
    };
    for (const auto &vector : vectors.at("positive")) checkConversion(vector.at("input"));
    auto headBody = fixture;
    headBody["parameters"]["selection.body_first_head_fallback_enabled"] = true;
    headBody["parameters"]["control.body_anchor_offset_ratio"] = 0.2;
    headBody["profile_sha256"] = "72D3C137CD0D04F60CF238255FFC3336F5622730AA0963F86FBA9FE03A16DA7C";
    checkConversion(headBody);
    auto derived = fixture;
    derived["parameters"]["gmc.grid_size"] = 5;
    derived["parameters"]["gmc.max_features"] = 250;
    derived["profile_sha256"] = "E19C80F401236A5BB18558CD1B3B8E07159A9E4B76CF3045662FB9A76391FDE7";
    checkConversion(derived);
    for (const auto &vector : vectors.at("negative")) {
        auto code = vector.at("expected_error_code").get<std::string>();
        std::transform(code.begin(), code.end(), code.begin(), [](unsigned char c) {
            return static_cast<char>(std::toupper(c));
        });
        require(expectError(vector.at("input").dump(), config, true).find("PROFILE_" + code) !=
                    std::string::npos,
                "legacy rejection vectors must retain their strict error categories");
    }
    const auto rejected = [&](const Json &input, const char *code) {
        require(expectError(input.dump(), config, true).find(code) != std::string::npos,
                "legacy compatibility must retain all strict validation boundaries");
        bool conversionRejected = false;
        try { static_cast<void>(aimer::ProfileCodec::convertForApplication(
            input.dump(), config, "2026-10-10T08:00:00Z")); }
        catch (const std::invalid_argument &) { conversionRejected = true; }
        require(conversionRejected, "invalid legacy inputs must never be converted");
    };
    auto invalid = fixture;
    invalid["profile_sha256"] = std::string(64, '0');
    rejected(invalid, "PROFILE_PROFILE_HASH_MISMATCH");
    invalid = fixture; invalid["manifest_sha256"] = std::string(64, '0');
    rejected(invalid, "PROFILE_MANIFEST_HASH_MISMATCH");
    invalid = fixture; invalid["schema"] = "aimer.v1.22.tracking-profile.v1";
    rejected(invalid, "PROFILE_SCHEMA_MISMATCH");
    invalid = fixture; invalid["version"] = "v1.22";
    rejected(invalid, "PROFILE_VERSION_MISMATCH");
    invalid = fixture; invalid["created_at"] = "2026-10-10T08:00:00";
    rejected(invalid, "PROFILE_INVALID_CREATED_AT");
    invalid = fixture; invalid["parameters"]["control.x_enabled"] = true;
    rejected(invalid, "PROFILE_UNKNOWN_PARAMETER");
    invalid = fixture; invalid["parameters"]["model.width"] = 321;
    rejected(invalid, "PROFILE_READ_ONLY_CHANGED");
    invalid = fixture; invalid["parameters"]["gmc.max_features"] = 250;
    rejected(invalid, "PROFILE_CONSTRAINT_VIOLATION");
    invalid = fixture; invalid["parameters"]["model.center_x"] = 160;
    rejected(invalid, "PROFILE_TYPE_MISMATCH");
    auto duplicate = bytes;
    duplicate.insert(duplicate.find('{') + 1, "\"schema\":\"aimer.v1.23.tracking-profile.v1\",");
    require(expectError(duplicate, config, true).find("PROFILE_DUPLICATE_FIELD") != std::string::npos &&
                expectError(R"({"value":NaN})", config, true).find("PROFILE_INVALID_JSON") != std::string::npos &&
                expectError(std::string(aimer::maximumTrackingProfileBytes + 1, ' '), config, true)
                    .find("PROFILE_JSON_SIZE") != std::string::npos,
            "compatible decoding must retain strict JSON syntax, duplicate and size protection");
    const auto currentBytes = read(AIME_PROFILE_DEFAULT_FIXTURE);
    require(aimer::ProfileCodec::decodeCompatible(currentBytes, config).parameters == config.defaultValues() &&
                aimer::ProfileCodec::convertForApplication(currentBytes, config, "2026-10-10T08:00:00Z")
                    .profileSha256 == initial->profileSha256(),
            "current inputs must preserve their existing identity through the compatible APIs");
    require(read(AIME_PROFILE_LEGACY_FIXTURE) == bytes && config.snapshot() == initial,
            "legacy inspection and conversion must not mutate source bytes or runtime state");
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
        testLegacyIdentityAndExplicitConversion(config);
        std::cout << "ProfileCodecTests passed: current and legacy identities, explicit conversion, strict bounds\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << "ProfileCodecTests failed: " << error.what() << '\n';
        return 1;
    }
}
