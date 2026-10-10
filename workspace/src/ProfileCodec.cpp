/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "ProfileCodec.hpp"
#include "GeneratedTrackingConfig.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cctype>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

namespace aimer {
namespace {
using Json = nlohmann::json;
using OrderedJson = nlohmann::ordered_json;
constexpr std::array<std::string_view, 4> axisParameters = {
    "control.x_enabled", "control.y_enabled",
    "control.x_tracking_ratio", "control.y_tracking_ratio"
};
[[nodiscard]] bool isAxisParameter(const std::string_view name) {
    return std::find(axisParameters.begin(), axisParameters.end(), name) != axisParameters.end();
}
[[noreturn]] void fail(std::string_view code) {
    std::string normalized(code);
    std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    throw std::invalid_argument("PROFILE_" + normalized);
}
[[nodiscard]] std::string upperHash(const Json &value, std::string_view field) {
    if (!value.is_string()) fail("INVALID_HASH");
    std::string hash = value.get<std::string>();
    if (hash.size() != 64 || !std::all_of(hash.begin(), hash.end(), [](unsigned char c) {
            return std::isxdigit(c) != 0;
        })) fail("INVALID_HASH");
    std::transform(hash.begin(), hash.end(), hash.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    static_cast<void>(field);
    return hash;
}
void validateTimestamp(std::string_view value) {
    // ISO 8601 date/time with seconds, optional fractional seconds, and an explicit zone.
    if (value.size() < 20 || value.size() > 64) fail("INVALID_CREATED_AT");
    const auto digit = [value](std::size_t i) { return i < value.size() && value[i] >= '0' && value[i] <= '9'; };
    for (const auto i : {0U,1U,2U,3U,5U,6U,8U,9U,11U,12U,14U,15U,17U,18U})
        if (!digit(i)) fail("INVALID_CREATED_AT");
    if (value[4] != '-' || value[7] != '-' || (value[10] != 'T' && value[10] != 't' && value[10] != ' ')
            || value[13] != ':' || value[16] != ':') fail("INVALID_CREATED_AT");
    const auto number = [value](std::size_t at, std::size_t count) {
        unsigned result = 0;
        for (std::size_t i = 0; i < count; ++i) result = result * 10 + static_cast<unsigned>(value[at+i] - '0');
        return result;
    };
    const unsigned year=number(0,4), month=number(5,2), day=number(8,2);
    const bool leap=(year%4==0 && year%100!=0)||year%400==0;
    const std::array<unsigned,12> days={31U,leap?29U:28U,31U,30U,31U,30U,31U,31U,30U,31U,30U,31U};
    if (!year || month<1 || month>12 || day<1 || day>days[month-1]
            || number(11,2)>23 || number(14,2)>59 || number(17,2)>59) fail("INVALID_CREATED_AT");
    std::size_t i=19;
    if (i<value.size() && (value[i]=='.' || value[i]==',')) {
        ++i; const auto start=i;
        while (digit(i)) ++i;
        if (i==start) fail("INVALID_CREATED_AT");
    }
    if (i<value.size() && (value[i]=='Z' || value[i]=='z')) ++i;
    else if (i<value.size() && (value[i]=='+' || value[i]=='-')) {
        if (i+6!=value.size() || !digit(i+1) || !digit(i+2) || value[i+3]!=':' || !digit(i+4) || !digit(i+5)
                || number(i+1,2)>23 || number(i+4,2)>59) fail("INVALID_CREATED_AT");
        i+=6;
    } else fail("INVALID_CREATED_AT");
    if (i!=value.size()) fail("INVALID_CREATED_AT");
}
[[nodiscard]] Json parseStrict(std::string_view text) {
    if (text.empty() || text.size()>maximumTrackingProfileBytes) fail("JSON_SIZE");
    std::vector<std::set<std::string>> keys;
    bool duplicate=false; bool deep=false;
    const auto callback=[&](int depth, Json::parse_event_t event, Json &value) {
        if (depth>32) deep=true;
        if (event==Json::parse_event_t::object_start) keys.emplace_back();
        else if (event==Json::parse_event_t::key) {
            if (keys.empty() || !keys.back().insert(value.get<std::string>()).second) duplicate=true;
        } else if (event==Json::parse_event_t::object_end && !keys.empty()) keys.pop_back();
        return true;
    };
    try {
        const auto value=Json::parse(text, callback);
        if (duplicate) fail("DUPLICATE_FIELD");
        if (deep) fail("JSON_DEPTH");
        if (!value.is_object()) fail("NOT_OBJECT");
        return value;
    } catch (const Json::exception &) { fail("INVALID_JSON"); }
}
void exactFields(const Json &object, const std::set<std::string> &expected, std::string_view code) {
    if (!object.is_object() || object.size()!=expected.size()) fail(code);
    for (const auto &[key, value] : object.items()) {
        static_cast<void>(value);
        if (!expected.contains(key)) fail(code);
    }
}
[[nodiscard]] std::string trimSource(std::string_view input) {
    const auto whitespace=[](unsigned char c){return c==' '||c=='\t'||c=='\n'||c=='\r'||c=='\f'||c=='\v';};
    while(!input.empty() && whitespace(static_cast<unsigned char>(input.front()))) input.remove_prefix(1);
    while(!input.empty() && whitespace(static_cast<unsigned char>(input.back()))) input.remove_suffix(1);
    if(input.empty()) input="AIMeTrackingProfile";
    try { static_cast<void>(Json(input).dump(-1, ' ', false, Json::error_handler_t::strict)); }
    catch (const Json::exception &) { fail("INVALID_SOURCE_NAME"); }
    std::size_t length=(std::min)(input.size(),std::size_t{128});
    if(length<input.size()) while(length>0 && (static_cast<unsigned char>(input[length])&0xC0U)==0x80U) --length;
    return std::string(input.substr(0,length));
}
[[nodiscard]] std::string errorCode(const TrackingConfigErrorCode code) {
    return std::string(toString(code));
}
[[nodiscard]] OrderedJson toJson(const TrackingParameterValue &value) {
    return std::visit([](const auto &item)->OrderedJson{return item;},value);
}
TrackingConfig::Values valuesFromJson(const Json &parameters, const TrackingConfig &config,
                                    const bool legacy = false) {
    if (!parameters.is_object()) fail("PARAMETERS_NOT_OBJECT");
    std::set<std::string> expected;
    for (const auto &definition:config.definitions())
        if (!legacy || !isAxisParameter(definition.name)) expected.insert(definition.name);
    for (const auto &[name,value]:parameters.items()) { static_cast<void>(value); if(!expected.contains(name)) fail("UNKNOWN_PARAMETER"); }
    for (const auto &name:expected) if(!parameters.contains(name)) fail("MISSING_PARAMETER");
    TrackingConfig::Values values; values.reserve(expected.size());
    for (const auto &definition:config.definitions()) {
        if (legacy && isAxisParameter(definition.name)) continue;
        const auto &value=parameters.at(definition.name);
        if (definition.type==TrackingParameterType::Boolean) {
            if (!value.is_boolean()) fail("TYPE_MISMATCH");
            values.emplace(definition.name,value.get<bool>());
        } else if (definition.type==TrackingParameterType::Integer) {
            if (!value.is_number_integer() && !value.is_number_unsigned()) fail("TYPE_MISMATCH");
            if (value.is_number_unsigned()) {
                const auto number=value.get<std::uint64_t>();
                if(number>static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)())) fail("OUT_OF_RANGE");
                values.emplace(definition.name,static_cast<std::int64_t>(number));
            } else values.emplace(definition.name,value.get<std::int64_t>());
        } else {
            if (!value.is_number_float()) fail("TYPE_MISMATCH");
            const double number=value.get<double>();
            if(!std::isfinite(number)) fail("NON_FINITE_VALUE");
            values.emplace(definition.name,number);
        }
    }
    auto validationValues = values;
    if (legacy) {
        const auto defaults = config.defaultValues();
        for (const auto name : axisParameters)
            validationValues.emplace(name, defaults.at(std::string(name)));
    }
    const auto validation=config.validate(validationValues);
    if(!validation.ok()) fail(errorCode(validation.errors.front().code));
    return values;
}
[[nodiscard]] TrackingProfile decodeProfile(std::string_view text, const TrackingConfig &config,
                                           std::string_view sourceName, const bool compatible) {
    const auto document=parseStrict(text);
    exactFields(document,{"schema","version","manifest_sha256","profile_sha256","created_at","parameters"},"PROFILE_FIELDS");
    if (!document.at("schema").is_string() || document.at("schema").get_ref<const std::string &>()!=trackingProfileSchema) fail("SCHEMA_MISMATCH");
    if (!document.at("version").is_string() || document.at("version").get_ref<const std::string &>()!=trackingProfileVersion) fail("VERSION_MISMATCH");
    const auto suppliedManifest=upperHash(document.at("manifest_sha256"),"manifest_sha256");
    const auto expectedManifest=config.snapshot()->manifestSha256();
    const bool legacy = suppliedManifest == legacyTrackingManifestSha256;
    if (suppliedManifest!=expectedManifest && !(compatible && legacy)) fail("MANIFEST_HASH_MISMATCH");
    if (!document.at("created_at").is_string()) fail("INVALID_CREATED_AT");
    const auto created=document.at("created_at").get<std::string>(); validateTimestamp(created);
    auto values=valuesFromJson(document.at("parameters"),config, legacy);
    std::string calculated;
    if (legacy) {
        std::string canonical;
        for (const auto &definition : config.definitions()) {
            if (isAxisParameter(definition.name)) continue;
            canonical += definition.name + "=" +
                config.parameterText(definition.name, values.at(definition.name)) + "\n";
        }
        calculated = TrackingConfig::canonicalProfileSha256(canonical);
    } else calculated = config.profileSha256(values);
    const auto supplied=upperHash(document.at("profile_sha256"),"profile_sha256");
    if(supplied!=calculated) fail("PROFILE_HASH_MISMATCH");
    return {std::string(trackingProfileSchema),std::string(trackingProfileVersion),suppliedManifest,
        supplied,created,trimSource(sourceName),std::move(values)};
}
}
TrackingConfig::Values ProfileCodec::decodeParameters(std::string_view text, const TrackingConfig &config) {
    return valuesFromJson(parseStrict(text), config);
}
TrackingProfile ProfileCodec::decode(std::string_view text, const TrackingConfig &config, std::string_view sourceName) {
    return decodeProfile(text, config, sourceName, false);
}
TrackingProfile ProfileCodec::decodeCompatible(std::string_view text, const TrackingConfig &config,
                                             std::string_view sourceName) {
    return decodeProfile(text, config, sourceName, true);
}
TrackingProfile ProfileCodec::convertForApplication(std::string_view text, const TrackingConfig &config,
                                                  std::string_view createdAt, std::string_view sourceName) {
    auto profile = decodeCompatible(text, config, sourceName);
    if (profile.manifestSha256 == config.snapshot()->manifestSha256()) return profile;
    validateTimestamp(createdAt);
    const auto defaults = config.defaultValues();
    for (const auto name : axisParameters)
        profile.parameters.emplace(name, defaults.at(std::string(name)));
    const auto validation = config.validate(profile.parameters);
    if (!validation.ok()) fail(errorCode(validation.errors.front().code));
    profile.manifestSha256 = config.snapshot()->manifestSha256();
    profile.profileSha256 = config.profileSha256(profile.parameters);
    profile.createdAt = createdAt;
    return profile;
}
std::string ProfileCodec::encode(const TrackingProfile &profile, const TrackingConfig &config) {
    if(profile.schema!=trackingProfileSchema) fail("SCHEMA_MISMATCH");
    if(profile.version!=trackingProfileVersion) fail("VERSION_MISMATCH");
    validateTimestamp(profile.createdAt);
    const auto validation=config.validate(profile.parameters);
    if(!validation.ok()) fail(errorCode(validation.errors.front().code));
    const auto manifest=config.snapshot()->manifestSha256();
    const auto digest=config.profileSha256(profile.parameters);
    if(upperHash(Json(profile.manifestSha256),"manifest_sha256")!=manifest
            || upperHash(Json(profile.profileSha256),"profile_sha256")!=digest) fail("PROFILE_HASH_MISMATCH");
    OrderedJson parameters=OrderedJson::object();
    for(const auto &definition:config.definitions()) parameters[definition.name]=toJson(profile.parameters.at(definition.name));
    OrderedJson document={{"schema",profile.schema},{"version",profile.version},{"manifest_sha256",manifest},
        {"profile_sha256",digest},{"created_at",profile.createdAt},{"parameters",std::move(parameters)}};
    return document.dump(2,' ',false,Json::error_handler_t::strict)+"\n";
}
TrackingProfile ProfileCodec::defaults(const TrackingConfig &config, std::string_view createdAt) {
    validateTimestamp(createdAt);
    auto values=config.defaultValues();
    const auto digest=config.profileSha256(values);
    return {std::string(trackingProfileSchema),std::string(trackingProfileVersion),config.snapshot()->manifestSha256(),
        digest,std::string(createdAt),"AIMeTrackingProfile",std::move(values)};
}
}
