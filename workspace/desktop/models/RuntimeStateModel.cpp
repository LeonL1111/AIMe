/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "RuntimeStateModel.hpp"
#include "CoreInstance.hpp"
#include <QLocale>
#include <QThread>
#include <cmath>
#include <limits>
#include <optional>
#include <stdexcept>

namespace aime::desktop {
using Json = runtime::detail::Json;
RuntimeStateModel::RuntimeStateModel(QObject *parent) : QObject(parent) {}
void RuntimeStateModel::requireThread() const {
    if (QThread::currentThread() != thread()) throw std::runtime_error("STATE_MODEL_THREAD");
}
RuntimeStateModel::Connection RuntimeStateModel::connection() const { requireThread(); return connection_; }
std::shared_ptr<const Json> RuntimeStateModel::snapshot() const { requireThread(); return snapshot_; }
void RuntimeStateModel::beginConnecting(const QString &instanceId) {
    requireThread();
    if (instanceId.isEmpty()) throw std::runtime_error("STATE_INSTANCE_REQUIRED");
    if (instance_id_ != instanceId) {
        snapshot_.reset(); identity_.clear(); received_.invalidate(); received_at_ = {};
    }
    instance_id_ = instanceId;
    setConnection(Connection::Connecting);
}
bool RuntimeStateModel::acceptIdentity(const QByteArray &bytes) {
    requireThread();
    try {
        const auto identity = runtime::detail::objectFromJson(bytes.toStdString());
        if (connection_ != Connection::Connecting || identity.at("instance_id") != instance_id_.toStdString()
                || identity.at("schema") != "aime.v2.instance.v1" || identity.at("protocol_schema").get<std::string>() != runtime::controlProtocolSchema
                || identity.at("ready") != true || identity.at("stage") != "ready") throw std::runtime_error("STATE_IDENTITY");
        identity_ = QByteArray::fromStdString(identity.dump());
        setConnection(Connection::Connected);
        return true;
    } catch (const std::exception &) {
        setConnection(Connection::Failed, QStringLiteral("STATE_IDENTITY_INVALID"));
        emit validationFailed(QStringLiteral("STATE_IDENTITY_INVALID")); return false;
    }
}
bool RuntimeStateModel::acceptStatus(const QByteArray &bytes) {
    requireThread();
    try {
        auto status = runtime::detail::objectFromJson(bytes.toStdString());
        if (connection_ != Connection::Connected || identity_.isEmpty()
                || status.at("protocol_schema").get<std::string>() != runtime::controlProtocolSchema
                || status.at("instance_id") != instance_id_.toStdString() || status.at("ok") != true
                || !status.at("running").is_boolean() || !status.at("paused").is_boolean()
                || !status.at("aim_anchor_revision").is_number_unsigned() || status.contains("auth_token"))
            throw std::runtime_error("STATE_STATUS");
        snapshot_ = std::make_shared<const Json>(std::move(status));
        received_.restart(); received_at_ = QDateTime::currentDateTimeUtc(); last_fresh_ = true;
        reason_.clear();
        emit changed(); return true;
    } catch (const std::exception &) {
        setConnection(Connection::ConnectionLost, QStringLiteral("STATE_STATUS_INVALID"));
        emit validationFailed(QStringLiteral("STATE_STATUS_INVALID")); return false;
    }
}
void RuntimeStateModel::setConnection(Connection connection, const QString &reason) {
    requireThread();
    if (connection_ == connection && reason_ == reason) return;
    connection_ = connection; reason_ = reason; last_fresh_ = isFresh();
    emit changed();
}
void RuntimeStateModel::setFreshnessBudget(std::chrono::milliseconds budget) {
    requireThread();
    if (budget < std::chrono::milliseconds(1) || budget > std::chrono::minutes(2))
        throw std::runtime_error("STATE_FRESHNESS_BUDGET");
    freshness_budget_ = budget; refreshFreshness();
}
bool RuntimeStateModel::isFresh() const {
    requireThread();
    return connection_ == Connection::Connected && snapshot_ && received_.isValid()
        && std::chrono::milliseconds(received_.elapsed()) < freshness_budget_;
}
void RuntimeStateModel::refreshFreshness() {
    requireThread();
    const bool fresh = isFresh();
    if (last_fresh_ != fresh) { last_fresh_ = fresh; emit changed(); }
}
QString RuntimeStateModel::connectionText() const {
    requireThread();
    switch (connection_) {
    case Connection::Disconnected: return tr("未连接 · Disconnected");
    case Connection::Connecting: return tr("正在校验实例 · Connecting");
    case Connection::Connected: return tr("已连接 · Connected");
    case Connection::ConnectionLost: return tr("连接中断 · ConnectionLost");
    case Connection::Failed: return tr("连接失败 · Failed");
    }
    throw std::runtime_error("STATE_CONNECTION_ENUM");
}
QString RuntimeStateModel::coreText() const {
    requireThread();
    if (!isFresh()) return tr("Core 状态未知");
    if (!snapshot_->at("running").get<bool>()) return tr("Core 正在停止");
    return snapshot_->at("paused").get<bool>() ? tr("Core 已暂停") : tr("Core 运行中");
}
QString RuntimeStateModel::sourceText() const {
    requireThread();
    if (!snapshot_) return tr("尚无 Core 遥测");
    return tr("来源：Core get_status · %1 · 更新于 %2")
        .arg(isFresh() ? tr("当前数据") : tr("上次数据，已过期"),
             QLocale().toString(received_at_.toLocalTime().time(), QLocale::LongFormat));
}
QString RuntimeStateModel::instanceText() const {
    requireThread();
    return instance_id_.isEmpty() ? tr("实例：未连接") : tr("实例：%1").arg(instance_id_);
}
QString RuntimeStateModel::stringValue(const char *key) const {
    if (!snapshot_ || !snapshot_->contains(key) || !snapshot_->at(key).is_string()) return tr("未获取");
    const auto value = QString::fromStdString(snapshot_->at(key).get<std::string>());
    return value.size() > 512 ? value.first(512) + tr("…（文本已截断）") : value;
}
QString RuntimeStateModel::numberValue(const char *key, int decimals, const QString &unit) const {
    if (!snapshot_ || !snapshot_->contains(key)) return tr("未获取");
    const auto &value = snapshot_->at(key);
    QString text;
    if (decimals == 0 && value.is_number_unsigned()) text = QLocale().toString(value.get<qulonglong>());
    else if (decimals == 0 && value.is_number_integer()) text = QLocale().toString(value.get<qlonglong>());
    else if (decimals > 0 && value.is_number() && std::isfinite(value.get<double>())) text = QLocale().toString(value.get<double>(), 'f', decimals);
    else return tr("未获取（类型无效）");
    return unit.isEmpty() ? text : text + QLatin1Char(' ') + unit;
}
QString RuntimeStateModel::booleanValue(const char *key, const QString &yes, const QString &no) const {
    if (!snapshot_ || !snapshot_->contains(key) || !snapshot_->at(key).is_boolean()) return tr("未获取");
    return snapshot_->at(key).get<bool>() ? yes : no;
}
QString RuntimeStateModel::sampledNumberValue(const char *key, const char *sampleKey, int decimals, const QString &unit) const {
    if (!snapshot_ || !snapshot_->contains(sampleKey) || !snapshot_->at(sampleKey).is_number_unsigned()
            || snapshot_->at(sampleKey).get<std::uint64_t>() == 0) return tr("未获取（尚无有效样本）");
    return numberValue(key, decimals, unit);
}
QStringList RuntimeStateModel::groupNames() const {
    requireThread();
    return {tr("连接"), tr("运行环境"), tr("性能"), tr("跟踪"), tr("时延"), tr("采集"), tr("GPU 优化"), tr("错误")};
}
QString RuntimeStateModel::aimPointText() const {
    requireThread();
    const auto unknown = tr("未知");
    if (!isFresh() || connection_ != Connection::Connected || !snapshot_) return unknown;
    const auto &status = *snapshot_;
    const auto integer = [&status](const char *key) -> std::optional<int> {
        if (!status.contains(key) || !status.at(key).is_number_integer()) return std::nullopt;
        const auto value = status.at(key).get<double>();
        if (value < (std::numeric_limits<int>::min)() || value > (std::numeric_limits<int>::max)()) return std::nullopt;
        return static_cast<int>(value);
    };
    const auto selected = integer("selected_class_id");
    if (!selected || !status.contains("active_aim_region") || !status.at("active_aim_region").is_string()) return unknown;
    const auto region = status.at("active_aim_region").get<std::string>();
    if (*selected == -1 && region == "none") return tr("未锁定");
    if (*selected < 0 || !status.contains("head_body_adaptive_enabled") || !status.at("head_body_adaptive_enabled").is_boolean()) return unknown;
    const auto body = integer("body_class_id"), head = integer("head_class_id");
    if (!body || !head || *body < 0 || *head < 0 || *body == *head) return unknown;
    const bool adaptive = status.at("head_body_adaptive_enabled").get<bool>();
    if (region == "body" && *selected == *body) return adaptive ? tr("身体优先") : tr("精确身体");
    if (region == "head" && *selected == *head) return adaptive ? tr("头部回退") : tr("精确头部");
    return unknown;
}
QString RuntimeStateModel::groupText(int index) const {
    requireThread();
    switch (index) {
    case 0: return connectionText() + tr(" · ") + coreText() + tr(" · ") + instanceText();
    case 1: return tr("后端 %1 · 输入驱动 %2 · 运行 %3 · 模型 %4")
        .arg(stringValue("backend"), stringValue("driver"), numberValue("uptime", 0, tr("秒")), stringValue("model_id"));
    case 2: return tr("采集 %1 · 实际推理 %2 · 推理容量 %3 · 控制 %4")
        .arg(numberValue("capture_fps", 1, tr("FPS")), numberValue("infer_fps", 1, tr("FPS")),
             sampledNumberValue("infer_capacity_fps", "infer_total_sample_count", 1, tr("FPS")), numberValue("control_hz", 1, tr("Hz")));
    case 3: {
        const auto lock = stringValue("lock_state");
        const auto label = lock == QStringLiteral("searching") ? tr("搜索中")
            : lock == QStringLiteral("locked") ? tr("已锁定") : lock == QStringLiteral("lost") ? tr("已丢失") : lock;
        const auto track = numberValue("track_id", 0);
        const auto trackLabel = lock == QStringLiteral("searching") || lock == QStringLiteral("lost")
            ? tr("当前无有效轨迹 · 最近报告轨迹 %1").arg(track) : tr("当前报告轨迹 %1").arg(track);
        return tr("%1 · 目标 %2 · %3 · 候选 %4 · 切换 %5 · 灵敏度 %6 · 强度 %7 · 置信度/NMS %8 / %9")
            .arg(label, stringValue("target"), trackLabel, numberValue("candidate_count", 0), numberValue("track_switch_count", 0),
                 numberValue("game_sensitivity", 3), numberValue("tracking_strength", 2), numberValue("conf_threshold", 2), numberValue("nms_threshold", 2));
    }
    case 4: return tr("目标年龄 %1 · 流水线 P95 %2 · 近目标抖动 %3")
        .arg(stringValue("lock_state") == QStringLiteral("locked") ? numberValue("target_age_ms", 1, tr("ms")) : tr("未获取（当前未锁定目标）"),
             sampledNumberValue("infer_pipeline_ms_p95", "pipeline_sample_count", 2, tr("ms")),
             sampledNumberValue("near_target_jitter_rms_px", "near_target_samples", 2, tr("px")));
    case 5: return tr("%1 → %2 · 窗口 %3 · PID %4 · 输出 %5 · 配置 %6 · 回退 %7 · 裁切 %8 × %9 · 输出索引 %10 · 覆盖/丢帧 %11 / %12")
        .arg(stringValue("capture_requested_mode"), stringValue("capture_effective_mode"),
             booleanValue("capture_window_found", tr("已找到"), tr("未找到或无效")), numberValue("capture_window_pid", 0),
             booleanValue("capture_output_match", tr("匹配"), tr("不匹配")), booleanValue("capture_config_valid", tr("有效"), tr("无效")),
             stringValue("capture_fallback_reason"), numberValue("capture_crop_width", 0), numberValue("capture_crop_height", 0),
             numberValue("output_index", 0), numberValue("mailbox_overwrite_count", 0), numberValue("dxgi_accumulated_drop_count", 0));
    case 6: return tr("GPU %1 → %2 · 自检 %3 · 回退原因 %4 · 缓存复用 %5")
        .arg(stringValue("requested_gpu_mode"), stringValue("active_gpu_mode"), booleanValue("gpu_mode_self_test_passed", tr("通过"), tr("失败")),
             stringValue("gpu_mode_fallback_reason"), booleanValue("cache_reused", tr("已复用"), tr("未复用")));
    case 7: {
        const auto error = stringValue("last_error");
        return (error.isEmpty() ? tr("Core 未报告错误") : error) + (reason_.isEmpty() ? QString{} : tr(" · 连接诊断：%1").arg(reason_));
    }
    }
    throw std::runtime_error("STATE_GROUP_INDEX");
}
QString RuntimeStateModel::cardValue(int index) const {
    requireThread();
    if (index < 0 || index >= 4) throw std::runtime_error("STATE_CARD_INDEX");
    if (!snapshot_) return index < 2 ? QStringLiteral("—") : tr("未知");
    switch (index) {
    case 0: return numberValue("infer_fps", 1, tr("FPS"));
    case 1: return sampledNumberValue("infer_pipeline_ms_p95", "pipeline_sample_count", 2, tr("ms"));
    case 2: return stringValue("active_gpu_mode") + QStringLiteral(" / ") + stringValue("backend");
    case 3: {
        const auto capture = stringValue("capture_effective_mode");
        const auto lock = stringValue("lock_state");
        const auto label = lock == QStringLiteral("searching") ? tr("搜索中")
            : lock == QStringLiteral("locked") ? tr("已锁定") : lock == QStringLiteral("lost") ? tr("已丢失") : lock;
        return (capture == QStringLiteral("primary-center") ? tr("主屏中心") : capture)
            + QStringLiteral(" / ") + label;
    }
    }
    throw std::runtime_error("STATE_CARD_INDEX");
}
}
