/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "BenchmarkCoordinator.hpp"
#include "ErrorPresenter.hpp"
#include "ErrorCode.hpp"
#include "BenchmarkResultReader.hpp"
#include "StoreFiles.hpp"
#include "SettingsStore.hpp"
#include "CoreInstance.hpp"
#include "JsonSupport.hpp"
#include <QDateTime>
#include <QDirIterator>
#include <QFile>
#include <QLockFile>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QRunnable>
#include <QTemporaryDir>
#include <QThread>
#include <QUuid>
#include <charconv>
#include <algorithm>
#include <cmath>
#include <set>

namespace aime::desktop {
namespace {
using runtime::detail::Json;
using runtime::fs::path;
[[noreturn]] void reject(const char *code) { throw std::runtime_error(code); }
Json document(const QByteArray &bytes) { return runtime::detail::objectFromJson(bytes.toStdString(), "BENCH"); }
QByteArray encoded(const Json &json) { return QByteArray::fromStdString(json.dump()); }
QString decimalDigits(const QString &value) {
    QString result;
    for (const auto code : value.toUcs4()) {
        if (QChar::category(code) == QChar::Number_DecimalDigit) result.append(QChar(u'0' + QChar::digitValue(code)));
        else result.append(QString::fromUcs4(&code, 1));
    }
    return result;
}
bool active(const Json &session) {
    static const std::set<std::string> states{"starting", "preflight", "warmup", "recording", "finalizing"};
    return states.contains(session.at("state").get<std::string>());
}
QString uuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
bool validUuid(const std::string &id) {
    const auto parsed = QUuid(QString::fromStdString(id));
    return !parsed.isNull() && parsed.toString(QUuid::WithoutBraces).toStdString() == id;
}
QString stableError(const std::exception &error) {
    return QString::fromStdString(runtime::stableErrorCode(error.what(), "BENCH_FILE_FAILED"));
}
QByteArray sourceBytes(const path &file) {
    const auto checked = runtime::checkedAbsolutePath(file);
    QFile stream(storage::name(checked));
    if (!stream.open(QIODevice::ReadOnly) || stream.size() < 0 || stream.size() > 1024 * 1024)
        reject("BENCH_SOURCE_READ");
    const auto bytes = stream.read(1024 * 1024 + 1);
    if (stream.error() != QFileDevice::NoError || bytes.size() != stream.size() || bytes.size() > 1024 * 1024)
        reject("BENCH_SOURCE_READ");
    return bytes;
}
path relativeFile(const path &root, const std::string &name) {
    if (name.empty() || name.find_first_of("\\:") != std::string::npos || name.front() == '/')
        reject("BENCH_SOURCE_PATH");
    const auto parts = QString::fromStdString(name).split(QLatin1Char('/'));
    for (const auto &part : parts) if (part.isEmpty() || part == QStringLiteral(".") || part == QStringLiteral(".."))
        reject("BENCH_SOURCE_PATH");
    const auto file = runtime::checkedAbsolutePath(root / runtime::pathFromUtf8(name));
    if (!runtime::isWithin(file, root)) reject("BENCH_SOURCE_PATH");
    return file;
}
std::uint64_t creation(const Json &json, const char *key) {
    const auto value = json.at(key).get<std::string>();
    std::uint64_t result = 0;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() || !result)
        reject("BENCH_PROCESS_IDENTITY");
    return result;
}
ChildProcessIdentity workerIdentity(const Json &record, const runtime::RuntimeContext &context) {
    if (!record.at("pid").is_number_unsigned() || record.at("pid").get<std::uint64_t>() > UINT32_MAX)
        reject("BENCH_PROCESS_IDENTITY");
    const auto python = runtime::checkedAbsolutePath(runtime::pathFromUtf8(record.at("python_exe").get<std::string>()));
    const auto expected = runtime::checkedAbsolutePath(context.runtime_root / "python/python.exe");
    if (python != expected) reject("BENCH_PROCESS_IDENTITY");
    return {record.at("pid").get<std::uint32_t>(), creation(record, "process_creation_filetime"), python};
}
Json identityFields(const Json &launch) {
    Json result = Json::object();
    for (const auto *key : {"session_id", "owner", "namespace_id", "instance_id", "producer_id"}) result[key] = launch.at(key);
    return result;
}
void matchSession(const Json &record, const Json &launch, const runtime::RuntimeContext &context) {
    if (record.at("schema") != "aime.v2.benchmark-session.v1") reject("BENCH_SESSION_SCHEMA");
    const auto fields = identityFields(launch);
    for (const auto &[key, value] : fields.items())
        if (record.at(key) != value) reject("BENCH_SESSION_IDENTITY");
    const auto &core = launch.at("core_identity");
    if (record.at("core_pid") != core.at("core_pid")
            || record.at("core_process_creation_filetime") != core.at("process_creation_filetime"))
        reject("BENCH_SESSION_CORE");
    const auto state = record.at("state").get<std::string>();
    if (!active(record) && state != "complete" && state != "interrupted" && state != "failed")
        reject("BENCH_SESSION_STATE");
    const auto progress = record.at("progress").get<double>();
    if (!std::isfinite(progress) || progress < 0 || progress > 1 || !record.at("counts").is_object()
            || !record.at("timing").is_object() || !record.at("result").is_object()) reject("BENCH_SESSION_FIELDS");
    (void)workerIdentity(record, context);
    for (const auto *key : {"started_epoch_ms", "updated_epoch_ms", "update_sequence"})
        if (record.contains(key) && (!record[key].is_number_unsigned())) reject("BENCH_SESSION_FIELDS");
}
void timestamp(Json &value) {
    value["created_at"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs).toStdString();
    value["created_epoch_ms"] = QDateTime::currentMSecsSinceEpoch();
}
path frozenPayload(const runtime::RuntimeContext &context, const runtime::LoadOptions &options) {
    const auto &artifact = context.components.at("benchmark");
    const auto raw = sourceBytes(artifact.file);
    if (runtime::sha256Text(raw.toStdString()) != artifact.artifact_sha256) reject("BENCH_DESCRIPTOR_HASH");
    const auto descriptor = document(raw);
    runtime::detail::keysExactly(descriptor, {"schema", "component_id", "files"});
    const auto &files = descriptor.at("files");
    if (descriptor.at("schema") != "aime.v2.benchmark-source.v1" || !files.is_object() || files.size() != 28
            || runtime::sha256Text(files.dump()) != artifact.component_id || descriptor.at("component_id") != artifact.component_id)
        reject("BENCH_DESCRIPTOR_IDENTITY");
    const auto payload = context.artifact_origin == "dev" ? context.temp_root / "producer" / artifact.component_id
        : context.package_root / "tools/benchmark/payload";
    const auto verify = [&](const path &root) {
        std::set<std::string> inventory;
        QDirIterator iterator(storage::name(root), QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
        while (iterator.hasNext()) {
            const auto file = runtime::checkedAbsolutePath(path(iterator.next().toStdWString()));
            if (!runtime::isWithin(file, root) || inventory.size() >= 28) reject("BENCH_PAYLOAD_INVENTORY");
            inventory.insert(runtime::fs::relative(file, root).generic_string());
        }
        if (inventory.size() != files.size()) reject("BENCH_PAYLOAD_INVENTORY");
        for (const auto &[name, hash] : files.items()) {
            if (!inventory.contains(name) || !hash.is_string()
                    || runtime::sha256File(relativeFile(root, name), 1024 * 1024) != hash.get<std::string>())
                reject("BENCH_PAYLOAD_HASH");
        }
        if (runtime::fs::exists(root / ".bytecode")) reject("BENCH_BYTECODE_PREFIX");
    };
    if (context.artifact_origin == "dev") {
        if (options.developer_root.empty()) reject("BENCH_WORKSPACE_REQUIRED");
        storage::directory(context, payload.parent_path());
        QLockFile lock(storage::name(payload.parent_path() / (artifact.component_id + ".lock")));
        if (!lock.tryLock(1000)) reject("BENCH_FREEZE_BUSY");
        if (!runtime::fs::exists(payload)) {
            QTemporaryDir temporary(storage::name(payload.parent_path() / ".freeze-XXXXXX"));
            if (!temporary.isValid()) reject("BENCH_FREEZE_DIRECTORY");
            const path staging(temporary.path().toStdWString());
            runtime::requireWritablePath(context, staging);
            for (const auto &[name, hash] : files.items()) {
                const auto bytes = sourceBytes(relativeFile(options.developer_root / "workspace", name));
                if (!hash.is_string() || runtime::sha256Text(bytes.toStdString()) != hash.get<std::string>())
                    reject("BENCH_WORKSPACE_REQUIRES_SYNC");
                const auto target = relativeFile(staging, name);
                storage::directory(context, target.parent_path());
                storage::immutableWrite(context, target, bytes, "benchmark_payload");
            }
            verify(staging);
            runtime::requireWritablePath(context, payload);
            runtime::fs::rename(staging, payload);
            temporary.setAutoRemove(false);
        }
        verify(payload);
    } else verify(payload);
    if (sourceBytes(context.runtime_root / "python/python314._pth") != sourceBytes(payload / "benchmark/python314._pth"))
        reject("BENCH_PYTHON_SEARCH_PATH");
    return payload;
}
QString negotiate(const path &payload, const QByteArray &capabilities) {
    const auto registry = document(sourceBytes(payload / "benchmark/contracts/registry.json"));
    Json references = Json::object();
    QStringList labels;
    for (const auto &entry : registry.at("entries")) {
        const auto family = entry.at("family").get<std::string>();
        if (references.contains(family) || entry.at("schema_version") != "1.0.0"
                || entry.at("capabilities").at("writer") != true || entry.at("capabilities").at("qt_reader") != true)
            reject("BENCH_VERSION_UNSUPPORTED");
        const auto &files = entry.at("files");
        if (runtime::sha256Text(files.dump()) != entry.at("definition_sha256").get<std::string>()) reject("BENCH_DEFINITION_HASH");
        for (const auto &file : files)
            if (runtime::sha256File(relativeFile(payload / "benchmark/contracts", file.at("path").get<std::string>()), 1024 * 1024)
                    != file.at("sha256").get<std::string>()) reject("BENCH_DEFINITION_HASH");
        references[family] = {{"schema", entry.at("schema")}, {"schema_version", entry.at("schema_version")},
            {"definition_sha256", entry.at("definition_sha256")}};
        labels.append(QString::fromStdString(family) + QStringLiteral(" 1.0.0"));
    }
    const auto verified = BenchmarkResultReader::references(Json({{"benchmark_versions", references}}).dump());
    for (const auto &[family, reference] : verified) if (!reference.recognized) reject("BENCH_VERSION_UNSUPPORTED");
    BenchmarkCoordinator::validateCapabilities(capabilities, sourceBytes(payload / "benchmark/contracts/samples/1.0.0/definition.json"));
    return labels.join(QStringLiteral(" · "));
}
}

BenchmarkConfiguration BenchmarkCoordinator::configuration(const QByteArray &draft) {
    const auto values = document(draft);
    auto settings = document(QByteArray::fromStdString(SettingsStore::defaultValues()));
    settings["benchmark_draft"] = values;
    (void)SettingsStore::validateValues(settings.dump());
    const auto text = [&](const char *key) { return QString::fromStdString(values.at(key).get<std::string>()); };
    const auto clean = [&](const char *key, int limit, bool required) {
        const auto original = text(key);
        for (const auto code : original.toUcs4())
            if (QChar::category(code) == QChar::Other_Control || QChar::category(code) == QChar::Other_Surrogate)
                reject("BENCH_CONFIG_TEXT");
        const auto trimmed = original.trimmed();
        if ((required && trimmed.isEmpty()) || trimmed.toUcs4().size() > limit) reject("BENCH_CONFIG_TEXT");
        return trimmed;
    };
    const auto integer = [&](const char *key, int minimum, int maximum) {
        static const QRegularExpression format(QStringLiteral("^[+-]?[0-9]+$"));
        const auto normalized = decimalDigits(text(key)).trimmed();
        bool ok = false; const auto value = normalized.toInt(&ok);
        if (!format.match(normalized).hasMatch() || !ok || value < minimum || value > maximum) reject("BENCH_CONFIG_INTEGER");
        return value;
    };
    const auto choice = [&](const char *key, const std::map<QString, QString> &choices) {
        const auto selected = text(key).trimmed();
        if (const auto found = choices.find(selected); found != choices.end()) return found->second;
        for (const auto &[label, value] : choices) if (selected == value) return value;
        reject("BENCH_CONFIG_CHOICE");
    };
    BenchmarkConfiguration result;
    result.draft = encoded(values); result.durationSeconds = integer("duration_minutes", 1, 30) * 60;
    const auto target = choice("target", {{QStringLiteral("CT Head"), QStringLiteral("ct_head")}, {QStringLiteral("T Head"), QStringLiteral("t_head")}});
    const auto msaa = choice("msaa", {{QStringLiteral("关闭"), QStringLiteral("disabled")}, {QStringLiteral("2x"), QStringLiteral("2x")},
        {QStringLiteral("4x"), QStringLiteral("4x")}, {QStringLiteral("8x"), QStringLiteral("8x")}});
    const auto fsr = choice("fsr_profile", {{QStringLiteral("关闭"), QStringLiteral("disabled")}, {QStringLiteral("超高质量"), QStringLiteral("ultra_quality")},
        {QStringLiteral("质量"), QStringLiteral("quality")}, {QStringLiteral("平衡"), QStringLiteral("balanced")}, {QStringLiteral("性能"), QStringLiteral("performance")}});
    static const QRegularExpression resolution(QStringLiteral("^\\s*([0-9]+)\\s*[xX×]\\s*([0-9]+)\\s*$"),
        QRegularExpression::UseUnicodePropertiesOption);
    const auto match = resolution.match(decimalDigits(text("resolution")));
    bool widthOk = false, heightOk = false;
    const int width = match.captured(1).toInt(&widthOk), height = match.captured(2).toInt(&heightOk);
    if (!match.hasMatch() || !widthOk || !heightOk || width < 640 || width > 7680 || height < 480 || height > 4320)
        reject("BENCH_CONFIG_RESOLUTION");
    result.arguments = {QStringLiteral("--scenario"), clean("scenario", 256, true), QStringLiteral("--target"), target,
        QStringLiteral("--duration-sec"), QString::number(result.durationSeconds), QStringLiteral("--warmup-sec"), QStringLiteral("10"),
        QStringLiteral("--map-name"), clean("map_name", 64, false), QStringLiteral("--weapon"), clean("weapon", 64, false),
        QStringLiteral("--game-fps-cap"), QString::number(integer("game_fps_cap", 30, 1000)), QStringLiteral("--resolution"),
        QString::number(width) + QLatin1Char('x') + QString::number(height), QStringLiteral("--msaa"), msaa,
        QStringLiteral("--fsr-profile"), fsr, QStringLiteral("--game-sensitivity"), QStringLiteral("1.000"),
        QStringLiteral("--tracking-strength"), QStringLiteral("1.000"), QStringLiteral("--distance"), QStringLiteral("unspecified"),
        QStringLiteral("--fire-state"), QStringLiteral("unspecified"), QStringLiteral("--benchmark-session-owner"), QStringLiteral("control_panel")};
    auto distance = decimalDigits(text("distance_m")).trimmed();
    if (!distance.isEmpty()) {
        for (qsizetype index = 0; index < distance.size(); ++index)
            if (distance.at(index) == QLatin1Char('_') && (index == 0 || index + 1 == distance.size()
                    || !distance.at(index - 1).isDigit() || !distance.at(index + 1).isDigit())) reject("BENCH_CONFIG_DISTANCE");
        distance.remove(QLatin1Char('_'));
        bool ok = false; const double number = distance.toDouble(&ok);
        if (!ok || !std::isfinite(number) || number < .1 || number > 500) reject("BENCH_CONFIG_DISTANCE");
        result.arguments.append({QStringLiteral("--distance-m"), QString::number(number, 'g', 6)});
    }
    return result;
}
void BenchmarkCoordinator::validateRuntime(const QByteArray &bytes) {
    const auto status = document(bytes);
    if (status.at("ok") != true || status.at("running") != true || status.at("paused") != false
            || status.at("tracking_trace_recording") != false) reject("BENCH_RUNTIME_NOT_READY");
    for (const auto *key : {"game_sensitivity", "tracking_strength"}) {
        if (!status.at(key).is_number()) reject("BENCH_RUNTIME_SCALE");
        const auto value = status.at(key).get<double>();
        if (!std::isfinite(value) || std::abs(value - 1) > .0001) reject("BENCH_RUNTIME_SCALE");
    }
}
void BenchmarkCoordinator::validateCapabilities(const QByteArray &bytes, const QByteArray &samples) {
    const auto reply = document(bytes), definition = document(samples);
    if (reply.at("ok") != true || reply.at("schema") != "aime.v2.benchmark-collection.v1") reject("BENCH_CORE_CAPABILITIES");
    const auto &native = reply.at("fields");
    runtime::detail::keysExactly(native, {"status", "tracking_trace", "selection_candidates", "acquisition_trace", "raw_input_trace"});
    const auto fieldSet = [](const Json &list) {
        std::set<std::string> result;
        if (!list.is_array() || list.size() > 4096) reject("BENCH_CORE_CAPABILITIES");
        for (const auto &item : list) if (!item.is_string() || !result.insert(item.get<std::string>()).second)
            reject("BENCH_CORE_CAPABILITIES");
        return result;
    };
    std::map<std::string, std::set<std::string>> expected, available;
    for (const auto &stream : definition.at("streams")) expected[stream.at("stream_id").get<std::string>()] = fieldSet(stream.at("fields"));
    for (const auto &[stream, fields] : native.items()) available[stream] = fieldSet(fields);
    auto status = expected.at("metrics");
    for (const auto *field : {"timestamp", "elapsed_sec", "version", "pid", "attached_existing", "cs2_running", "control_reachable",
            "process_alive", "process_cpu_percent", "process_ram_mb", "gpu_util_percent", "gpu_memory_mb", "resource_sample_time",
            "resource_sample_age_ms", "resource_sample_error", "tracking_config_revision", "tracking_profile_sha256"}) status.erase(field);
    for (const auto &field : status) if (!available.at("status").contains(field)) reject("BENCH_CORE_STATUS_FIELDS");
    for (const auto *field : {"radial_error_px", "along_motion_lag_px", "along_motion_lag_abs_px", "radial_group", "head_size_group"})
        expected.at("tracking_trace").erase(field);
    expected.at("tracking_trace").insert("selection_candidates");
    for (const auto *field : {"raw_input_qpc_time_ms", "raw_input_qpc_to_steady_offset_ms"}) expected.at("raw_input_trace").erase(field);
    for (const auto *field : {"active_region_candidate", "detection_role", "pair_ambiguous", "pair_cost", "paired", "person_tracklet_id"})
        expected.at("acquisition_trace").insert(field);
    auto requiredTrace = expected.at("tracking_trace");
    for (const auto *field : {"output_permission_revision", "key_tracking_enabled", "trigger_held", "output_allowed", "no_output_reason"})
        if (!requiredTrace.contains(field)) available.at("tracking_trace").erase(field);
    for (const auto *stream : {"tracking_trace", "raw_input_trace", "acquisition_trace"})
        if (available.at(stream) != expected.at(stream)) reject("BENCH_CORE_STREAM_FIELDS");
    const auto &candidates = available.at("selection_candidates");
    const auto &trace = available.at("tracking_trace");
    for (const auto &field : expected.at("selection_candidates"))
        if (!trace.contains(field) && !candidates.contains(field)) reject("BENCH_CORE_STREAM_FIELDS");
    for (const auto &field : candidates) if (!expected.at("selection_candidates").contains(field)) reject("BENCH_CORE_STREAM_FIELDS");
}

BenchmarkCoordinator::BenchmarkCoordinator(QObject *parent) : QObject(parent), pool_(new QThreadPool(this)),
        timer_(new QTimer(this)), deadline_(new QTimer(this)), stop_deadline_(new QTimer(this)), state_(tr("尚无会话")) {
    pool_->setMaxThreadCount(1); timer_->setInterval(1000); deadline_->setSingleShot(true);
    stop_deadline_->setSingleShot(true); stop_deadline_->setObjectName(QStringLiteral("benchmarkStopDeadline"));
    connect(stop_deadline_, &QTimer::timeout, this, [this] {
        stop_pending_ = false; failure_stage_ = QStringLiteral("benchmark-stop");
        fail(QStringLiteral("BENCH_STOP_TIMEOUT"));
    });
    connect(timer_, &QTimer::timeout, this, &BenchmarkCoordinator::refresh);
    connect(deadline_, &QTimer::timeout, this, [this] {
        if (preparing_) { preparing_ = false; fail(QStringLiteral("BENCH_PREFLIGHT_TIMEOUT")); }
        else { fail(QStringLiteral("BENCH_SESSION_TIMEOUT")); }
    });
}
BenchmarkCoordinator::~BenchmarkCoordinator() {
    timer_->stop(); deadline_->stop(); stop_deadline_->stop(); pool_->waitForDone();
    // Closing a GUI releases handles only; the authenticated worker owns its lease and lifetime.
}
void BenchmarkCoordinator::bind(ControlClient &client, const runtime::RuntimeContext &context, const QString &contextFile,
        const runtime::LoadOptions &options) {
    if (context_ || thread() != QThread::currentThread()) throw std::logic_error("BENCH_COORDINATOR_BOUND");
    client_ = &client; context_ = context; context_file_ = contextFile; options_ = options;
    connect(&client, &ControlClient::benchmarkCapabilitiesReady, this, &BenchmarkCoordinator::capabilities);
    connect(&client, &ControlClient::identityReady, this, [this](const QByteArray &identity) {
        if (!protected_) identity_ = identity;
        refresh();
    });
    connect(&client, &ControlClient::operationFailed, this, [this](const QString &) {
        if (preparing_ && !file_running_) { preparing_ = false; fail(QStringLiteral("BENCH_CORE_CONNECTION_LOST")); }
    });
    connect(&client, &ControlClient::parametersReady, this, [this](const QByteArray &bytes) {
        if (terminal_observed_at_ == std::chrono::steady_clock::time_point{}
                || client_->parametersRequestedAt() <= terminal_observed_at_
                || client_->identityJson() != identity_) return;
        try {
            lease_released_ = document(bytes).at("locked") == false;
            if (lease_released_) refresh();
        } catch (const std::exception &error) { fail(stableError(error)); }
    });
    timer_->start();
    if (client.isConnected()) { identity_ = client.identityJson(); refresh(); }
}
void BenchmarkCoordinator::setContext(const runtime::RuntimeContext &context) {
    if (protected_) throw std::logic_error("BENCH_CONTEXT_ACTIVE");
    ++generation_;
    context_ = context; identity_.clear(); session_.clear(); id_.clear(); process_.reset();
    session_root_.clear(); output_.clear(); terminal_reported_ = false;
    lease_released_ = false; terminal_observed_at_ = {}; stop_deadline_->stop();
    emit workerLogReady({});
}
bool BenchmarkCoordinator::protectedSession() const noexcept { return protected_; }
bool BenchmarkCoordinator::preparing() const noexcept { return preparing_; }
bool BenchmarkCoordinator::panelOwnedSession() const noexcept {
    if (preparing_) return true;
    if (session_.isEmpty()) return process_ && process_->isOwned() && deadline_->isActive();
    try { return document(session_).at("owner") == "control_panel"; }
    catch (const std::exception &) { return false; }
}
QString BenchmarkCoordinator::stateText() const { return state_ + (versions_.isEmpty() ? QString{} : QLatin1Char('\n') + versions_); }
QString BenchmarkCoordinator::outputPath() const { return output_.empty() ? QString{} : storage::name(output_); }
QByteArray BenchmarkCoordinator::sessionJson() const { return session_; }
void BenchmarkCoordinator::protect(bool value) {
    if (protected_ == value) return;
    protected_ = value;
    if (client_) client_->setBenchmarkProtected(value);
    emit protectionChanged(value);
}
void BenchmarkCoordinator::fail(const QString &code) {
    const auto stage = failure_stage_; const auto operation = id_;
    state_ = ErrorPresenter::text(ErrorPresenter::describe(code, stage)); session_.clear(); deadline_->stop(); stop_deadline_->stop();
    QPointer<BenchmarkCoordinator> guard(this);
    if (!process_ && id_.isEmpty()) protect(false);
    if (!guard) return;
    emit changed();
    if (guard) emit errorOccurred(code, stage, operation);
}
bool BenchmarkCoordinator::start(const QByteArray &draft) {
    if (!canStart()) return false;
    failure_stage_ = QStringLiteral("benchmark-prepare");
    try {
        configuration_ = configuration(draft); validateRuntime(client_->statusJson());
        identity_ = client_->identityJson();
        runtime::verifyCoreIdentityJson(identity_.toStdString(), *context_);
        preparing_ = true; state_ = tr("正在确认采集、worker 写入与 GUI 读取能力");
        protect(true); deadline_->start(30000);
        if (!client_->refreshBenchmarkCapabilities()) { preparing_ = false; fail(QStringLiteral("BENCH_CAPABILITIES_UNAVAILABLE")); return false; }
        emit changed(); return true;
    } catch (const std::exception &error) { fail(stableError(error)); return false; }
}
void BenchmarkCoordinator::capabilities(const QByteArray &response) {
    if (!preparing_ || file_running_) return;
    capabilities_ = response; prepare();
}
void BenchmarkCoordinator::prepare() {
    if (!context_ || !preparing_ || file_running_) return;
    file_running_ = true; state_ = tr("正在校验并冻结 worker 源码与合同"); emit changed();
    const auto context = *context_; const auto options = options_;
    const auto contextFile = context_file_; const auto identity = identity_; const auto capabilities = capabilities_;
    const auto configuration = configuration_;
    const auto generation = generation_;
    pool_->start(QRunnable::create([this, context, options, contextFile, identity, capabilities, configuration, generation] {
        FileResult result; result.generation = generation;
        try {
            const auto payload = frozenPayload(context, options);
            result.versions = negotiate(payload, capabilities);
            auto source = runtime::detail::objectFromFile(path(contextFile.toStdWString()));
            if (source.at("namespace_id") != context.namespace_id || source.at("build_id") != context.build_id)
                reject("BENCH_CONTEXT_CHANGED");
            source["instance_id"] = context.instance_id;
            for (const auto &[key, file] : std::map<std::string, path>{{"state_root", context.state_root},
                    {"temp_root", context.temp_root}, {"credentials_file", context.credentials_file}})
                source["paths"][key] = runtime::pathToUtf8(file);
            result.id = uuid(); result.sessionRoot = context.data_root / "state/benchmarks" / result.id.toStdString();
            result.output = context.benchmark_root / result.id.toStdString();
            if (runtime::fs::exists(result.sessionRoot) || runtime::fs::exists(result.output)) reject("BENCH_SESSION_UUID_USED");
            storage::directory(context, result.sessionRoot); storage::directory(context, context.state_root);
            storage::directory(context, context.temp_root); storage::directory(context, context.logs_root);
            const auto workerRuntimeFile = context.state_root / ("benchmark-" + result.id.toStdString() + "-context.json");
            storage::immutableWrite(context, workerRuntimeFile, encoded(source), "benchmark_context");
            auto workerOptions = options; workerOptions.consumer = "benchmark";
            workerOptions.consumer_file = context.components.at("benchmark").file;
            const auto verified = runtime::loadRuntimeContext(workerRuntimeFile, workerOptions);
            const auto core = document(identity);
            runtime::verifyCoreIdentityJson(core.dump(), verified);
            Json launch = {{"schema", "aime.v2.worker-context.v1"}, {"session_id", result.id.toStdString()},
                {"owner", "control_panel"}, {"namespace_id", context.namespace_id}, {"instance_id", context.instance_id},
                {"producer_id", context.components.at("benchmark").component_id}, {"core_identity", core},
                {"output_dir", runtime::pathToUtf8(result.output)}};
            storage::immutableWrite(context, result.sessionRoot / "worker-context.json", encoded(launch), "benchmark_launch");
            auto authorization = identityFields(launch);
            authorization["schema"] = "aime.v2.benchmark-authorization.v1"; timestamp(authorization);
            storage::immutableWrite(context, result.sessionRoot / "benchmark-panel-authorization.json", encoded(authorization), "benchmark_authorization");
            ChildProcessLaunch child;
            child.context = verified; child.executable = context.runtime_root / "python/python.exe"; child.working_directory = payload;
            child.arguments = {L"-I", L"-B", L"-X", L"utf8", L"-X", L"pycache_prefix=" + (payload / ".bytecode").wstring(),
                (payload / "benchmark/WorkerBootstrap.py").wstring(), L"--context", workerRuntimeFile.wstring(),
            };
            if (context.mode == "test") {
                if (options.developer_root.empty()) reject("BENCH_TEST_WORKSPACE_REQUIRED");
                child.arguments.insert(child.arguments.end(), {L"--developer-root", options.developer_root.wstring()});
            }
            child.arguments.insert(child.arguments.end(), {
                L"--worker-context", (result.sessionRoot / "worker-context.json").wstring(), L"--run", L"--"});
            auto arguments = configuration.arguments;
            arguments.append({QStringLiteral("--benchmark-session-id"), result.id, QStringLiteral("--report-root"), storage::name(result.output)});
            for (const auto &argument : arguments) child.arguments.push_back(argument.toStdWString());
            const auto environment = QProcessEnvironment::systemEnvironment();
            const auto windows = environment.value(QStringLiteral("SystemRoot"));
            if (windows.isEmpty()) reject("BENCH_SYSTEM_ROOT");
            child.environment = {{L"SystemRoot", windows.toStdWString()}, {L"WINDIR", windows.toStdWString()},
                {L"PATH", (windows + QStringLiteral("/System32")).toStdWString()}, {L"TEMP", context.temp_root.wstring()}, {L"TMP", context.temp_root.wstring()}};
            for (const auto *key : {"USERPROFILE", "LOCALAPPDATA"}) {
                const auto name = QString::fromLatin1(key);
                if (environment.contains(name)) child.environment[name.toStdWString()] = environment.value(name).toStdWString();
            }
            child.stderr_file = context.logs_root / ("benchmark-bootstrap-" + result.id.toStdString() + ".stderr.log");
            child.stdout_file = context.logs_root / ("benchmark-bootstrap-" + result.id.toStdString() + ".stdout.log");
            result.launch = std::move(child);
        } catch (const std::exception &error) { result.error = stableError(error); }
        QMetaObject::invokeMethod(this, [this, result = std::move(result)]() mutable { finished(std::move(result), true); }, Qt::QueuedConnection);
    }));
}
bool BenchmarkCoordinator::canStart() const {
    return startBlocker().isEmpty();
}
QString BenchmarkCoordinator::startBlocker() const {
    if (!context_ || context_file_.isEmpty()) return tr("运行环境尚未绑定，请重新连接 Core。");
    if (!client_ || !client_->canWrite()) return tr("等待已验证的 Core 连接。");
    if (preparing_) return tr("测试正在准备，请等待能力校验完成。");
    if (protected_) return tr("已有测试会话，请先等待结束或停止当前测试。");
    if (file_running_) return tr("正在检查会话文件，请稍候。");
    if (process_ && !process_->exitCode().has_value()) return tr("worker 正在收尾，请等待进程退出。");
    return {};
}
bool BenchmarkCoordinator::canStop() const noexcept {
    if (!protected_ || preparing_ || file_running_ || stop_pending_ || session_.isEmpty()) return false;
    try { const auto record = document(session_); return active(record) && record.at("owner") == "control_panel"; }
    catch (const std::exception &) { return false; }
}
bool BenchmarkCoordinator::stop() {
    if (!canStop()) return false;
    stop_pending_ = true;
    // The worker uses a 30 s lease; allow another bounded interval for result finalization.
    stop_deadline_->start(60000); readSession(true); return true;
}
void BenchmarkCoordinator::refresh() {
    if (!context_ || file_running_ || preparing_ || (identity_.isEmpty() && id_.isEmpty())) return;
    readSession(false);
}
void BenchmarkCoordinator::readSession(bool requestStop) {
    failure_stage_ = requestStop ? QStringLiteral("benchmark-stop") : QStringLiteral("benchmark-session");
    file_running_ = true;
    emit changed();
    const auto context = *context_;
    const bool workerExited = process_ && process_->exitCode().has_value();
    const bool discover = !protected_ && (workerExited || (!session_.isEmpty() && !active(document(session_)) && !process_));
    const auto exitedSession = workerExited && discover ? id_ : QString{};
    const auto selected = discover ? QString{} : id_; const auto identity = identity_;
    const auto previous = id_;
    const auto generation = generation_;
    pool_->start(QRunnable::create([this, context, selected, previous, exitedSession, identity, requestStop, generation] {
        FileResult result; result.generation = generation;
        try {
            const auto root = context.data_root / "state/benchmarks";
            QStringList candidates;
            if (!selected.isEmpty()) candidates.append(selected);
            else if (runtime::fs::exists(root)) {
                runtime::requireWritablePath(context, root);
                std::vector<std::pair<qint64, QString>> directories;
                QDirIterator iterator(storage::name(root), QDir::Dirs | QDir::NoDotAndDotDot);
                while (iterator.hasNext()) {
                    iterator.next();
                    if (directories.size() >= 4096) reject("BENCH_SESSION_SCAN_LIMIT");
                    directories.emplace_back(iterator.fileInfo().lastModified().toMSecsSinceEpoch(), iterator.fileName());
                }
                std::sort(directories.begin(), directories.end(), [](const auto &left, const auto &right) {
                    return left.first != right.first ? left.first > right.first : left.second < right.second;
                });
                for (const auto &[time, name] : directories) candidates.append(name);
            }
            std::size_t scanBytes = 0;
            const auto read = [&](const path &file) {
                auto bytes = storage::read(context, file);
                scanBytes += static_cast<std::size_t>(bytes.size());
                if (scanBytes > 16 * 1024 * 1024) reject("BENCH_SESSION_SCAN_BYTES");
                return bytes;
            };
            for (const auto &candidate : candidates) {
                if (!validUuid(candidate.toStdString())) continue;
                const auto sessionRoot = root / candidate.toStdString();
                const auto launchPath = sessionRoot / "worker-context.json";
                runtime::requireWritablePath(context, launchPath);
                if (!runtime::fs::exists(launchPath)) continue;
                const auto launch = document(read(launchPath));
                runtime::detail::keysExactly(launch, {"schema", "session_id", "owner", "namespace_id", "instance_id", "producer_id", "core_identity", "output_dir"});
                if (launch.at("namespace_id") != context.namespace_id || launch.at("instance_id") != context.instance_id) {
                    if (!selected.isEmpty()) reject("BENCH_SESSION_IDENTITY");
                    continue;
                }
                if (launch.at("schema") != "aime.v2.worker-context.v1" || launch.at("session_id") != candidate.toStdString()
                        || (launch.at("owner") != "external" && launch.at("owner") != "control_panel")
                        || launch.at("producer_id") != context.components.at("benchmark").component_id)
                    reject("BENCH_SESSION_IDENTITY");
                const auto &core = launch.at("core_identity");
                runtime::verifyCoreIdentityJson(core.dump(), context);
                if (core != document(identity)) reject("BENCH_SESSION_CORE");
                const auto output = runtime::checkedAbsolutePath(runtime::pathFromUtf8(launch.at("output_dir").get<std::string>()));
                if (output != runtime::checkedAbsolutePath(context.benchmark_root / candidate.toStdString())) reject("BENCH_SESSION_OUTPUT");
                const auto sessionFile = sessionRoot / "benchmark-session.json";
                if (!runtime::fs::exists(sessionFile)) {
                    if (!selected.isEmpty()) { result.id = candidate; result.sessionRoot = sessionRoot; result.output = output; }
                    continue;
                }
                const auto bytes = read(sessionFile);
                const auto record = document(bytes);
                matchSession(record, launch, context);
                if (candidate == exitedSession && active(record)) continue;
                std::optional<WindowsChildProcess> peer = std::nullopt;
                peer = WindowsChildProcess::observePeer(workerIdentity(record, context));
                if (active(record)) {
                    if (!peer) {
                        if (!selected.isEmpty()) reject("BENCH_WORKER_EXITED");
                        continue;
                    }
                }
                if (!selected.isEmpty() || active(record) || (result.session.isEmpty() && (previous.isEmpty() || candidate == previous))) {
                    result.id = candidate; result.sessionRoot = sessionRoot; result.output = output;
                    result.session = bytes;
                }
                if (requestStop) {
                    if (!peer || launch.at("owner") != "control_panel") reject("BENCH_STOP_OWNER");
                    const auto authorization = document(storage::read(context, sessionRoot / "benchmark-panel-authorization.json"));
                    if (authorization.at("schema") != "aime.v2.benchmark-authorization.v1") reject("BENCH_STOP_AUTHORIZATION");
                    const auto fields = identityFields(launch);
                    for (const auto &[key, value] : fields.items()) if (authorization.at(key) != value) reject("BENCH_STOP_AUTHORIZATION");
                    auto command = fields;
                    command["schema"] = "aime.v2.benchmark-command.v1"; command["command"] = "stop";
                    command["command_id"] = uuid().toStdString(); command["requested_by"] = "control_panel"; timestamp(command);
                    command["pid"] = record.at("pid"); command["process_creation_filetime"] = record.at("process_creation_filetime");
                    if (peer->exitCode()) reject("BENCH_STOP_PROCESS_EXITED");
                    storage::atomicWrite(context, sessionRoot / "benchmark-command.json", encoded(command), "benchmark_stop");
                }
                if (result.id == candidate && peer) result.process = std::move(peer);
                if (!selected.isEmpty() || active(record)) break;
            }
        } catch (const std::exception &error) { result.error = stableError(error); }
        QMetaObject::invokeMethod(this, [this, result = std::move(result)]() mutable { finished(std::move(result), false); }, Qt::QueuedConnection);
    }));
}
void BenchmarkCoordinator::finished(FileResult result, bool launching) {
    file_running_ = false;
    if (result.generation != generation_) { refresh(); return; }
    if (!result.error.isEmpty()) {
        preparing_ = false; stop_pending_ = false; fail(result.error); return;
    }
    if (launching) {
        try {
            if (!preparing_ || !client_ || !client_->canWrite() || client_->identityJson() != identity_)
                reject("BENCH_PREFLIGHT_IDENTITY_CHANGED");
            validateRuntime(client_->statusJson());
            process_ = std::make_unique<WindowsChildProcess>(WindowsChildProcess::launch(*result.launch));
            id_ = result.id; session_root_ = result.sessionRoot; output_ = result.output;
            session_.clear(); versions_ = result.versions; preparing_ = false; stop_pending_ = false; terminal_reported_ = false;
            lease_released_ = false; terminal_observed_at_ = {};
            state_ = tr("worker 已启动，等待权威会话记录"); deadline_->start(30000);
            QPointer<BenchmarkCoordinator> guard(this);
            emit workerLogReady(id_);
            if (guard) emit changed();
            if (guard) refresh();
        } catch (const std::exception &error) { preparing_ = false; fail(stableError(error)); }
        return;
    }
    if (result.session.isEmpty()) {
        if (process_ && process_->exitCode()) fail(QStringLiteral("BENCH_WORKER_EXITED"));
        else emit changed();
        return;
    }
    try {
        const auto record = document(result.session);
        const bool running = active(record);
        const bool phaseChanged = session_.isEmpty() || document(session_).at("state") != record.at("state");
        const bool logChanged = session_.isEmpty() || id_ != result.id;
        if (id_ != result.id) {
            process_.reset(); terminal_reported_ = false;
            lease_released_ = false; terminal_observed_at_ = {};
        }
        id_ = result.id; session_root_ = result.sessionRoot; output_ = result.output; session_ = result.session;
        QPointer<BenchmarkCoordinator> guard(this);
        if (!lease_released_ || running) protect(true);
        if (!guard) return;
        if (result.process && !process_)
            process_ = std::make_unique<WindowsChildProcess>(std::move(*result.process));
        if (process_) {
            const auto expected = workerIdentity(record, *context_);
            const auto observed = process_->identity();
            if (observed.pid != expected.pid || observed.creation_filetime != expected.creation_filetime
                    || observed.executable != expected.executable || (running && process_->exitCode())) reject("BENCH_SESSION_PROCESS");
        }
        const bool workerAlive = process_ && !process_->exitCode();
        if (logChanged) emit workerLogReady(id_);
        if (!guard) return;
        if (!running && !workerAlive && terminal_observed_at_ == std::chrono::steady_clock::time_point{})
            terminal_observed_at_ = std::chrono::steady_clock::now();
        deadline_->stop(); protect(running || workerAlive || !lease_released_);
        if (!guard) return;
        if (!running && !workerAlive && !lease_released_ && client_ && client_->isConnected()) client_->refreshParameters();
        if (phaseChanged && client_ && client_->isConnected()) client_->refreshParameters();
        state_ = QString::fromStdString(record.at("state").get<std::string>()) + QStringLiteral(" · ") + id_;
        if (record.at("owner") == "external") state_ += tr(" · 外部会话，只读");
        if (stop_pending_ && protected_) state_ += tr(" · 已请求停止，等待 worker 退出与租约释放");
        if (!running) {
            const bool expectedInterruption = stop_pending_ && record.at("state") == "interrupted";
            if (!protected_) { stop_pending_ = false; stop_deadline_->stop(); }
            if (!expectedInterruption && !record.at("error").get<std::string>().empty()) {
                const auto code = stableError(std::runtime_error(record.at("error").get<std::string>()));
                state_ += QLatin1Char('\n') + ErrorPresenter::text(ErrorPresenter::describe(code, QStringLiteral("benchmark-worker")));
                QPointer<BenchmarkCoordinator> guard(this);
                if (phaseChanged) emit errorOccurred(code, QStringLiteral("benchmark-worker"), id_);
                if (!guard) return;
            }
            const auto run = record.at("run_dir").get<std::string>();
            if (!run.empty()) {
                const auto directory = runtime::checkedAbsolutePath(runtime::pathFromUtf8(run));
                if (!runtime::isWithin(directory, output_)) reject("BENCH_REPORT_PATH");
                output_ = directory;
                if (!terminal_reported_ && !protected_) {
                    terminal_reported_ = true;
                    QPointer<BenchmarkCoordinator> guard(this); emit reportReady(storage::name(directory));
                    if (!guard) return;
                }
            }
        }
        emit changed();
    } catch (const std::exception &error) { fail(stableError(error)); }
}
}
