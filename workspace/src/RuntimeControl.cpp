/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "RuntimeControl.hpp"
#include "Win32PreviewWindow.hpp"
#include "HotkeyVoice.hpp"
#include "CoreInstance.hpp"
#include "RuntimeLog.hpp"
#include "JsonSupport.hpp"

#include "ModelContract.hpp"
#include "detector/Detector.hpp"
#include <WinSock2.h>
#include <WS2tcpip.h>
#include <Windows.h>
#include "MouseController.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iostream>
#include <limits>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#pragma comment(lib, "Ws2_32.lib")

namespace {
constexpr uintptr_t INVALID_SOCKET_VALUE = static_cast<uintptr_t>(-1);
constexpr int BUFFER_SIZE = 4096;
constexpr size_t MAX_REQUEST_SIZE = 64 * 1024;
constexpr std::int64_t MIN_TRACKING_LOCK_LEASE_MS = 100;
constexpr std::int64_t MAX_TRACKING_LOCK_LEASE_MS = 60 * 1000;
constexpr size_t MAX_TRACKING_LOCK_SESSION_ID_LENGTH = 128;
constexpr size_t PERFORMANCE_SAMPLE_LIMIT = 2048;
constexpr size_t TRACKING_TRACE_LIMIT = 16384;
constexpr size_t ACQUISITION_TRACE_LIMIT = 16384;
constexpr size_t RAW_INPUT_TRACE_LIMIT = 32768;
[[nodiscard]] std::string trim(const std::string &value) {
    const auto begin = std::find_if_not(value.begin(), value.end(), [](const unsigned char ch) {
        return std::isspace(ch) != 0;
    });
    const auto end = std::find_if_not(value.rbegin(), value.rend(), [](const unsigned char ch) {
        return std::isspace(ch) != 0;
    }).base();
    return begin < end ? std::string(begin, end) : std::string{};
}

[[nodiscard]] std::string escapeJson(const std::string &value) {
    std::string escaped;
    escaped.reserve(value.size() + 8);
    for (const unsigned char ch : value) {
        switch (ch) {
            case '\\': escaped += "\\\\"; break;
            case '"': escaped += "\\\""; break;
            case '\n': escaped += "\\n"; break;
            case '\r': escaped += "\\r"; break;
            case '\t': escaped += "\\t"; break;
            default:
                if (ch < 0x20) {
                    constexpr char HEX[] = "0123456789ABCDEF";
                    escaped += "\\u00";
                    escaped.push_back(HEX[(ch >> 4) & 0x0F]);
                    escaped.push_back(HEX[ch & 0x0F]);
                } else {
                    escaped.push_back(static_cast<char>(ch));
                }
                break;
        }
    }
    return escaped;
}

[[nodiscard]] std::string nullableJsonFloat(const bool valid, const float value) {
    if (!valid || !std::isfinite(value)) return "null";
    std::ostringstream stream;
    stream.setf(std::ios::fixed);
    stream.precision(6);
    stream << value;
    return stream.str();
}

[[nodiscard]] std::string nullableJsonInt(const bool valid, const int value) {
    return valid ? std::to_string(value) : "null";
}

[[nodiscard]] std::string nullableJsonUint64(
    const bool valid,
    const std::uint64_t value) {
    return valid ? std::to_string(value) : "null";
}

[[nodiscard]] std::string nullableJsonString(
    const bool valid,
    const std::string_view value) {
    return valid ? "\"" + escapeJson(std::string(value)) + "\"" : "null";
}

using Json = nlohmann::json;

const char *inputBackendName(aime::runtime::InputBackend backend) {
    using aime::runtime::InputBackend;
    return backend == InputBackend::Logitech ? "logitech" :
        backend == InputBackend::Windows ? "windows_standard" : "none";
}

Json inputBackendJson(const InputBackendSnapshot &status) {
    Json operation = nullptr;
    if (status.operation) {
        const auto &value = *status.operation;
        operation = {{"operation_id", value.id}, {"backend", inputBackendName(value.backend)},
            {"base_revision", value.baseRevision}, {"state", value.state},
            {"kind", value.verification ? "verify_input" : "set_backend"}};
    }
    return {{"schema", "aime.v2.input-backend.v1"}, {"revision", status.revision},
        {"supported", status.supported}, {"requested_backend", inputBackendName(status.requested)},
        {"active_backend", inputBackendName(status.active)}, {"stage", status.stage},
        {"effect", status.effect}, {"error_code", status.code},
        {"native_domain", aime::runtime::errorName(status.nativeDomain)},
        {"native_value", status.nativeValue ? Json(std::to_string(*status.nativeValue)) : Json(nullptr)},
        {"event", status.event ? Json::parse(aime::runtime::serializeErrorEvent(*status.event)) : Json(nullptr)},
        {"operation", operation}};
}

struct ProtocolError {
    std::string code;
    std::string parameter;
    std::string constraint;
    std::string message;
};

[[nodiscard]] Json parseStrictJsonObject(const std::string &request) {
    std::vector<std::unordered_set<std::string>> objectKeys;
    std::string duplicateKey;
    const auto callback = [&objectKeys, &duplicateKey](
                              const int,
                              const Json::parse_event_t event,
                              Json &parsed) {
        if (event == Json::parse_event_t::object_start) {
            objectKeys.emplace_back();
        } else if (event == Json::parse_event_t::key) {
            if (objectKeys.empty()) {
                throw std::runtime_error("invalid JSON parser object state");
            }
            const std::string key = parsed.get<std::string>();
            if (!objectKeys.back().insert(key).second && duplicateKey.empty()) {
                duplicateKey = key;
            }
        } else if (event == Json::parse_event_t::object_end) {
            if (objectKeys.empty()) {
                throw std::runtime_error("invalid JSON parser object state");
            }
            objectKeys.pop_back();
        }
        return true;
    };

    Json parsed;
    try {
        parsed = Json::parse(request, callback, true, false);
    } catch (const Json::exception &error) {
        throw std::runtime_error("malformed JSON request: " +
                                 std::string(error.what()));
    }
    if (!duplicateKey.empty()) {
        throw std::runtime_error("duplicate JSON field: " + duplicateKey);
    }
    if (!parsed.is_object()) {
        throw std::runtime_error("JSON request must be an object");
    }
    return parsed;
}

[[nodiscard]] const Json &requireField(const Json &request,
                                       const std::string_view fieldName) {
    const auto iterator = request.find(std::string(fieldName));
    if (iterator == request.end()) {
        throw std::runtime_error("missing field: " + std::string(fieldName));
    }
    return *iterator;
}

void requireAllowedFields(
    const Json &request,
    const std::initializer_list<std::string_view> allowedFields) {
    for (const auto &[name, value] : request.items()) {
        static_cast<void>(value);
        if (std::find(allowedFields.begin(), allowedFields.end(), name) ==
            allowedFields.end()) {
            throw std::runtime_error("unknown request field: " + name);
        }
    }
}

[[nodiscard]] std::string requireStringField(
    const Json &request,
    const std::string_view fieldName) {
    const Json &value = requireField(request, fieldName);
    if (!value.is_string()) {
        throw std::runtime_error("field is not a string: " +
                                 std::string(fieldName));
    }
    return value.get<std::string>();
}

[[nodiscard]] bool requireBooleanField(const Json &request,
                                       const std::string_view fieldName) {
    const Json &value = requireField(request, fieldName);
    if (!value.is_boolean()) {
        throw std::runtime_error("field is not a boolean: " +
                                 std::string(fieldName));
    }
    return value.get<bool>();
}

[[nodiscard]] double requireFiniteNumberField(
    const Json &request,
    const std::string_view fieldName) {
    const Json &value = requireField(request, fieldName);
    if (!value.is_number()) {
        throw std::runtime_error("field is not a number: " +
                                 std::string(fieldName));
    }
    const double result = value.get<double>();
    if (!std::isfinite(result)) {
        throw std::runtime_error("field is not finite: " +
                                 std::string(fieldName));
    }
    return result;
}

[[nodiscard]] std::uint64_t requireUnsignedIntegerField(
    const Json &request,
    const std::string_view fieldName) {
    const Json &value = requireField(request, fieldName);
    if (!value.is_number_integer()) {
        throw std::runtime_error("field is not an unsigned integer: " +
                                 std::string(fieldName));
    }
    if (value.is_number_unsigned()) return value.get<std::uint64_t>();
    const std::int64_t signedValue = value.get<std::int64_t>();
    if (signedValue < 0) {
        throw std::runtime_error("field is not an unsigned integer: " +
                                 std::string(fieldName));
    }
    return static_cast<std::uint64_t>(signedValue);
}

[[nodiscard]] std::int64_t requireSignedIntegerField(
    const Json &request,
    const std::string_view fieldName) {
    const std::uint64_t value = requireUnsignedIntegerField(request, fieldName);
    if (value > static_cast<std::uint64_t>(
                    std::numeric_limits<std::int64_t>::max())) {
        throw std::runtime_error("integer field is too large: " +
                                 std::string(fieldName));
    }
    return static_cast<std::int64_t>(value);
}

struct ParsedTrackingValues {
    aimer::TrackingConfig::Values values;
    std::vector<ProtocolError> errors;
};

[[nodiscard]] ParsedTrackingValues parseTrackingValues(
    const Json &request,
    const aimer::TrackingConfig &config) {
    const Json &parameters = requireField(request, "parameters");
    if (!parameters.is_object()) {
        throw std::runtime_error("field is not an object: parameters");
    }

    ParsedTrackingValues result;
    result.values.reserve(config.definitions().size());
    std::unordered_set<std::string> knownNames;
    knownNames.reserve(config.definitions().size());
    for (const aimer::TrackingParameterDefinition &definition :
         config.definitions()) {
        knownNames.insert(definition.name);
    }

    for (const auto &[name, value] : parameters.items()) {
        if (!knownNames.contains(name)) {
            result.errors.push_back(ProtocolError{
                "unknown_parameter", name, {},
                "unknown tracking parameter: " + name});
        }
        static_cast<void>(value);
    }

    for (const aimer::TrackingParameterDefinition &definition :
         config.definitions()) {
        const auto iterator = parameters.find(definition.name);
        if (iterator == parameters.end()) {
            result.errors.push_back(ProtocolError{
                "missing_parameter", definition.name, {},
                "missing tracking parameter: " + definition.name});
            continue;
        }

        const Json &value = *iterator;
        try {
            switch (definition.type) {
            case aimer::TrackingParameterType::Boolean:
                if (!value.is_boolean()) throw std::runtime_error("boolean");
                result.values.emplace(definition.name, value.get<bool>());
                break;
            case aimer::TrackingParameterType::Integer:
                if (!value.is_number_integer()) {
                    throw std::runtime_error("integer");
                }
                if (value.is_number_unsigned() &&
                    value.get<std::uint64_t>() > static_cast<std::uint64_t>(
                        std::numeric_limits<std::int64_t>::max())) {
                    throw std::runtime_error("integer");
                }
                result.values.emplace(
                    definition.name, value.get<std::int64_t>());
                break;
            case aimer::TrackingParameterType::Float:
                if (!value.is_number_float()) {
                    throw std::runtime_error("float");
                }
                if (!std::isfinite(value.get<double>())) {
                    throw std::runtime_error("finite float");
                }
                result.values.emplace(definition.name, value.get<double>());
                break;
            }
        } catch (const std::exception &) {
            result.errors.push_back(ProtocolError{
                "type_mismatch", definition.name, {},
                "tracking parameter has the wrong JSON type: " +
                    definition.name});
        }
    }
    return result;
}

[[nodiscard]] Json trackingParametersJson(
    const aimer::TrackingConfigSnapshot &snapshot) {
    Json parameters = Json::object();
    for (const auto &[name, value] : snapshot.values()) {
        std::visit(
            [&parameters, &name](const auto &stored) {
                parameters[name] = stored;
            },
            value);
    }
    return parameters;
}

[[nodiscard]] Json lockInfoJson(const TrackingParametersLockInfo &lock) {
    if (!lock.locked) return nullptr;
    return Json{
        {"session_id", lock.sessionId},
        {"owner_pid", lock.ownerPid},
        {"revision", lock.revision},
        {"manifest_sha256", lock.manifestSha256},
        {"profile_sha256", lock.profileSha256},
        {"lease_ms", lock.leaseMs},
        {"remaining_lease_ms", lock.remainingLeaseMs}};
}

[[nodiscard]] Json trackingParametersResponse(
    RuntimeState &state,
    const bool ok,
    const std::string &message,
    aimer::TrackingConfigSnapshotPtr snapshot,
    const std::vector<std::string> &changedParameters,
    const std::set<aimer::TrackingResetScope> &resetScopes,
    const std::vector<ProtocolError> &errors,
    const bool includeParameters,
    const TrackingParametersLockInfo *lockOverride = nullptr) {
    if (!snapshot) snapshot = state.trackingConfig().snapshot();
    const TrackingParametersLockInfo lock =
        lockOverride ? *lockOverride : state.trackingParametersLockInfo();
    Json response = {
        {"ok", ok},
        {"message", message},
        {"revision", snapshot->revision()},
        {"manifest_sha256", snapshot->manifestSha256()},
        {"profile_sha256", snapshot->profileSha256()},
        {"changed_parameters", changedParameters},
        {"reset_scope", Json::array()},
        {"errors", Json::array()},
        {"locked", lock.locked},
        {"lock", lockInfoJson(lock)}};
    for (const aimer::TrackingResetScope scope : resetScopes) {
        response["reset_scope"].push_back(std::string(aimer::toString(scope)));
    }
    for (const ProtocolError &error : errors) {
        response["errors"].push_back({
            {"code", error.code},
            {"parameter", error.parameter},
            {"constraint", error.constraint},
            {"message", error.message}});
    }
    if (includeParameters) response["parameters"] = trackingParametersJson(*snapshot);
    return response;
}

[[nodiscard]] std::vector<ProtocolError> protocolErrorsFromConfig(
    const std::vector<aimer::TrackingConfigError> &errors) {
    std::vector<ProtocolError> result;
    result.reserve(errors.size());
    for (const aimer::TrackingConfigError &error : errors) {
        result.push_back(ProtocolError{
            std::string(aimer::toString(error.code)),
            error.parameter,
            error.constraint,
            error.message});
    }
    return result;
}

void pushBoundedSample(std::deque<double> &samples, const double value) {
    if (!std::isfinite(value)) return;
    samples.push_back(value);
    while (samples.size() > PERFORMANCE_SAMPLE_LIMIT) samples.pop_front();
}

struct Distribution {
    size_t count{0};
    double average{0.0};
    double p01{0.0};
    double p50{0.0};
    double p95{0.0};
    double p99{0.0};
};

[[nodiscard]] double percentileFromSorted(const std::vector<double> &values,
                                          const double percentile) {
    if (values.empty()) return 0.0;
    if (values.size() == 1) return values.front();
    const double rank = (static_cast<double>(values.size()) - 1.0) * percentile;
    const size_t low = static_cast<size_t>(std::floor(rank));
    const size_t high = static_cast<size_t>(std::ceil(rank));
    if (low == high) return values[low];
    const double weight = rank - static_cast<double>(low);
    return values[low] * (1.0 - weight) + values[high] * weight;
}

[[nodiscard]] Distribution summarize(const std::deque<double> &samples) {
    std::vector<double> values;
    values.reserve(samples.size());
    for (const double value : samples) {
        if (std::isfinite(value)) values.push_back(value);
    }
    if (values.empty()) return {};

    Distribution result;
    result.count = values.size();
    result.average = std::accumulate(values.begin(), values.end(), 0.0) /
                     static_cast<double>(values.size());
    std::sort(values.begin(), values.end());
    result.p01 = percentileFromSorted(values, 0.01);
    result.p50 = percentileFromSorted(values, 0.50);
    result.p95 = percentileFromSorted(values, 0.95);
    result.p99 = percentileFromSorted(values, 0.99);
    return result;
}

[[nodiscard]] bool sendAll(const SOCKET socket, const std::string &response) {
    size_t sentTotal = 0;
    while (sentTotal < response.size()) {
        const size_t remaining = response.size() - sentTotal;
        const int chunkSize = static_cast<int>(std::min<size_t>(
            remaining, static_cast<size_t>(std::numeric_limits<int>::max())));
        const int sent = send(socket, response.data() + sentTotal, chunkSize, 0);
        if (sent == SOCKET_ERROR || sent <= 0) return false;
        sentTotal += static_cast<size_t>(sent);
    }
    return true;
}

[[nodiscard]] std::runtime_error winsockFailure(
    const std::string &operation,
    const int errorCode) {
    return std::runtime_error(
        operation + " failed, Winsock error=" + std::to_string(errorCode));
}
} // namespace

RuntimeState::RuntimeState(std::vector<std::string> targets,
                           std::string initialTarget,
                           const float initialGameSensitivity,
                           const float initialTrackingStrength,
                           std::string backend,
                           const int outputIndex,
                           std::string settingsSource,
                           HotkeyBindings initialHotkeys)
    : m_targets(std::move(targets)),
      m_backend(std::move(backend)),
      m_settingsSource(std::move(settingsSource)),
      m_outputIndex(outputIndex),
      m_startTime(std::chrono::steady_clock::now()) {
    if (m_targets.empty()) {
        throw std::invalid_argument("target list cannot be empty");
    }
    if (!setTarget(initialTarget)) {
        throw std::invalid_argument("unknown target: " + initialTarget);
    }
    if (!setGameSensitivity(initialGameSensitivity)) {
        throw std::invalid_argument("invalid game sensitivity");
    }
    if (!setTrackingStrength(initialTrackingStrength)) {
        throw std::invalid_argument("tracking strength must be between 0.50 and 1.50");
    }
    const HotkeyValidationResult validation =
        validateHotkeyBindings(initialHotkeys);
    if (!validation.valid) {
        throw std::invalid_argument("invalid hotkey configuration: " + validation.error);
    }
    m_hotkeyBindings = validation.normalized;
    m_trackingChord = validation.chords[HOTKEY_TRACKING_TRIGGER_INDEX];
    m_keyTrackingQueries = nativeKeyTrackingQueries();
}

RuntimeState::~RuntimeState() {
    std::scoped_lock lock(m_trackingParametersMutex);
    releaseTrackingParametersLockLocked();
}

void RuntimeState::releaseTrackingParametersLockLocked() noexcept {
    if (m_trackingParametersLock.has_value() &&
        m_trackingParametersLock->ownerProcessHandle != 0) {
        CloseHandle(reinterpret_cast<HANDLE>(
            m_trackingParametersLock->ownerProcessHandle));
    }
    m_trackingParametersLock.reset();
}

void RuntimeState::expireTrackingParametersLockLocked(
    const std::chrono::steady_clock::time_point now) noexcept {
    if (!m_trackingParametersLock.has_value()) return;
    const HANDLE ownerProcess = reinterpret_cast<HANDLE>(
        m_trackingParametersLock->ownerProcessHandle);
    const bool ownerExited =
        ownerProcess == nullptr || WaitForSingleObject(ownerProcess, 0) != WAIT_TIMEOUT;
    if (ownerExited || now >= m_trackingParametersLock->expiresAt) {
        releaseTrackingParametersLockLocked();
    }
}

TrackingParametersLockInfo RuntimeState::trackingParametersLockInfoLocked(
    const std::chrono::steady_clock::time_point now) const {
    TrackingParametersLockInfo result;
    if (!m_trackingParametersLock.has_value()) return result;
    const TrackingParametersLockState &lock = *m_trackingParametersLock;
    result.locked = true;
    result.sessionId = lock.sessionId;
    result.ownerPid = lock.ownerPid;
    result.revision = lock.revision;
    result.manifestSha256 = lock.manifestSha256;
    result.profileSha256 = lock.profileSha256;
    result.leaseMs = lock.leaseMs;
    const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
        lock.expiresAt - now);
    result.remainingLeaseMs = std::max<std::int64_t>(1, remaining.count());
    return result;
}

TrackingParametersLockInfo RuntimeState::trackingParametersLockInfo() {
    std::scoped_lock lock(m_trackingParametersMutex);
    expireTrackingParametersLockLocked(std::chrono::steady_clock::now());
    return trackingParametersLockInfoLocked(std::chrono::steady_clock::now());
}

TrackingParametersMutationResult RuntimeState::applyTrackingParameters(
    const aimer::TrackingConfig::Values &values,
    const std::uint64_t baseRevision) {
    TrackingParametersMutationResult result;
    std::scoped_lock lock(m_trackingParametersMutex);
    const auto now = std::chrono::steady_clock::now();
    expireTrackingParametersLockLocked(now);
    result.lock = trackingParametersLockInfoLocked(now);
    if (result.lock.locked) {
        result.rejectedByLock = true;
        result.result.snapshot = m_trackingConfig.snapshot();
        return result;
    }
    result.result = m_trackingConfig.replaceAll(values, baseRevision);
    result.lock = trackingParametersLockInfoLocked(std::chrono::steady_clock::now());
    return result;
}

OutputPermissionSnapshot RuntimeState::outputPermissionSnapshot() const {
    std::scoped_lock lock(m_trackingParametersMutex);
    auto snapshot = m_outputPermission;
    snapshot.phase = m_keyTrackingPhase;
    return snapshot;
}

bool synchronizeTrackingOutputDemand(const OutputPermissionSnapshot &permission,
                                    std::uint64_t &revision,
                                    ContinuousAimController &controller) {
    const bool changed = revision != permission.revision;
    if (changed || !permission.permitsTracking()) controller.cancel();
    revision = permission.revision;
    return changed;
}

void RuntimeState::setInputBackendAvailable(const bool available) {
    std::scoped_lock lock(m_trackingParametersMutex);
    const bool effective = available && !isShutdownRequested();
    if (m_outputPermission.inputBackendAvailable != effective) {
        m_outputPermission.inputBackendAvailable = effective;
        invalidateKeyTrackingLocked();
        ++m_outputPermission.revision;
    }
}

void RuntimeState::setPreviewOutputSafe(const bool safe) {
    setPreviewOutputProtection(safe ? PreviewOutputProtection::Safe : PreviewOutputProtection::Overlap);
}

void RuntimeState::setPreviewOutputProtection(const PreviewOutputProtection protection) {
    std::scoped_lock lock(m_trackingParametersMutex);
    setPreviewOutputProtectionLocked(protection);
}

void RuntimeState::setPreviewOutputProtectionLocked(const PreviewOutputProtection protection) {
    const bool safe = protection == PreviewOutputProtection::Safe;
    if (m_outputPermission.previewProtection != protection) {
        if (!m_outputPermission.previewSafe && safe) requireFreshFrameLocked();
        m_outputPermission.previewProtection = protection;
        m_outputPermission.previewSafe = safe;
        ++m_outputPermission.revision;
    }
}

void RuntimeState::setPreviewOutputGeometry(const PreviewOutputSafety &safety) {
    std::scoped_lock dispatchLock(m_trackingParametersMutex);
    std::scoped_lock stateLock(m_mutex);
    m_previewGeometryKnown = true;
    m_previewWindowRect = safety.windowRect;
    m_previewWindowVisible = safety.visible;
    m_previewWindowDragging = safety.dragging;
    refreshPreviewProtectionLocked();
}

void RuntimeState::refreshPreviewProtectionLocked() {
    if (!m_previewGeometryKnown) return;
    const auto capture = m_captureStatus.desktopCaptureRegion;
    const auto protection = !m_previewWindowVisible ? PreviewOutputProtection::Safe
        : m_previewWindowDragging ? PreviewOutputProtection::Dragging
        : !capture.valid() || !m_previewWindowRect.valid() ? PreviewOutputProtection::CaptureUnknown
        : !Win32PreviewWindow::hasCaptureClearance(m_previewWindowRect, capture)
            ? PreviewOutputProtection::Overlap : PreviewOutputProtection::Safe;
    setPreviewOutputProtectionLocked(protection);
}

void RuntimeState::noteCapturedFrame(const std::uint64_t sequence) {
    std::scoped_lock lock(m_trackingParametersMutex);
    m_latestCaptureSequence = std::max(m_latestCaptureSequence, sequence);
}

void RuntimeState::requireFreshFrameLocked() {
    m_outputPermission.captureSequenceFloor = m_latestCaptureSequence;
    m_outputPermission.frameNotBefore = std::chrono::steady_clock::now();
    ++m_outputPermission.revision;
}

void RuntimeState::invalidateKeyTrackingLocked() {
    m_keyTrackingPhase = KeyTrackingPhase::WaitingRelease;
    m_trackingFocus = {};
    if (m_outputPermission.triggerHeld) {
        m_outputPermission.triggerHeld = false;
        ++m_outputPermission.revision;
    }
}

void RuntimeState::invalidateKeyTracking() {
    std::scoped_lock lock(m_trackingParametersMutex);
    invalidateKeyTrackingLocked();
}

bool RuntimeState::configureKeyTracking(const bool enabled, const std::string &binding,
                                       std::string *error, const HotkeyBindings *bindings,
                                       const std::optional<std::uint64_t> baseRevision) {
    std::scoped_lock dispatchLock(m_trackingParametersMutex);
    std::scoped_lock stateLock(m_mutex);
    if (baseRevision && *baseRevision != m_outputPermission.keyTrackingRevision) {
        if (error) *error = "CONFIG_STATE_MISMATCH";
        return false;
    }
    HotkeyBindings proposed = bindings ? *bindings : m_hotkeyBindings;
    proposed.trackingTrigger = binding;
    const auto validation = validateHotkeyBindings(proposed);
    if (!validation.valid || (enabled && !validation.chords[HOTKEY_TRACKING_TRIGGER_INDEX].enabled())) {
        if (error) *error = validation.valid ? "key tracking requires a trigger" : validation.error;
        return false;
    }
    expireTrackingParametersLockLocked(std::chrono::steady_clock::now());
    if (m_trackingParametersLock || isShutdownRequested()) {
        if (error) *error = "key tracking configuration is protected";
        return false;
    }
    if (m_hotkeyBindings == validation.normalized &&
        m_outputPermission.keyTrackingEnabled == enabled) return true;
    m_hotkeyBindings = validation.normalized;
    m_trackingChord = validation.chords[HOTKEY_TRACKING_TRIGGER_INDEX];
    m_outputPermission.keyTrackingEnabled = enabled;
    ++m_outputPermission.keyTrackingRevision;
    invalidateKeyTrackingLocked();
    ++m_outputPermission.revision;
    m_hotkeyGeneration.fetch_add(1, std::memory_order_release);
    return true;
}

void RuntimeState::setKeyTrackingQueries(KeyTrackingQueries queries) {
    std::scoped_lock lock(m_trackingParametersMutex);
    invalidateKeyTrackingLocked();
    m_keyTrackingQueries = std::move(queries);
}

void RuntimeState::synchronizeKeyTrackingLocked() {
    if (!m_outputPermission.keyTrackingEnabled) return;
    if (!m_trackingChord.enabled() || !m_keyTrackingQueries.keyDown || !m_keyTrackingQueries.focus ||
        !isRawInputMonitorRegistered() || !isTriggerInputMonitorReady() || isPaused() || isShutdownRequested() ||
        isHotkeyRecording() || m_outputPermission.configurationApplying || !m_outputPermission.inputBackendAvailable) {
        invalidateKeyTrackingLocked();
        return;
    }
    CaptureRuntimeStatus capture;
    {
        std::scoped_lock stateLock(m_mutex);
        capture = m_captureStatus;
    }
    const auto focus = m_keyTrackingQueries.focus(capture);
    const KeyTrackingFocus observed = focus.eligible && focus.window && focus.processId
        ? focus : KeyTrackingFocus{};
    if (m_trackingFocusObserved && observed != m_observedTrackingFocus) requireFreshFrameLocked();
    m_observedTrackingFocus = observed;
    m_trackingFocusObserved = true;
    const bool trigger = m_keyTrackingQueries.keyDown(m_trackingChord.triggerVirtualKey);
    const bool newPress = trigger && !m_trackingTriggerDown;
    m_trackingTriggerDown = trigger;
    if (!focus.eligible || !focus.window || !focus.processId ||
        (m_keyTrackingPhase == KeyTrackingPhase::Held && focus != m_trackingFocus)) {
        invalidateKeyTrackingLocked();
        return;
    }
    const bool chordDown = trigger && std::all_of(m_trackingChord.modifiers.begin(),
        m_trackingChord.modifiers.end(), m_keyTrackingQueries.keyDown);
    if (!trigger) {
        if (m_outputPermission.triggerHeld) {
            m_outputPermission.triggerHeld = false;
            ++m_outputPermission.revision;
        }
        m_keyTrackingPhase = KeyTrackingPhase::Released;
        m_trackingFocus = {};
    } else if (m_keyTrackingPhase == KeyTrackingPhase::Held && !chordDown) {
        invalidateKeyTrackingLocked();
    } else if (m_keyTrackingPhase == KeyTrackingPhase::Released && newPress && chordDown) {
        m_keyTrackingPhase = KeyTrackingPhase::Held;
        m_trackingFocus = focus;
        m_outputPermission.triggerHeld = true;
        ++m_outputPermission.revision;
    }
}

void RuntimeState::synchronizeKeyTracking() {
    std::scoped_lock lock(m_trackingParametersMutex);
    synchronizeKeyTrackingLocked();
}

void RuntimeState::onTrackingKeyEvent(const int virtualKey, const bool down) {
    std::scoped_lock lock(m_trackingParametersMutex);
    if (!m_outputPermission.keyTrackingEnabled || !m_trackingChord.enabled()) return;
    const auto modifierMatches = [virtualKey](const int modifier) {
        return virtualKey == modifier ||
            (modifier == VK_CONTROL && (virtualKey == VK_LCONTROL || virtualKey == VK_RCONTROL)) ||
            (modifier == VK_MENU && (virtualKey == VK_LMENU || virtualKey == VK_RMENU)) ||
            (modifier == VK_SHIFT && (virtualKey == VK_LSHIFT || virtualKey == VK_RSHIFT));
    };
    const bool main = virtualKey == m_trackingChord.triggerVirtualKey;
    if (!main && !std::any_of(m_trackingChord.modifiers.begin(), m_trackingChord.modifiers.end(), modifierMatches)) return;
    if (!down) {
        invalidateKeyTrackingLocked();
        if (main) {
            m_trackingTriggerDown = false;
            // Preserve a release shorter than the polling interval; key-down still checks all guards.
            m_keyTrackingPhase = KeyTrackingPhase::Released;
        }
    } else if (main) {
        synchronizeKeyTrackingLocked();
    }
}

KeyTrackingPhase RuntimeState::keyTrackingPhase() const {
    std::scoped_lock lock(m_trackingParametersMutex);
    return m_keyTrackingPhase;
}

bool RuntimeState::setHotkeyRecording(const bool recording) {
    // Recording/action lock precedes dispatch and general-state locks.
    std::scoped_lock actionLock(m_hotkeyActionMutex);
    std::scoped_lock lock(m_trackingParametersMutex);
    if (recording) {
        std::scoped_lock stateLock(m_mutex);
        expireTrackingParametersLockLocked(std::chrono::steady_clock::now());
        if (m_trackingParametersLock || isShutdownRequested()) return false;
    }
    m_hotkeyRecordingDeadline = recording ? std::chrono::steady_clock::now() + std::chrono::seconds(2)
        : std::chrono::steady_clock::time_point{};
    if (m_hotkeyRecording.exchange(recording, std::memory_order_acq_rel) != recording) {
        m_outputPermission.hotkeyRecording = recording;
        invalidateKeyTrackingLocked();
        ++m_outputPermission.revision;
        m_hotkeyGeneration.fetch_add(1, std::memory_order_release);
    }
    return true;
}

void RuntimeState::expireHotkeyRecording(const std::chrono::steady_clock::time_point now) {
    std::scoped_lock actionLock(m_hotkeyActionMutex);
    std::scoped_lock lock(m_trackingParametersMutex);
    if (m_hotkeyRecording.load(std::memory_order_acquire) && now >= m_hotkeyRecordingDeadline) {
        m_hotkeyRecording.store(false, std::memory_order_release);
        m_hotkeyRecordingDeadline = {};
        m_outputPermission.hotkeyRecording = false;
        invalidateKeyTrackingLocked();
        ++m_outputPermission.revision;
        m_hotkeyGeneration.fetch_add(1, std::memory_order_release);
    }
}

bool RuntimeState::setConfigurationApplying(const bool applying) {
    std::scoped_lock actionLock(m_hotkeyActionMutex);
    std::scoped_lock dispatchLock(m_trackingParametersMutex);
    if (applying) {
        std::scoped_lock stateLock(m_mutex);
        expireTrackingParametersLockLocked(std::chrono::steady_clock::now());
        if (m_trackingParametersLock || isShutdownRequested()) return false;
    }
    if (m_outputPermission.configurationApplying != applying) {
        m_outputPermission.configurationApplying = applying;
        invalidateKeyTrackingLocked();
        ++m_outputPermission.revision;
    }
    return true;
}

bool RuntimeState::isHotkeyRecording() const noexcept {
    return m_hotkeyRecording.load(std::memory_order_acquire);
}

bool RuntimeState::performHotkeyAction(const std::function<void()> &action) {
    std::scoped_lock lock(m_hotkeyActionMutex);
    if (isHotkeyRecording() || !action) return false;
    {
        std::scoped_lock dispatchLock(m_trackingParametersMutex);
        if (m_outputPermission.configurationApplying) return false;
    }
    action();
    return true;
}

TrackingDispatchResult RuntimeState::dispatchTrackingMovement(
    const std::uint64_t revision, const std::uint64_t resetToken,
    const std::uint64_t permissionRevision,
    int dx, int dy, const std::function<bool(int, int)> &dispatch,
    const std::uint64_t captureSequence,
    const std::chrono::steady_clock::time_point captureTime) {
    std::scoped_lock lock(m_trackingParametersMutex);
    const auto current = m_trackingConfig.snapshot();
    if (current->revision() != revision) return {TrackingDispatchStatus::StalePlan, "config_revision_changed", {}};
    if (getResetToken() != resetToken) return {TrackingDispatchStatus::StalePlan, "generation_reset", {}};
    if (m_outputPermission.revision != permissionRevision) return {TrackingDispatchStatus::StalePlan, "permission_revision_changed", {}};
    if (isShutdownRequested()) return {TrackingDispatchStatus::Blocked, "shutdown", {}};
    if (isPaused()) return {TrackingDispatchStatus::Blocked, "paused", {}};
    if (!m_outputPermission.inputBackendAvailable) return {TrackingDispatchStatus::Blocked, "input_backend_unavailable", {}};
    if (!m_outputPermission.previewSafe) return {TrackingDispatchStatus::Blocked, "preview_output_unsafe", {}};
    if (isHotkeyRecording()) return {TrackingDispatchStatus::Blocked, "hotkey_recording", {}};
    if (m_outputPermission.configurationApplying) return {TrackingDispatchStatus::Blocked, "configuration_applying", {}};
    if (m_outputPermission.keyTrackingEnabled) {
        const bool wasHeld = m_outputPermission.triggerHeld;
        synchronizeKeyTrackingLocked();
        if (!wasHeld || !m_outputPermission.triggerHeld)
            return {TrackingDispatchStatus::Blocked, "trigger_not_held", {}};
        if (m_outputPermission.revision != permissionRevision)
            return {TrackingDispatchStatus::StalePlan, "permission_revision_changed", {}};
    }
    if (!m_outputPermission.acceptsFrame(captureSequence, captureTime))
        return {TrackingDispatchStatus::Blocked, "waiting_safe_frame", {}};
    if (!dispatch) return {TrackingDispatchStatus::Blocked, "dispatcher_unavailable", {}};
    if (!current->boolean("control.x_enabled")) dx = 0;
    if (!current->boolean("control.y_enabled")) dy = 0;
    if (dx == 0 && dy == 0)
        return {TrackingDispatchStatus::Blocked,
            !current->boolean("control.x_enabled") && !current->boolean("control.y_enabled") ? "axes_disabled" : "zero_movement", {}};
    if (dispatch(dx, dy)) {
        std::scoped_lock stateLock(m_mutex);
        if (m_inputBackend.supported) m_inputBackend.effect = "api_accepted";
        return {TrackingDispatchStatus::Dispatched, {}, {}};
    }
    m_outputPermission.inputBackendAvailable = false;
    invalidateKeyTrackingLocked();
    ++m_outputPermission.revision;
    {
        std::scoped_lock stateLock(m_mutex);
        if (m_inputBackend.supported) {
            m_inputBackend.stage = "unavailable";
            m_inputBackend.effect = "inconclusive";
            m_inputBackend.code = "INPUT_DISPATCH_FAILED";
            m_inputBackend.nativeDomain = aime::runtime::NativeErrorDomain::None;
            m_inputBackend.nativeValue.reset();
            m_inputBackend.event.reset();
            ++m_inputBackend.revision;
        }
    }
    return {TrackingDispatchStatus::DriverRejected, "move_relative_failed", "INPUT_DISPATCH_FAILED"};
}

TrackingParametersMutationResult RuntimeState::resetTrackingParameters(
    const std::uint64_t baseRevision) {
    TrackingParametersMutationResult result;
    std::scoped_lock lock(m_trackingParametersMutex);
    const auto now = std::chrono::steady_clock::now();
    expireTrackingParametersLockLocked(now);
    result.lock = trackingParametersLockInfoLocked(now);
    if (result.lock.locked) {
        result.rejectedByLock = true;
        result.result.snapshot = m_trackingConfig.snapshot();
        return result;
    }
    result.result = m_trackingConfig.resetToDefaults(baseRevision);
    result.lock = trackingParametersLockInfoLocked(std::chrono::steady_clock::now());
    return result;
}

TrackingParametersLockOperationResult RuntimeState::lockTrackingParameters(
    std::string sessionId,
    const std::uint32_t ownerPid,
    const std::int64_t leaseMs) {
    TrackingParametersLockOperationResult result;
    if (sessionId.empty() || sessionId.size() > MAX_TRACKING_LOCK_SESSION_ID_LENGTH) {
        result.errorCode = "invalid_session_id";
        result.error = "session_id must be non-empty and at most 128 bytes";
        result.lock = trackingParametersLockInfo();
        return result;
    }
    if (ownerPid == 0) {
        result.errorCode = "invalid_owner_pid";
        result.error = "owner_pid must be a positive process id";
        result.lock = trackingParametersLockInfo();
        return result;
    }
    if (leaseMs < MIN_TRACKING_LOCK_LEASE_MS ||
        leaseMs > MAX_TRACKING_LOCK_LEASE_MS) {
        result.errorCode = "invalid_lease";
        result.error = "lease_ms must be between 100 and 60000";
        result.lock = trackingParametersLockInfo();
        return result;
    }

    const HANDLE ownerProcess = OpenProcess(SYNCHRONIZE, FALSE, ownerPid);
    if (ownerProcess == nullptr) {
        result.errorCode = "owner_process_unavailable";
        result.error = "owner_pid is not an accessible running process";
        result.lock = trackingParametersLockInfo();
        return result;
    }
    if (WaitForSingleObject(ownerProcess, 0) != WAIT_TIMEOUT) {
        CloseHandle(ownerProcess);
        result.errorCode = "owner_process_exited";
        result.error = "owner_pid has already exited";
        result.lock = trackingParametersLockInfo();
        return result;
    }

    std::scoped_lock lock(m_trackingParametersMutex);
    const auto now = std::chrono::steady_clock::now();
    expireTrackingParametersLockLocked(now);
    {
        std::scoped_lock stateLock(m_mutex);
        if (m_outputPermission.configurationApplying || m_outputPermission.hotkeyRecording ||
            (m_inputBackend.operation && (m_inputBackend.operation->state == "pending" ||
             m_inputBackend.operation->state == "running" || m_inputBackend.operation->state == "cancelling"))) {
            CloseHandle(ownerProcess);
            result.errorCode = "configuration_busy";
            result.error = "output conditions are being configured";
            result.lock = trackingParametersLockInfoLocked(now);
            return result;
        }
    }
    if (m_trackingParametersLock.has_value()) {
        CloseHandle(ownerProcess);
        result.errorCode = "already_locked";
        result.error = "tracking parameters are already locked";
        result.lock = trackingParametersLockInfoLocked(now);
        return result;
    }

    const aimer::TrackingConfigSnapshotPtr snapshot = m_trackingConfig.snapshot();
    TrackingParametersLockState newLock;
    newLock.sessionId = std::move(sessionId);
    newLock.ownerPid = ownerPid;
    newLock.revision = snapshot->revision();
    newLock.manifestSha256 = snapshot->manifestSha256();
    newLock.profileSha256 = snapshot->profileSha256();
    newLock.leaseMs = leaseMs;
    newLock.expiresAt = now + std::chrono::milliseconds(leaseMs);
    newLock.ownerProcessHandle = reinterpret_cast<std::uintptr_t>(ownerProcess);
    m_trackingParametersLock.emplace(std::move(newLock));
    if (WaitForSingleObject(ownerProcess, 0) != WAIT_TIMEOUT) {
        releaseTrackingParametersLockLocked();
        result.errorCode = "owner_process_exited";
        result.error = "owner_pid exited while acquiring the lock";
        return result;
    }
    result.ok = true;
    result.lock = trackingParametersLockInfoLocked(std::chrono::steady_clock::now());
    return result;
}

TrackingParametersLockOperationResult RuntimeState::heartbeatTrackingParametersLock(
    const std::string &sessionId) {
    TrackingParametersLockOperationResult result;
    std::scoped_lock lock(m_trackingParametersMutex);
    const auto now = std::chrono::steady_clock::now();
    expireTrackingParametersLockLocked(now);
    if (!m_trackingParametersLock.has_value()) {
        result.errorCode = "lock_not_held";
        result.error = "tracking parameter lock is not held";
        return result;
    }
    if (m_trackingParametersLock->sessionId != sessionId) {
        result.errorCode = "lock_session_mismatch";
        result.error = "session_id does not own the tracking parameter lock";
        result.lock = trackingParametersLockInfoLocked(now);
        return result;
    }
    m_trackingParametersLock->expiresAt =
        now + std::chrono::milliseconds(m_trackingParametersLock->leaseMs);
    result.ok = true;
    result.lock = trackingParametersLockInfoLocked(now);
    return result;
}

TrackingParametersLockOperationResult RuntimeState::unlockTrackingParameters(
    const std::string &sessionId) {
    TrackingParametersLockOperationResult result;
    std::scoped_lock lock(m_trackingParametersMutex);
    const auto now = std::chrono::steady_clock::now();
    expireTrackingParametersLockLocked(now);
    if (!m_trackingParametersLock.has_value()) {
        result.errorCode = "lock_not_held";
        result.error = "tracking parameter lock is not held";
        return result;
    }
    if (m_trackingParametersLock->sessionId != sessionId) {
        result.errorCode = "lock_session_mismatch";
        result.error = "session_id does not own the tracking parameter lock";
        result.lock = trackingParametersLockInfoLocked(now);
        return result;
    }
    releaseTrackingParametersLockLocked();
    result.ok = true;
    return result;
}

void RuntimeState::expireTrackingParametersLock() noexcept {
    std::scoped_lock lock(m_trackingParametersMutex);
    expireTrackingParametersLockLocked(std::chrono::steady_clock::now());
}

bool RuntimeState::setTarget(const std::string &target, bool *changed) {
    std::scoped_lock lock(m_trackingParametersMutex);
    if (changed) *changed = false;
    for (size_t index = 0; index < m_targets.size(); ++index) {
        if (m_targets[index] == target) {
            const int previous = m_targetIndex.load(std::memory_order_acquire);
            m_targetIndex.store(static_cast<int>(index), std::memory_order_release);
            if (previous != static_cast<int>(index)) {
                if (changed) *changed = true;
                m_resetToken.fetch_add(1, std::memory_order_release);
            }
            return true;
        }
    }
    return false;
}

std::string RuntimeState::getTarget() const {
    const int index = std::clamp(m_targetIndex.load(std::memory_order_acquire), 0, static_cast<int>(m_targets.size()) - 1);
    return m_targets[static_cast<size_t>(index)];
}

const std::vector<std::string> &RuntimeState::getTargets() const {
    return m_targets;
}

float RuntimeState::getGameSensitivity() const {
    return m_gameSensitivity.load(std::memory_order_relaxed);
}

bool RuntimeState::setGameSensitivity(const float value) {
    if (!std::isfinite(value) || value <= 0.0f) return false;
    m_gameSensitivity.store(value, std::memory_order_relaxed);
    return true;
}

float RuntimeState::getTrackingStrength() const {
    return m_trackingStrength.load(std::memory_order_relaxed);
}

bool RuntimeState::setTrackingStrength(const float value) {
    if (!std::isfinite(value) || value < 0.5f || value > 1.5f) return false;
    m_trackingStrength.store(value, std::memory_order_relaxed);
    return true;
}

bool RuntimeState::setPaused(const bool value) {
    std::scoped_lock lock(m_trackingParametersMutex);
    const bool previous = m_paused.exchange(value, std::memory_order_acq_rel);
    if (previous != value) {
        invalidateKeyTrackingLocked();
        m_resetToken.fetch_add(1, std::memory_order_release);
    }
    return previous != value;
}

bool RuntimeState::isPaused() const {
    return m_paused.load(std::memory_order_acquire);
}

bool RuntimeState::setHotkeyBinding(const HotkeyAction action,
                                    const std::string &binding,
                                    std::string *error) {
    std::scoped_lock dispatchLock(m_trackingParametersMutex);
    std::scoped_lock lock(m_mutex);
    HotkeyBindings proposed = m_hotkeyBindings;
    switch (action) {
    case HotkeyAction::Pause:
        proposed.pause = binding;
        break;
    case HotkeyAction::Resume:
        proposed.resume = binding;
        break;
    case HotkeyAction::SelectCtHead:
        proposed.ctHead = binding;
        break;
    case HotkeyAction::SelectTHead:
        proposed.tHead = binding;
        break;
    case HotkeyAction::ToggleHeadBodyAdaptive:
        proposed.headBodyAdaptive = binding;
        break;
    case HotkeyAction::ToggleKeyTracking:
        proposed.keyTrackingToggle = binding;
        break;
    }

    const HotkeyValidationResult validation = validateHotkeyBindings(proposed);
    if (!validation.valid) {
        if (error) *error = validation.error;
        return false;
    }
    if (validation.normalized == m_hotkeyBindings) {
        return true;
    }
    m_hotkeyBindings = validation.normalized;
    m_hotkeyGeneration.fetch_add(1, std::memory_order_release);
    ++m_outputPermission.keyTrackingRevision;
    return true;
}

HotkeyBindings RuntimeState::getHotkeyBindings() const {
    std::scoped_lock lock(m_mutex);
    return m_hotkeyBindings;
}

bool RuntimeState::toggleHeadBodyAdaptive(bool *enabledAfter) {
    const auto snapshot = m_trackingConfig.snapshot();
    auto values = snapshot->values();
    auto &enabled = std::get<bool>(values.at("selection.body_first_head_fallback_enabled"));
    enabled = !enabled;
    const auto mutation = applyTrackingParameters(values, snapshot->revision());
    const bool applied = !mutation.rejectedByLock && mutation.result.ok();
    if (applied && enabledAfter) *enabledAfter = enabled;
    return applied;
}

bool RuntimeState::toggleKeyTracking(std::string *error, bool *enabledAfter) {
    std::scoped_lock dispatchLock(m_trackingParametersMutex);
    std::scoped_lock stateLock(m_mutex);
    expireTrackingParametersLockLocked(std::chrono::steady_clock::now());
    if (m_trackingParametersLock || isShutdownRequested() || isHotkeyRecording() ||
        m_outputPermission.configurationApplying) {
        if (error) *error = "CONFIG_APPLY_REJECTED";
        return false;
    }
    if (!m_outputPermission.keyTrackingEnabled && !m_trackingChord.enabled()) {
        if (error) *error = "HOTKEY_TRIGGER_REQUIRED";
        return false;
    }
    m_outputPermission.keyTrackingEnabled = !m_outputPermission.keyTrackingEnabled;
    ++m_outputPermission.keyTrackingRevision;
    invalidateKeyTrackingLocked();
    ++m_outputPermission.revision;
    if (enabledAfter) *enabledAfter = m_outputPermission.keyTrackingEnabled;
    return true;
}

void RuntimeState::bindHotkeyVoice(HotkeyVoice &voice) {
    std::scoped_lock lock(m_mutex);
    m_hotkeyVoice = &voice;
}

bool RuntimeState::configureHotkeyVoice(const bool enabled, std::string *error) {
    std::scoped_lock actionLock(m_hotkeyActionMutex);
    std::scoped_lock dispatchLock(m_trackingParametersMutex);
    HotkeyVoice *voice = nullptr;
    {
        std::scoped_lock stateLock(m_mutex);
        expireTrackingParametersLockLocked(std::chrono::steady_clock::now());
        if (m_trackingParametersLock || isShutdownRequested() || !m_hotkeyVoice) {
            if (error) *error = "hotkey voice configuration is protected or unsupported";
            return false;
        }
        voice = m_hotkeyVoice;
    }
    voice->setEnabled(enabled);
    return true;
}

HotkeyVoiceStatus RuntimeState::hotkeyVoiceStatus() const {
    HotkeyVoice *voice = nullptr;
    {
        std::scoped_lock lock(m_mutex);
        voice = m_hotkeyVoice;
    }
    return voice ? voice->snapshot() : HotkeyVoiceStatus{};
}

void RuntimeState::announceHotkeyAction(const std::wstring_view phrase) {
    HotkeyVoice *voice = nullptr;
    {
        std::scoped_lock lock(m_mutex);
        voice = m_hotkeyVoice;
    }
    if (voice) (void)voice->submit(phrase,
        m_hotkeyVoiceActionSequence.fetch_add(1, std::memory_order_relaxed) + 1,
        std::chrono::steady_clock::now());
}

std::uint64_t RuntimeState::getHotkeyGeneration() const {
    return m_hotkeyGeneration.load(std::memory_order_acquire);
}

void RuntimeState::requestShutdown() {
    std::scoped_lock lock(m_trackingParametersMutex);
    if (isShutdownRequested()) return;
    m_shutdownRequested.store(true, std::memory_order_release);
    invalidateKeyTrackingLocked();
    m_outputPermission.inputBackendAvailable = false;
    ++m_outputPermission.revision;
    std::scoped_lock stateLock(m_mutex);
    if (m_inputBackend.operation &&
        (m_inputBackend.operation->state == "pending" || m_inputBackend.operation->state == "running"
            || m_inputBackend.operation->state == "cancelling")) {
        m_inputBackend.operation->state = "cancelled";
        m_inputBackend.stage = "unavailable";
        ++m_inputBackend.revision;
    }
}

bool RuntimeState::isShutdownRequested() const {
    return m_shutdownRequested.load(std::memory_order_acquire);
}

void RuntimeState::setDriver(std::string driverName) {
    std::scoped_lock lock(m_mutex);
    m_driver = std::move(driverName);
}

std::string RuntimeState::getDriver() const {
    std::scoped_lock lock(m_mutex);
    return m_driver;
}

InputBackendSnapshot RuntimeState::inputBackendSnapshot() const {
    std::scoped_lock lock(m_mutex);
    return m_inputBackend;
}

void RuntimeState::initializeInputBackendState(const MouseInitializationResult &result,
    std::string driver, std::optional<aime::runtime::ErrorEvent> event) {
    std::scoped_lock dispatchLock(m_trackingParametersMutex);
    std::scoped_lock stateLock(m_mutex);
    m_inputBackend.supported = true;
    m_inputBackend.requested = result.backend;
    m_inputBackend.active = result.ok ? result.backend : aime::runtime::InputBackend::None;
    m_inputBackend.stage = result.ok ? "ready" : "unavailable";
    m_inputBackend.effect = "unverified";
    m_inputBackend.code = result.code;
    m_inputBackend.nativeDomain = result.native_domain;
    m_inputBackend.nativeValue = result.native_value;
    m_inputBackend.event = std::move(event);
    ++m_inputBackend.revision;
    m_driver = std::move(driver);
    m_outputPermission.inputBackendAvailable = result.ok && !isShutdownRequested();
    invalidateKeyTrackingLocked();
    ++m_outputPermission.revision;
}

std::string RuntimeState::queueInputBackendOperation(InputBackendOperation operation) {
    using aime::runtime::InputBackend;
    if (!aime::runtime::errorIdentifier(operation.id) ||
        !aime::runtime::errorIdentifier(operation.requestId, true) ||
        (operation.backend != InputBackend::Logitech && operation.backend != InputBackend::Windows))
        return "INPUT_OPERATION_INVALID";
    if (!operation.verification && operation.backend == InputBackend::Windows && !operation.confirmed)
        return "INPUT_CONFIRMATION_REQUIRED";
    std::scoped_lock dispatchLock(m_trackingParametersMutex);
    std::scoped_lock stateLock(m_mutex);
    if (!m_inputBackend.supported) return "INPUT_BACKEND_UNSUPPORTED";
    if (isShutdownRequested()) return "INPUT_SHUTDOWN";
    if (m_inputBackend.operation && m_inputBackend.operation->id == operation.id) {
        const auto &current = *m_inputBackend.operation;
        return current.backend == operation.backend && current.baseRevision == operation.baseRevision &&
            current.confirmed == operation.confirmed && current.verification == operation.verification &&
            current.diagnosticWindow == operation.diagnosticWindow && current.processId == operation.processId
            ? "" : "INPUT_OPERATION_CONFLICT";
    }
    if (m_inputBackend.operation &&
        (m_inputBackend.operation->state == "pending" || m_inputBackend.operation->state == "running"
            || m_inputBackend.operation->state == "cancelling"))
        return "INPUT_OPERATION_BUSY";
    if (operation.baseRevision != m_inputBackend.revision) return "INPUT_REVISION_STALE";
    expireTrackingParametersLockLocked(std::chrono::steady_clock::now());
    if (m_trackingParametersLock) return "INPUT_BENCHMARK_LOCKED";
    if (operation.verification) {
        if (!isPaused() || isHotkeyRecording() || m_outputPermission.configurationApplying || m_inputBackend.stage != "ready" ||
            !m_outputPermission.inputBackendAvailable || operation.backend != m_inputBackend.active ||
            !operation.diagnosticWindow || !operation.processId) return "INPUT_VERIFICATION_REJECTED";
        operation.trackingRevision = m_trackingConfig.snapshot()->revision();
    }
    operation.state = "pending";
    m_inputBackend.operation = std::move(operation);
    m_inputBackend.requested = m_inputBackend.operation->backend;
    m_inputBackend.stage = m_inputBackend.operation->verification ? "verifying" : "switching";
    m_inputBackend.effect = "unverified";
    m_inputBackend.event.reset();
    m_inputBackend.code.clear();
    m_inputBackend.nativeDomain = aime::runtime::NativeErrorDomain::None;
    m_inputBackend.nativeValue.reset();
    ++m_inputBackend.revision;
    m_outputPermission.inputBackendAvailable = false;
    m_outputPermission.triggerHeld = false;
    invalidateKeyTrackingLocked();
    if (!m_paused.exchange(true, std::memory_order_acq_rel))
        m_resetToken.fetch_add(1, std::memory_order_release);
    ++m_outputPermission.revision;
    return {};
}

std::optional<InputBackendOperation> RuntimeState::takeInputBackendOperation() {
    std::scoped_lock lock(m_mutex);
    if (isShutdownRequested() || !m_inputBackend.operation || m_inputBackend.operation->state != "pending")
        return std::nullopt;
    m_inputBackend.operation->state = "running";
    return m_inputBackend.operation;
}

bool RuntimeState::completeInputBackendOperation(const std::string &id,
    const MouseInitializationResult &result, std::string driver,
    std::optional<aime::runtime::ErrorEvent> event, std::string effect) {
    std::scoped_lock dispatchLock(m_trackingParametersMutex);
    std::scoped_lock stateLock(m_mutex);
    if (isShutdownRequested() || !m_inputBackend.operation ||
        m_inputBackend.operation->id != id ||
        (m_inputBackend.operation->state != "running" && m_inputBackend.operation->state != "cancelling") ||
        m_inputBackend.operation->backend != result.backend) return false;
    const bool verification = m_inputBackend.operation->verification;
    if (verification && effect != "desktop_observed" && effect != "not_observed" && effect != "inconclusive") return false;
    m_inputBackend.operation->state = m_inputBackend.operation->state == "cancelling" ? "cancelled" :
        (result.ok && (!verification || effect == "desktop_observed") ? "succeeded" : "failed");
    if (!verification) m_inputBackend.active = result.ok ? result.backend : aime::runtime::InputBackend::None;
    m_inputBackend.stage = result.ok ? "ready" : "unavailable";
    m_inputBackend.effect = verification ? std::move(effect) : "unverified";
    m_inputBackend.code = result.code;
    m_inputBackend.nativeDomain = result.native_domain;
    m_inputBackend.nativeValue = result.native_value;
    m_inputBackend.event = std::move(event);
    ++m_inputBackend.revision;
    m_driver = std::move(driver);
    m_outputPermission.inputBackendAvailable = result.ok;
    m_outputPermission.triggerHeld = false;
    invalidateKeyTrackingLocked();
    ++m_outputPermission.revision;
    return true;
}

bool RuntimeState::cancelInputVerification(const std::string &id) {
    std::scoped_lock dispatchLock(m_trackingParametersMutex);
    std::scoped_lock stateLock(m_mutex);
    if (!m_inputBackend.operation || !m_inputBackend.operation->verification || m_inputBackend.operation->id != id)
        return false;
    if (m_inputBackend.operation->state == "pending") {
        m_inputBackend.operation->state = "cancelled";
        m_inputBackend.stage = "ready";
        m_inputBackend.effect = "inconclusive";
        m_outputPermission.inputBackendAvailable = !isShutdownRequested();
        ++m_outputPermission.revision;
        ++m_inputBackend.revision;
    } else if (m_inputBackend.operation->state == "running") {
        m_inputBackend.operation->state = "cancelling";
    }
    return true;
}

TrackingDispatchResult RuntimeState::dispatchInputVerification(const std::string &id,
    const std::function<bool()> &safe, const std::function<bool()> &dispatch) {
    std::scoped_lock dispatchLock(m_trackingParametersMutex);
    {
        std::scoped_lock stateLock(m_mutex);
        if (!m_inputBackend.operation || !m_inputBackend.operation->verification ||
            m_inputBackend.operation->id != id || m_inputBackend.operation->state != "running" ||
            isShutdownRequested() || !isPaused() || isHotkeyRecording() || m_outputPermission.configurationApplying)
        return {TrackingDispatchStatus::Blocked, "verification_cancelled", {}};
        expireTrackingParametersLockLocked(std::chrono::steady_clock::now());
        if (m_trackingParametersLock || m_trackingConfig.snapshot()->revision() != m_inputBackend.operation->trackingRevision)
            return {TrackingDispatchStatus::Blocked, "verification_configuration_changed", {}};
    }
    if (!safe || !safe() || !dispatch) return {TrackingDispatchStatus::Blocked, "verification_unsafe", {}};
    if (dispatch()) return {TrackingDispatchStatus::Dispatched, {}, {}};
    return {TrackingDispatchStatus::DriverRejected, "move_relative_failed", "INPUT_DISPATCH_FAILED"};
}

void RuntimeState::updateFps(const double fps1s, const double fps5s) {
    m_fps1s.store(fps1s, std::memory_order_relaxed);
    m_fps5s.store(fps5s, std::memory_order_relaxed);
}

double RuntimeState::getFps1s() const {
    return m_fps1s.load(std::memory_order_relaxed);
}

double RuntimeState::getFps5s() const {
    return m_fps5s.load(std::memory_order_relaxed);
}

long long RuntimeState::getUptimeSeconds() const {
    const auto elapsed = std::chrono::steady_clock::now() - m_startTime;
    return std::chrono::duration_cast<std::chrono::seconds>(elapsed).count();
}

void RuntimeState::setLastError(std::string error) {
    std::scoped_lock lock(m_mutex);
    if (m_runtimeFailure) return;
    m_lastError = std::move(error);
}

void RuntimeState::clearLastError() {
    std::scoped_lock lock(m_mutex);
    if (m_runtimeFailure) return;
    m_lastError.clear();
}

std::string RuntimeState::getLastError() const {
    std::scoped_lock lock(m_mutex);
    return m_lastError;
}

void RuntimeState::bindRuntimeLog(aime::runtime::RuntimeLog &log) {
    std::scoped_lock lock(m_mutex);
    m_runtimeLog = &log;
}

void RuntimeState::reportRuntimeFailure(aime::runtime::ErrorEvent event) {
    static std::atomic<std::uint64_t> nextEvent{0};
    if (event.event_id.empty()) event.event_id = "runtime-failure-" + std::to_string(++nextEvent);
    aime::runtime::validateErrorEvent(event);
    aime::runtime::RuntimeLog *log = nullptr;
    bool first = false;
    {
        std::scoped_lock dispatchLock(m_trackingParametersMutex);
        std::scoped_lock stateLock(m_mutex);
        if (!m_runtimeFailure) {
            first = true; m_runtimeFailure = event; m_lastError = event.code;
        } else event.parent_event_id = m_runtimeFailure->event_id;
        m_outputPermission.inputBackendAvailable = false;
        invalidateKeyTrackingLocked();
        ++m_outputPermission.revision;
        log = m_runtimeLog;
    }
    requestShutdown();
    if (log) (void)log->writeEvent(event);
    if (first) {
        std::scoped_lock lock(m_mutex);
        m_runtimeFailure = std::move(event);
    }
}

std::optional<aime::runtime::ErrorEvent> RuntimeState::runtimeFailure() const {
    std::scoped_lock lock(m_mutex);
    return m_runtimeFailure;
}

void RuntimeState::reportInputFailure(aime::runtime::ErrorEvent event) {
    static std::atomic<std::uint64_t> nextEvent{0};
    if (event.event_id.empty()) event.event_id = "input-failure-" + std::to_string(++nextEvent);
    aime::runtime::RuntimeLog *log = nullptr;
    {
        std::scoped_lock lock(m_mutex);
        event.backend = m_inputBackend.active;
        m_inputBackend.event = event;
        log = m_runtimeLog;
        if (!m_runtimeFailure) m_lastError = event.code;
    }
    const auto sourceId = event.event_id;
    if (log) (void)log->writeEvent(event);
    {
        std::scoped_lock lock(m_mutex);
        if (m_inputBackend.event && m_inputBackend.event->event_id == sourceId) m_inputBackend.event = std::move(event);
    }
}

void RuntimeState::reportMonitorFailure(std::optional<std::uint32_t> native) {
    static std::atomic<std::uint64_t> sequence{0};
    aime::runtime::ErrorEvent event;
    event.event_id = "trigger-monitor-" + std::to_string(++sequence);
    event.module = aime::runtime::ErrorModule::Hotkey;
    event.stage = aime::runtime::ErrorStage::Monitor;
    event.code = "INPUT_TRIGGER_MONITOR_UNAVAILABLE";
    event.state = aime::runtime::ErrorState::Unavailable;
    if (native) { event.native_domain = aime::runtime::NativeErrorDomain::Win32; event.native_value = *native; }
    aime::runtime::RuntimeLog *log = nullptr;
    {
        std::scoped_lock lock(m_mutex);
        log = m_runtimeLog;
    }
    setTriggerInputMonitorStatus(false, event.code);
    if (log) (void)log->writeEvent(event);
    {
        std::scoped_lock lock(m_mutex);
        m_monitorFailure = std::move(event);
    }
}

std::optional<aime::runtime::ErrorEvent> RuntimeState::monitorFailure() const {
    std::scoped_lock lock(m_mutex);
    return m_monitorFailure;
}

void RuntimeState::setCaptureFps(const double fps) {
    m_captureFps.store(fps, std::memory_order_relaxed);
}

double RuntimeState::getCaptureFps() const {
    return m_captureFps.load(std::memory_order_relaxed);
}

void RuntimeState::setInferFps(const double fps) {
    m_inferFps.store(fps, std::memory_order_relaxed);
}

double RuntimeState::getInferFps() const {
    return m_inferFps.load(std::memory_order_relaxed);
}

void RuntimeState::setControlHz(const double hz) {
    m_controlHz.store(hz, std::memory_order_relaxed);
}

double RuntimeState::getControlHz() const {
    return m_controlHz.load(std::memory_order_relaxed);
}

DebugPreviewSettings RuntimeState::getDebugPreviewSettings() const noexcept {
    DebugPreviewSettings settings;
    settings.enabled = m_previewEnabled.load(std::memory_order_acquire);
    settings.showDetections = m_previewShowDetections.load(std::memory_order_relaxed);
    settings.showActiveTrack = m_previewShowActiveTrack.load(std::memory_order_relaxed);
    settings.showRawAimVector = m_previewShowRawAimVector.load(std::memory_order_relaxed);
    settings.showEstimatedAimVector =
        m_previewShowEstimatedAimVector.load(std::memory_order_relaxed);
    settings.showPredictedAimVector =
        m_previewShowPredictedAimVector.load(std::memory_order_relaxed);
    settings.showAcquisitionRange =
        m_previewShowAcquisitionRange.load(std::memory_order_relaxed);
    settings.showPerformance = m_previewShowPerformance.load(std::memory_order_relaxed);
    settings.showBenchmarkTimestamp =
        m_previewShowBenchmarkTimestamp.load(std::memory_order_relaxed);
    return settings;
}

void RuntimeState::setPreviewEnabled(const bool enabled) {
    const bool wasEnabled = m_previewEnabled.exchange(enabled, std::memory_order_acq_rel);
    if (enabled) {
        if (!wasEnabled) {
            setPreviewLifecycleState(DebugPreviewLifecycleState::Opening);
        }
        return;
    }
    m_previewFps.store(0.0, std::memory_order_relaxed);
    setPreviewLifecycleState(DebugPreviewLifecycleState::Disabled);
}

void RuntimeState::setPreviewLifecycleState(
    const DebugPreviewLifecycleState state, std::string error) {
    if (state != DebugPreviewLifecycleState::Disabled &&
        state != DebugPreviewLifecycleState::Error &&
        !m_previewEnabled.load(std::memory_order_acquire)) {
        return;
    }
    std::scoped_lock lock(m_mutex);
    m_previewLifecycleState = state;
    if (state == DebugPreviewLifecycleState::Error) {
        m_previewError = error.empty() ? "unknown preview error" : std::move(error);
    } else {
        m_previewError.clear();
    }
}

void RuntimeState::setPreviewFailure(std::string error) {
    m_previewEnabled.store(false, std::memory_order_release);
    m_previewFps.store(0.0, std::memory_order_relaxed);
    setPreviewLifecycleState(DebugPreviewLifecycleState::Error, std::move(error));
}

DebugPreviewRuntimeStatus RuntimeState::getPreviewRuntimeStatus() const {
    std::scoped_lock lock(m_mutex);
    return {m_previewLifecycleState, m_previewError};
}

void RuntimeState::setPreviewOption(
    bool DebugPreviewSettings::*option, const bool enabled) noexcept {
    if (option == &DebugPreviewSettings::showDetections) {
        m_previewShowDetections.store(enabled, std::memory_order_relaxed);
    } else if (option == &DebugPreviewSettings::showActiveTrack) {
        m_previewShowActiveTrack.store(enabled, std::memory_order_relaxed);
    } else if (option == &DebugPreviewSettings::showRawAimVector) {
        m_previewShowRawAimVector.store(enabled, std::memory_order_relaxed);
    } else if (option == &DebugPreviewSettings::showEstimatedAimVector) {
        m_previewShowEstimatedAimVector.store(enabled, std::memory_order_relaxed);
    } else if (option == &DebugPreviewSettings::showPredictedAimVector) {
        m_previewShowPredictedAimVector.store(enabled, std::memory_order_relaxed);
    } else if (option == &DebugPreviewSettings::showAcquisitionRange) {
        m_previewShowAcquisitionRange.store(enabled, std::memory_order_relaxed);
    } else if (option == &DebugPreviewSettings::showPerformance) {
        m_previewShowPerformance.store(enabled, std::memory_order_relaxed);
    } else if (option == &DebugPreviewSettings::showBenchmarkTimestamp) {
        m_previewShowBenchmarkTimestamp.store(enabled, std::memory_order_relaxed);
    }
}

void RuntimeState::setPreviewCounters(const std::uint64_t publishCount,
                                      const std::uint64_t overwriteCount,
                                      const std::uint64_t cloneCount) noexcept {
    m_previewPublishCount.store(publishCount, std::memory_order_relaxed);
    m_previewOverwriteCount.store(overwriteCount, std::memory_order_relaxed);
    m_previewCloneCount.store(cloneCount, std::memory_order_relaxed);
}

void RuntimeState::setPreviewFps(const double fps) noexcept {
    m_previewFps.store(std::isfinite(fps) && fps >= 0.0 ? fps : 0.0,
                       std::memory_order_relaxed);
}

std::uint64_t RuntimeState::getPreviewPublishCount() const noexcept {
    return m_previewPublishCount.load(std::memory_order_relaxed);
}

std::uint64_t RuntimeState::getPreviewOverwriteCount() const noexcept {
    return m_previewOverwriteCount.load(std::memory_order_relaxed);
}

std::uint64_t RuntimeState::getPreviewCloneCount() const noexcept {
    return m_previewCloneCount.load(std::memory_order_relaxed);
}

double RuntimeState::getPreviewFps() const noexcept {
    return m_previewFps.load(std::memory_order_relaxed);
}

void RuntimeState::setCapturePipelineCounters(
    const std::uint64_t publishedFrames,
    const std::uint64_t mailboxOverwrites,
    const std::uint64_t dxgiAccumulatedDrops,
    const std::uint64_t dxgiTimestampErrors) {
    m_capturePublishedCount.store(publishedFrames, std::memory_order_relaxed);
    m_mailboxOverwriteCount.store(mailboxOverwrites, std::memory_order_relaxed);
    m_dxgiAccumulatedDropCount.store(dxgiAccumulatedDrops, std::memory_order_relaxed);
    m_dxgiTimestampErrorCount.store(dxgiTimestampErrors, std::memory_order_relaxed);
}

std::uint64_t RuntimeState::getCapturePublishedCount() const {
    return m_capturePublishedCount.load(std::memory_order_relaxed);
}

std::uint64_t RuntimeState::getMailboxOverwriteCount() const {
    return m_mailboxOverwriteCount.load(std::memory_order_relaxed);
}

std::uint64_t RuntimeState::getDxgiAccumulatedDropCount() const {
    return m_dxgiAccumulatedDropCount.load(std::memory_order_relaxed);
}

std::uint64_t RuntimeState::getDxgiTimestampErrorCount() const {
    return m_dxgiTimestampErrorCount.load(std::memory_order_relaxed);
}

void RuntimeState::setLockState(const LockState lockState,
                                const int missedFrames) {
    m_lockStateValue.store(static_cast<int>(lockState), std::memory_order_relaxed);
    m_missedFrames.store(missedFrames, std::memory_order_relaxed);
}

LockState RuntimeState::getLockState() const {
    return static_cast<LockState>(m_lockStateValue.load(std::memory_order_relaxed));
}

int RuntimeState::getMissedFrames() const {
    return m_missedFrames.load(std::memory_order_relaxed);
}

void RuntimeState::setTrackStatus(const int trackId, const int candidateCount) {
    m_trackId.store(trackId, std::memory_order_relaxed);
    m_candidateCount.store(candidateCount, std::memory_order_relaxed);
}

int RuntimeState::getTrackId() const {
    return m_trackId.load(std::memory_order_relaxed);
}

int RuntimeState::getCandidateCount() const {
    return m_candidateCount.load(std::memory_order_relaxed);
}

void RuntimeState::setCrowdMode(const bool crowdMode) {
    m_crowdMode.store(crowdMode, std::memory_order_relaxed);
}

bool RuntimeState::isCrowdMode() const {
    return m_crowdMode.load(std::memory_order_relaxed);
}

void RuntimeState::setTrackSwitchCount(const uint64_t count) {
    m_trackSwitchCount.store(count, std::memory_order_relaxed);
}

uint64_t RuntimeState::getTrackSwitchCount() const {
    return m_trackSwitchCount.load(std::memory_order_relaxed);
}

void RuntimeState::setAimAnchorStatus(
    const uint64_t revision,
    const uint64_t regionSwitchCount) {
    m_aimAnchorRevision.store(revision, std::memory_order_relaxed);
    m_aimRegionSwitchCount.store(regionSwitchCount, std::memory_order_relaxed);
    std::scoped_lock lock(m_aimRegionStatusMutex);
    m_aimRegionStatus.aimAnchorRevision = revision;
    m_aimRegionStatus.aimRegionSwitchCount = regionSwitchCount;
}

uint64_t RuntimeState::getAimAnchorRevision() const {
    return m_aimAnchorRevision.load(std::memory_order_relaxed);
}

uint64_t RuntimeState::getAimRegionSwitchCount() const {
    return m_aimRegionSwitchCount.load(std::memory_order_relaxed);
}

void RuntimeState::setAimRegionStatus(AimRegionRuntimeStatus status) {
    m_aimAnchorRevision.store(
        status.aimAnchorRevision, std::memory_order_relaxed);
    m_aimRegionSwitchCount.store(
        status.aimRegionSwitchCount, std::memory_order_relaxed);
    std::scoped_lock lock(m_aimRegionStatusMutex);
    m_aimRegionStatus = std::move(status);
}

AimRegionRuntimeStatus RuntimeState::getAimRegionStatus() const {
    std::scoped_lock lock(m_aimRegionStatusMutex);
    return m_aimRegionStatus;
}

void RuntimeState::setCaptureStatus(CaptureRuntimeStatus status) {
    std::scoped_lock dispatchLock(m_trackingParametersMutex);
    std::scoped_lock lock(m_mutex);
    const auto &previous = m_captureStatus;
    if (previous.configValid != status.configValid || previous.outputMatch != status.outputMatch ||
        previous.requestedMode != status.requestedMode ||
        previous.windowFound != status.windowFound ||
        previous.effectiveMode != status.effectiveMode || previous.windowHandle != status.windowHandle ||
        previous.windowPid != status.windowPid ||
        previous.outputDesktopRegion.left != status.outputDesktopRegion.left ||
        previous.outputDesktopRegion.top != status.outputDesktopRegion.top ||
        previous.outputDesktopRegion.width != status.outputDesktopRegion.width ||
        previous.outputDesktopRegion.height != status.outputDesktopRegion.height ||
        previous.desktopCaptureRegion.left != status.desktopCaptureRegion.left ||
        previous.desktopCaptureRegion.top != status.desktopCaptureRegion.top ||
        previous.desktopCaptureRegion.width != status.desktopCaptureRegion.width ||
        previous.desktopCaptureRegion.height != status.desktopCaptureRegion.height) {
        invalidateKeyTrackingLocked();
        requireFreshFrameLocked();
    }
    m_captureStatus = std::move(status);
    refreshPreviewProtectionLocked();
}

CaptureRuntimeStatus RuntimeState::getCaptureStatus() const {
    std::scoped_lock lock(m_mutex);
    return m_captureStatus;
}

std::string RuntimeState::getCaptureMode() const {
    return getCaptureStatus().effectiveMode;
}

int RuntimeState::getCaptureLeft() const {
    return getCaptureStatus().captureLeft;
}

int RuntimeState::getCaptureTop() const {
    return getCaptureStatus().captureTop;
}

int RuntimeState::getCaptureWidth() const {
    return getCaptureStatus().captureWidth;
}

int RuntimeState::getCaptureHeight() const {
    return getCaptureStatus().captureHeight;
}

int RuntimeState::getCaptureCropWidth() const {
    return getCaptureStatus().cropWidth;
}

int RuntimeState::getCaptureCropHeight() const {
    return getCaptureStatus().cropHeight;
}

DesktopRect RuntimeState::getDesktopCaptureRegion() const {
    return getCaptureStatus().desktopCaptureRegion;
}

void RuntimeState::updateBenchmarkTelemetry(const double targetErrorPx,
                                            const double targetAgeMs,
                                            const double mouseSpeed,
                                            const double mouseAccel,
                                            const bool hasTarget,
                                            const bool nearTarget,
                                            const bool signFlip,
                                            const bool overshoot,
                                            const AssistState assistState,
                                            const double targetSpeedPxS,
                                            const double predictionLeadMs,
                                            const bool staleDrop,
                                            const bool unstableSuppressed,
                                            const bool assistSuppressed) {
    m_targetErrorPx.store(targetErrorPx, std::memory_order_relaxed);
    m_targetAgeMs.store(targetAgeMs, std::memory_order_relaxed);
    m_mouseSpeed.store(mouseSpeed, std::memory_order_relaxed);
    m_mouseAccel.store(mouseAccel, std::memory_order_relaxed);
    m_assistStateValue.store(static_cast<int>(assistState), std::memory_order_relaxed);
    m_targetSpeedPxS.store(targetSpeedPxS, std::memory_order_relaxed);
    m_predictionLeadMs.store(predictionLeadMs, std::memory_order_relaxed);
    m_telemetrySamples.fetch_add(1, std::memory_order_relaxed);
    if (hasTarget) {
        m_lockedSamples.fetch_add(1, std::memory_order_relaxed);
    }
    if (nearTarget) {
        m_nearTargetSamples.fetch_add(1, std::memory_order_relaxed);
        m_nearTargetJitterSumSq.fetch_add(
            targetErrorPx * targetErrorPx, std::memory_order_relaxed);
    }
    if (signFlip) {
        m_signFlipCount.fetch_add(1, std::memory_order_relaxed);
    }
    if (overshoot) {
        m_overshootCount.fetch_add(1, std::memory_order_relaxed);
    }
    if (staleDrop) {
        m_staleDropCount.fetch_add(1, std::memory_order_relaxed);
    }
    if (unstableSuppressed) {
        m_unstableSuppressedCount.fetch_add(1, std::memory_order_relaxed);
    }
    if (assistSuppressed) {
        m_assistSuppressedCount.fetch_add(1, std::memory_order_relaxed);
    }
}

void RuntimeState::recordInferenceDuration(const double inferTotalMs) {
    std::scoped_lock lock(m_mutex);
    pushBoundedSample(m_inferTotalMsSamples, inferTotalMs);
}

void RuntimeState::updatePerformanceTelemetry(const double inferFpsSample,
                                              const double captureMs,
                                              const double preprocessMs,
                                              const double ortRunMs,
                                              const double postprocessMs,
                                              const double h2dMs,
                                              const double cudaComputeMs,
                                              const double d2hMs,
                                              const double trackMs,
                                              const double detectLoopMs,
                                              const double frameToPublishMs,
                                              const double inferPipelineMs,
                                              const bool ioBindingEnabled,
                                              const bool cudaGraphEnabled,
                                              std::string cudaGraphFallbackReason,
                                              std::string requestedGpuMode,
                                              std::string activeGpuMode,
                                              const bool gpuModeSelfTestPassed,
                                              std::string gpuModeFallbackReason) {
    std::scoped_lock lock(m_mutex);
    pushBoundedSample(m_inferFpsSamples, inferFpsSample);
    pushBoundedSample(m_captureMsSamples, captureMs);
    pushBoundedSample(m_preprocessMsSamples, preprocessMs);
    pushBoundedSample(m_ortRunMsSamples, ortRunMs);
    pushBoundedSample(m_postprocessMsSamples, postprocessMs);
    pushBoundedSample(m_h2dMsSamples, h2dMs);
    pushBoundedSample(m_cudaComputeMsSamples, cudaComputeMs);
    pushBoundedSample(m_d2hMsSamples, d2hMs);
    pushBoundedSample(m_trackMsSamples, trackMs);
    pushBoundedSample(m_detectLoopMsSamples, detectLoopMs);
    pushBoundedSample(m_frameToPublishMsSamples, frameToPublishMs);
    pushBoundedSample(m_inferPipelineMsSamples, inferPipelineMs);
    m_ioBindingEnabled = ioBindingEnabled;
    m_cudaGraphEnabled = cudaGraphEnabled;
    m_cudaGraphFallbackReason = std::move(cudaGraphFallbackReason);
    m_requestedGpuMode = std::move(requestedGpuMode);
    m_activeGpuMode = std::move(activeGpuMode);
    m_gpuModeSelfTestPassed = gpuModeSelfTestPassed;
    m_gpuModeFallbackReason = std::move(gpuModeFallbackReason);
}

RuntimePerformanceSummary RuntimeState::getPerformanceSummary() const {
    std::deque<double> inferFps;
    std::deque<double> captureMs;
    std::deque<double> preprocessMs;
    std::deque<double> ortRunMs;
    std::deque<double> postprocessMs;
    std::deque<double> h2dMs;
    std::deque<double> cudaComputeMs;
    std::deque<double> d2hMs;
    std::deque<double> inferTotalMs;
    std::deque<double> trackMs;
    std::deque<double> detectLoopMs;
    std::deque<double> frameToPublishMs;
    std::deque<double> inferPipelineMs;
    bool ioBindingEnabled = false;
    bool cudaGraphEnabled = false;
    std::string cudaGraphFallbackReason;
    std::string requestedGpuMode;
    std::string activeGpuMode;
    bool gpuModeSelfTestPassed = true;
    std::string gpuModeFallbackReason;
    {
        std::scoped_lock lock(m_mutex);
        inferFps = m_inferFpsSamples;
        captureMs = m_captureMsSamples;
        preprocessMs = m_preprocessMsSamples;
        ortRunMs = m_ortRunMsSamples;
        postprocessMs = m_postprocessMsSamples;
        h2dMs = m_h2dMsSamples;
        cudaComputeMs = m_cudaComputeMsSamples;
        d2hMs = m_d2hMsSamples;
        inferTotalMs = m_inferTotalMsSamples;
        trackMs = m_trackMsSamples;
        detectLoopMs = m_detectLoopMsSamples;
        frameToPublishMs = m_frameToPublishMsSamples;
        inferPipelineMs = m_inferPipelineMsSamples;
        ioBindingEnabled = m_ioBindingEnabled;
        cudaGraphEnabled = m_cudaGraphEnabled;
        cudaGraphFallbackReason = m_cudaGraphFallbackReason;
        requestedGpuMode = m_requestedGpuMode;
        activeGpuMode = m_activeGpuMode;
        gpuModeSelfTestPassed = m_gpuModeSelfTestPassed;
        gpuModeFallbackReason = m_gpuModeFallbackReason;
    }

    const Distribution infer = summarize(inferFps);
    const Distribution capture = summarize(captureMs);
    const Distribution preprocess = summarize(preprocessMs);
    const Distribution ort = summarize(ortRunMs);
    const Distribution postprocess = summarize(postprocessMs);
    const Distribution h2d = summarize(h2dMs);
    const Distribution cudaCompute = summarize(cudaComputeMs);
    const Distribution d2h = summarize(d2hMs);
    const Distribution inferTotal = summarize(inferTotalMs);
    const Distribution track = summarize(trackMs);
    const Distribution detectLoop = summarize(detectLoopMs);
    const Distribution frameToPublish = summarize(frameToPublishMs);
    const Distribution inferPipeline = summarize(inferPipelineMs);

    RuntimePerformanceSummary summary;
    summary.inferFpsP1 = infer.p01;
    summary.inferFpsP50 = infer.p50;
    summary.inferFpsP95 = infer.p95;
    summary.inferCapacityFps = inferTotal.average > 0.0
                                   ? 1000.0 / inferTotal.average
                                   : 0.0;
    summary.inferTotalSampleCount = static_cast<std::uint64_t>(inferTotal.count);
    summary.pipelineSampleCount = static_cast<std::uint64_t>(inferPipeline.count);
    summary.performanceSampleLimit = PERFORMANCE_SAMPLE_LIMIT;
    summary.inferTotalMsAvg = inferTotal.average;
    summary.inferTotalMsP50 = inferTotal.p50;
    summary.inferTotalMsP95 = inferTotal.p95;
    summary.inferTotalMsP99 = inferTotal.p99;
    summary.captureMsAvg = capture.average;
    summary.captureMsP95 = capture.p95;
    summary.captureMsP99 = capture.p99;
    summary.preprocessMsAvg = preprocess.average;
    summary.preprocessMsP95 = preprocess.p95;
    summary.preprocessMsP99 = preprocess.p99;
    summary.ortRunMsAvg = ort.average;
    summary.ortRunMsP95 = ort.p95;
    summary.ortRunMsP99 = ort.p99;
    summary.postprocessMsAvg = postprocess.average;
    summary.postprocessMsP95 = postprocess.p95;
    summary.postprocessMsP99 = postprocess.p99;
    summary.h2dMsAvg = h2d.average;
    summary.h2dMsP95 = h2d.p95;
    summary.h2dMsP99 = h2d.p99;
    summary.cudaComputeMsAvg = cudaCompute.average;
    summary.cudaComputeMsP95 = cudaCompute.p95;
    summary.cudaComputeMsP99 = cudaCompute.p99;
    summary.d2hMsAvg = d2h.average;
    summary.d2hMsP95 = d2h.p95;
    summary.d2hMsP99 = d2h.p99;
    summary.trackMsAvg = track.average;
    summary.trackMsP95 = track.p95;
    summary.trackMsP99 = track.p99;
    summary.detectLoopMsAvg = detectLoop.average;
    summary.detectLoopMsP95 = detectLoop.p95;
    summary.detectLoopMsP99 = detectLoop.p99;
    summary.frameToPublishMsAvg = frameToPublish.average;
    summary.frameToPublishMsP95 = frameToPublish.p95;
    summary.frameToPublishMsP99 = frameToPublish.p99;
    summary.inferPipelineMsAvg = inferPipeline.average;
    summary.inferPipelineMsP95 = inferPipeline.p95;
    summary.inferPipelineMsP99 = inferPipeline.p99;
    summary.ioBindingEnabled = ioBindingEnabled;
    summary.cudaGraphEnabled = cudaGraphEnabled;
    summary.cudaGraphFallbackReason = std::move(cudaGraphFallbackReason);
    summary.requestedGpuMode = std::move(requestedGpuMode);
    summary.activeGpuMode = std::move(activeGpuMode);
    summary.gpuModeSelfTestPassed = gpuModeSelfTestPassed;
    summary.gpuModeFallbackReason = std::move(gpuModeFallbackReason);
    return summary;
}

double RuntimeState::getTargetErrorPx() const {
    return m_targetErrorPx.load(std::memory_order_relaxed);
}

double RuntimeState::getTargetAgeMs() const {
    return m_targetAgeMs.load(std::memory_order_relaxed);
}

double RuntimeState::getMouseSpeed() const {
    return m_mouseSpeed.load(std::memory_order_relaxed);
}

double RuntimeState::getMouseAccel() const {
    return m_mouseAccel.load(std::memory_order_relaxed);
}

AssistState RuntimeState::getAssistState() const {
    return static_cast<AssistState>(m_assistStateValue.load(std::memory_order_relaxed));
}

double RuntimeState::getTargetSpeedPxS() const {
    return m_targetSpeedPxS.load(std::memory_order_relaxed);
}

double RuntimeState::getPredictionLeadMs() const {
    return m_predictionLeadMs.load(std::memory_order_relaxed);
}

uint64_t RuntimeState::getStaleDropCount() const {
    return m_staleDropCount.load(std::memory_order_relaxed);
}

uint64_t RuntimeState::getUnstableSuppressedCount() const {
    return m_unstableSuppressedCount.load(std::memory_order_relaxed);
}

uint64_t RuntimeState::getAssistSuppressedCount() const {
    return m_assistSuppressedCount.load(std::memory_order_relaxed);
}

double RuntimeState::getNearTargetJitterRmsPx() const {
    const uint64_t samples = m_nearTargetSamples.load(std::memory_order_relaxed);
    if (samples == 0) return 0.0;
    return std::sqrt(m_nearTargetJitterSumSq.load(std::memory_order_relaxed) / static_cast<double>(samples));
}

uint64_t RuntimeState::getTelemetrySamples() const {
    return m_telemetrySamples.load(std::memory_order_relaxed);
}

uint64_t RuntimeState::getLockedSamples() const {
    return m_lockedSamples.load(std::memory_order_relaxed);
}

uint64_t RuntimeState::getNearTargetSamples() const {
    return m_nearTargetSamples.load(std::memory_order_relaxed);
}

uint64_t RuntimeState::getSignFlipCount() const {
    return m_signFlipCount.load(std::memory_order_relaxed);
}

uint64_t RuntimeState::getOvershootCount() const {
    return m_overshootCount.load(std::memory_order_relaxed);
}

TrackingTraceSessionInfo RuntimeState::startTrackingTraceSession() {
    std::scoped_lock lock(m_trackingTraceMutex, m_rawInputTraceMutex);
    m_trackingTrace.clear();
    m_acquisitionTrace.clear();
    m_rawInputTrace.clear();
    ++m_trackingTraceSessionId;
    m_trackingTraceNextRecordId = 1;
    m_trackingTraceSessionDroppedCount = 0;
    m_acquisitionTraceNextRecordId = 1;
    m_acquisitionTraceSessionDroppedCount = 0;
    m_rawInputTraceSessionId = m_trackingTraceSessionId;
    m_rawInputTraceNextRecordId = 1;
    m_rawInputTraceSessionDroppedCount = 0;
    m_rawInputTraceRecording = true;
    m_trackingTraceDroppedCount.store(0, std::memory_order_relaxed);
    m_acquisitionTraceDroppedCount.store(0, std::memory_order_relaxed);
    m_rawInputTraceDroppedCount.store(0, std::memory_order_relaxed);
    m_trackingTraceSessionState = TrackingTraceSessionState::Recording;
    return {m_trackingTraceSessionId, 0, 0, true, true};
}

TrackingTraceSessionInfo RuntimeState::stopTrackingTraceSession(
    const std::chrono::milliseconds timeout) {
    {
        std::scoped_lock rawInputLock(m_rawInputTraceMutex);
        m_rawInputTraceRecording = false;
    }
    std::unique_lock lock(m_trackingTraceMutex);
    if (m_trackingTraceSessionState == TrackingTraceSessionState::Stopped) {
        return {
            m_trackingTraceSessionId,
            m_trackingTraceSessionDroppedCount,
            m_trackingTrace.size(),
            false,
            true
        };
    }

    m_trackingTraceSessionState = TrackingTraceSessionState::StopRequested;
    const bool flushed = m_trackingTraceCondition.wait_for(
        lock, timeout, [this] {
            return m_trackingTraceSessionState ==
                   TrackingTraceSessionState::Stopped;
        });
    if (!flushed) {
        m_trackingTraceSessionState = TrackingTraceSessionState::Stopped;
    }
    return {
        m_trackingTraceSessionId,
        m_trackingTraceSessionDroppedCount,
        m_trackingTrace.size(),
        false,
        flushed
    };
}

void RuntimeState::completeTrackingTraceStop() {
    std::scoped_lock lock(m_trackingTraceMutex);
    if (m_trackingTraceSessionState ==
        TrackingTraceSessionState::StopRequested) {
        m_trackingTraceSessionState = TrackingTraceSessionState::Stopped;
        m_trackingTraceCondition.notify_all();
    }
}

bool RuntimeState::isTrackingTraceRecording() const {
    std::scoped_lock lock(m_trackingTraceMutex);
    return m_trackingTraceSessionState ==
           TrackingTraceSessionState::Recording;
}

bool RuntimeState::isTrackingTraceStopRequested() const {
    std::scoped_lock lock(m_trackingTraceMutex);
    return m_trackingTraceSessionState ==
           TrackingTraceSessionState::StopRequested;
}

uint64_t RuntimeState::getTrackingTraceSessionId() const {
    std::scoped_lock lock(m_trackingTraceMutex);
    return m_trackingTraceSessionId;
}

TrackingTraceSessionInfo RuntimeState::getTrackingTraceSessionInfo() const {
    std::scoped_lock lock(m_trackingTraceMutex);
    return {
        m_trackingTraceSessionId,
        m_trackingTraceSessionDroppedCount,
        m_trackingTrace.size(),
        m_trackingTraceSessionState == TrackingTraceSessionState::Recording,
        m_trackingTraceSessionState != TrackingTraceSessionState::StopRequested
    };
}

bool RuntimeState::pushTrackingTrace(TrackingTraceRecord record) {
    std::scoped_lock lock(m_trackingTraceMutex);
    if (m_trackingTraceSessionState ==
        TrackingTraceSessionState::Stopped) {
        return false;
    }
    record.sessionId = m_trackingTraceSessionId;
    record.recordId = m_trackingTraceNextRecordId++;
    if (m_trackingTrace.size() >= TRACKING_TRACE_LIMIT) {
        m_trackingTrace.pop_front();
        ++m_trackingTraceSessionDroppedCount;
        m_trackingTraceDroppedCount.store(
            m_trackingTraceSessionDroppedCount,
            std::memory_order_relaxed);
    }
    m_trackingTrace.push_back(std::move(record));
    return true;
}

TrackingTraceDrainResult RuntimeState::drainTrackingTrace(
    const size_t maxRecords) {
    TrackingTraceDrainResult result;
    std::scoped_lock lock(m_trackingTraceMutex);
    const size_t count = std::min(maxRecords, m_trackingTrace.size());
    result.records.reserve(count);
    for (size_t index = 0; index < count; ++index) {
        result.records.push_back(std::move(m_trackingTrace.front()));
        m_trackingTrace.pop_front();
    }
    result.session = {
        m_trackingTraceSessionId,
        m_trackingTraceSessionDroppedCount,
        m_trackingTrace.size(),
        m_trackingTraceSessionState ==
            TrackingTraceSessionState::Recording,
        m_trackingTraceSessionState !=
            TrackingTraceSessionState::StopRequested
    };
    return result;
}

uint64_t RuntimeState::getTrackingTraceDroppedCount() const {
    return m_trackingTraceDroppedCount.load(std::memory_order_relaxed);
}

bool RuntimeState::pushAcquisitionTrace(AcquisitionTraceRecord record) {
    std::scoped_lock lock(m_trackingTraceMutex);
    if (m_trackingTraceSessionState ==
        TrackingTraceSessionState::Stopped) {
        return false;
    }
    record.sessionId = m_trackingTraceSessionId;
    record.recordId = m_acquisitionTraceNextRecordId++;
    if (m_acquisitionTrace.size() >= ACQUISITION_TRACE_LIMIT) {
        m_acquisitionTrace.pop_front();
        ++m_acquisitionTraceSessionDroppedCount;
        m_acquisitionTraceDroppedCount.store(
            m_acquisitionTraceSessionDroppedCount,
            std::memory_order_relaxed);
    }
    m_acquisitionTrace.push_back(std::move(record));
    return true;
}

AcquisitionTraceDrainResult RuntimeState::drainAcquisitionTrace(
    const size_t maxRecords) {
    AcquisitionTraceDrainResult result;
    std::scoped_lock lock(m_trackingTraceMutex);
    const size_t count = std::min(maxRecords, m_acquisitionTrace.size());
    result.records.reserve(count);
    for (size_t index = 0; index < count; ++index) {
        result.records.push_back(std::move(m_acquisitionTrace.front()));
        m_acquisitionTrace.pop_front();
    }
    result.session = {
        m_trackingTraceSessionId,
        m_acquisitionTraceSessionDroppedCount,
        m_acquisitionTrace.size(),
        m_trackingTraceSessionState ==
            TrackingTraceSessionState::Recording,
        m_trackingTraceSessionState !=
            TrackingTraceSessionState::StopRequested
    };
    return result;
}

uint64_t RuntimeState::getAcquisitionTraceDroppedCount() const {
    return m_acquisitionTraceDroppedCount.load(std::memory_order_relaxed);
}

bool RuntimeState::pushRawInputTrace(RawInputTraceRecord record) {
    m_rawInputActivityRevision.fetch_add(1, std::memory_order_release);
    std::scoped_lock lock(m_rawInputTraceMutex);
    if (!m_rawInputTraceRecording) return false;
    record.sessionId = m_rawInputTraceSessionId;
    record.recordId = m_rawInputTraceNextRecordId++;
    if (m_rawInputTrace.size() >= RAW_INPUT_TRACE_LIMIT) {
        m_rawInputTrace.pop_front();
        ++m_rawInputTraceSessionDroppedCount;
        m_rawInputTraceDroppedCount.store(
            m_rawInputTraceSessionDroppedCount,
            std::memory_order_relaxed);
    }
    m_rawInputTrace.push_back(std::move(record));
    return true;
}

RawInputTraceDrainResult RuntimeState::drainRawInputTrace(
    const size_t maxRecords) {
    RawInputTraceDrainResult result;
    std::scoped_lock lock(m_rawInputTraceMutex);
    const size_t count = std::min(maxRecords, m_rawInputTrace.size());
    result.records.reserve(count);
    for (size_t index = 0; index < count; ++index) {
        result.records.push_back(std::move(m_rawInputTrace.front()));
        m_rawInputTrace.pop_front();
    }
    result.session = {
        m_rawInputTraceSessionId,
        m_rawInputTraceSessionDroppedCount,
        m_rawInputTrace.size(),
        m_rawInputTraceRecording,
        true
    };
    return result;
}

uint64_t RuntimeState::getRawInputTraceDroppedCount() const {
    return m_rawInputTraceDroppedCount.load(std::memory_order_relaxed);
}

void RuntimeState::setRawInputMonitorStatus(
    const bool registered, std::string error) {
    std::scoped_lock dispatchLock(m_trackingParametersMutex);
    if (!registered || registered != m_rawInputMonitorRegistered.load(std::memory_order_acquire))
        invalidateKeyTrackingLocked();
    m_rawInputMonitorRegistered.store(registered, std::memory_order_release);
    if (!registered) m_triggerInputMonitorReady.store(false, std::memory_order_release);
    std::scoped_lock lock(m_mutex);
    m_rawInputMonitorError = std::move(error);
}

bool RuntimeState::isRawInputMonitorRegistered() const {
    return m_rawInputMonitorRegistered.load(std::memory_order_acquire);
}

std::string RuntimeState::getRawInputMonitorError() const {
    std::scoped_lock lock(m_mutex);
    return m_rawInputMonitorError;
}

void RuntimeState::setTriggerInputMonitorStatus(const bool ready, std::string error) {
    std::scoped_lock dispatchLock(m_trackingParametersMutex);
    if (!ready || ready != m_triggerInputMonitorReady.load(std::memory_order_acquire))
        invalidateKeyTrackingLocked();
    m_triggerInputMonitorReady.store(ready, std::memory_order_release);
    std::scoped_lock stateLock(m_mutex);
    m_triggerInputMonitorError = std::move(error);
    if (ready) m_monitorFailure.reset();
}

bool RuntimeState::isTriggerInputMonitorReady() const noexcept {
    return m_triggerInputMonitorReady.load(std::memory_order_acquire);
}

std::string RuntimeState::getTriggerInputMonitorError() const {
    std::scoped_lock lock(m_mutex);
    return m_triggerInputMonitorError;
}

std::uint64_t RuntimeState::getRawInputActivityRevision() const noexcept {
    return m_rawInputActivityRevision.load(std::memory_order_acquire);
}

const std::string &RuntimeState::getBackend() const {
    return m_backend;
}

int RuntimeState::getOutputIndex() const {
    return m_outputIndex;
}

std::string RuntimeState::getSettingsSource() const {
    std::scoped_lock lock(m_mutex);
    return m_settingsSource;
}

uint64_t RuntimeState::getResetToken() const {
    return m_resetToken.load(std::memory_order_acquire);
}

const aimer::TrackingConfig &RuntimeState::trackingConfig() const noexcept {
    return m_trackingConfig;
}

ControlServer::ControlServer(RuntimeState &runtimeState,
                             Detector &detector,
                             aime::runtime::CoreInstance &instance,
                             std::string modelRuntimeFields, aime::runtime::RuntimeLog *log)
    : ControlServer(runtimeState, detector, 0, std::move(modelRuntimeFields), &instance, log) {
    if (!runtimeState.isPaused()) throw std::runtime_error("CORE_STARTUP_NOT_PAUSED");
}

ControlServer::ControlServer(RuntimeState &runtimeState,
                             Detector &detector,
                             const unsigned short port,
                             std::string modelRuntimeFields,
                             aime::runtime::CoreInstance *instance, aime::runtime::RuntimeLog *log)
    : m_runtimeState(runtimeState),
      m_detector(detector),
      m_port(port), m_modelRuntimeFields(modelRuntimeFields.empty()
          ? aimer::model_contract::runtimeStatusJsonFields() : std::move(modelRuntimeFields)), m_instance(instance), m_log(log) {
}

ControlServer::~ControlServer() {
    stop();
}

void ControlServer::start() {
    std::scoped_lock lock(m_lifecycleMutex);
    if (m_running.load(std::memory_order_acquire)) return;
    if (m_thread.joinable()) m_thread.join();

    m_expectedStop.store(false, std::memory_order_release);
    try {
        bindSocketOrThrow();
        m_running.store(true, std::memory_order_release);
        m_thread = std::thread(&ControlServer::run, this);
    } catch (...) {
        m_running.store(false, std::memory_order_release);
        m_boundPort.store(0, std::memory_order_release);
        const uintptr_t listenSocket = m_listenSocket.exchange(
            INVALID_SOCKET_VALUE, std::memory_order_acq_rel);
        if (listenSocket != INVALID_SOCKET_VALUE) {
            closesocket(static_cast<SOCKET>(listenSocket));
        }
        if (m_wsaReady) {
            WSACleanup();
            m_wsaReady = false;
        }
        throw;
    }
}

void ControlServer::stop() {
    std::scoped_lock lock(m_lifecycleMutex);
    m_expectedStop.store(true, std::memory_order_release);
    m_running.store(false, std::memory_order_release);
    m_boundPort.store(0, std::memory_order_release);

    const uintptr_t listenSocket = m_listenSocket.exchange(
        INVALID_SOCKET_VALUE, std::memory_order_acq_rel);
    if (listenSocket != INVALID_SOCKET_VALUE) {
        closesocket(static_cast<SOCKET>(listenSocket));
    }

    if (m_thread.joinable() && m_thread.get_id() != std::this_thread::get_id()) {
        m_thread.join();
    }
    if (m_wsaReady) {
        WSACleanup();
        m_wsaReady = false;
    }
}

unsigned short ControlServer::boundPort() const noexcept {
    return m_boundPort.load(std::memory_order_acquire);
}

void ControlServer::bindSocketOrThrow() {
    if (m_port == 47639) throw std::runtime_error("CORE_CONTROL_LEGACY_PORT");
    WSADATA wsaData{};
    const int startupResult = WSAStartup(MAKEWORD(2, 2), &wsaData);
    if (startupResult != 0) {
        throw winsockFailure("WSAStartup", startupResult);
    }
    m_wsaReady = true;

    for (int attempt = 0; attempt < 8; ++attempt) {
        const SOCKET listenSocket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listenSocket == INVALID_SOCKET) {
            throw winsockFailure("control socket creation", WSAGetLastError());
        }
        const auto closeOnFailure = [&] { closesocket(listenSocket); };
        sockaddr_in address = {};
        address.sin_family = AF_INET;
        address.sin_port = htons(m_port);
        if (inet_pton(AF_INET, "127.0.0.1", &address.sin_addr) != 1) {
            const int errorCode = WSAGetLastError();
            closeOnFailure();
            throw winsockFailure("control address parsing", errorCode);
        }
        constexpr BOOL optValue = TRUE;
        if (setsockopt(listenSocket, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                       reinterpret_cast<const char *>(&optValue), sizeof(optValue)) == SOCKET_ERROR) {
            const int errorCode = WSAGetLastError();
            closeOnFailure();
            throw winsockFailure("SO_EXCLUSIVEADDRUSE", errorCode);
        }
        if (bind(listenSocket, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) == SOCKET_ERROR) {
            const int errorCode = WSAGetLastError();
            closeOnFailure();
            throw winsockFailure("control socket bind", errorCode);
        }
        int addressSize = sizeof(address);
        if (getsockname(listenSocket, reinterpret_cast<sockaddr *>(&address), &addressSize) == SOCKET_ERROR) {
            const int errorCode = WSAGetLastError();
            closeOnFailure();
            throw winsockFailure("control socket bound address", errorCode);
        }
        const auto actualPort = ntohs(address.sin_port);
        if (!actualPort || actualPort == 47639) {
            closeOnFailure();
            continue;
        }
        if (listen(listenSocket, SOMAXCONN) == SOCKET_ERROR) {
            const int errorCode = WSAGetLastError();
            closeOnFailure();
            throw winsockFailure("control socket listen", errorCode);
        }
        m_listenSocket.store(static_cast<uintptr_t>(listenSocket), std::memory_order_release);
        m_boundPort.store(actualPort, std::memory_order_release);
        return;
    }
    throw std::runtime_error("CORE_CONTROL_PORT_ALLOCATION");
}

std::string ControlServer::buildStatusResponse(const bool ok, const std::string &message) const {
    const RuntimePerformanceSummary perf = m_runtimeState.getPerformanceSummary();
    const Detector::PerformanceMetrics detectorPerf =
        m_detector.getPerformanceMetrics();
    const HotkeyBindings hotkeys = m_runtimeState.getHotkeyBindings();
    const DebugPreviewSettings preview = m_runtimeState.getDebugPreviewSettings();
    const DebugPreviewRuntimeStatus previewStatus =
        m_runtimeState.getPreviewRuntimeStatus();
    const CaptureRuntimeStatus capture = m_runtimeState.getCaptureStatus();
    const AimRegionRuntimeStatus aimRegion =
        m_runtimeState.getAimRegionStatus();
    const auto logHealth = m_log ? m_log->health() : aime::runtime::LogHealth{};
    const auto outputPermission = m_runtimeState.outputPermissionSnapshot();
    const auto voice = m_runtimeState.hotkeyVoiceStatus();
    const auto fatal = m_runtimeState.runtimeFailure();
    const auto monitorFailure = m_runtimeState.monitorFailure();
    std::ostringstream oss;
    oss.setf(std::ios::fixed);
    oss.precision(3);
    oss << "{"
        << "\"ok\":" << (ok ? "true" : "false")
        << ",\"message\":\"" << escapeJson(message) << "\""
        << ",\"running\":" << (m_running.load(std::memory_order_acquire) && !m_runtimeState.isShutdownRequested() ? "true" : "false")
        << ",\"paused\":" << (m_runtimeState.isPaused() ? "true" : "false")
        << ",\"input_backend\":" << inputBackendJson(m_runtimeState.inputBackendSnapshot()).dump()
        << ",\"runtime_failure_event\":" << (fatal ? aime::runtime::serializeErrorEvent(*fatal) : "null")
        << ",\"output_permission_revision\":" << outputPermission.revision
        << ",\"output_permission\":{\"backend_available\":" << (outputPermission.inputBackendAvailable ? "true" : "false")
        << ",\"phase\":\"" << (outputPermission.phase == KeyTrackingPhase::Held ? "held"
            : outputPermission.phase == KeyTrackingPhase::Released ? "released" : "waiting_release") << "\""
        << ",\"preview_safe\":" << (outputPermission.previewSafe ? "true" : "false")
        << ",\"capture_sequence_floor\":" << outputPermission.captureSequenceFloor
        << ",\"frame_not_before_ms\":" << std::chrono::duration<double, std::milli>(outputPermission.frameNotBefore.time_since_epoch()).count()
        << ",\"preview_protection\":\"" << (outputPermission.previewProtection == PreviewOutputProtection::Dragging ? "dragging"
            : outputPermission.previewProtection == PreviewOutputProtection::Overlap ? "overlap"
            : outputPermission.previewProtection == PreviewOutputProtection::CaptureUnknown ? "capture_unknown" : "safe") << "\""
        << ",\"key_tracking_enabled\":" << (outputPermission.keyTrackingEnabled ? "true" : "false")
        << ",\"trigger_held\":" << (outputPermission.triggerHeld ? "true" : "false")
        << ",\"hotkey_recording\":" << (outputPermission.hotkeyRecording ? "true" : "false")
        << ",\"configuration_applying\":" << (outputPermission.configurationApplying ? "true" : "false")
        << ",\"allowed\":" << (outputPermission.permitsTracking() && !m_runtimeState.isPaused()
            && !m_runtimeState.isShutdownRequested() ? "true" : "false") << "}"
        << ",\"hotkey_pause\":\"" << escapeJson(hotkeys.pause) << "\""
        << ",\"hotkey_resume\":\"" << escapeJson(hotkeys.resume) << "\""
        << ",\"hotkey_ct_head\":\"" << escapeJson(hotkeys.ctHead) << "\""
        << ",\"hotkey_t_head\":\"" << escapeJson(hotkeys.tHead) << "\""
        << ",\"hotkey_head_body_adaptive\":\"" << escapeJson(hotkeys.headBodyAdaptive) << "\""
        << ",\"hotkey_tracking_trigger\":\"" << escapeJson(hotkeys.trackingTrigger) << "\""
        << ",\"hotkey_key_tracking_toggle\":\"" << escapeJson(hotkeys.keyTrackingToggle) << "\""
        << ",\"configuration_applying\":" << (outputPermission.configurationApplying ? "true" : "false")
        << ",\"key_tracking_revision\":" << outputPermission.keyTrackingRevision
        << ",\"key_tracking_enabled\":" << (outputPermission.keyTrackingEnabled ? "true" : "false")
        << ",\"hotkey_recording\":" << (outputPermission.hotkeyRecording ? "true" : "false")
        << ",\"hotkey_voice_enabled\":" << (voice.enabled ? "true" : "false")
        << ",\"hotkey_voice_available\":" << (voice.available ? "true" : "false")
        << ",\"hotkey_voice_stage\":\"" << escapeJson(voice.stage) << "\""
        << ",\"hotkey_voice_error_code\":\"" << escapeJson(voice.error_code) << "\""
        << ",\"hotkey_voice_native_domain\":\"" << aime::runtime::errorName(voice.native_domain) << "\""
        << ",\"hotkey_voice_native_value\":" << (voice.native_value ? Json(std::to_string(*voice.native_value)).dump() : "null")
        << ",\"hotkey_voice_event\":" << (voice.error_event ? aime::runtime::serializeErrorEvent(*voice.error_event) : "null")
        << ",\"trigger_monitor_available\":" << (m_runtimeState.isTriggerInputMonitorReady() ? "true" : "false")
        << ",\"trigger_monitor_error\":\"" << escapeJson(m_runtimeState.getTriggerInputMonitorError()) << "\""
        << ",\"trigger_monitor_event\":" << (monitorFailure
            ? aime::runtime::serializeErrorEvent(*monitorFailure) : "null")
        << ",\"fps_1s\":" << m_runtimeState.getFps1s()
        << ",\"fps_5s\":" << m_runtimeState.getFps5s()
        << ",\"target\":\"" << escapeJson(m_runtimeState.getTarget()) << "\""
        << ",\"target_name\":\"" << escapeJson(aimRegion.targetName) << "\""
        << ",\"algorithm_revision\":\"" << AIME_ALGORITHM_REVISION << "\""
        << ",\"requested_target_class_id\":"
        << aimRegion.requestedTargetClassId
        << ",\"effective_target_family\":\""
        << escapeJson(aimRegion.effectiveTargetFamily) << "\""
        << ",\"head_body_adaptive_enabled\":"
        << (aimRegion.headBodyAdaptiveEnabled ? "true" : "false")
        << ",\"body_aim_top_ratio\":" << aimRegion.bodyAimTopRatio
        << ",\"allowed_class_mask\":" << aimRegion.allowedClassMask
        << ",\"body_class_id\":" << aimRegion.bodyClassId
        << ",\"head_class_id\":" << aimRegion.headClassId
        << ",\"selected_class_id\":" << aimRegion.selectedClassId
        << ",\"active_aim_region\":\""
        << activeAimRegionName(aimRegion.activeAimRegion) << "\""
        << ",\"aim_region_switch_reason\":\""
        << toString(aimRegion.aimRegionSwitchReason) << "\""
        << ",\"body_candidate_count\":" << aimRegion.bodyCandidateCount
        << ",\"head_candidate_count\":" << aimRegion.headCandidateCount
        << ",\"paired_person_count\":" << aimRegion.pairedPersonCount
        << ",\"ambiguous_pair_count\":" << aimRegion.ambiguousPairCount
        << ",\"game_sensitivity\":" << nlohmann::json(m_runtimeState.getGameSensitivity()).dump()
        << ",\"tracking_strength\":" << nlohmann::json(m_runtimeState.getTrackingStrength()).dump()
        << ",\"conf_threshold\":" << m_detector.getConfidenceThreshold()
        << ",\"nms_threshold\":" << m_detector.getNmsThreshold()
        << ",\"driver\":\"" << escapeJson(m_runtimeState.getDriver()) << "\""
        << ",\"uptime\":" << m_runtimeState.getUptimeSeconds()
        << ",\"last_error\":\"" << escapeJson(m_runtimeState.getLastError()) << "\""
        << ",\"runtime_log_overrun_count\":" << logHealth.overrun
        << ",\"runtime_log_error_count\":" << logHealth.errors
        << ",\"runtime_log_truncated_count\":" << logHealth.truncated
        << ",\"runtime_log_critical_count\":" << logHealth.critical
        << ",\"runtime_log_last_error\":\"" << escapeJson(logHealth.last_error) << "\""
        << ",\"runtime_log_last_critical_error\":\"" << escapeJson(logHealth.last_critical_error) << "\""
        << ",\"backend\":\"" << escapeJson(m_runtimeState.getBackend()) << "\""
        << m_modelRuntimeFields
        << ",\"capture_fps\":" << m_runtimeState.getCaptureFps()
        << ",\"infer_fps\":" << m_runtimeState.getInferFps()
        << ",\"infer_capacity_fps\":" << perf.inferCapacityFps
        << ",\"control_hz\":" << m_runtimeState.getControlHz()
        << ",\"preview_enabled\":" << (preview.enabled ? "true" : "false")
        << ",\"preview_state\":\""
        << debugPreviewLifecycleStateName(previewStatus.state) << "\""
        << ",\"preview_error\":\"" << escapeJson(previewStatus.error) << "\""
        << ",\"preview_output_message\":\"" << (outputPermission.previewProtection == PreviewOutputProtection::Overlap
            ? "预览与捕获区域重叠，辅助输出已停止" : outputPermission.previewProtection == PreviewOutputProtection::Dragging
            ? "预览正在移动或缩放，辅助输出已停止" : outputPermission.previewProtection == PreviewOutputProtection::CaptureUnknown
            ? "捕获区域尚未确认，辅助输出已停止" : "") << "\""
        << ",\"preview_show_detections\":"
        << (preview.showDetections ? "true" : "false")
        << ",\"preview_show_active_track\":"
        << (preview.showActiveTrack ? "true" : "false")
        << ",\"preview_show_raw_aim\":"
        << (preview.showRawAimVector ? "true" : "false")
        << ",\"preview_show_estimated_aim\":"
        << (preview.showEstimatedAimVector ? "true" : "false")
        << ",\"preview_show_predicted_aim\":"
        << (preview.showPredictedAimVector ? "true" : "false")
        << ",\"preview_show_acquisition_range\":"
        << (preview.showAcquisitionRange ? "true" : "false")
        << ",\"preview_show_performance\":"
        << (preview.showPerformance ? "true" : "false")
        << ",\"preview_show_benchmark_timestamp\":"
        << (preview.showBenchmarkTimestamp ? "true" : "false")
        << ",\"preview_publish_count\":" << m_runtimeState.getPreviewPublishCount()
        << ",\"preview_overwrite_count\":" << m_runtimeState.getPreviewOverwriteCount()
        << ",\"preview_clone_count\":" << m_runtimeState.getPreviewCloneCount()
        << ",\"preview_fps\":" << m_runtimeState.getPreviewFps()
        << ",\"capture_published_count\":" << m_runtimeState.getCapturePublishedCount()
        << ",\"mailbox_overwrite_count\":" << m_runtimeState.getMailboxOverwriteCount()
        << ",\"dxgi_accumulated_drop_count\":" << m_runtimeState.getDxgiAccumulatedDropCount()
        << ",\"dxgi_timestamp_error_count\":" << m_runtimeState.getDxgiTimestampErrorCount()
        << ",\"lock_state\":\"" << escapeJson(toString(m_runtimeState.getLockState())) << "\""
        << ",\"missed_frames\":" << m_runtimeState.getMissedFrames()
        << ",\"output_index\":" << m_runtimeState.getOutputIndex()
        << ",\"capture_requested_mode\":\""
        << escapeJson(capture.requestedMode) << "\""
        << ",\"capture_effective_mode\":\""
        << escapeJson(capture.effectiveMode) << "\""
        << ",\"capture_window_found\":"
        << (capture.windowFound ? "true" : "false")
        << ",\"capture_window_pid\":" << capture.windowPid
        << ",\"capture_output_match\":"
        << (capture.outputMatch ? "true" : "false")
        << ",\"capture_fallback_reason\":\""
        << escapeJson(capture.fallbackReason) << "\""
        << ",\"capture_config_valid\":"
        << (capture.configValid ? "true" : "false")
        << ",\"capture_mode\":\"" << escapeJson(capture.effectiveMode) << "\""
        << ",\"capture_left\":" << capture.captureLeft
        << ",\"capture_top\":" << capture.captureTop
        << ",\"capture_width\":" << capture.captureWidth
        << ",\"capture_height\":" << capture.captureHeight
        << ",\"capture_crop_width\":" << capture.cropWidth
        << ",\"capture_crop_height\":" << capture.cropHeight
        << ",\"track_id\":" << m_runtimeState.getTrackId()
        << ",\"candidate_count\":" << m_runtimeState.getCandidateCount()
        << ",\"crowd_mode\":" << (m_runtimeState.isCrowdMode() ? "true" : "false")
        << ",\"track_switch_count\":" << m_runtimeState.getTrackSwitchCount()
        << ",\"aim_anchor_revision\":" << aimRegion.aimAnchorRevision
        << ",\"aim_region_switch_count\":" << aimRegion.aimRegionSwitchCount
        << ",\"settings_source\":\"" << escapeJson(m_runtimeState.getSettingsSource()) << "\""
        << ",\"target_error_px\":" << m_runtimeState.getTargetErrorPx()
        << ",\"target_age_ms\":" << m_runtimeState.getTargetAgeMs()
        << ",\"mouse_speed\":" << m_runtimeState.getMouseSpeed()
        << ",\"mouse_accel\":" << m_runtimeState.getMouseAccel()
        << ",\"assist_state\":\"" << escapeJson(toString(m_runtimeState.getAssistState())) << "\""
        << ",\"target_speed_px_s\":" << m_runtimeState.getTargetSpeedPxS()
        << ",\"prediction_lead_ms\":" << m_runtimeState.getPredictionLeadMs()
        << ",\"stale_drop_count\":" << m_runtimeState.getStaleDropCount()
        << ",\"unstable_suppressed_count\":" << m_runtimeState.getUnstableSuppressedCount()
        << ",\"assist_suppressed_count\":" << m_runtimeState.getAssistSuppressedCount()
        << ",\"near_target_jitter_rms_px\":" << m_runtimeState.getNearTargetJitterRmsPx()
        << ",\"telemetry_samples\":" << m_runtimeState.getTelemetrySamples()
        << ",\"locked_samples\":" << m_runtimeState.getLockedSamples()
        << ",\"near_target_samples\":" << m_runtimeState.getNearTargetSamples()
        << ",\"sign_flip_count\":" << m_runtimeState.getSignFlipCount()
        << ",\"overshoot_count\":" << m_runtimeState.getOvershootCount()
        << ",\"tracking_trace_dropped_count\":"
        << m_runtimeState.getTrackingTraceDroppedCount()
        << ",\"acquisition_trace_dropped_count\":"
        << m_runtimeState.getAcquisitionTraceDroppedCount()
        << ",\"raw_input_trace_dropped_count\":"
        << m_runtimeState.getRawInputTraceDroppedCount()
        << ",\"raw_input_registered\":"
        << (m_runtimeState.isRawInputMonitorRegistered() ? "true" : "false")
        << ",\"raw_input_error\":\""
        << escapeJson(m_runtimeState.getRawInputMonitorError()) << "\""
        << ",\"tracking_trace_session_id\":"
        << m_runtimeState.getTrackingTraceSessionId()
        << ",\"tracking_trace_recording\":"
        << (m_runtimeState.isTrackingTraceRecording() ? "true" : "false")
        << ",\"infer_fps_p1\":" << perf.inferFpsP1
        << ",\"infer_fps_p50\":" << perf.inferFpsP50
        << ",\"infer_fps_p95\":" << perf.inferFpsP95
        << ",\"infer_total_sample_count\":" << perf.inferTotalSampleCount
        << ",\"pipeline_sample_count\":" << perf.pipelineSampleCount
        << ",\"performance_sample_limit\":" << perf.performanceSampleLimit
        << ",\"infer_total_ms_avg\":" << perf.inferTotalMsAvg
        << ",\"infer_total_ms_p50\":" << perf.inferTotalMsP50
        << ",\"infer_total_ms_p95\":" << perf.inferTotalMsP95
        << ",\"infer_total_ms_p99\":" << perf.inferTotalMsP99
        << ",\"capture_ms_avg\":" << perf.captureMsAvg
        << ",\"capture_ms_p95\":" << perf.captureMsP95
        << ",\"capture_ms_p99\":" << perf.captureMsP99
        << ",\"preprocess_ms_avg\":" << perf.preprocessMsAvg
        << ",\"preprocess_ms_p95\":" << perf.preprocessMsP95
        << ",\"preprocess_ms_p99\":" << perf.preprocessMsP99
        << ",\"ort_run_ms_avg\":" << perf.ortRunMsAvg
        << ",\"ort_run_ms_p95\":" << perf.ortRunMsP95
        << ",\"ort_run_ms_p99\":" << perf.ortRunMsP99
        << ",\"postprocess_ms_avg\":" << perf.postprocessMsAvg
        << ",\"postprocess_ms_p95\":" << perf.postprocessMsP95
        << ",\"postprocess_ms_p99\":" << perf.postprocessMsP99
        << ",\"h2d_ms_avg\":" << perf.h2dMsAvg
        << ",\"h2d_ms_p95\":" << perf.h2dMsP95
        << ",\"h2d_ms_p99\":" << perf.h2dMsP99
        << ",\"cuda_compute_ms_avg\":" << perf.cudaComputeMsAvg
        << ",\"cuda_compute_ms_p95\":" << perf.cudaComputeMsP95
        << ",\"cuda_compute_ms_p99\":" << perf.cudaComputeMsP99
        << ",\"d2h_ms_avg\":" << perf.d2hMsAvg
        << ",\"d2h_ms_p95\":" << perf.d2hMsP95
        << ",\"d2h_ms_p99\":" << perf.d2hMsP99
        << ",\"track_ms_avg\":" << perf.trackMsAvg
        << ",\"track_ms_p95\":" << perf.trackMsP95
        << ",\"track_ms_p99\":" << perf.trackMsP99
        << ",\"detect_loop_ms_avg\":" << perf.detectLoopMsAvg
        << ",\"detect_loop_ms_p95\":" << perf.detectLoopMsP95
        << ",\"detect_loop_ms_p99\":" << perf.detectLoopMsP99
        << ",\"frame_to_publish_ms_avg\":" << perf.frameToPublishMsAvg
        << ",\"frame_to_publish_ms_p95\":" << perf.frameToPublishMsP95
        << ",\"frame_to_publish_ms_p99\":" << perf.frameToPublishMsP99
        << ",\"infer_pipeline_ms_avg\":" << perf.inferPipelineMsAvg
        << ",\"infer_pipeline_ms_p95\":" << perf.inferPipelineMsP95
        << ",\"infer_pipeline_ms_p99\":" << perf.inferPipelineMsP99
        << ",\"io_binding_enabled\":"
        << (detectorPerf.ioBindingEnabled ? "true" : "false")
        << ",\"cuda_graph_enabled\":"
        << (detectorPerf.cudaGraphEnabled ? "true" : "false")
        << ",\"cuda_graph_fallback_reason\":\""
        << escapeJson(detectorPerf.cudaGraphFallbackReason) << "\""
        << ",\"requested_gpu_mode\":\""
        << escapeJson(detectorPerf.requestedGpuMode) << "\""
        << ",\"active_gpu_mode\":\""
        << escapeJson(detectorPerf.activeGpuMode) << "\""
        << ",\"gpu_mode_self_test_passed\":"
        << (detectorPerf.gpuModeSelfTestPassed ? "true" : "false")
        << ",\"gpu_mode_fallback_reason\":\""
        << escapeJson(detectorPerf.gpuModeFallbackReason) << "\""
        << "}\n";
    return oss.str();
}

std::string ControlServer::buildTrackingTraceResponse(const size_t maxRecords) {
    return serializeTrackingTrace(m_runtimeState.drainTrackingTrace(maxRecords));
}

std::string ControlServer::serializeTrackingTrace(const TrackingTraceDrainResult &drain) {
    const auto finite = [](const double value) {
        return std::isfinite(value) ? value : 0.0;
    };

    std::ostringstream oss;
    oss.setf(std::ios::fixed);
    oss.precision(6);
    oss << "{\"ok\":true,\"records\":[";
    for (size_t index = 0; index < drain.records.size(); ++index) {
        if (index != 0) oss << ',';
        const TrackingTraceRecord &record = drain.records[index];
        oss << '{'
            << "\"session_id\":" << record.sessionId
            << ",\"record_id\":" << record.recordId
            << ",\"sequence_id\":" << record.sequenceId
            << ",\"generation\":" << record.generation
            << ",\"output_permission_revision\":" << record.outputPermissionRevision
            << ",\"key_tracking_enabled\":" << (record.keyTrackingEnabled ? "true" : "false")
            << ",\"trigger_held\":" << (record.triggerHeld ? "true" : "false")
            << ",\"output_allowed\":" << (record.outputAllowed ? "true" : "false")
            << ",\"no_output_reason\":\"" << escapeJson(record.noOutputReason) << "\""
            << ",\"event_type\":\"" << escapeJson(record.eventType) << "\""
            << ",\"end_reason\":\"" << escapeJson(record.endReason) << "\""
            << ",\"target_name\":\"" << escapeJson(record.targetName) << "\""
            << ",\"algorithm_revision\":\""
            << escapeJson(record.algorithmRevision) << "\""
            << ",\"requested_target_class_id\":"
            << record.requestedTargetClassId
            << ",\"effective_target_family\":\""
            << escapeJson(record.effectiveTargetFamily) << "\""
            << ",\"head_body_adaptive_enabled\":"
            << (record.headBodyAdaptiveEnabled ? "true" : "false")
            << ",\"body_aim_top_ratio\":" << finite(record.bodyAimTopRatio)
            << ",\"allowed_class_mask\":" << record.allowedClassMask
            << ",\"body_class_id\":" << record.bodyClassId
            << ",\"head_class_id\":" << record.headClassId
            << ",\"active_aim_region\":\""
            << activeAimRegionName(record.activeAimRegion) << "\""
            << ",\"aim_region_switch_reason\":\""
            << toString(record.aimRegionSwitchReason) << "\""
            << ",\"aim_anchor_revision\":" << record.aimAnchorRevision
            << ",\"aim_region_switch_count\":"
            << record.aimRegionSwitchCount
            << ",\"body_candidate_count\":" << record.bodyCandidateCount
            << ",\"head_candidate_count\":" << record.headCandidateCount
            << ",\"paired_person_count\":" << record.pairedPersonCount
            << ",\"ambiguous_pair_count\":" << record.ambiguousPairCount
            << ",\"has_target\":" << (record.hasTarget ? "true" : "false")
            << ",\"lock_state\":\""
            << escapeJson(toString(record.lockState)) << "\""
            << ",\"track_id\":" << record.trackId
            << ",\"track_observations\":" << record.trackObservations
            << ",\"candidate_count\":" << record.candidateCount
            << ",\"high_candidate_count\":" << record.highCandidateCount
            << ",\"low_candidate_count\":" << record.lowCandidateCount
            << ",\"shadow_low_candidate_count\":"
            << record.shadowLowCandidateCount
            << ",\"candidate_overflow_count\":"
            << record.candidateOverflowCount
            << ",\"observed_this_frame\":"
            << (record.observedThisFrame ? "true" : "false")
            << ",\"crowd_mode\":" << (record.crowdMode ? "true" : "false")
            << ",\"selected_tracklet_id\":" << record.selectedTrackletId
            << ",\"previous_tracklet_id\":" << record.previousTrackletId
            << ",\"selection_state\":\""
            << escapeJson(toString(record.selectionState)) << "\""
            << ",\"selection_reason\":\""
            << escapeJson(toString(record.selectionReason)) << "\""
            << ",\"selected_target_visible\":"
            << (record.selectedTargetVisible ? "true" : "false")
            << ",\"identity_ambiguous\":"
            << (record.identityAmbiguous ? "true" : "false")
            << ",\"occlusion_detected\":"
            << (record.occlusionDetected ? "true" : "false")
            << ",\"occluder_tracklet_id\":" << record.occluderTrackletId
            << ",\"successor_anchor_x\":" << finite(record.successorAnchorX)
            << ",\"successor_anchor_y\":" << finite(record.successorAnchorY)
            << ",\"successor_distance_px\":" << finite(record.successorDistancePx)
            << ",\"visible_tracklet_count\":" << record.visibleTrackletCount
            << ",\"retained_tracklet_count\":" << record.retainedTrackletCount
            << ",\"association_visible\":"
            << (record.associationVisible ? "true" : "false")
            << ",\"selection_visible\":"
            << (record.selectionVisible ? "true" : "false")
            << ",\"measurement_quality\":\""
            << escapeJson(toString(record.measurementQuality)) << "\""
            << ",\"association_stage\":\""
            << escapeJson(toString(record.associationStage)) << "\""
            << ",\"association_cost\":" << finite(record.associationCost)
            << ",\"association_second_best_margin\":"
            << finite(record.associationSecondBestMargin)
            << ",\"low_confidence_match\":"
            << (record.lowConfidenceMatch ? "true" : "false")
            << ",\"low_match_reject_reason\":\""
            << escapeJson(toString(record.lowMatchRejectReason)) << "\""
            << ",\"last_high_age_ms\":" << finite(record.lastHighAgeMs)
            << ",\"track_age_ms\":" << finite(record.trackAgeMs)
            << ",\"track_confirmed\":"
            << (record.trackConfirmed ? "true" : "false")
            << ",\"track_missed_frames\":" << record.trackMissedFrames
            << ",\"ocm_horizon_ms\":" << finite(record.ocmHorizonMs)
            << ",\"ocm_actual_dt_ms\":" << finite(record.ocmActualDtMs)
            << ",\"ocm_velocity_x\":" << finite(record.ocmVelocityX)
            << ",\"ocm_velocity_y\":" << finite(record.ocmVelocityY)
            << ",\"ocm_prediction_dt_ms\":"
            << finite(record.ocmPredictionDtMs)
            << ",\"ocm_velocity_trusted\":"
            << (record.ocmVelocityTrusted ? "true" : "false")
            << ",\"oru_applied\":"
            << (record.oruApplied ? "true" : "false")
            << ",\"oru_steps\":" << record.oruSteps
            << ",\"oru_gap_ms\":" << finite(record.oruGapMs)
            << ",\"oru_reject_reason\":\""
            << escapeJson(toString(record.oruRejectReason)) << "\""
            << ",\"sign_flip\":" << (record.signFlip ? "true" : "false")
            << ",\"coasting\":" << (record.coasting ? "true" : "false")
            << ",\"rate_limited\":" << (record.rateLimited ? "true" : "false")
            << ",\"acceleration_limited\":"
            << (record.accelerationLimited ? "true" : "false")
            << ",\"fire_down\":" << (record.fireDown ? "true" : "false")
            << ",\"fire_pressed_edge\":"
            << (record.firePressedEdge ? "true" : "false")
            << ",\"burst_id\":" << record.burstId
            << ",\"frame_dt_ms\":" << finite(record.frameDtMs)
            << ",\"presentation_time_ms\":"
            << finite(record.presentationTimeMs)
            << ",\"target_age_ms\":" << finite(record.targetAgeMs)
            << ",\"missed_seconds\":" << finite(record.missedSeconds)
            << ",\"raw_error_x\":" << finite(record.rawErrorX)
            << ",\"raw_error_y\":" << finite(record.rawErrorY)
            << ",\"estimated_error_x\":" << finite(record.estimatedErrorX)
            << ",\"estimated_error_y\":" << finite(record.estimatedErrorY)
            << ",\"predicted_error_x\":" << finite(record.predictedErrorX)
            << ",\"predicted_error_y\":" << finite(record.predictedErrorY)
            << ",\"effective_error_x\":" << finite(record.effectiveErrorX)
            << ",\"effective_error_y\":" << finite(record.effectiveErrorY)
            << ",\"target_velocity_x\":" << finite(record.targetVelocityX)
            << ",\"target_velocity_y\":" << finite(record.targetVelocityY)
            << ",\"mixed_velocity_x\":" << finite(record.mixedVelocityX)
            << ",\"mixed_velocity_y\":" << finite(record.mixedVelocityY)
            << ",\"local_target_velocity_x\":"
            << finite(record.localTargetVelocityX)
            << ",\"local_target_velocity_y\":"
            << finite(record.localTargetVelocityY)
            << ",\"capture_sequence\":" << record.captureSequence
            << ",\"global_motion_reference_sequence\":"
            << record.globalMotionReferenceSequence
            << ",\"global_motion_valid\":"
            << (record.globalMotionValid ? "true" : "false")
            << ",\"global_motion_mode\":\""
            << escapeJson(record.globalMotionMode) << "\""
            << ",\"global_motion_x\":" << finite(record.globalMotionX)
            << ",\"global_motion_y\":" << finite(record.globalMotionY)
            << ",\"global_motion_rotation_deg\":"
            << finite(record.globalMotionRotationDegrees)
            << ",\"global_motion_scale\":" << finite(record.globalMotionScale)
            << ",\"global_motion_inliers\":" << record.globalMotionInliers
            << ",\"global_motion_inlier_ratio\":"
            << finite(record.globalMotionInlierRatio)
            << ",\"global_motion_covered_cells\":"
            << record.globalMotionCoveredCells
            << ",\"global_motion_coverage_ratio\":"
            << finite(record.globalMotionCoverageRatio)
            << ",\"global_motion_residual_px\":"
            << finite(record.globalMotionResidualPx)
            << ",\"global_motion_p90_residual_px\":"
            << finite(record.globalMotionP90ResidualPx)
            << ",\"global_motion_variance_x\":"
            << finite(record.globalMotionVarianceX)
            << ",\"global_motion_variance_y\":"
            << finite(record.globalMotionVarianceY)
            << ",\"global_motion_ms\":" << finite(record.globalMotionMs)
            << ",\"pending_command_effect_x\":"
            << finite(record.pendingCommandEffectX)
            << ",\"pending_command_effect_y\":"
            << finite(record.pendingCommandEffectY)
            << ",\"position_servo_term_x\":"
            << finite(record.positionServoTermX)
            << ",\"position_servo_term_y\":"
            << finite(record.positionServoTermY)
            << ",\"velocity_servo_term_x\":"
            << finite(record.velocityServoTermX)
            << ",\"velocity_servo_term_y\":"
            << finite(record.velocityServoTermY)
            << ",\"box_width\":" << finite(record.boxWidth)
            << ",\"box_height\":" << finite(record.boxHeight)
            << ",\"detection_confidence\":"
            << finite(record.detectionConfidence)
            << ",\"selected_class_id\":" << record.selectedClassId
            << ",\"raw_box_center_x\":" << finite(record.rawBoxCenterX)
            << ",\"raw_box_center_y\":" << finite(record.rawBoxCenterY)
            << ",\"raw_box_width\":" << finite(record.rawBoxWidth)
            << ",\"raw_box_height\":" << finite(record.rawBoxHeight)
            << ",\"filtered_box_center_x\":"
            << finite(record.filteredBoxCenterX)
            << ",\"filtered_box_center_y\":"
            << finite(record.filteredBoxCenterY)
            << ",\"filtered_box_width\":"
            << finite(record.filteredBoxWidth)
            << ",\"filtered_box_height\":"
            << finite(record.filteredBoxHeight)
            << ",\"raw_aim_point_x\":" << finite(record.rawAimPointX)
            << ",\"raw_aim_point_y\":" << finite(record.rawAimPointY)
            << ",\"filtered_aim_point_x\":"
            << finite(record.filteredAimPointX)
            << ",\"filtered_aim_point_y\":"
            << finite(record.filteredAimPointY)
            << ",\"final_aim_point_x\":" << finite(record.finalAimPointX)
            << ",\"final_aim_point_y\":" << finite(record.finalAimPointY)
            << ",\"innovation_x\":" << finite(record.innovationX)
            << ",\"innovation_y\":" << finite(record.innovationY)
            << ",\"position_nis\":" << finite(record.positionNis)
            << ",\"nis_x\":" << finite(record.nisX)
            << ",\"nis_y\":" << finite(record.nisY)
            << ",\"maneuver_x\":" << (record.maneuverX ? "true" : "false")
            << ",\"maneuver_y\":" << (record.maneuverY ? "true" : "false")
            << ",\"direction_change_x\":"
            << (record.directionChangeX ? "true" : "false")
            << ",\"direction_change_y\":"
            << (record.directionChangeY ? "true" : "false")
            << ",\"direction_brake_triggered_x\":"
            << (record.directionBrakeTriggeredX ? "true" : "false")
            << ",\"direction_brake_triggered_y\":"
            << (record.directionBrakeTriggeredY ? "true" : "false")
            << ",\"direction_old_rate_x\":"
            << finite(record.directionOldRateX)
            << ",\"direction_old_rate_y\":"
            << finite(record.directionOldRateY)
            << ",\"direction_new_demand_x\":"
            << finite(record.directionNewDemandX)
            << ",\"direction_new_demand_y\":"
            << finite(record.directionNewDemandY)
            << ",\"direction_rate_after_x\":"
            << finite(record.directionRateAfterX)
            << ",\"direction_rate_after_y\":"
            << finite(record.directionRateAfterY)
            << ",\"direction_response_ms_x\":"
            << finite(record.directionResponseMsX)
            << ",\"direction_response_ms_y\":"
            << finite(record.directionResponseMsY)
            << ",\"direction_brake_ticks_x\":"
            << record.directionBrakeTicksX
            << ",\"direction_brake_ticks_y\":"
            << record.directionBrakeTicksY
            << ",\"direction_wrong_way_ticks_x\":"
            << record.directionWrongWayTicksX
            << ",\"direction_wrong_way_ticks_y\":"
            << record.directionWrongWayTicksY
            << ",\"direction_residual_cleared_x\":"
            << (record.directionResidualClearedX ? "true" : "false")
            << ",\"direction_residual_cleared_y\":"
            << (record.directionResidualClearedY ? "true" : "false")
            << ",\"observer_measurement_accepted\":"
            << (record.observerMeasurementAccepted ? "true" : "false")
            << ",\"observer_measurement_status\":\""
            << escapeJson(record.observerMeasurementStatus) << "\""
            << ",\"measurement_residual_px\":"
            << finite(record.measurementResidualPx)
            << ",\"association_score\":" << finite(record.associationScore)
            << ",\"bandwidth\":" << finite(record.bandwidth)
            << ",\"damping_ratio\":" << finite(record.dampingRatio)
            << ",\"target_scale\":" << finite(record.targetScale)
            << ",\"velocity_confidence\":"
            << finite(record.velocityConfidence)
            << ",\"velocity_confidence_x\":"
            << finite(record.velocityConfidenceX)
            << ",\"velocity_confidence_y\":"
            << finite(record.velocityConfidenceY)
            << ",\"gmc_velocity_weight\":"
            << finite(record.gmcVelocityWeight)
            << ",\"reacquire_gain_enabled\":"
            << (record.reacquireGainEnabled ? "true" : "false")
            << ",\"fire_gain_enabled\":"
            << (record.fireGainEnabled ? "true" : "false")
            << ",\"desired_rate_x\":" << finite(record.desiredRateX)
            << ",\"desired_rate_y\":" << finite(record.desiredRateY)
            << ",\"control_rate_start_x\":"
            << finite(record.controlRateStartX)
            << ",\"control_rate_start_y\":"
            << finite(record.controlRateStartY)
            << ",\"control_rate_end_x\":"
            << finite(record.controlRateEndX)
            << ",\"control_rate_end_y\":"
            << finite(record.controlRateEndY)
            << ",\"game_sensitivity\":"
            << finite(record.gameSensitivity)
            << ",\"tracking_strength\":"
            << finite(record.trackingStrength)
            << ",\"conf_threshold\":" << finite(record.confThreshold)
            << ",\"nms_threshold\":" << finite(record.nmsThreshold)
            << ",\"first_command_delay_ms\":"
            << finite(record.firstCommandDelayMs)
            << ",\"emitted_mouse_x\":" << record.emittedMouseX
            << ",\"emitted_mouse_y\":" << record.emittedMouseY
            << ",\"assist_state\":\""
            << escapeJson(toString(record.assistState)) << "\""
            << ",\"selection_candidates\":[";
        for (size_t candidateIndex = 0;
             candidateIndex < record.candidateDiagnostics.size();
             ++candidateIndex) {
            if (candidateIndex != 0) oss << ',';
            const auto &candidate = record.candidateDiagnostics[candidateIndex];
            oss << '{'
                << "\"tracklet_id\":" << candidate.trackletId
                << ",\"candidate_valid\":"
                << (candidate.candidateValid ? "true" : "false")
                << ",\"detection_role\":"
                << nullableJsonString(
                       candidate.candidateValid,
                       aimer::detectionRoleName(candidate.detectionRole))
                << ",\"person_tracklet_id\":"
                << nullableJsonUint64(
                       candidate.candidateValid,
                       candidate.personTrackletId)
                << ",\"paired\":"
                << (candidate.candidateValid && candidate.paired
                        ? "true" : "false")
                << ",\"pair_cost\":"
                << nullableJsonFloat(
                       candidate.candidateValid && candidate.paired,
                       candidate.pairCost)
                << ",\"pair_ambiguous\":"
                << (candidate.candidateValid && candidate.pairAmbiguous
                        ? "true" : "false")
                << ",\"active_region_candidate\":"
                << (candidate.candidateValid &&
                            candidate.activeRegionCandidate
                        ? "true" : "false")
                << ",\"class_id\":"
                << nullableJsonInt(candidate.candidateValid, candidate.classId)
                << ",\"box_x\":" << finite(candidate.box.x)
                << ",\"box_y\":" << finite(candidate.box.y)
                << ",\"box_width\":" << finite(candidate.box.width)
                << ",\"box_height\":" << finite(candidate.box.height)
                << ",\"confidence\":" << finite(candidate.confidence)
                << ",\"aim_point_x\":"
                << nullableJsonFloat(
                       candidate.candidateValid, candidate.aimPoint.x)
                << ",\"aim_point_y\":"
                << nullableJsonFloat(
                       candidate.candidateValid, candidate.aimPoint.y)
                << ",\"center_distance_px\":"
                << nullableJsonFloat(
                       candidate.candidateValid, candidate.centerDistancePx)
                << ",\"applied_gate_px\":"
                << nullableJsonFloat(
                       candidate.candidateValid, candidate.appliedGatePx)
                << ",\"rejection_reason\":\""
                << escapeJson(candidate.rejectionReason) << "\""
                << ",\"observations\":" << candidate.observations
                << ",\"match_cost\":" << finite(candidate.matchCost)
                << ",\"association_visible\":"
                << (candidate.associationVisible ? "true" : "false")
                << ",\"selection_visible\":"
                << (candidate.selectionVisible ? "true" : "false")
                << ",\"measurement_quality\":\""
                << escapeJson(toString(candidate.measurementQuality)) << "\""
                << ",\"association_stage\":\""
                << escapeJson(toString(candidate.associationStage)) << "\""
                << ",\"second_best_margin\":"
                << finite(candidate.secondBestMargin)
                << ",\"low_match_reject_reason\":\""
                << escapeJson(toString(candidate.lowMatchRejectReason)) << "\""
                << ",\"last_high_age_ms\":"
                << finite(candidate.lastHighAgeMs)
                << ",\"track_age_ms\":"
                << finite(candidate.trackAgeMs)
                << ",\"track_confirmed\":"
                << (candidate.trackConfirmed ? "true" : "false")
                << ",\"missed_frames\":" << candidate.missedFrames
                << ",\"ocm_horizon_ms\":"
                << finite(candidate.ocmHorizonMs)
                << ",\"ocm_actual_dt_ms\":"
                << finite(candidate.ocmActualDtMs)
                << ",\"ocm_velocity_x\":"
                << finite(candidate.ocmVelocityPxS.x)
                << ",\"ocm_velocity_y\":"
                << finite(candidate.ocmVelocityPxS.y)
                << ",\"ocm_prediction_dt_ms\":"
                << finite(candidate.ocmPredictionDtMs)
                << ",\"ocm_velocity_trusted\":"
                << (candidate.ocmVelocityTrusted ? "true" : "false")
                << ",\"distance_to_selected_px\":"
                << finite(candidate.distanceToSelectedPx)
                << ",\"distance_to_successor_anchor_px\":"
                << finite(candidate.distanceToSuccessorAnchorPx)
                << ",\"iou_with_selected\":"
                << finite(candidate.iouWithSelected)
                << ",\"visible\":" << (candidate.visible ? "true" : "false")
                << ",\"selected\":" << (candidate.selected ? "true" : "false")
                << '}';
        }
        oss << "]}";
    }
    oss << "],\"session_id\":" << drain.session.sessionId
        << ",\"remaining_count\":" << drain.session.remainingCount
        << ",\"dropped_count\":" << drain.session.droppedCount
        << ",\"recording\":"
        << (drain.session.recording ? "true" : "false")
        << ",\"stop_flushed\":"
        << (drain.session.stopFlushed ? "true" : "false")
        << "}\n";
    return oss.str();
}

std::string ControlServer::buildAcquisitionTraceResponse(
    const size_t maxRecords) {
    return serializeAcquisitionTrace(m_runtimeState.drainAcquisitionTrace(maxRecords));
}

std::string ControlServer::serializeAcquisitionTrace(const AcquisitionTraceDrainResult &drain) {
    const auto finite = [](const double value) {
        return std::isfinite(value) ? value : 0.0;
    };

    std::ostringstream oss;
    oss.setf(std::ios::fixed);
    oss.precision(6);
    oss << "{\"ok\":true,\"records\":[";
    for (size_t index = 0; index < drain.records.size(); ++index) {
        if (index != 0) oss << ',';
        const AcquisitionTraceRecord &record = drain.records[index];
        oss << '{'
            << "\"session_id\":" << record.sessionId
            << ",\"record_id\":" << record.recordId
            << ",\"sequence_id\":" << record.sequenceId
            << ",\"generation\":" << record.generation
            << ",\"capture_sequence\":" << record.captureSequence
            << ",\"target_name\":\"" << escapeJson(record.targetName) << "\""
            << ",\"algorithm_revision\":\""
            << escapeJson(record.algorithmRevision) << "\""
            << ",\"selected_class_id\":" << record.selectedClassId
            << ",\"requested_target_class_id\":"
            << record.requestedTargetClassId
            << ",\"effective_target_family\":\""
            << escapeJson(record.effectiveTargetFamily) << "\""
            << ",\"head_body_adaptive_enabled\":"
            << (record.headBodyAdaptiveEnabled ? "true" : "false")
            << ",\"body_aim_top_ratio\":" << finite(record.bodyAimTopRatio)
            << ",\"allowed_class_mask\":" << record.allowedClassMask
            << ",\"body_class_id\":" << record.bodyClassId
            << ",\"head_class_id\":" << record.headClassId
            << ",\"active_aim_region\":\""
            << activeAimRegionName(record.activeAimRegion) << "\""
            << ",\"aim_region_switch_reason\":\""
            << toString(record.aimRegionSwitchReason) << "\""
            << ",\"aim_anchor_revision\":" << record.aimAnchorRevision
            << ",\"aim_region_switch_count\":"
            << record.aimRegionSwitchCount
            << ",\"body_candidate_count\":" << record.bodyCandidateCount
            << ",\"head_candidate_count\":" << record.headCandidateCount
            << ",\"paired_person_count\":" << record.pairedPersonCount
            << ",\"ambiguous_pair_count\":" << record.ambiguousPairCount
            << ",\"presentation_time_ms\":"
            << finite(record.presentationTimeMs)
            << ",\"inference_start_time_ms\":"
            << finite(record.inferenceStartTimeMs)
            << ",\"inference_completed_time_ms\":"
            << finite(record.inferenceCompletedTimeMs)
            << ",\"tracking_completed_time_ms\":"
            << finite(record.trackingCompletedTimeMs)
            << ",\"snapshot_publish_time_ms\":"
            << finite(record.snapshotPublishTimeMs)
            << ",\"control_publish_time_ms\":"
            << finite(record.controlPublishTimeMs)
            << ",\"control_plan_eligible_time_ms\":"
            << finite(record.controlPlanEligibleTimeMs)
            << ",\"controller_start_time_ms\":"
            << finite(record.controllerStartTimeMs)
            << ",\"nonzero_command_time_ms\":"
            << finite(record.nonzeroCommandTimeMs)
            << ",\"raw_candidate_count\":" << record.rawCandidateCount
            << ",\"preferred_class_max_raw_confidence\":"
            << finite(record.preferredClassMaxRawConfidence)
            << ",\"preferred_class_above_threshold_count\":"
            << record.preferredClassAboveThresholdCount
            << ",\"pre_nms_candidate_count\":"
            << record.preNmsCandidateCount
            << ",\"post_nms_candidate_count\":"
            << record.postNmsCandidateCount
            << ",\"tracker_candidate_count\":"
            << record.trackerCandidateCount
            << ",\"initial_lock_radius_rejected\":"
            << (record.initialLockRadiusRejected ? "true" : "false")
            << ",\"successor_gate_rejected\":"
            << (record.successorGateRejected ? "true" : "false")
            << ",\"tracker_accepted\":"
            << (record.trackerAccepted ? "true" : "false")
            << ",\"new_track_acquired\":"
            << (record.newTrackAcquired ? "true" : "false")
            << ",\"track_established\":"
            << (record.trackEstablished ? "true" : "false")
            << ",\"control_published\":"
            << (record.controlPublished ? "true" : "false")
            << ",\"control_plan_eligible\":"
            << (record.controlPlanEligible ? "true" : "false")
            << ",\"controller_started\":"
            << (record.controllerStarted ? "true" : "false")
            << ",\"nonzero_command_emitted\":"
            << (record.nonzeroCommandEmitted ? "true" : "false")
            << ",\"track_id\":" << record.trackId
            << ",\"lock_state\":\""
            << escapeJson(toString(record.lockState)) << "\""
            << ",\"candidate_valid\":"
            << (record.candidateValid ? "true" : "false")
            << ",\"detection_role\":"
            << nullableJsonString(
                   record.candidateValid,
                   aimer::detectionRoleName(record.candidateDetectionRole))
            << ",\"person_tracklet_id\":"
            << nullableJsonUint64(
                   record.candidateValid,
                   record.candidatePersonTrackletId)
            << ",\"paired\":"
            << (record.candidateValid && record.candidatePaired
                    ? "true" : "false")
            << ",\"pair_cost\":"
            << nullableJsonFloat(
                   record.candidateValid && record.candidatePaired,
                   record.candidatePairCost)
            << ",\"pair_ambiguous\":"
            << (record.candidateValid && record.candidatePairAmbiguous
                    ? "true" : "false")
            << ",\"active_region_candidate\":"
            << (record.candidateValid && record.candidateActiveRegion
                    ? "true" : "false")
            << ",\"candidate_class_id\":"
            << nullableJsonInt(record.candidateValid, record.candidateClassId)
            << ",\"class_id\":"
            << nullableJsonInt(record.candidateValid, record.candidateClassId)
            << ",\"candidate_confidence\":"
            << nullableJsonFloat(
                   record.candidateValid, record.candidateConfidence)
            << ",\"candidate_box_x\":"
            << nullableJsonFloat(record.candidateValid, record.candidateBox.x)
            << ",\"candidate_box_y\":"
            << nullableJsonFloat(record.candidateValid, record.candidateBox.y)
            << ",\"candidate_box_width\":"
            << nullableJsonFloat(
                   record.candidateValid, record.candidateBox.width)
            << ",\"candidate_box_height\":"
            << nullableJsonFloat(
                   record.candidateValid, record.candidateBox.height)
            << ",\"candidate_aim_point_x\":"
            << nullableJsonFloat(
                   record.candidateValid, record.candidateAimPoint.x)
            << ",\"candidate_aim_point_y\":"
            << nullableJsonFloat(
                   record.candidateValid, record.candidateAimPoint.y)
            << ",\"aim_point_x\":"
            << nullableJsonFloat(
                   record.candidateValid, record.candidateAimPoint.x)
            << ",\"aim_point_y\":"
            << nullableJsonFloat(
                   record.candidateValid, record.candidateAimPoint.y)
            << ",\"candidate_center_distance_px\":"
            << nullableJsonFloat(
                   record.candidateValid,
                   record.candidateCenterDistancePx)
            << ",\"center_distance_px\":"
            << nullableJsonFloat(
                   record.candidateValid,
                   record.candidateCenterDistancePx)
            << ",\"candidate_applied_gate_px\":"
            << nullableJsonFloat(
                   record.candidateValid, record.candidateAppliedGatePx)
            << ",\"applied_gate_px\":"
            << nullableJsonFloat(
                   record.candidateValid, record.candidateAppliedGatePx)
            << ",\"candidate_rejection_reason\":\""
            << escapeJson(record.candidateRejectionReason) << "\""
            << ",\"rejection_reason\":\""
            << escapeJson(record.rejectionReason) << "\""
            << ",\"no_output_reason\":\""
            << escapeJson(record.noOutputReason) << "\""
            << ",\"conf_threshold\":" << finite(record.confThreshold)
            << ",\"nms_threshold\":" << finite(record.nmsThreshold)
            << ",\"raw_box_center_x\":" << finite(record.rawBoxCenterX)
            << ",\"raw_box_center_y\":" << finite(record.rawBoxCenterY)
            << ",\"raw_box_width\":" << finite(record.rawBoxWidth)
            << ",\"raw_box_height\":" << finite(record.rawBoxHeight)
            << ",\"filtered_box_center_x\":"
            << finite(record.filteredBoxCenterX)
            << ",\"filtered_box_center_y\":"
            << finite(record.filteredBoxCenterY)
            << ",\"filtered_box_width\":"
            << finite(record.filteredBoxWidth)
            << ",\"filtered_box_height\":"
            << finite(record.filteredBoxHeight)
            << ",\"raw_aim_point_x\":" << finite(record.rawAimPointX)
            << ",\"raw_aim_point_y\":" << finite(record.rawAimPointY)
            << ",\"filtered_aim_point_x\":"
            << finite(record.filteredAimPointX)
            << ",\"filtered_aim_point_y\":"
            << finite(record.filteredAimPointY)
            << ",\"final_aim_point_x\":" << finite(record.finalAimPointX)
            << ",\"final_aim_point_y\":" << finite(record.finalAimPointY)
            << '}';
    }
    oss << "],\"session_id\":" << drain.session.sessionId
        << ",\"remaining_count\":" << drain.session.remainingCount
        << ",\"dropped_count\":" << drain.session.droppedCount
        << ",\"recording\":"
        << (drain.session.recording ? "true" : "false")
        << ",\"stop_flushed\":"
        << (drain.session.stopFlushed ? "true" : "false")
        << "}\n";
    return oss.str();
}

std::string ControlServer::buildRawInputTraceResponse(
    const size_t maxRecords) {
    return serializeRawInputTrace(m_runtimeState.drainRawInputTrace(maxRecords));
}

std::string ControlServer::serializeRawInputTrace(const RawInputTraceDrainResult &drain) {
    const auto finite = [](const double value) {
        return std::isfinite(value) ? value : 0.0;
    };

    std::ostringstream oss;
    oss.setf(std::ios::fixed);
    oss.precision(6);
    oss << "{\"ok\":true,\"records\":[";
    for (size_t index = 0; index < drain.records.size(); ++index) {
        if (index != 0) oss << ',';
        const RawInputTraceRecord &record = drain.records[index];
        oss << '{'
            << "\"session_id\":" << record.sessionId
            << ",\"record_id\":" << record.recordId
            << ",\"raw_input_qpc_ticks\":" << record.rawInputQpcTicks
            << ",\"raw_input_qpc_frequency\":"
            << record.rawInputQpcFrequency
            << ",\"raw_input_time_ms\":" << finite(record.rawInputTimeMs)
            << ",\"raw_input_device\":\""
            << escapeJson(record.rawInputDevice) << "\""
            << ",\"raw_input_event_kind\":\""
            << escapeJson(record.rawInputEventKind) << "\""
            << ",\"raw_input_relative\":"
            << (record.rawInputRelative ? "true" : "false")
            << ",\"raw_input_dx\":" << record.rawInputDx
            << ",\"raw_input_dy\":" << record.rawInputDy
            << ",\"raw_input_button_flags\":"
            << record.rawInputButtonFlags
            << ",\"raw_input_wheel_delta\":"
            << record.rawInputWheelDelta
            << ",\"raw_input_horizontal_wheel_delta\":"
            << record.rawInputHorizontalWheelDelta
            << ",\"raw_input_left_down\":"
            << (record.rawInputLeftDown ? "true" : "false")
            << ",\"raw_input_left_up\":"
            << (record.rawInputLeftUp ? "true" : "false")
            << ",\"raw_input_right_down\":"
            << (record.rawInputRightDown ? "true" : "false")
            << ",\"raw_input_right_up\":"
            << (record.rawInputRightUp ? "true" : "false")
            << ",\"raw_input_middle_down\":"
            << (record.rawInputMiddleDown ? "true" : "false")
            << ",\"raw_input_middle_up\":"
            << (record.rawInputMiddleUp ? "true" : "false")
            << ",\"raw_input_button4_down\":"
            << (record.rawInputButton4Down ? "true" : "false")
            << ",\"raw_input_button4_up\":"
            << (record.rawInputButton4Up ? "true" : "false")
            << ",\"raw_input_button5_down\":"
            << (record.rawInputButton5Down ? "true" : "false")
            << ",\"raw_input_button5_up\":"
            << (record.rawInputButton5Up ? "true" : "false")
            << '}';
    }
    oss << "],\"session_id\":" << drain.session.sessionId
        << ",\"remaining_count\":" << drain.session.remainingCount
        << ",\"dropped_count\":" << drain.session.droppedCount
        << ",\"recording\":"
        << (drain.session.recording ? "true" : "false")
        << ",\"stop_flushed\":true}\n";
    return oss.str();
}

std::string ControlServer::buildBenchmarkCapabilities() const {
    // Use the compiled serializers without consuming any live trace queues.
    TrackingTraceDrainResult tracking;
    tracking.records.emplace_back().candidateDiagnostics.emplace_back();
    AcquisitionTraceDrainResult acquisition;
    acquisition.records.emplace_back();
    RawInputTraceDrainResult raw;
    raw.records.emplace_back();
    const auto keys = [](const Json &object) {
        Json fields = Json::array();
        for (auto it = object.begin(); it != object.end(); ++it) fields.push_back(it.key());
        return fields;
    };
    const auto trace = Json::parse(serializeTrackingTrace(tracking)).at("records").at(0);
    return Json({{"ok", true}, {"schema", "aime.v2.benchmark-collection.v1"},
        {"fields", {{"status", keys(Json::parse(buildStatusResponse(true, "")))},
            {"tracking_trace", keys(trace)},
            {"selection_candidates", keys(trace.at("selection_candidates").at(0))},
            {"acquisition_trace", keys(Json::parse(serializeAcquisitionTrace(acquisition)).at("records").at(0))},
            {"raw_input_trace", keys(Json::parse(serializeRawInputTrace(raw)).at("records").at(0))}}}}).dump();
}

std::string ControlServer::handleRequest(const std::string &request) {
    if (!m_instance) return handleBusinessRequest(request);
    std::string requestId;
    try {
        const auto route = m_instance->authorize(request);
        requestId = route.request_id;
        const auto payload = aime::runtime::detail::objectFromJson(route.payload_json, "CONTROL");
        const auto command = requireStringField(payload, "command");
        const auto identity = aime::runtime::detail::objectFromJson(m_instance->identityJson(), "CONTROL");
        if (command == "get_identity") {
            requireAllowedFields(payload, {"command"});
            return m_instance->response(requestId, Json({{"ok", true}, {"identity", identity}}).dump());
        }
        if (identity.at("ready") != true) throw std::runtime_error("CONTROL_CORE_NOT_READY");
        const auto reply = handleBusinessRequest(route.payload_json, requestId);
        const bool trace = command == "drain_tracking_trace" || command == "drain_acquisition_trace" || command == "drain_raw_input_trace";
        return m_instance->response(requestId, reply, trace ? 8 * 1024 * 1024 : 1024 * 1024);
    } catch (const std::exception &error) {
        const std::string code = std::string_view(error.what()).starts_with("CONTROL_")
            ? error.what() : "CONTROL_REQUEST_REJECTED";
        const Json failure = {{"ok", false}, {"error_code", code},
            {"protocol_schema", aime::runtime::controlProtocolSchema}, {"request_id", requestId.empty() ? Json(nullptr) : Json(requestId)}};
        return failure.dump() + '\n';
    }
}

std::string ControlServer::handleBusinessRequest(const std::string &request,
                                               const std::string &requestId) {
    const auto began = std::chrono::steady_clock::now();
    auto response = handleCommand(request, requestId);
    if (!m_log) return response;
    try {
        const auto input = parseStrictJsonObject(request);
        const auto command = requireStringField(input, "command");
        if (!aime::runtime::errorIdentifier(command)) return response;
        if (command.starts_with("get_") || command.starts_with("drain_") ||
            command == "heartbeat_tracking_parameters_lock") return response;
        auto result = parseStrictJsonObject(response);
        const bool accepted = result.value("ok", false);
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - began).count();
        if (!accepted) {
            static std::atomic<std::uint64_t> sequence{0};
            aime::runtime::ErrorEvent event;
            event.event_id = "control-result-" + std::to_string(++sequence);
            event.module = aime::runtime::ErrorModule::Control;
            event.stage = aime::runtime::ErrorStage::Apply;
            event.code = aime::runtime::stableErrorCode(result.value("error_code", std::string{}), "CONFIG_APPLY_REJECTED");
            if (const auto colon = event.code.find(':'); colon != std::string::npos) event.code.resize(colon);
            event.state = aime::runtime::ErrorState::Rejected;
            event.result = aime::runtime::ErrorResult::Rejected;
            if (aime::runtime::errorIdentifier(requestId)) event.request_id = requestId;
            if (const auto fatal = m_runtimeState.runtimeFailure()) event.parent_event_id = fatal->event_id;
            bool existingSource = false;
            if (result.contains("input_backend") && result.at("input_backend").contains("event") &&
                !result.at("input_backend").at("event").is_null()) {
                const auto source = aime::runtime::parseErrorEvent(result.at("input_backend").at("event").dump());
                if (source.code == event.code && source.request_id == event.request_id &&
                    input.contains("operation_id") && input.at("operation_id").is_string() &&
                    source.operation_id == input.at("operation_id").get<std::string>()) {
                    event = source; existingSource = true;
                }
            }
            if (!existingSource) (void)m_log->writeEvent(event);
            result["control_event"] = Json::parse(aime::runtime::serializeErrorEvent(event));
            response = result.dump() + "\n";
            (void)m_log->write(aime::runtime::LogLevel::Info, "core.control",
                command + " rejected event=" + event.event_id + " elapsed_ms=" + std::to_string(elapsed));
        } else {
            (void)m_log->write(accepted ? aime::runtime::LogLevel::Info : aime::runtime::LogLevel::Error,
                "core.control", command + (accepted ? " succeeded" : " rejected") + " elapsed_ms=" + std::to_string(elapsed));
        }
    } catch (const std::exception &) {
        // The command response is authoritative even if diagnostic projection fails.
        (void)m_log->write(aime::runtime::LogLevel::Error, "core.control", "CONTROL_RESULT_LOG_FAILED");
    }
    return response;
}

std::string ControlServer::handleCommand(const std::string &request,
                                       const std::string &requestId) {
    if (request.size() > MAX_REQUEST_SIZE) {
        return buildStatusResponse(false, "request exceeds size limit");
    }

    try {
        const Json parsed = parseStrictJsonObject(request);
        const std::string command = requireStringField(parsed, "command");
        if (command == "set_input_backend" || command == "get_input_backend_operation" ||
            command == "verify_current_input" || command == "cancel_input_verification") {
            std::string code;
            try {
                if (command == "cancel_input_verification") {
                    requireAllowedFields(parsed, {"command", "operation_id"});
                    const auto id = requireStringField(parsed, "operation_id");
                    if (!aime::runtime::errorIdentifier(id) || !m_runtimeState.cancelInputVerification(id))
                        code = "INPUT_OPERATION_UNKNOWN";
                } else if (command == "verify_current_input") {
                    requireAllowedFields(parsed, {"command", "base_revision", "operation_id", "diagnostic_window", "process_id"});
                    InputBackendOperation operation;
                    operation.id = requireStringField(parsed, "operation_id");
                    operation.baseRevision = requireUnsignedIntegerField(parsed, "base_revision");
                    operation.backend = m_runtimeState.inputBackendSnapshot().active;
                    operation.requestId = requestId;
                    operation.verification = true;
                    operation.diagnosticWindow = requireUnsignedIntegerField(parsed, "diagnostic_window");
                    const auto pid = requireUnsignedIntegerField(parsed, "process_id");
                    if (!pid || pid > (std::numeric_limits<std::uint32_t>::max)())
                        throw std::runtime_error("INPUT_OPERATION_INVALID");
                    operation.processId = static_cast<std::uint32_t>(pid);
                    code = m_runtimeState.queueInputBackendOperation(std::move(operation));
                } else if (command == "set_input_backend") {
                    requireAllowedFields(parsed, {"command", "backend", "base_revision", "operation_id", "confirmed"});
                    const auto backend = requireStringField(parsed, "backend");
                    if (backend != "logitech" && backend != "windows_standard")
                        throw std::runtime_error("INPUT_OPERATION_INVALID");
                    InputBackendOperation operation;
                    operation.id = requireStringField(parsed, "operation_id");
                    operation.backend = backend == "logitech" ? aime::runtime::InputBackend::Logitech : aime::runtime::InputBackend::Windows;
                    operation.baseRevision = requireUnsignedIntegerField(parsed, "base_revision");
                    operation.confirmed = requireBooleanField(parsed, "confirmed");
                    operation.requestId = requestId;
                    code = m_runtimeState.queueInputBackendOperation(std::move(operation));
                } else {
                    requireAllowedFields(parsed, {"command", "operation_id"});
                    const auto id = requireStringField(parsed, "operation_id");
                    const auto status = m_runtimeState.inputBackendSnapshot();
                    if (!aime::runtime::errorIdentifier(id)) code = "INPUT_OPERATION_INVALID";
                    else if (!status.operation || status.operation->id != id) code = "INPUT_OPERATION_UNKNOWN";
                }
            } catch (const std::exception &) {
                code = "INPUT_OPERATION_INVALID";
            }
            return Json({{"ok", code.empty()}, {"error_code", code},
                {"input_backend", inputBackendJson(m_runtimeState.inputBackendSnapshot())}}).dump() + "\n";
        }
        if (command == "get_benchmark_capabilities") {
            requireAllowedFields(parsed, {"command"});
            return buildBenchmarkCapabilities();
        }
        const auto isTrackingParametersCommand = [](const std::string &value) {
            return value == "get_tracking_parameters" ||
                value == "apply_tracking_parameters" ||
                value == "reset_tracking_parameters" ||
                value == "lock_tracking_parameters" ||
                value == "heartbeat_tracking_parameters_lock" ||
                value == "unlock_tracking_parameters";
        };

        if (isTrackingParametersCommand(command)) {
            try {
                const std::set<aimer::TrackingResetScope> noResetScopes;
                if (command == "get_tracking_parameters") {
                    requireAllowedFields(parsed, {"command"});
                    const auto snapshot = m_runtimeState.trackingConfig().snapshot();
                    return trackingParametersResponse(
                               m_runtimeState, true,
                               "tracking parameters read", snapshot, {},
                               noResetScopes, {}, true)
                        .dump() + "\n";
                }

                if (command == "apply_tracking_parameters") {
                    requireAllowedFields(
                        parsed, {"command", "base_revision", "parameters", "source"});
                    const std::uint64_t baseRevision =
                        requireUnsignedIntegerField(parsed, "base_revision");
                    const std::string source = requireStringField(parsed, "source");
                    if (source.empty() || source.size() > 64) {
                        throw std::runtime_error(
                            "source must be non-empty and at most 64 bytes");
                    }
                    const ParsedTrackingValues values = parseTrackingValues(
                        parsed, m_runtimeState.trackingConfig());
                    const auto current = m_runtimeState.trackingConfig().snapshot();
                    if (!values.errors.empty()) {
                        return trackingParametersResponse(
                                   m_runtimeState, false,
                                   "tracking parameter package rejected", current, {},
                                   noResetScopes, values.errors, false)
                            .dump() + "\n";
                    }

                    TrackingParametersMutationResult mutation =
                        m_runtimeState.applyTrackingParameters(
                            values.values, baseRevision);
                    if (mutation.rejectedByLock) {
                        return trackingParametersResponse(
                                   m_runtimeState, false,
                                   "tracking parameters are locked", mutation.result.snapshot,
                                   {}, noResetScopes,
                                   {ProtocolError{
                                       "locked", {}, {},
                                       "Benchmark lock rejects parameter changes"}},
                                   false, &mutation.lock)
                            .dump() + "\n";
                    }
                    const auto snapshot = mutation.result.snapshot
                        ? mutation.result.snapshot
                        : current;
                    const bool applied = mutation.result.applied;
                    const auto scopes = applied ? snapshot->pendingResetScopes()
                                                : noResetScopes;
                    return trackingParametersResponse(
                               m_runtimeState,
                               mutation.result.ok(),
                               applied ? "tracking parameters applied"
                                       : "tracking parameters unchanged",
                               snapshot,
                               applied ? mutation.result.changedParameters
                                       : std::vector<std::string>{},
                               scopes,
                               protocolErrorsFromConfig(mutation.result.errors),
                               false, &mutation.lock)
                        .dump() + "\n";
                }

                if (command == "reset_tracking_parameters") {
                    requireAllowedFields(parsed, {"command", "base_revision", "source"});
                    const std::uint64_t baseRevision =
                        requireUnsignedIntegerField(parsed, "base_revision");
                    if (parsed.contains("source")) {
                        const std::string source = requireStringField(parsed, "source");
                        if (source.empty() || source.size() > 64) {
                            throw std::runtime_error(
                                "source must be non-empty and at most 64 bytes");
                        }
                    }
                    TrackingParametersMutationResult mutation =
                        m_runtimeState.resetTrackingParameters(baseRevision);
                    const auto current = mutation.result.snapshot
                        ? mutation.result.snapshot
                        : m_runtimeState.trackingConfig().snapshot();
                    if (mutation.rejectedByLock) {
                        return trackingParametersResponse(
                                   m_runtimeState, false,
                                   "tracking parameters are locked", current, {},
                                   noResetScopes,
                                   {ProtocolError{
                                       "locked", {}, {},
                                       "Benchmark lock rejects parameter reset"}},
                                   false, &mutation.lock)
                            .dump() + "\n";
                    }
                    const bool applied = mutation.result.applied;
                    return trackingParametersResponse(
                               m_runtimeState,
                               mutation.result.ok(),
                               applied ? "tracking parameters reset"
                                       : "tracking parameters already default",
                               current,
                               applied ? mutation.result.changedParameters
                                       : std::vector<std::string>{},
                               applied ? current->pendingResetScopes() : noResetScopes,
                               protocolErrorsFromConfig(mutation.result.errors),
                               false, &mutation.lock)
                        .dump() + "\n";
                }

                if (command == "lock_tracking_parameters") {
                    requireAllowedFields(
                        parsed, {"command", "session_id", "owner_pid", "lease_ms"});
                    const std::string sessionId =
                        requireStringField(parsed, "session_id");
                    const std::uint64_t ownerPid =
                        requireUnsignedIntegerField(parsed, "owner_pid");
                    if (ownerPid > std::numeric_limits<std::uint32_t>::max()) {
                        throw std::runtime_error("owner_pid is too large");
                    }
                    const std::uint64_t lease =
                        requireUnsignedIntegerField(parsed, "lease_ms");
                    if (lease > static_cast<std::uint64_t>(
                                     std::numeric_limits<std::int64_t>::max())) {
                        throw std::runtime_error("lease_ms is too large");
                    }
                    const TrackingParametersLockOperationResult operation =
                        m_runtimeState.lockTrackingParameters(
                            sessionId, static_cast<std::uint32_t>(ownerPid),
                            static_cast<std::int64_t>(lease));
                    const auto snapshot = m_runtimeState.trackingConfig().snapshot();
                    const std::vector<ProtocolError> errors = operation.ok
                        ? std::vector<ProtocolError>{}
                        : std::vector<ProtocolError>{ProtocolError{
                              operation.errorCode, {}, {}, operation.error}};
                    return trackingParametersResponse(
                               m_runtimeState, operation.ok,
                               operation.ok ? "tracking parameters locked"
                                            : "tracking parameters lock rejected",
                               snapshot, {}, noResetScopes, errors, false,
                               &operation.lock)
                        .dump() + "\n";
                }

                const std::string sessionId =
                    requireStringField(parsed, "session_id");
                requireAllowedFields(parsed, {"command", "session_id"});
                const TrackingParametersLockOperationResult operation =
                    command == "heartbeat_tracking_parameters_lock"
                    ? m_runtimeState.heartbeatTrackingParametersLock(sessionId)
                    : m_runtimeState.unlockTrackingParameters(sessionId);
                const auto snapshot = m_runtimeState.trackingConfig().snapshot();
                const std::vector<ProtocolError> errors = operation.ok
                    ? std::vector<ProtocolError>{}
                    : std::vector<ProtocolError>{ProtocolError{
                          operation.errorCode, {}, {}, operation.error}};
                return trackingParametersResponse(
                           m_runtimeState, operation.ok,
                           operation.ok
                               ? (command == "heartbeat_tracking_parameters_lock"
                                      ? "tracking parameters lock renewed"
                                      : "tracking parameters unlocked")
                               : "tracking parameters lock operation rejected",
                           snapshot, {}, noResetScopes, errors, false,
                           &operation.lock)
                    .dump() + "\n";
            } catch (const std::exception &error) {
                const auto snapshot = m_runtimeState.trackingConfig().snapshot();
                return trackingParametersResponse(
                           m_runtimeState, false, "invalid tracking parameter request",
                           snapshot, {}, {},
                           {ProtocolError{"invalid_request", {}, {}, error.what()}},
                           false)
                    .dump() + "\n";
            }
        }

        if (command == "pause") {
            requireAllowedFields(parsed, {"command"});
            m_runtimeState.setPaused(true);
            m_runtimeState.clearLastError();
            return buildStatusResponse(true, "paused");
        }
        if (command == "resume") {
            requireAllowedFields(parsed, {"command"});
            m_runtimeState.setPaused(false);
            m_runtimeState.clearLastError();
            return buildStatusResponse(true, "resumed");
        }
        if (command == "set_target") {
            requireAllowedFields(parsed, {"command", "value"});
            const std::string value = requireStringField(parsed, "value");
            if (!m_runtimeState.setTarget(value)) {
                throw std::runtime_error("unknown target: " + value);
            }
            m_runtimeState.clearLastError();
            return buildStatusResponse(true, "target updated");
        }
        if (command == "set_configuration_applying") {
            requireAllowedFields(parsed, {"command", "value"});
            const bool applying = requireBooleanField(parsed, "value");
            const bool accepted = m_runtimeState.setConfigurationApplying(applying);
            return buildStatusResponse(accepted, accepted ? "configuration protection updated" : "configuration protected");
        }
        if (command == "set_hotkey_recording") {
            requireAllowedFields(parsed, {"command", "value"});
            const bool recording = requireBooleanField(parsed, "value");
            const bool accepted = m_runtimeState.setHotkeyRecording(recording);
            return buildStatusResponse(accepted, accepted ? "hotkey recording updated" : "hotkey recording protected");
        }
        if (command == "set_hotkey_voice_enabled") {
            requireAllowedFields(parsed, {"command", "value"});
            const bool enabled = requireBooleanField(parsed, "value");
            std::string error;
            if (!m_runtimeState.configureHotkeyVoice(enabled, &error)) return buildStatusResponse(false, error);
            return buildStatusResponse(true, "hotkey voice configured");
        }
        if (command == "configure_key_tracking") {
            requireAllowedFields(parsed, {"command", "enabled", "trigger", "hotkeys", "base_revision"});
            const bool enabled = requireBooleanField(parsed, "enabled");
            const auto baseRevision = requireUnsignedIntegerField(parsed, "base_revision");
            const std::string trigger = requireStringField(parsed, "trigger");
            std::optional<HotkeyBindings> bindings;
            if (parsed.contains("hotkeys")) {
                const auto &keys = parsed.at("hotkeys");
                if (!keys.is_object()) throw std::runtime_error("HOTKEY_CONFLICT");
                requireAllowedFields(keys, {"pause", "resume", "ct_head", "t_head", "head_body_adaptive", "key_tracking_toggle"});
                bindings = HotkeyBindings{requireStringField(keys, "pause"), requireStringField(keys, "resume"),
                    requireStringField(keys, "ct_head"), requireStringField(keys, "t_head"),
                    requireStringField(keys, "head_body_adaptive"), trigger,
                    keys.contains("key_tracking_toggle") ? requireStringField(keys, "key_tracking_toggle")
                        : m_runtimeState.getHotkeyBindings().keyTrackingToggle};
            }
            std::string error;
            if (!m_runtimeState.configureKeyTracking(enabled, trigger, &error, bindings ? &*bindings : nullptr, baseRevision))
                return buildStatusResponse(false, error);
            return buildStatusResponse(true, "key tracking configured");
        }
        if (command == "set_hotkey_pause" ||
            command == "set_hotkey_resume" ||
            command == "set_hotkey_ct_head" ||
            command == "set_hotkey_t_head" ||
            command == "set_hotkey_head_body_adaptive" ||
            command == "set_hotkey_key_tracking_toggle") {
            requireAllowedFields(parsed, {"command", "value"});
            const std::string value = requireStringField(parsed, "value");
            HotkeyAction action = HotkeyAction::Pause;
            if (command == "set_hotkey_resume") {
                action = HotkeyAction::Resume;
            } else if (command == "set_hotkey_ct_head") {
                action = HotkeyAction::SelectCtHead;
            } else if (command == "set_hotkey_t_head") {
                action = HotkeyAction::SelectTHead;
            } else if (command == "set_hotkey_head_body_adaptive") {
                action = HotkeyAction::ToggleHeadBodyAdaptive;
            } else if (command == "set_hotkey_key_tracking_toggle") {
                action = HotkeyAction::ToggleKeyTracking;
            }
            std::string error;
            if (!m_runtimeState.setHotkeyBinding(action, value, &error)) {
                throw std::runtime_error("invalid hotkey: " + error);
            }
            m_runtimeState.clearLastError();
            return buildStatusResponse(true, "hotkey updated");
        }
        if (command == "set_game_sensitivity") {
            requireAllowedFields(parsed, {"command", "value"});
            const float value = static_cast<float>(
                requireFiniteNumberField(parsed, "value"));
            if (!m_runtimeState.setGameSensitivity(value)) {
                throw std::runtime_error("invalid game sensitivity");
            }
            m_runtimeState.clearLastError();
            return buildStatusResponse(true, "game sensitivity updated");
        }
        if (command == "set_tracking_strength") {
            requireAllowedFields(parsed, {"command", "value"});
            const float value = static_cast<float>(
                requireFiniteNumberField(parsed, "value"));
            if (!m_runtimeState.setTrackingStrength(value)) {
                throw std::runtime_error(
                    "tracking strength must be between 0.50 and 1.50");
            }
            m_runtimeState.clearLastError();
            return buildStatusResponse(true, "tracking strength updated");
        }
        if (command == "set_preview_enabled") {
            requireAllowedFields(parsed, {"command", "value"});
            m_runtimeState.setPreviewEnabled(
                requireBooleanField(parsed, "value"));
            m_runtimeState.clearLastError();
            return buildStatusResponse(true, "preview state updated");
        }
        if (command == "set_preview_show_detections" ||
            command == "set_preview_show_active_track" ||
            command == "set_preview_show_raw_aim" ||
            command == "set_preview_show_estimated_aim" ||
            command == "set_preview_show_predicted_aim" ||
            command == "set_preview_show_acquisition_range" ||
            command == "set_preview_show_performance" ||
            command == "set_preview_show_benchmark_timestamp") {
            requireAllowedFields(parsed, {"command", "value"});
            const bool value = requireBooleanField(parsed, "value");
            bool DebugPreviewSettings::*option = &DebugPreviewSettings::showDetections;
            if (command == "set_preview_show_active_track") {
                option = &DebugPreviewSettings::showActiveTrack;
            } else if (command == "set_preview_show_raw_aim") {
                option = &DebugPreviewSettings::showRawAimVector;
            } else if (command == "set_preview_show_estimated_aim") {
                option = &DebugPreviewSettings::showEstimatedAimVector;
            } else if (command == "set_preview_show_predicted_aim") {
                option = &DebugPreviewSettings::showPredictedAimVector;
            } else if (command == "set_preview_show_acquisition_range") {
                option = &DebugPreviewSettings::showAcquisitionRange;
            } else if (command == "set_preview_show_performance") {
                option = &DebugPreviewSettings::showPerformance;
            } else if (command == "set_preview_show_benchmark_timestamp") {
                option = &DebugPreviewSettings::showBenchmarkTimestamp;
            }
            m_runtimeState.setPreviewOption(option, value);
            m_runtimeState.clearLastError();
            return buildStatusResponse(true, "preview display option updated");
        }
        if (command == "shutdown") {
            requireAllowedFields(parsed, {"command"});
            m_runtimeState.requestShutdown();
            m_runtimeState.clearLastError();
            return buildStatusResponse(true, "shutdown requested");
        }
        if (command == "get_status") {
            requireAllowedFields(parsed, {"command"});
            return buildStatusResponse(true, "status");
        }
        if (command == "start_tracking_trace") {
            requireAllowedFields(parsed, {"command"});
            const TrackingTraceSessionInfo session =
                m_runtimeState.startTrackingTraceSession();
            std::ostringstream oss;
            oss << "{\"ok\":true,\"message\":\"tracking trace started\""
                << ",\"session_id\":" << session.sessionId
                << ",\"remaining_count\":0,\"dropped_count\":0"
                << ",\"recording\":true,\"stop_flushed\":true}\n";
            return oss.str();
        }
        if (command == "stop_tracking_trace") {
            requireAllowedFields(parsed, {"command"});
            const TrackingTraceSessionInfo session =
                m_runtimeState.stopTrackingTraceSession(
                    std::chrono::milliseconds(100));
            std::ostringstream oss;
            oss << "{\"ok\":true,\"message\":\"tracking trace stopped\""
                << ",\"session_id\":" << session.sessionId
                << ",\"remaining_count\":" << session.remainingCount
                << ",\"dropped_count\":" << session.droppedCount
                << ",\"recording\":false,\"stop_flushed\":"
                << (session.stopFlushed ? "true" : "false") << "}\n";
            return oss.str();
        }
        if (command == "drain_tracking_trace") {
            requireAllowedFields(parsed, {"command"});
            return buildTrackingTraceResponse(1024);
        }
        if (command == "drain_acquisition_trace") {
            requireAllowedFields(parsed, {"command"});
            return buildAcquisitionTraceResponse(1024);
        }
        if (command == "drain_raw_input_trace") {
            requireAllowedFields(parsed, {"command"});
            return buildRawInputTraceResponse(2048);
        }

        throw std::runtime_error("unsupported command: " + command);
    } catch (const std::exception &ex) {
        m_runtimeState.setLastError(ex.what());
        return buildStatusResponse(false, ex.what());
    }
}

void ControlServer::run() {
    std::cout << "ControlServer: listening on 127.0.0.1:" << boundPort() << std::endl;
    std::string failureReason;
    std::optional<std::int64_t> socketFailure;

    while (m_running.load(std::memory_order_acquire) &&
           !m_runtimeState.isShutdownRequested()) {
        m_runtimeState.expireTrackingParametersLock();
        const uintptr_t storedSocket = m_listenSocket.load(std::memory_order_acquire);
        if (storedSocket == INVALID_SOCKET_VALUE) break;
        const SOCKET listenSocket = static_cast<SOCKET>(storedSocket);

        fd_set readSet;
        FD_ZERO(&readSet);
        FD_SET(listenSocket, &readSet);
        timeval timeout{};
        timeout.tv_usec = 200000;

        const int selectResult = select(0, &readSet, nullptr, nullptr, &timeout);
        if (!m_running.load(std::memory_order_acquire)) break;
        if (selectResult == 0) continue;
        if (selectResult == SOCKET_ERROR) {
            if (!m_expectedStop.load(std::memory_order_acquire)) {
                socketFailure = WSAGetLastError();
                failureReason = "CORE_CONTROL_SERVER_FAILED";
            }
            break;
        }

        sockaddr_in clientAddress{};
        int clientAddressLength = sizeof(clientAddress);
        const SOCKET clientSocket = accept(listenSocket,
                                           reinterpret_cast<sockaddr *>(&clientAddress),
                                           &clientAddressLength);
        if (clientSocket == INVALID_SOCKET) {
            if (!m_expectedStop.load(std::memory_order_acquire)) {
                socketFailure = WSAGetLastError();
                failureReason = "CORE_CONTROL_SERVER_FAILED";
                break;
            }
            continue;
        }

        constexpr int timeoutMs = 500;
        setsockopt(clientSocket, SOL_SOCKET, SO_RCVTIMEO,
                   reinterpret_cast<const char *>(&timeoutMs), sizeof(timeoutMs));
        setsockopt(clientSocket, SOL_SOCKET, SO_SNDTIMEO,
                   reinterpret_cast<const char *>(&timeoutMs), sizeof(timeoutMs));

        std::string request;
        char buffer[BUFFER_SIZE];
        bool requestTooLarge = false;
        while (request.find('\n') == std::string::npos) {
            const int received = recv(clientSocket, buffer, BUFFER_SIZE, 0);
            if (received <= 0) break;
            request.append(buffer, static_cast<size_t>(received));
            if (request.size() > MAX_REQUEST_SIZE) {
                requestTooLarge = true;
                break;
            }
        }

        std::string response;
        if (requestTooLarge) {
            response = m_instance ? handleRequest(request) : buildStatusResponse(false, "request exceeds size limit");
        } else {
            request = trim(request);
            if (request.empty() && !m_instance) request = "{\"command\":\"get_status\"}";
            response = handleRequest(request);
        }

        (void)sendAll(clientSocket, response);
        shutdown(clientSocket, SD_BOTH);
        closesocket(clientSocket);
    }

    m_running.store(false, std::memory_order_release);
    const bool unexpectedExit =
        !m_expectedStop.load(std::memory_order_acquire) &&
        !m_runtimeState.isShutdownRequested();
    m_boundPort.store(0, std::memory_order_release);
    if (unexpectedExit) {
        if (failureReason.empty()) {
            failureReason = "control server thread exited unexpectedly";
        }
        aime::runtime::ErrorEvent event;
        event.module = aime::runtime::ErrorModule::Control; event.stage = aime::runtime::ErrorStage::Connect;
        event.code = "CORE_CONTROL_SERVER_FAILED";
        if (socketFailure) { event.native_domain = aime::runtime::NativeErrorDomain::Socket; event.native_value = socketFailure; }
        m_runtimeState.reportRuntimeFailure(std::move(event));
    }
}
