/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once

#include "../../include/TrackingConfig.hpp"
#include <QObject>
#include <QByteArray>
#include <QString>
#include <QStringList>
#include <optional>
#include <set>
#include <map>

namespace aime::desktop {
using aimer::TrackingConfig;
using aimer::TrackingConfigErrorCode;
using aimer::TrackingConfigValidationResult;
using aimer::TrackingParameterDefinition;
using aimer::TrackingParameterModuleDefinition;
using aimer::TrackingParameterType;
using aimer::TrackingParameterValue;

class ParameterEditModel final : public QObject {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(ParameterEditModel)
public:
    explicit ParameterEditModel(TrackingConfig &config, QObject *parent = nullptr);

    [[nodiscard]] const std::vector<TrackingParameterDefinition> &definitions() const;
    [[nodiscard]] const std::vector<TrackingParameterModuleDefinition> &modules() const;
    [[nodiscard]] const TrackingParameterValue *baseValue(std::string_view name) const;
    [[nodiscard]] const TrackingParameterValue *currentValue(std::string_view name) const;
    [[nodiscard]] const TrackingParameterValue *draftValue(std::string_view name) const;
    [[nodiscard]] bool hasRuntimeSnapshot() const;
    [[nodiscard]] bool runtimeConnected() const;
    [[nodiscard]] bool runtimeLocked() const;
    [[nodiscard]] bool hasActiveEditor() const;
    [[nodiscard]] const TrackingConfig::Values &draftValues() const;
    [[nodiscard]] const TrackingConfig::Values *currentValues() const;
    void setRuntimeConnected(bool connected);
    bool acceptRuntimeResponse(const QByteArray &response, const QString &expectedInstanceId);
    [[nodiscard]] bool isDirty(std::string_view name) const;
    [[nodiscard]] bool isReadOnly(std::string_view name) const;
    [[nodiscard]] bool isConflicted(std::string_view name) const;
    [[nodiscard]] bool hasConflicts() const;
    [[nodiscard]] int dirtyCount() const;
    [[nodiscard]] bool hasDraft() const;
    [[nodiscard]] QStringList dirtyNames() const;
    [[nodiscard]] QString baseInstanceId() const;
    [[nodiscard]] QString currentInstanceId() const;
    [[nodiscard]] std::optional<std::uint64_t> baseRevision() const;
    [[nodiscard]] std::optional<std::uint64_t> currentRevision() const;
    [[nodiscard]] TrackingConfigValidationResult validateDraft() const;
    [[nodiscard]] QString valueText(std::string_view name, const TrackingParameterValue &value) const;
    [[nodiscard]] QString invalidText(std::string_view name) const;
    [[nodiscard]] bool hasInvalidText(std::string_view name) const;
    void setInvalidText(std::string_view name, const QString &text);
    bool beginEditing(std::string_view name);
    void endEditing(std::string_view name);

    bool setDraftValue(std::string_view name, TrackingParameterValue value);
    bool loadSavedDraft(const TrackingConfig::Values &values, bool explicitDraft = false);
    bool updateRuntimeSnapshot(const QString &instanceId, std::uint64_t revision,
                               const TrackingConfig::Values &values);
    bool acknowledgeApplied(const QString &instanceId, std::uint64_t revision,
                            const TrackingConfig::Values &submittedValues);
    void discardDraft();

signals:
    void refreshRequested();
    void changed();
    void editRejected(const QString &parameter, const QString &reason);
    void editAccepted();

private:
    void requireThread() const;
    void updateDirtyState();
    [[nodiscard]] bool hasRevisionConflict() const;
    [[nodiscard]] const TrackingParameterDefinition *findDefinition(std::string_view name) const;
    [[nodiscard]] QString errorText(const TrackingConfigValidationResult &result) const;

    TrackingConfig &config_;
    TrackingConfig::Values base_values_;
    TrackingConfig::Values draft_values_;
    std::optional<TrackingConfig::Values> current_values_ = std::nullopt;
    bool runtime_connected_ = false;
    bool runtime_locked_ = false;
    bool explicit_draft_ = false;
    std::set<std::string, std::less<>> dirty_names_;
    std::set<std::string, std::less<>> editing_names_;
    std::map<std::string, QString, std::less<>> invalid_text_;
    QString base_instance_id_;
    QString current_instance_id_;
    std::optional<std::uint64_t> base_revision_ = std::nullopt;
    std::optional<std::uint64_t> current_revision_ = std::nullopt;
};
}
