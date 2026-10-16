/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "ErrorPresenter.hpp"
#include "StoreFiles.hpp"
#include "../models/LogModel.hpp"
#include <QObject>
#include <QThreadPool>

namespace aime::desktop {
struct DiagnosticRange {
    bool selectedOnly;
    qsizetype loadedCount;
    quint64 evictedCount;
};
class DiagnosticService final : public QObject {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(DiagnosticService)
public:
    explicit DiagnosticService(QObject *parent = nullptr);
    ~DiagnosticService() override;
    bool exportSelected(const runtime::RuntimeContext &context, const QList<PresentedError> &errors,
        const QList<LogEntry> &selected, DiagnosticRange range);
    bool busy() const noexcept;
    static QString inputBackendText(const QByteArray &snapshot);
    // The same bounded, atomic operation is used by the asynchronous service and fault tests.
    static QString write(const runtime::RuntimeContext &context, const QList<PresentedError> &errors,
        const QList<LogEntry> &selected, DiagnosticRange range, const storage::WriteObserver &observer = {});
    static constexpr qint64 maximumOutputBytes = storage::maximumFileBytes;
signals:
    void exported(const QString &file);
    void failed(const QString &code);
    void changed();
private:
    QThreadPool *pool_;
    bool busy_ = false;
};
}
