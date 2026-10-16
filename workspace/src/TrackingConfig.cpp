/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "TrackingConfig.hpp"

#include "GeneratedTrackingConfig.hpp"

#include <Windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <system_error>
#include <unordered_set>
#include <utility>

namespace {
using aimer::TrackingConfigError;
using aimer::TrackingConfigErrorCode;
using aimer::TrackingConfigValidationResult;
using aimer::TrackingParameterDefinition;
using aimer::TrackingParameterModuleDefinition;
using aimer::TrackingParameterType;
using aimer::TrackingParameterValue;
using aimer::TrackingResetScope;

struct ConstraintDefinition {
    std::string id;
    std::string type;
    std::vector<std::string> parameters;
    std::optional<double> expectedValue;
    std::string rule;
};

struct TrackingRegistry {
    std::vector<TrackingParameterModuleDefinition> modules;
    std::vector<TrackingParameterDefinition> definitions;
    std::unordered_map<std::string, std::size_t> definitionIndices;
    std::vector<ConstraintDefinition> constraints;
    std::unordered_set<std::string> derivedParameters;
    aimer::TrackingConfig::Values defaults;
};

class AlgorithmHandle final {
public:
    AlgorithmHandle() {
        const NTSTATUS status = BCryptOpenAlgorithmProvider(
            &m_handle, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
        if (status < 0) {
            throw std::runtime_error(
                "BCryptOpenAlgorithmProvider(SHA-256) failed");
        }
    }

    ~AlgorithmHandle() {
        if (m_handle != nullptr) BCryptCloseAlgorithmProvider(m_handle, 0);
    }

    [[nodiscard]] BCRYPT_ALG_HANDLE get() const noexcept { return m_handle; }

private:
    BCRYPT_ALG_HANDLE m_handle{nullptr};
};

class HashHandle final {
public:
    explicit HashHandle(const BCRYPT_ALG_HANDLE algorithm) {
        const NTSTATUS status = BCryptCreateHash(
            algorithm, &m_handle, nullptr, 0, nullptr, 0, 0);
        if (status < 0) {
            throw std::runtime_error("BCryptCreateHash(SHA-256) failed");
        }
    }

    ~HashHandle() {
        if (m_handle != nullptr) BCryptDestroyHash(m_handle);
    }

    [[nodiscard]] BCRYPT_HASH_HANDLE get() const noexcept { return m_handle; }

private:
    BCRYPT_HASH_HANDLE m_handle{nullptr};
};

[[nodiscard]] std::vector<std::string> splitPipeList(const std::string_view text) {
    std::vector<std::string> values;
    std::size_t start = 0;
    while (start < text.size()) {
        const std::size_t end = text.find('|', start);
        const std::size_t length = end == std::string_view::npos
            ? text.size() - start
            : end - start;
        if (length == 0) {
            throw std::runtime_error("generated tracking list contains an empty item");
        }
        values.emplace_back(text.substr(start, length));
        if (end == std::string_view::npos) break;
        start = end + 1;
    }
    return values;
}

[[nodiscard]] std::int64_t parseInteger(const std::string_view text,
                                        const std::string_view field) {
    std::int64_t value = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size()) {
        throw std::runtime_error(
            "invalid generated integer for " + std::string(field) + ": " +
            std::string(text));
    }
    return value;
}

[[nodiscard]] double parseFloat(const std::string_view text,
                                const std::string_view field) {
    double value = 0.0;
    const auto result = std::from_chars(
        text.data(), text.data() + text.size(), value, std::chars_format::general);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size() ||
        !std::isfinite(value)) {
        throw std::runtime_error(
            "invalid generated float for " + std::string(field) + ": " +
            std::string(text));
    }
    return value;
}

[[nodiscard]] std::optional<double> parseOptionalFloat(
    const std::string_view text,
    const std::string_view field) {
    if (text.empty()) return std::nullopt;
    return parseFloat(text, field);
}

[[nodiscard]] TrackingParameterType parseType(const std::string_view type) {
    if (type == "boolean") return TrackingParameterType::Boolean;
    if (type == "integer") return TrackingParameterType::Integer;
    if (type == "float") return TrackingParameterType::Float;
    throw std::runtime_error("unsupported generated tracking parameter type: " +
                             std::string(type));
}

[[nodiscard]] TrackingResetScope parseResetScope(const std::string_view scope) {
    if (scope == "none") return TrackingResetScope::None;
    if (scope == "tracker") return TrackingResetScope::Tracker;
    if (scope == "observer") return TrackingResetScope::Observer;
    if (scope == "gmc") return TrackingResetScope::Gmc;
    if (scope == "controller") return TrackingResetScope::Controller;
    if (scope == "all") return TrackingResetScope::All;
    throw std::runtime_error("unsupported generated tracking reset scope: " +
                             std::string(scope));
}

[[nodiscard]] TrackingParameterValue parseDefaultValue(
    const TrackingParameterType type,
    const std::string_view text,
    const std::string_view name) {
    switch (type) {
    case TrackingParameterType::Boolean:
        if (text == "true") return true;
        if (text == "false") return false;
        throw std::runtime_error(
            "invalid generated boolean for " + std::string(name));
    case TrackingParameterType::Integer:
        return parseInteger(text, name);
    case TrackingParameterType::Float:
        return parseFloat(text, name);
    }
    throw std::runtime_error("unreachable tracking parameter type");
}

[[nodiscard]] std::string sha256Text(const std::string_view input) {
    if (input.size() > std::numeric_limits<ULONG>::max()) {
        throw std::runtime_error("tracking profile is too large for SHA-256");
    }

    AlgorithmHandle algorithm;
    HashHandle hash(algorithm.get());
    if (!input.empty()) {
        const NTSTATUS status = BCryptHashData(
            hash.get(),
            reinterpret_cast<PUCHAR>(const_cast<char *>(input.data())),
            static_cast<ULONG>(input.size()), 0);
        if (status < 0) {
            throw std::runtime_error("BCryptHashData(SHA-256) failed");
        }
    }

    std::array<unsigned char, 32> digest{};
    if (BCryptFinishHash(hash.get(), digest.data(),
                         static_cast<ULONG>(digest.size()), 0) < 0) {
        throw std::runtime_error("BCryptFinishHash(SHA-256) failed");
    }

    constexpr std::array<char, 16> hex{
        '0', '1', '2', '3', '4', '5', '6', '7',
        '8', '9', 'A', 'B', 'C', 'D', 'E', 'F'};
    std::string result;
    result.resize(digest.size() * 2);
    for (std::size_t index = 0; index < digest.size(); ++index) {
        result[index * 2] = hex[digest[index] >> 4U];
        result[index * 2 + 1] = hex[digest[index] & 0x0FU];
    }
    return result;
}

[[nodiscard]] std::string canonicalFloat(const double value) {
    std::array<char, 64> buffer{};
    const auto result = std::to_chars(
        buffer.data(), buffer.data() + buffer.size(), value,
        std::chars_format::general, std::numeric_limits<double>::max_digits10);
    if (result.ec != std::errc{}) {
        throw std::runtime_error("cannot serialize tracking float");
    }
    return std::string(buffer.data(), result.ptr);
}

[[nodiscard]] std::string canonicalValue(
    const TrackingParameterDefinition &definition,
    const TrackingParameterValue &value) {
    if (value == definition.defaultValue) return definition.defaultText;

    switch (definition.type) {
    case TrackingParameterType::Boolean:
        return std::get<bool>(value) ? "true" : "false";
    case TrackingParameterType::Integer:
        return std::to_string(std::get<std::int64_t>(value));
    case TrackingParameterType::Float:
        return canonicalFloat(std::get<double>(value));
    }
    throw std::runtime_error("unreachable tracking parameter type");
}

[[nodiscard]] std::string profileCanonical(
    const TrackingRegistry &registry,
    const aimer::TrackingConfig::Values &values) {
    std::string output;
    output.reserve(registry.definitions.size() * 48);
    for (const TrackingParameterDefinition &definition : registry.definitions) {
        const auto iterator = values.find(definition.name);
        if (iterator == values.end()) {
            throw std::runtime_error(
                "cannot hash incomplete tracking profile: " + definition.name);
        }
        output += definition.name;
        output.push_back('=');
        output += canonicalValue(definition, iterator->second);
        output.push_back('\n');
    }
    return output;
}

[[nodiscard]] bool hasExpectedVariant(const TrackingParameterType type,
                                      const TrackingParameterValue &value) {
    switch (type) {
    case TrackingParameterType::Boolean:
        return std::holds_alternative<bool>(value);
    case TrackingParameterType::Integer:
        return std::holds_alternative<std::int64_t>(value);
    case TrackingParameterType::Float:
        return std::holds_alternative<double>(value);
    }
    return false;
}

[[nodiscard]] std::int64_t checkedMultiply(const std::int64_t left,
                                           const std::int64_t right) {
    using Limits = std::numeric_limits<std::int64_t>;
    if (left == 0 || right == 0) return 0;
    if ((left == -1 && right == (Limits::min)()) ||
        (right == -1 && left == (Limits::min)())) {
        throw std::overflow_error("derived tracking value overflow");
    }
    if (left > 0) {
        if ((right > 0 && left > (Limits::max)() / right) ||
            (right < 0 && right < (Limits::min)() / left)) {
            throw std::overflow_error("derived tracking value overflow");
        }
    } else if ((right > 0 && left < (Limits::min)() / right) ||
               (right < 0 && left < (Limits::max)() / right)) {
        throw std::overflow_error("derived tracking value overflow");
    }
    return left * right;
}

[[nodiscard]] double numericValue(const TrackingParameterValue &value) {
    if (const auto integer = std::get_if<std::int64_t>(&value)) {
        return static_cast<double>(*integer);
    }
    if (const auto floating = std::get_if<double>(&value)) return *floating;
    throw std::runtime_error("tracking constraint references a non-numeric value");
}

void addError(TrackingConfigValidationResult &result,
              const TrackingConfigErrorCode code,
              std::string parameter,
              std::string constraint,
              std::string message) {
    result.errors.push_back(TrackingConfigError{
        code,
        std::move(parameter),
        std::move(constraint),
        std::move(message)});
}

[[nodiscard]] TrackingConfigValidationResult validateValues(
    const TrackingRegistry &registry,
    const aimer::TrackingConfig::Values &values) {
    TrackingConfigValidationResult result;

    for (const auto &[name, value] : values) {
        static_cast<void>(value);
        if (!registry.definitionIndices.contains(name)) {
            addError(result, TrackingConfigErrorCode::UnknownParameter,
                     name, {}, "unknown tracking parameter: " + name);
        }
    }

    for (const TrackingParameterDefinition &definition : registry.definitions) {
        const auto iterator = values.find(definition.name);
        if (iterator == values.end()) {
            addError(result, TrackingConfigErrorCode::MissingParameter,
                     definition.name, {},
                     "missing tracking parameter: " + definition.name);
            continue;
        }

        const TrackingParameterValue &value = iterator->second;
        if (!hasExpectedVariant(definition.type, value)) {
            addError(result, TrackingConfigErrorCode::TypeMismatch,
                     definition.name, {},
                     "tracking parameter type mismatch: " + definition.name);
            continue;
        }

        if (definition.type == TrackingParameterType::Float &&
            !std::isfinite(std::get<double>(value))) {
            addError(result, TrackingConfigErrorCode::NonFiniteValue,
                     definition.name, {},
                     "tracking parameter must be finite: " + definition.name);
            continue;
        }

        if (definition.type != TrackingParameterType::Boolean) {
            const double numeric = numericValue(value);
            if ((definition.minimum.has_value() && numeric < *definition.minimum) ||
                (definition.maximum.has_value() && numeric > *definition.maximum)) {
                addError(result, TrackingConfigErrorCode::OutOfRange,
                         definition.name, {},
                         "tracking parameter is outside its allowed range: " +
                         definition.name);
                continue;
            }
        }

        if (definition.readOnly && value != definition.defaultValue &&
            !registry.derivedParameters.contains(definition.name)) {
            addError(result, TrackingConfigErrorCode::ReadOnlyChanged,
                     definition.name, {},
                     "read-only tracking parameter cannot be changed: " +
                     definition.name);
        }
    }

    if (!result.ok()) return result;

    constexpr double equalityTolerance = 1.0e-9;
    for (const ConstraintDefinition &constraint : registry.constraints) {
        std::vector<double> operands;
        operands.reserve(constraint.parameters.size());
        for (const std::string &parameter : constraint.parameters) {
            operands.push_back(numericValue(values.at(parameter)));
        }

        bool satisfied = false;
        if (constraint.type == "ordered") {
            satisfied = std::is_sorted(operands.begin(), operands.end());
        } else if (constraint.type == "sum_equals") {
            double sum = 0.0;
            for (const double value : operands) sum += value;
            satisfied = constraint.expectedValue.has_value() &&
                std::abs(sum - *constraint.expectedValue) <= equalityTolerance;
        } else if (constraint.type == "less_equal") {
            satisfied = operands.size() == 2 && operands[0] <= operands[1];
        } else if (constraint.type == "derived_equals") {
            satisfied = operands.size() == 3 &&
                std::abs(operands[0] - operands[1] * operands[1] * operands[2]) <=
                    equalityTolerance;
        } else if (constraint.type == "greater_equal") {
            satisfied = operands.size() == 1 && constraint.expectedValue.has_value() &&
                operands[0] >= *constraint.expectedValue;
        } else {
            throw std::runtime_error(
                "unsupported generated tracking constraint type: " + constraint.type);
        }

        if (!satisfied) {
            addError(result, TrackingConfigErrorCode::ConstraintViolation,
                     constraint.parameters.empty() ? std::string{} :
                         constraint.parameters.front(),
                     constraint.id,
                     "tracking constraint failed: " + constraint.rule);
        }
    }
    return result;
}

[[nodiscard]] TrackingRegistry buildRegistry() {
    TrackingRegistry registry;
    registry.modules.reserve(
        aimer::generated_tracking_config::moduleDefinitions.size());
    std::unordered_set<std::string> moduleIds;
    for (const auto &raw : aimer::generated_tracking_config::moduleDefinitions) {
        TrackingParameterModuleDefinition module = {
            std::string(raw.id), std::string(raw.labelZh), raw.editable};
        if (module.id.empty() || module.labelZh.empty() ||
            !moduleIds.insert(module.id).second) {
            throw std::runtime_error("invalid generated tracking module");
        }
        registry.modules.push_back(std::move(module));
    }
    registry.definitions.reserve(
        aimer::generated_tracking_config::parameterDefinitions.size());
    registry.definitionIndices.reserve(
        aimer::generated_tracking_config::parameterDefinitions.size());
    registry.defaults.reserve(
        aimer::generated_tracking_config::parameterDefinitions.size());

    for (const auto &raw :
         aimer::generated_tracking_config::parameterDefinitions) {
        TrackingParameterDefinition definition;
        definition.name = raw.name;
        definition.labelZh = raw.labelZh;
        definition.module = raw.module;
        definition.type = parseType(raw.type);
        definition.defaultText = raw.defaultValue;
        definition.defaultValue = parseDefaultValue(
            definition.type, raw.defaultValue, raw.name);
        definition.minimum = parseOptionalFloat(raw.minimum, raw.name);
        definition.maximum = parseOptionalFloat(raw.maximum, raw.name);
        definition.step = parseOptionalFloat(raw.step, raw.name);
        definition.unit = raw.unit;
        definition.hotReload = raw.hotReload;
        definition.resetScope = parseResetScope(raw.resetScope);
        definition.coordinateSpace = raw.coordinateSpace;
        definition.constraints = splitPipeList(raw.constraints);
        definition.readOnly = raw.readOnly;
        definition.source = raw.source;
        definition.conversionReason = raw.conversionReason;
        definition.auditStatus = raw.auditStatus;

        const std::size_t index = registry.definitions.size();
        if (!registry.definitionIndices.emplace(definition.name, index).second) {
            throw std::runtime_error(
                "duplicate generated tracking parameter: " + definition.name);
        }
        if (!moduleIds.contains(definition.module)) {
            throw std::runtime_error(
                "tracking parameter references an unknown module: " + definition.module);
        }
        registry.defaults.emplace(definition.name, definition.defaultValue);
        registry.definitions.push_back(std::move(definition));
    }

    registry.constraints.reserve(
        aimer::generated_tracking_config::constraintDefinitions.size());
    for (const auto &raw :
         aimer::generated_tracking_config::constraintDefinitions) {
        ConstraintDefinition constraint;
        constraint.id = raw.id;
        constraint.type = raw.type;
        constraint.parameters = splitPipeList(raw.parameters);
        constraint.expectedValue = parseOptionalFloat(raw.expectedValue, raw.id);
        constraint.rule = raw.rule;
        for (const std::string &parameter : constraint.parameters) {
            if (!registry.definitionIndices.contains(parameter)) {
                throw std::runtime_error(
                    "tracking constraint references an unknown parameter: " +
                    parameter);
            }
        }
        if (constraint.type == "derived_equals") {
            if (constraint.parameters.size() != 3) {
                throw std::runtime_error(
                    "derived tracking constraint must contain three parameters: " +
                    constraint.id);
            }
            registry.derivedParameters.insert(constraint.parameters.front());
            registry.definitions.at(registry.definitionIndices.at(constraint.parameters.front())).derived = true;
        }
        registry.constraints.push_back(std::move(constraint));
    }

    const TrackingConfigValidationResult validation =
        validateValues(registry, registry.defaults);
    if (!validation.ok()) {
        throw std::runtime_error(
            "generated default tracking profile failed validation: " +
            validation.errors.front().message);
    }

    const std::string actualDefaultHash =
        sha256Text(profileCanonical(registry, registry.defaults));
    if (actualDefaultHash !=
        aimer::generated_tracking_config::defaultProfileSha256) {
        throw std::runtime_error(
            "generated default tracking profile SHA-256 mismatch: expected " +
            std::string(aimer::generated_tracking_config::defaultProfileSha256) +
            ", got " + actualDefaultHash);
    }
    return registry;
}

[[nodiscard]] const TrackingRegistry &trackingRegistry() {
    static const TrackingRegistry registry = buildRegistry();
    return registry;
}

[[nodiscard]] std::set<TrackingResetScope> resetScopesForChanges(
    const TrackingRegistry &registry,
    const std::vector<std::string> &changedParameters) {
    std::set<TrackingResetScope> scopes;
    for (const std::string &name : changedParameters) {
        const TrackingResetScope scope =
            registry.definitions.at(registry.definitionIndices.at(name)).resetScope;
        if (scope == TrackingResetScope::None) continue;
        if (scope == TrackingResetScope::All) return {TrackingResetScope::All};
        scopes.insert(scope);
    }
    return scopes;
}
} // namespace

namespace aimer {

namespace {
thread_local TrackingConfigSnapshotPtr g_activeTrackingConfigSnapshot;
}

TrackingConfigSnapshot::TrackingConfigSnapshot(
    const std::uint64_t revision,
    std::string manifestSha256,
    std::string profileSha256,
    Values values,
    std::set<TrackingResetScope> pendingResetScopes)
    : m_revision(revision),
      m_manifestSha256(std::move(manifestSha256)),
      m_profileSha256(std::move(profileSha256)),
      m_values(std::move(values)),
      m_pendingResetScopes(std::move(pendingResetScopes)) {}

const TrackingParameterValue &TrackingConfigSnapshot::value(
    const std::string_view name) const {
    const auto iterator = m_values.find(name);
    if (iterator == m_values.end()) {
        throw std::out_of_range("unknown tracking parameter: " + std::string(name));
    }
    return iterator->second;
}

bool TrackingConfigSnapshot::boolean(const std::string_view name) const {
    const TrackingParameterValue &stored = value(name);
    if (const auto result = std::get_if<bool>(&stored)) return *result;
    throw std::invalid_argument(
        "tracking parameter is not boolean: " + std::string(name));
}

std::int64_t TrackingConfigSnapshot::integer(const std::string_view name) const {
    const TrackingParameterValue &stored = value(name);
    if (const auto result = std::get_if<std::int64_t>(&stored)) return *result;
    throw std::invalid_argument(
        "tracking parameter is not integer: " + std::string(name));
}

double TrackingConfigSnapshot::floating(const std::string_view name) const {
    const TrackingParameterValue &stored = value(name);
    if (const auto result = std::get_if<double>(&stored)) return *result;
    throw std::invalid_argument(
        "tracking parameter is not float: " + std::string(name));
}

TrackingConfig::TrackingConfig() {
    const TrackingRegistry &registry = trackingRegistry();
    SnapshotPtr initial{new TrackingConfigSnapshot(
        1,
        std::string(generated_tracking_config::manifestSha256),
        std::string(generated_tracking_config::defaultProfileSha256),
        registry.defaults,
        std::set<TrackingResetScope>{})};
    m_snapshot.store(std::move(initial), std::memory_order_release);
}

TrackingConfig::SnapshotPtr TrackingConfig::snapshot() const noexcept {
    return m_snapshot.load(std::memory_order_acquire);
}

const std::vector<TrackingParameterModuleDefinition> &TrackingConfig::modules() const {
    return trackingRegistry().modules;
}

const std::vector<TrackingParameterDefinition> &TrackingConfig::definitions() const {
    return trackingRegistry().definitions;
}

void TrackingConfig::recalculateDerivedValues(Values &values) const {
    Values updated = values;
    const auto &registry = trackingRegistry();
    for (const auto &constraint : registry.constraints) {
        if (constraint.type != "derived_equals") continue;
        if (constraint.parameters.size() != 3) {
            throw std::logic_error("invalid derived tracking constraint");
        }
        const auto output = registry.definitionIndices.find(constraint.parameters[0]);
        if (output == registry.definitionIndices.end() ||
            !registry.definitions[output->second].readOnly) {
            throw std::logic_error("derived tracking output must be read-only");
        }
        const auto first = updated.find(constraint.parameters[1]);
        const auto second = updated.find(constraint.parameters[2]);
        const auto result = updated.find(constraint.parameters[0]);
        if (first == updated.end() || second == updated.end() || result == updated.end()) {
            throw std::invalid_argument("derived tracking value is missing");
        }
        if (std::get_if<std::int64_t>(&result->second)) {
            const auto *firstInteger = std::get_if<std::int64_t>(&first->second);
            const auto *secondInteger = std::get_if<std::int64_t>(&second->second);
            if (!firstInteger || !secondInteger) {
                throw std::invalid_argument("derived integer inputs must be integers");
            }
            updated[constraint.parameters[0]] = checkedMultiply(
                checkedMultiply(*firstInteger, *firstInteger), *secondInteger);
        } else if (std::get_if<double>(&result->second)) {
            const double value = numericValue(first->second) * numericValue(first->second) *
                numericValue(second->second);
            if (!std::isfinite(value)) {
                throw std::overflow_error("derived tracking value is not finite");
            }
            updated[constraint.parameters[0]] = value;
        } else {
            throw std::invalid_argument("derived tracking output must be numeric");
        }
    }
    values.swap(updated);
}

std::string TrackingConfig::parameterText(const std::string_view name,
                                        const TrackingParameterValue &value) const {
    const auto &registry = trackingRegistry();
    const auto entry = registry.definitionIndices.find(std::string(name));
    if (entry == registry.definitionIndices.end())
        throw std::invalid_argument("unknown tracking parameter");
    const auto &definition = registry.definitions[entry->second];
    const auto *floating = std::get_if<double>(&value);
    if (!hasExpectedVariant(definition.type, value) || (floating && !std::isfinite(*floating)))
        throw std::invalid_argument("invalid tracking parameter value");
    return canonicalValue(definition, value);
}

std::string TrackingConfig::canonicalProfile(const Values &values) const {
    return profileCanonical(trackingRegistry(), values);
}

std::string TrackingConfig::profileSha256(const Values &values) const {
    return canonicalProfileSha256(canonicalProfile(values));
}

std::string TrackingConfig::canonicalProfileSha256(const std::string_view canonical) {
    return sha256Text(canonical);
}

TrackingConfig::Values TrackingConfig::defaultValues() const {
    return trackingRegistry().defaults;
}

TrackingConfigValidationResult TrackingConfig::validate(const Values &values) const {
    return validateValues(trackingRegistry(), values);
}

TrackingConfigApplyResult TrackingConfig::replaceAll(
    const Values &values,
    const std::uint64_t baseRevision) {
    TrackingConfigApplyResult result;
    const TrackingRegistry &registry = trackingRegistry();
    TrackingConfigValidationResult validation = validateValues(registry, values);
    if (!validation.ok()) {
        result.snapshot = snapshot();
        result.errors = std::move(validation.errors);
        return result;
    }

    std::lock_guard lock(m_writerMutex);
    const SnapshotPtr current = m_snapshot.load(std::memory_order_acquire);
    if (current->revision() != baseRevision) {
        result.snapshot = current;
        result.errors.push_back(TrackingConfigError{
            TrackingConfigErrorCode::RevisionConflict,
            {},
            {},
            "tracking configuration revision conflict: expected " +
                std::to_string(current->revision()) + ", got " +
                std::to_string(baseRevision)});
        return result;
    }

    result.changedParameters.reserve(registry.definitions.size());
    for (const TrackingParameterDefinition &definition : registry.definitions) {
        if (current->values().at(definition.name) != values.at(definition.name)) {
            result.changedParameters.push_back(definition.name);
        }
    }

    if (result.changedParameters.empty()) {
        result.snapshot = current;
        return result;
    }
    if (current->revision() == std::numeric_limits<std::uint64_t>::max()) {
        result.snapshot = current;
        result.errors.push_back(TrackingConfigError{
            TrackingConfigErrorCode::InternalError,
            {},
            {},
            "tracking configuration revision is exhausted"});
        return result;
    }

    try {
        const std::string profileHash =
            sha256Text(profileCanonical(registry, values));
        SnapshotPtr replacement{new TrackingConfigSnapshot(
            current->revision() + 1,
            std::string(generated_tracking_config::manifestSha256),
            profileHash,
            values,
            resetScopesForChanges(registry, result.changedParameters))};
        m_snapshot.store(replacement, std::memory_order_release);
        result.applied = true;
        result.snapshot = std::move(replacement);
    } catch (const std::exception &error) {
        result.snapshot = current;
        result.errors.push_back(TrackingConfigError{
            TrackingConfigErrorCode::InternalError,
            {},
            {},
            error.what()});
    }
    return result;
}

TrackingConfigApplyResult TrackingConfig::resetToDefaults(
    const std::uint64_t baseRevision) {
    return replaceAll(defaultValues(), baseRevision);
}

std::string_view toString(const TrackingParameterType type) noexcept {
    switch (type) {
    case TrackingParameterType::Boolean: return "boolean";
    case TrackingParameterType::Integer: return "integer";
    case TrackingParameterType::Float: return "float";
    }
    return "unknown";
}

std::string_view toString(const TrackingResetScope scope) noexcept {
    switch (scope) {
    case TrackingResetScope::None: return "none";
    case TrackingResetScope::Tracker: return "tracker";
    case TrackingResetScope::Observer: return "observer";
    case TrackingResetScope::Gmc: return "gmc";
    case TrackingResetScope::Controller: return "controller";
    case TrackingResetScope::All: return "all";
    }
    return "unknown";
}

std::string_view toString(const TrackingConfigErrorCode code) noexcept {
    switch (code) {
    case TrackingConfigErrorCode::MissingParameter: return "missing_parameter";
    case TrackingConfigErrorCode::UnknownParameter: return "unknown_parameter";
    case TrackingConfigErrorCode::TypeMismatch: return "type_mismatch";
    case TrackingConfigErrorCode::NonFiniteValue: return "non_finite_value";
    case TrackingConfigErrorCode::OutOfRange: return "out_of_range";
    case TrackingConfigErrorCode::ReadOnlyChanged: return "read_only_changed";
    case TrackingConfigErrorCode::ConstraintViolation: return "constraint_violation";
    case TrackingConfigErrorCode::RevisionConflict: return "revision_conflict";
    case TrackingConfigErrorCode::InternalError: return "internal_error";
    }
    return "unknown";
}

TrackingConfigScope::TrackingConfigScope(TrackingConfigSnapshotPtr snapshot)
    : m_previous(std::move(g_activeTrackingConfigSnapshot)) {
    if (!snapshot) {
        throw std::invalid_argument("tracking configuration scope requires a snapshot");
    }
    g_activeTrackingConfigSnapshot = std::move(snapshot);
}

TrackingConfigScope::~TrackingConfigScope() {
    g_activeTrackingConfigSnapshot = std::move(m_previous);
}

TrackingConfigSnapshotPtr activeTrackingConfigSnapshot() {
    if (g_activeTrackingConfigSnapshot) return g_activeTrackingConfigSnapshot;
    static const TrackingConfig defaultConfig;
    return defaultConfig.snapshot();
}

const TrackingConfigSnapshot &activeTrackingConfig() {
    return *activeTrackingConfigSnapshot();
}

bool trackingResetScopeIncludes(
    const std::set<TrackingResetScope> &pending,
    const TrackingResetScope requested) noexcept {
    if (pending.contains(TrackingResetScope::All)) return true;
    return pending.contains(requested);
}

} // namespace aimer
