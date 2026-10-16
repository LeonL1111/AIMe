/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "ControlClient.hpp"
#include "WindowsChildProcess.hpp"
#include <QThreadPool>
#include <QPointer>
#include <QStringList>
#include <memory>
#include <optional>

namespace aime::desktop {
// The original ten user fields. Runtime/session identities never enter Settings.
struct BenchmarkConfiguration {
    QByteArray draft;
    QStringList arguments;
    int durationSeconds = 0;
};
class BenchmarkCoordinator final : public QObject {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(BenchmarkCoordinator)
public:
    explicit BenchmarkCoordinator(QObject *parent = nullptr);
    ~BenchmarkCoordinator() override;
    void bind(ControlClient &client, const runtime::RuntimeContext &context, const QString &contextFile,
        const runtime::LoadOptions &options = {});
    void setContext(const runtime::RuntimeContext &context);
    bool start(const QByteArray &draft);
    bool stop();
    void refresh();
    bool protectedSession() const noexcept;
    bool preparing() const noexcept;
    bool panelOwnedSession() const noexcept;
    bool canStop() const noexcept;
    bool canStart() const;
    QString startBlocker() const;
    QString stateText() const;
    QString outputPath() const;
    QByteArray sessionJson() const;
    [[nodiscard]] static BenchmarkConfiguration configuration(const QByteArray &draft);
    static void validateCapabilities(const QByteArray &capabilities, const QByteArray &samplesDefinition);
    static void validateRuntime(const QByteArray &status);
signals:
    void errorOccurred(const QString &code, const QString &stage, const QString &operationId);
    void changed();
    void protectionChanged(bool active);
    void reportReady(const QString &directory);
    void workerLogReady(const QString &sessionId);
private:
    struct FileResult {
        std::optional<ChildProcessLaunch> launch = std::nullopt;
        QByteArray session;
        QString id;
        QString error;
        QString versions;
        runtime::fs::path output;
        runtime::fs::path sessionRoot;
        std::optional<WindowsChildProcess> process = std::nullopt;
        std::uint64_t generation = 0;
    };
    void protect(bool value);
    void capabilities(const QByteArray &response);
    void prepare();
    void readSession(bool requestStop);
    void finished(FileResult result, bool launching);
    void fail(const QString &code);
    QPointer<ControlClient> client_;
    std::optional<runtime::RuntimeContext> context_ = std::nullopt;
    QString context_file_;
    runtime::LoadOptions options_;
    QThreadPool *pool_;
    QTimer *timer_;
    QTimer *deadline_;
    QTimer *stop_deadline_;
    BenchmarkConfiguration configuration_;
    QByteArray capabilities_;
    QByteArray identity_;
    QByteArray session_;
    QString id_;
    QString state_;
    QString failure_stage_ = QStringLiteral("benchmark-session");
    QString versions_;
    runtime::fs::path session_root_;
    runtime::fs::path output_;
    std::unique_ptr<WindowsChildProcess> process_;
    bool protected_ = false;
    bool preparing_ = false;
    bool file_running_ = false;
    bool stop_pending_ = false;
    bool terminal_reported_ = false;
    bool lease_released_ = false;
    std::chrono::steady_clock::time_point terminal_observed_at_ = {};
    std::uint64_t generation_ = 0;
};
}
