/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "ControlClient.hpp"
#include "SettingsStore.hpp"
#include "../models/ParameterEditModel.hpp"
#include <QThreadPool>
#include <QPointer>
#include <QTimer>
#include <chrono>
#include <atomic>
#include <memory>
#include <utility>

namespace aime::desktop {
class ProfileCoordinator final : public QObject {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(ProfileCoordinator)
public:
    enum class State { Loading, Idle, Refreshing, Preparing, Guarding, Applying, Confirming, Basics, RollingBack, Releasing, Saving, AppliedUnsaved, DraftUnsaved, Conflict, RecoveryRequired };
    Q_ENUM(State)
    explicit ProfileCoordinator(ParameterEditModel &model, const aimer::TrackingConfig &config,
        QObject *parent = nullptr, storage::WriteObserver observer = {});
    ~ProfileCoordinator() override;
    void bind(ControlClient &client, const runtime::RuntimeContext &context);
    bool applyDraft();
    bool applyDraftAndPreferences(const QByteArray &values);
    bool applySingleParameter(std::string_view name, aimer::TrackingParameterValue value);
    bool applyPreferences(const QByteArray &values);
    bool saveBenchmarkDraft(const QByteArray &draft);
    bool restoreSaved();
    bool importV1(const runtime::fs::path &settingsFile);
    bool importTrackingDraft(const runtime::fs::path &profileFile);
    bool cancelTrackingImport();
    bool restoreTrackingDefaults();
    bool exportSavedProfile(const runtime::fs::path &destination);
    bool retrySave();
    bool configureStartup(const runtime::RuntimeContext &context);
    bool adoptDefaultConfiguration();
    [[nodiscard]] State state() const;
    [[nodiscard]] bool isBusy() const;
    [[nodiscard]] bool isLoaded() const;
    [[nodiscard]] bool canApply() const;
    [[nodiscard]] bool canRetrySave() const;
    [[nodiscard]] bool canRestoreSaved() const;
    [[nodiscard]] bool canResume() const;
    [[nodiscard]] bool canAdoptDefaultConfiguration() const;
    [[nodiscard]] bool needsDefaultConfigurationChoice() const;
    [[nodiscard]] bool canImport() const;
    [[nodiscard]] bool canLoadTrackingDraft() const;
    [[nodiscard]] bool canCancelTrackingImport() const;
    [[nodiscard]] bool canExportSavedProfile() const;
    [[nodiscard]] QByteArray preferences() const;
    [[nodiscard]] QString stateText() const;
signals:
    void errorOccurred(const QString &code, const QString &stage);
    void changed();
    void loaded(bool valid);
    void startupFinished(bool confirmed);
    void profileConverted(const QString &identity);
    void trackingProfileExported(const QString &path, const QString &documentSha256);
    void trackingDraftLoaded(const QString &path);
    void trackingImportCancelled();
private:
    enum class FileJob { Load, Prepare, Save, Import, BenchmarkDraft, TrackingImport, Export };
    struct FileResult {
        std::optional<CommittedSettings> settings = std::nullopt;
        std::optional<ProfileReference> reference = std::nullopt;
        aimer::TrackingConfig::Values values;
        QByteArray parameters;
        QString error;
        QString notice;
        QString load_notice;
        std::string profile_document;
        std::string preferences;
    };
    void requireThread() const;
    bool begin(const aimer::TrackingConfig::Values &values, const std::string &preferences, bool basics,
        const std::string &profileDocument = {});
    bool applyValues(const aimer::TrackingConfig::Values &values);
    void files(FileJob job);
    void fileFinished(const FileResult &result);
    void ack(const QString &command, const QByteArray &response, bool accepted);
    void parameters(const QByteArray &response);
    void status(const QByteArray &response);
    void sendBasic();
    bool matchingRuntime() const;
    bool matchingPreferences(const QByteArray &response) const;
    void fail(const QString &code, State state = State::Conflict);
    void transition(State state);
    ParameterEditModel &model_;
    const aimer::TrackingConfig &config_;
    storage::WriteObserver observer_;
    QPointer<ControlClient> client_;
    std::optional<runtime::RuntimeContext> context_ = std::nullopt;
    QThreadPool *pool_;
    bool file_running_ = false;
    std::shared_ptr<std::atomic_bool> file_cancelled_;
    QTimer *deadline_;
    FileJob file_job_ = FileJob::Load;
    State file_return_state_ = State::Idle;
    State state_ = State::Loading;
    bool loaded_ = false;
    bool startup_ = false;
    bool default_adoption_ = false;
    bool apply_basics_ = false;
    bool saving_confirmed_ = false;
    bool snapshot_confirmed_ = false;
    bool basic_uncertain_ = false;
    bool configuration_guarded_ = false;
    bool configuration_uncertain_ = false;
    bool restoring_basics_ = false;
    bool mutation_started_ = false;
    QString rollback_error_;
    std::string original_preferences_;
    bool post_save_ = false;
    int basic_index_ = 0;
    QString error_;
    QString notice_;
    QString load_notice_;
    runtime::fs::path import_file_;
    std::string imported_document_;
    QString instance_;
    std::optional<std::pair<std::string, aimer::TrackingParameterValue>> quick_change_ = std::nullopt;
    std::chrono::steady_clock::time_point quick_refresh_started_ = {};
    std::uint64_t base_revision_ = 0;
    std::uint64_t expected_revision_ = 0;
    std::optional<CommittedSettings> saved_ = std::nullopt;
    aimer::TrackingConfig::Values saved_values_;
    aimer::TrackingConfig::Values submitted_;
    aimer::TrackingConfig::Values original_;
    std::optional<ProfileReference> prepared_ = std::nullopt;
    QByteArray parameters_;
    std::string preferences_;
    std::string submitted_preferences_;
};
}
