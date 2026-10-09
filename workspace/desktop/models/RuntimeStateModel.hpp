/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "JsonSupport.hpp"
#include <QByteArray>
#include <QDateTime>
#include <QElapsedTimer>
#include <QObject>
#include <QStringList>
#include <chrono>
#include <memory>

namespace aime::desktop {
class RuntimeStateModel final : public QObject {
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(RuntimeStateModel)
public:
    enum class Connection : unsigned char { Disconnected, Connecting, Connected, ConnectionLost, Failed, };
    Q_ENUM(Connection)
    explicit RuntimeStateModel(QObject *parent = nullptr);
    void beginConnecting(const QString &instanceId);
    bool acceptIdentity(const QByteArray &identity);
    bool acceptStatus(const QByteArray &status);
    void setConnection(Connection connection, const QString &reason = {});
    void setFreshnessBudget(std::chrono::milliseconds budget);
    void refreshFreshness();
    Connection connection() const;
    bool isFresh() const;
    QString connectionText() const;
    QString coreText() const;
    QString aimPointText() const;
    QString sourceText() const;
    QString instanceText() const;
    QStringList groupNames() const;
    QString groupText(int index) const;
    QString cardValue(int index) const;
    std::shared_ptr<const runtime::detail::Json> snapshot() const;
signals:
    void changed();
    void validationFailed(const QString &code);
private:
    void requireThread() const;
    QString stringValue(const char *key) const;
    QString numberValue(const char *key, int decimals = 1, const QString &unit = {}) const;
    QString sampledNumberValue(const char *key, const char *sampleKey, int decimals, const QString &unit) const;
    QString booleanValue(const char *key, const QString &yes, const QString &no) const;
    std::shared_ptr<const runtime::detail::Json> snapshot_;
    QByteArray identity_;
    QString instance_id_;
    QString reason_;
    QElapsedTimer received_;
    QDateTime received_at_;
    Connection connection_ = Connection::Disconnected;
    std::chrono::milliseconds freshness_budget_ = std::chrono::seconds(3);
    bool last_fresh_ = false;
};
}
