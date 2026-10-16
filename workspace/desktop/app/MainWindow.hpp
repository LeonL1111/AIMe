/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include <QMainWindow>
#include <QPointer>
#include <QStringList>
#include "../models/ParameterEditModel.hpp"
#include "../models/RuntimeStateModel.hpp"
#include "../services/ErrorPresenter.hpp"
#include "../services/HotkeyCodec.hpp"
#include <array>
#include <optional>
#include <memory>
#include <string>
#include <utility>
namespace aime::runtime { class RuntimeLog; }
class QGridLayout;
class QLabel;
class QResizeEvent;
class QCloseEvent;
class QShowEvent;
class QTimer;
class QMessageBox;
class QDialog;
class QFileSystemWatcher;
class QVariant;
namespace aime::desktop {
class AppController;
class ControlClient;
class ProfileCoordinator;
class BenchmarkCoordinator;
class LogService;
class LogModel;
class LogFilterModel;
class DiagnosticService;
class HotkeyEditor;
class MainWindow final : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;
    void setDataLocation(const QString &path);
    void bindRuntime(ControlClient &client, const runtime::RuntimeContext &context, bool automaticPolling = true, const QString &contextFile = {}, const runtime::LoadOptions &options = {}, bool automaticConfiguration = true);
    RuntimeStateModel *runtimeState() noexcept;
    const RuntimeStateModel *runtimeState() const noexcept;
    ParameterEditModel *parameterEditModel() noexcept;
    const ParameterEditModel *parameterEditModel() const noexcept;
    std::chrono::milliseconds pollingInterval() const;
    std::chrono::milliseconds parameterPollingInterval() const;
protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void changeEvent(QEvent *event) override;
    bool nativeEvent(const QByteArray &eventType, void *message, qintptr *result) override;
private:
    void refreshTheme();
    void presentError(const QString &code, const QString &stage, const QString &request = {}, const QString &operation = {});
    void presentError(const PresentedError &error);
    std::optional<PresentedError> selectedDiagnosticError() const;
    void renderDiagnosticSelection();
    void showDiagnosticDetails();
    void renderInputBackend();
    void promptWindowsInput(const QString &eventId = {});
    void verifyCurrentInput();
    QPointer<QMessageBox> input_dialog_;
    QPointer<QDialog> input_verification_window_;
    QStringList input_failure_events_;
    QString pending_input_failure_;
    void exportDiagnostics(bool includeSelectedLogs);
    DiagnosticService *diagnostics_ = nullptr;
    QList<PresentedError> errors_;
    QString last_core_error_;
    void connectActions();
    void renderControls();
    void renderPreview();
    void renderHotkeys();
    void applyHotkeys();
    void cancelHotkeyDraft();
    bool hotkeyCaptureActive() const;
    bool hotkeyDraftActive() const;
    bool canEditHotkeys() const;
    void changePreview(const QString &command, bool enabled);
    void renderProfile();
    void finishCloseWait();
    void promptUnsavedClose();
    void promptBenchmarkClose();
    void cancelBenchmarkClose();
    bool trackingCloseDraftActive() const;
    bool canSaveTrackingCloseDraft() const;
    bool saveTrackingCloseDraft();
    QByteArray closeDraftPreferences() const;
    void configureStartup();
    void changePreference(const char *key, const QVariant &value);
    bool basicDraftActive(bool includeBodyHeight = true, bool includeAxes = true, bool requireValidInputs = true) const;
    void renderBodyHeight();
    bool body_height_dirty_ = false;
    std::optional<double> body_height_request_ = std::nullopt;
    std::optional<bool> head_body_request_ = std::nullopt;
    QString body_height_message_;
    void renderAxisControls();
    std::optional<std::pair<std::string, aimer::TrackingParameterValue>> axis_request_ = std::nullopt;
    QString axis_message_;
    void updateSummary();
    aimer::TrackingConfig parameter_config_;
    ParameterEditModel *parameter_edit_model_;
    void renderRuntime();
    void renderLogs();
    LogService *logs_ = nullptr;
    LogModel *log_model_ = nullptr;
    LogFilterModel *log_filter_ = nullptr;
    std::unique_ptr<runtime::RuntimeLog> log_writer_;
    QString desktop_instance_id_;
    QString diagnostic_export_summary_;
    QString log_error_;
    QString log_health_message_;
    bool log_following_ = true;
    void updatePollingBudget();
    void pollRuntime();
    RuntimeStateModel *state_;
    QPointer<ControlClient> client_;
    AppController *controller_ = nullptr;
    ProfileCoordinator *profiles_ = nullptr;
    BenchmarkCoordinator *benchmark_ = nullptr;
    bool startup_pending_ = false;
    bool hotkey_apply_pending_ = false;
    void renderFeaturePreferences();
    void finishHotkeyRecording();
    QPointer<HotkeyEditor> recording_editor_;
    QStringList recording_others_;
    QTimer *recording_timer_ = nullptr;
    bool recording_pending_ = false;
    bool recording_release_pending_ = false;
    std::optional<HotkeyValues> submitted_hotkeys_ = std::nullopt;
    QString hotkey_message_;
    bool startup_attempted_ = false;
    bool automatic_start_attempted_ = false;
    bool close_waiting_ = false;
    bool close_save_failed_ = false;
    bool close_save_pending_ = false;
    bool close_save_discarded_ = false;
    bool close_benchmark_pending_ = false;
    bool close_benchmark_stop_sent_ = false;
    bool close_benchmark_failed_ = false;
    QTimer *close_benchmark_deadline_ = nullptr;
    QPointer<QMessageBox> close_dialog_;
    bool close_requested_ = false;
    bool background_requested_ = false;
    std::optional<runtime::RuntimeContext> context_ = std::nullopt;
    bool closing_ = false;
    bool close_confirmed_ = false;
    QTimer *poll_timer_;
    QTimer *freshness_timer_;
    QTimer *parameter_timer_;
    QFileSystemWatcher *instance_watcher_;
    bool attaching_ = false;
    bool automatic_polling_ = false;
    QWidget *cards_ = nullptr;
    QGridLayout *cardLayout_ = nullptr;
    QLabel *compactSummary_ = nullptr;
    std::array<QWidget *, 4> statusCards_{};
    int columns_ = 0;
    bool initialPlacement_ = true;
};
}
