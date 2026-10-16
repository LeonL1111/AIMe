/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "ParameterEditModel.hpp"
#include "ProfileCodec.hpp"
#include "JsonSupport.hpp"
#include "CoreInstance.hpp"
#include <QThread>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace aime::desktop {
namespace {
QString fromUtf8(const std::string &value) {
    return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}

bool hasInvalidDraftError(const TrackingConfigValidationResult &validation) {
    return std::any_of(validation.errors.cbegin(), validation.errors.cend(), [](const auto &error) {
        return error.code != TrackingConfigErrorCode::ConstraintViolation;
    });
}
}

ParameterEditModel::ParameterEditModel(TrackingConfig &config, QObject *parent)
    : QObject(parent), config_(config), base_values_(config.defaultValues()), draft_values_(base_values_) {}

void ParameterEditModel::requireThread() const {
    if (QThread::currentThread() != thread())
        throw std::runtime_error("PARAMETER_MODEL_THREAD");
}

const std::vector<TrackingParameterDefinition> &ParameterEditModel::definitions() const {
    requireThread();
    return config_.definitions();
}

const std::vector<TrackingParameterModuleDefinition> &ParameterEditModel::modules() const {
    requireThread();
    return config_.modules();
}

const TrackingParameterDefinition *ParameterEditModel::findDefinition(const std::string_view name) const {
    const auto &all = config_.definitions();
    const auto found = std::find_if(all.cbegin(), all.cend(), [name](const auto &definition) {
        return definition.name == name;
    });
    return found == all.cend() ? nullptr : &*found;
}

const TrackingParameterValue *ParameterEditModel::baseValue(const std::string_view name) const {
    requireThread();
    const auto found = base_values_.find(name);
    return found == base_values_.cend() ? nullptr : &found->second;
}

const TrackingParameterValue *ParameterEditModel::currentValue(const std::string_view name) const {
    requireThread();
    if (!current_values_) return nullptr;
    const auto found = current_values_->find(name);
    return found == current_values_->cend() ? nullptr : &found->second;
}

const TrackingParameterValue *ParameterEditModel::draftValue(const std::string_view name) const {
    requireThread();
    const auto found = draft_values_.find(name);
    return found == draft_values_.cend() ? nullptr : &found->second;
}

bool ParameterEditModel::hasRuntimeSnapshot() const {
    requireThread();
    return current_values_.has_value();
}

bool ParameterEditModel::runtimeConnected() const {
    requireThread();
    return runtime_connected_;
}
bool ParameterEditModel::runtimeLocked() const { requireThread(); return runtime_locked_; }
bool ParameterEditModel::hasActiveEditor() const { requireThread(); return !editing_names_.empty(); }
const TrackingConfig::Values &ParameterEditModel::draftValues() const { requireThread(); return draft_values_; }
const TrackingConfig::Values *ParameterEditModel::currentValues() const {
    requireThread(); return current_values_ ? &*current_values_ : nullptr;
}

void ParameterEditModel::setRuntimeConnected(const bool connected) {
    requireThread();
    if (runtime_connected_ == connected) return;
    runtime_connected_ = connected;
    emit changed();
}

bool ParameterEditModel::acceptRuntimeResponse(const QByteArray &response, const QString &expectedInstanceId) {
    requireThread();
    try {
        const auto document = runtime::detail::objectFromJson(response.toStdString(), "PARAMETER");
        if (document.at("ok") != true || document.at("instance_id") != expectedInstanceId.toStdString()
                || document.at("protocol_schema").get<std::string>() != runtime::controlProtocolSchema
                || !document.at("revision").is_number_unsigned()
                || document.at("manifest_sha256") != config_.snapshot()->manifestSha256()
                || !document.at("locked").is_boolean()) throw std::invalid_argument("invalid parameter snapshot");
        const auto values = aimer::ProfileCodec::decodeParameters(document.at("parameters").dump(), config_);
        if (document.at("profile_sha256") != config_.profileSha256(values))
            throw std::invalid_argument("parameter snapshot hash mismatch");
        const auto previousLock = runtime_locked_;
        runtime_locked_ = document.at("locked").get<bool>();
        if (updateRuntimeSnapshot(expectedInstanceId, document.at("revision").get<std::uint64_t>(), values)) return true;
        runtime_locked_ = previousLock;
        return false;
    } catch (const std::exception &) {
        emit editRejected({}, tr("Core 参数快照校验失败，保留已有草稿"));
        return false;
    }
}

bool ParameterEditModel::isDirty(const std::string_view name) const {
    requireThread();
    return dirty_names_.contains(name) || invalid_text_.contains(name);
}

bool ParameterEditModel::isReadOnly(const std::string_view name) const {
    requireThread();
    const auto *definition = findDefinition(name);
    return definition && definition->readOnly;
}

bool ParameterEditModel::isConflicted(const std::string_view name) const {
    requireThread();
    const auto current = currentValue(name);
    const auto draft = draftValue(name);
    return (isDirty(name) || (explicit_draft_ && current && draft && *current != *draft)) && hasRevisionConflict();
}

bool ParameterEditModel::hasConflicts() const {
    requireThread();
    return hasDraft() && hasRevisionConflict();
}

bool ParameterEditModel::hasRevisionConflict() const {
    if (!current_values_) return false;
    return !base_revision_ || !current_revision_ ||
        base_instance_id_.isEmpty() || base_instance_id_ != current_instance_id_ ||
        *base_revision_ != *current_revision_;
}

int ParameterEditModel::dirtyCount() const {
    requireThread();
    return dirtyNames().size();
}
bool ParameterEditModel::hasDraft() const {
    requireThread();
    return explicit_draft_ || dirtyCount() != 0;
}

QStringList ParameterEditModel::dirtyNames() const {
    requireThread();
    QStringList result;
    result.reserve(static_cast<qsizetype>(dirty_names_.size()));
    for (const auto &definition : config_.definitions())
        if (isDirty(definition.name)) result.push_back(fromUtf8(definition.name));
    return result;
}

QString ParameterEditModel::baseInstanceId() const {
    requireThread();
    return base_instance_id_;
}

QString ParameterEditModel::currentInstanceId() const {
    requireThread();
    return current_instance_id_;
}

std::optional<std::uint64_t> ParameterEditModel::baseRevision() const {
    requireThread();
    return base_revision_;
}

std::optional<std::uint64_t> ParameterEditModel::currentRevision() const {
    requireThread();
    return current_revision_;
}

TrackingConfigValidationResult ParameterEditModel::validateDraft() const {
    requireThread();
    auto result = config_.validate(draft_values_);
    for (const auto &[name, text] : invalid_text_) {
        static_cast<void>(text);
        result.errors.push_back({TrackingConfigErrorCode::TypeMismatch, name, {}, "参数文本无效"});
    }
    return result;
}

QString ParameterEditModel::valueText(const std::string_view name, const TrackingParameterValue &value) const {
    requireThread();
    return fromUtf8(config_.parameterText(name, value));
}

QString ParameterEditModel::invalidText(const std::string_view name) const {
    requireThread();
    const auto entry = invalid_text_.find(name);
    return entry == invalid_text_.end() ? QString{} : entry->second;
}

bool ParameterEditModel::hasInvalidText(const std::string_view name) const {
    requireThread();
    return invalid_text_.contains(name);
}

void ParameterEditModel::setInvalidText(const std::string_view name, const QString &text) {
    requireThread();
    const auto *definition = findDefinition(name);
    if (!definition || definition->readOnly) return;
    invalid_text_[definition->name] = text.left(128);
    emit changed();
}

bool ParameterEditModel::beginEditing(const std::string_view name) {
    requireThread();
    const auto *definition = findDefinition(name);
    if (!definition || definition->readOnly) return false;
    if (editing_names_.insert(definition->name).second) emit changed();
    return true;
}

void ParameterEditModel::endEditing(const std::string_view name) {
    requireThread();
    const bool removed = editing_names_.erase(std::string(name)) != 0;
    if (editing_names_.empty() && !hasDraft() && current_values_) {
        discardDraft();
    } else if (removed) emit changed();
}

QString ParameterEditModel::errorText(const TrackingConfigValidationResult &result) const {
    if (result.errors.empty()) return {};
    if (std::any_of(result.errors.cbegin(), result.errors.cend(), [](const auto &error) {
            return error.code == TrackingConfigErrorCode::OutOfRange;
        })) return tr("值超出允许范围");
    if (std::any_of(result.errors.cbegin(), result.errors.cend(), [](const auto &error) {
            return error.code == TrackingConfigErrorCode::TypeMismatch ||
                error.code == TrackingConfigErrorCode::NonFiniteValue;
        })) return tr("值的类型或格式无效");
    if (std::any_of(result.errors.cbegin(), result.errors.cend(), [](const auto &error) {
            return error.code == TrackingConfigErrorCode::ReadOnlyChanged;
        })) return tr("只读参数不能修改");
    return tr("参数组合暂不符合约束");
}

bool ParameterEditModel::setDraftValue(const std::string_view name,
                                       TrackingParameterValue value) {
    requireThread();
    const auto *definition = findDefinition(name);
    if (!definition) {
        emit editRejected(fromUtf8(std::string(name)), tr("未知参数"));
        return false;
    }
    if (definition->readOnly) {
        emit editRejected(fromUtf8(definition->name), tr("只读参数不能修改"));
        return false;
    }
    const auto expectedIndex = definition->type == TrackingParameterType::Boolean ? 0U :
        definition->type == TrackingParameterType::Integer ? 1U : 2U;
    if (value.index() != expectedIndex) {
        emit editRejected(fromUtf8(definition->name), tr("值的类型无效"));
        return false;
    }
    if (definition->type == TrackingParameterType::Float &&
        !std::isfinite(std::get<double>(value))) {
        emit editRejected(fromUtf8(definition->name), tr("浮点数必须为有限值"));
        return false;
    }

    auto candidate = draft_values_;
    candidate[definition->name] = std::move(value);
    try {
        config_.recalculateDerivedValues(candidate);
    } catch (const std::exception &) {
        emit editRejected(fromUtf8(definition->name), tr("派生参数计算失败"));
        return false;
    }
    const auto validation = config_.validate(candidate);
    if (hasInvalidDraftError(validation)) {
        emit editRejected(fromUtf8(definition->name), errorText(validation));
        return false;
    }
    draft_values_.swap(candidate);
    invalid_text_.erase(definition->name);
    updateDirtyState();
    emit editAccepted();
    emit changed();
    return true;
}

bool ParameterEditModel::updateRuntimeSnapshot(const QString &instanceId,
                                               const std::uint64_t revision,
                                               const TrackingConfig::Values &values) {
    requireThread();
    if (instanceId.trimmed().isEmpty() || instanceId.size() > 128 || revision == 0) {
        emit editRejected({}, tr("Core 实例标识缺失"));
        return false;
    }
    if (!config_.validate(values).ok()) {
        emit editRejected({}, tr("Core 参数快照无效"));
        return false;
    }
    const bool sameInstance = instanceId == current_instance_id_;
    if (sameInstance && current_revision_ && revision < *current_revision_) {
        emit editRejected({}, tr("已忽略较旧的 Core 参数快照"));
        return false;
    }
    if (sameInstance && current_revision_ && revision == *current_revision_ &&
        current_values_ && *current_values_ != values) {
        emit editRejected({}, tr("相同 Core 版本不能包含不同参数值"));
        return false;
    }

    current_values_ = values;
    runtime_connected_ = true;
    current_instance_id_ = instanceId;
    current_revision_ = revision;
    // A dirty draft belongs to its complete base snapshot, never a mix of revisions.
    if (!hasDraft() && editing_names_.empty()) {
        base_values_ = values;
        draft_values_ = values;
        base_instance_id_ = instanceId;
        base_revision_ = revision;
    }
    emit changed();
    return true;
}

bool ParameterEditModel::loadSavedDraft(const TrackingConfig::Values &values, const bool explicitDraft) {
    requireThread();
    if (hasDraft() || hasActiveEditor() || !invalid_text_.empty() || !config_.validate(values).ok()) return false;
    draft_values_ = values;
    explicit_draft_ = explicitDraft;
    updateDirtyState();
    emit changed();
    return true;
}
bool ParameterEditModel::acknowledgeApplied(const QString &instanceId, const std::uint64_t revision,
                                           const TrackingConfig::Values &submittedValues) {
    requireThread();
    if (!runtime_connected_ || instanceId != current_instance_id_ || revision == 0
            || !config_.validate(submittedValues).ok() || !current_revision_ || revision < *current_revision_
            || (revision == *current_revision_ && current_values_ && *current_values_ != submittedValues)) return false;
    current_values_ = submittedValues;
    current_revision_ = revision;
    // Rebase onto the acknowledged submission while retaining edits made during the request.
    base_values_ = submittedValues;
    explicit_draft_ = false;
    base_revision_ = revision;
    base_instance_id_ = instanceId;
    updateDirtyState();
    if (dirtyCount() == 0) emit editAccepted();
    emit changed();
    return true;
}
void ParameterEditModel::discardDraft() {
    requireThread();
    explicit_draft_ = false;
    if (current_values_) {
        base_values_ = *current_values_;
        draft_values_ = *current_values_;
        base_instance_id_ = current_instance_id_;
        base_revision_ = current_revision_;
    } else {
        draft_values_ = base_values_;
    }
    dirty_names_.clear();
    invalid_text_.clear();
    emit editAccepted();
    emit changed();
}

void ParameterEditModel::updateDirtyState() {
    dirty_names_.clear();
    for (const auto &definition : config_.definitions()) {
        if (draft_values_.at(definition.name) != base_values_.at(definition.name))
            dirty_names_.insert(definition.name);
    }
    if (!hasDraft() && editing_names_.empty() && current_values_) {
        base_values_ = *current_values_;
        draft_values_ = *current_values_;
        base_instance_id_ = current_instance_id_;
        base_revision_ = current_revision_;
    }
}
}
