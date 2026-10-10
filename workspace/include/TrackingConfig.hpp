/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

namespace aimer {

enum class TrackingParameterType {
    Boolean,
    Integer,
    Float
};

enum class TrackingResetScope {
    None,
    Tracker,
    Observer,
    Gmc,
    Controller,
    All
};

using TrackingParameterValue = std::variant<bool, std::int64_t, double>;

struct TrackingParameterNameHash {
    using is_transparent = void;

    [[nodiscard]] std::size_t operator()(const std::string_view name) const noexcept {
        return std::hash<std::string_view>{}(name);
    }
};

struct TrackingParameterNameEqual {
    using is_transparent = void;

    [[nodiscard]] bool operator()(const std::string_view left,
                                  const std::string_view right) const noexcept {
        return left == right;
    }
};

struct TrackingParameterModuleDefinition {
    std::string id;
    std::string labelZh;
    bool editable = false;
};

struct TrackingParameterDefinition {
    std::string name;
    std::string labelZh;
    std::string module;
    TrackingParameterType type{TrackingParameterType::Float};
    TrackingParameterValue defaultValue{0.0};
    std::string defaultText;
    std::optional<double> minimum;
    std::optional<double> maximum;
    std::optional<double> step;
    std::string unit;
    bool hotReload{false};
    TrackingResetScope resetScope{TrackingResetScope::None};
    std::string coordinateSpace;
    std::vector<std::string> constraints;
    bool readOnly{false};
    bool derived = false;
    std::string source;
    std::string conversionReason;
    std::string auditStatus;
};

enum class TrackingConfigErrorCode {
    MissingParameter,
    UnknownParameter,
    TypeMismatch,
    NonFiniteValue,
    OutOfRange,
    ReadOnlyChanged,
    ConstraintViolation,
    RevisionConflict,
    InternalError
};

struct TrackingConfigError {
    TrackingConfigErrorCode code{TrackingConfigErrorCode::InternalError};
    std::string parameter;
    std::string constraint;
    std::string message;
};

struct TrackingConfigValidationResult {
    std::vector<TrackingConfigError> errors;

    [[nodiscard]] bool ok() const noexcept { return errors.empty(); }
};

class TrackingConfigSnapshot final {
public:
    using Values = std::unordered_map<
        std::string,
        TrackingParameterValue,
        TrackingParameterNameHash,
        TrackingParameterNameEqual>;

    [[nodiscard]] std::uint64_t revision() const noexcept { return m_revision; }
    [[nodiscard]] const std::string &manifestSha256() const noexcept {
        return m_manifestSha256;
    }
    [[nodiscard]] const std::string &profileSha256() const noexcept {
        return m_profileSha256;
    }
    [[nodiscard]] const Values &values() const noexcept { return m_values; }
    [[nodiscard]] const std::set<TrackingResetScope> &pendingResetScopes() const noexcept {
        return m_pendingResetScopes;
    }

    [[nodiscard]] const TrackingParameterValue &value(std::string_view name) const;
    [[nodiscard]] bool boolean(std::string_view name) const;
    [[nodiscard]] std::int64_t integer(std::string_view name) const;
    [[nodiscard]] double floating(std::string_view name) const;

private:
    friend class TrackingConfig;

    TrackingConfigSnapshot(std::uint64_t revision,
                           std::string manifestSha256,
                           std::string profileSha256,
                           Values values,
                           std::set<TrackingResetScope> pendingResetScopes);

    std::uint64_t m_revision{0};
    std::string m_manifestSha256;
    std::string m_profileSha256;
    Values m_values;
    std::set<TrackingResetScope> m_pendingResetScopes;
};

using TrackingConfigSnapshotPtr = std::shared_ptr<const TrackingConfigSnapshot>;

struct TrackingConfigApplyResult {
    bool applied{false};
    std::shared_ptr<const TrackingConfigSnapshot> snapshot;
    std::vector<std::string> changedParameters;
    std::vector<TrackingConfigError> errors;

    [[nodiscard]] bool ok() const noexcept { return errors.empty(); }
};

class TrackingConfig final {
public:
    using SnapshotPtr = TrackingConfigSnapshotPtr;
    using Values = TrackingConfigSnapshot::Values;

    TrackingConfig();

    [[nodiscard]] SnapshotPtr snapshot() const noexcept;
    [[nodiscard]] const std::vector<TrackingParameterModuleDefinition> &modules() const;
    [[nodiscard]] const std::vector<TrackingParameterDefinition> &definitions() const;
    [[nodiscard]] Values defaultValues() const;
    void recalculateDerivedValues(Values &values) const;
    [[nodiscard]] std::string parameterText(std::string_view name,
                                           const TrackingParameterValue &value) const;
    [[nodiscard]] TrackingConfigValidationResult validate(const Values &values) const;
    [[nodiscard]] std::string canonicalProfile(const Values &values) const;
    [[nodiscard]] static std::string canonicalProfileSha256(std::string_view canonical);
    [[nodiscard]] std::string profileSha256(const Values &values) const;

    [[nodiscard]] TrackingConfigApplyResult replaceAll(
        const Values &values,
        std::uint64_t baseRevision);
    [[nodiscard]] TrackingConfigApplyResult resetToDefaults(
        std::uint64_t baseRevision);

private:
    std::atomic<SnapshotPtr> m_snapshot;
    mutable std::mutex m_writerMutex;
};

[[nodiscard]] std::string_view toString(TrackingParameterType type) noexcept;
[[nodiscard]] std::string_view toString(TrackingResetScope scope) noexcept;
[[nodiscard]] std::string_view toString(TrackingConfigErrorCode code) noexcept;

// Algorithm code reads one immutable snapshot through this thread-local scope.
// A scope is installed at a frame or control-tick boundary and restored on exit,
// so asynchronous work cannot observe a partially updated profile.
class TrackingConfigScope final {
public:
    explicit TrackingConfigScope(TrackingConfigSnapshotPtr snapshot);
    ~TrackingConfigScope();

    TrackingConfigScope(const TrackingConfigScope &) = delete;
    TrackingConfigScope &operator=(const TrackingConfigScope &) = delete;

private:
    TrackingConfigSnapshotPtr m_previous;
};

[[nodiscard]] TrackingConfigSnapshotPtr activeTrackingConfigSnapshot();
[[nodiscard]] const TrackingConfigSnapshot &activeTrackingConfig();

[[nodiscard]] inline double trackingConfigFloat(const std::string_view name) {
    return activeTrackingConfig().floating(name);
}

[[nodiscard]] inline std::int64_t trackingConfigInteger(const std::string_view name) {
    return activeTrackingConfig().integer(name);
}

[[nodiscard]] inline bool trackingConfigBoolean(const std::string_view name) {
    return activeTrackingConfig().boolean(name);
}

[[nodiscard]] inline double trackingConfigMilliseconds(const std::string_view name) {
    return trackingConfigFloat(name);
}

[[nodiscard]] inline double trackingConfigSeconds(const std::string_view name) {
    return trackingConfigFloat(name) / 1000.0;
}

[[nodiscard]] bool trackingResetScopeIncludes(
    const std::set<TrackingResetScope> &pending,
    TrackingResetScope requested) noexcept;

} // namespace aimer
