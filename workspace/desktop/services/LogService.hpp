/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "RuntimeContext.hpp"
#include "../models/LogModel.hpp"
#include <QObject>
#include <QThreadPool>
#include <QTimer>
#include <memory>

namespace aime::desktop {
class LogService final : public QObject {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(LogService)
public:
    explicit LogService(QObject *parent = nullptr);
    ~LogService() override;
    void bind(const runtime::RuntimeContext &context, const runtime::fs::path &desktopFile);
    void setCoreContext(const runtime::RuntimeContext &context);
    void setWorkerSession(const runtime::RuntimeContext &context, const QString &sessionId);
    void awaitCoreIdentity();
    void setPaused(bool paused);
    [[nodiscard]] bool isPaused() const;
    [[nodiscard]] QString stateText() const;
    [[nodiscard]] quint64 errorCount() const;
    [[nodiscard]] quint64 rotationCount() const;
    void poll(bool terminal = false);
signals:
    void errorOccurred(const QString &code);
    void batchReady(const QList<aime::desktop::LogEntry> &entries);
    void changed();
private:
    struct State;
    struct Result;
    static Result read(State state);
    void requireThread() const;
    void finished(Result result, quint64 generation);
    std::unique_ptr<State> state_;
    QTimer *timer_;
    QThreadPool *pool_;
    bool running_ = false;
    bool paused_ = false;
    quint64 generation_ = 0;
    quint64 errors_ = 0;
    quint64 rotations_ = 0;
    QString error_;
};
}
