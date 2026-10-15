/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "ErrorPresenter.hpp"
#include "ErrorCode.hpp"
#include "RuntimeLog.hpp"
#include <QCoreApplication>
#include <QRegularExpression>
#include <QUuid>

namespace aime::desktop {
namespace {
QString tr(const char *source) { return QCoreApplication::translate("ErrorPresenter", source); }
struct Explanation { const char *code, *reason, *action; };
constexpr Explanation eventExplanations[] = {
    {"IMPORT_JSON_INVALID", "所选文件不是有效的 JSON 配置，导入未完成。", "选择有效的 v1 settings.json 后重试；当前配置已保留。"},
    {"DIAGNOSTIC_OPEN_DIRECTORY_FAILED", "诊断文件已保存，但无法打开所在文件夹。", "复制保存路径，在文件管理器中打开。"},
    {"CORE_INPUT_LIBRARY_SHA256", "输入库完整性校验失败，输入输出已关闭。", "使用完整且匹配的当前版本载荷，核对输入库完整性后重试。"},
    {"INPUT_LIBRARY_LOAD_FAILED", "输入库加载失败，输入输出已关闭。", "检查输入库、依赖和原生加载错误，再重新检查输入后端。"},
    {"INPUT_EXPORT_MISSING", "输入库缺少所需导出接口。", "使用当前版本匹配的完整输入库，不要从其他版本复制 DLL。"},
    {"INPUT_DEVICE_NOT_FOUND", "未找到所请求后端的输入设备。", "检查设备和驱动后重新检测；如需切换 Windows 后端，请明确确认。"},
    {"INPUT_DEVICE_OPEN_FAILED", "输入设备打开失败。", "检查驱动状态、访问权限和设备占用，再重新检查输入后端。"},
    {"INPUT_BACKEND_INIT_FAILED", "所请求的输入后端初始化失败。", "核对原生错误与驱动状态后重试；切换后端需要明确确认。"},
    {"INPUT_BACKEND_SWITCH_REJECTED", "输入后端切换请求被拒绝，输出保持关闭。", "核对当前操作状态与用户确认结果后重新发起切换。"},
    {"INPUT_BACKEND_SWITCH_FAILED", "输入后端切换失败，输出保持关闭。", "检查原生错误，重新检测设备后再发起切换。"},
    {"INPUT_DISPATCH_FAILED", "输入驱动拒绝本次派发，当前控制需求已停止。", "重新检查输入后端；确认可用后再恢复输出。"},
    {"INPUT_EFFECT_NOT_OBSERVED", "受控输入验证未观察到预期效果。", "检查驱动和目标窗口，再在受控诊断窗口中重新验证。"},
    {"INPUT_EFFECT_INCONCLUSIVE", "输入验证条件不足，尚不能确认实际效果。", "完成受控诊断窗口的验证条件后重试。"},
    {"INPUT_OPERATION_BUSY", "当前输入操作尚未结束。", "查询原操作结果，等待其结束后重新选择。"},
    {"INPUT_OPERATION_INVALID", "输入操作参数不符合当前协议。", "核对当前实例与客户端版本，刷新后重新操作。"},
    {"INPUT_BACKEND_UNSUPPORTED", "当前 Core 实例不支持输入后端选择。", "连接支持此功能的正式 Core 实例。"},
    {"INPUT_SHUTDOWN", "Core 正在退出，本次输入操作未受理。", "等待退出完成，再启动并核对新实例状态。"},
    {"INPUT_OPERATION_UNKNOWN", "Core 未找到所查询的输入操作。", "刷新当前实例状态并核对操作标识，确认后再发起新操作。"},
    {"INPUT_OPERATION_CONFLICT", "输入操作标识与已受理的参数不一致。", "查询已受理的原操作，确认结果后再发起新操作。"},
    {"INPUT_REVISION_STALE", "输入状态已经变化，本次操作未受理。", "刷新输入状态后重新作出选择。"},
    {"INPUT_CONFIRMATION_REQUIRED", "Windows 输入后端尚未得到明确确认。", "在后端选择对话框中确认本次切换。"},
    {"INPUT_BENCHMARK_LOCKED", "Benchmark 正在保护输入状态。", "停止测试并等待收尾后再进行输入操作。"},
    {"INPUT_VERIFICATION_REJECTED", "输入验证条件未满足。", "暂停 Core，释放鼠标按钮，并保持独立诊断窗口在前台后重新验证。"},
    {"INPUT_CURSOR_RESTORE_FAILED", "受控验证结束后未能恢复鼠标位置。", "保留当前暂停状态，检查原生错误并手动调整鼠标位置后再操作。"},
    {"CAPTURE_WINDOW_UNAVAILABLE", "捕获窗口当前不可用。", "恢复目标窗口并核对捕获对象，确认可用后再恢复输出。"},
    {"CAPTURE_OUTPUT_MISMATCH", "捕获对象与当前输出对象不匹配，输出已关闭。", "重新选择并核对捕获与输出对象后再恢复输出。"},
    {"OUTPUT_CAPTURE_OVERLAP", "预览窗口与捕获区域重叠，输出已关闭。", "将预览窗口移出捕获区域，确认捕获安全后再恢复输出。"},
    {"HOTKEY_TRIGGER_REQUIRED", "启用按键跟踪需要有效触发键。", "设置触发键并确认应用成功后再启用按键跟踪。"},
    {"HOTKEY_CONFLICT", "热键设置存在冲突，本次设置未应用。", "修改冲突的热键并重新确认应用。"},
    {"INPUT_TRIGGER_MONITOR_UNAVAILABLE", "触发键监视不可用，按键跟踪输出已关闭。", "检查输入设备和监视状态，重新检查后再恢复输出。"},
    {"CONFIG_APPLY_REJECTED", "Core 拒绝本次配置应用。", "核对参数和运行状态，刷新后重新应用；保留未保存草稿。"},
    {"CONFIG_STATE_MISMATCH", "已保存配置与 Core 已确认状态不一致。", "刷新并核对运行值与草稿，重新应用并确认后再保存。"},
    {"VOICE_INITIALIZATION_FAILED", "语音提示初始化失败。", "检查系统语音组件和音频设备后重试；其它控制功能可继续使用。"},
    {"VOICE_ZH_CN_UNAVAILABLE", "系统没有可用的中文语音。", "安装或启用系统中文语音后重试；已保存的语音选择会保留。"},
    {"VOICE_PLAYBACK_FAILED", "语音提示播放失败。", "检查音频设备和原生错误后重试；其它控制功能可继续使用。"},
    {"CAPTURE_API_FAILED", "捕获接口返回错误，Core 已安全停止。", "核对捕获对象、显示设备和原生 HRESULT 后重启 Core；原参数保留。"},
    {"CORE_CAPTURE_FAILED", "捕获线程发生故障，Core 已安全停止。", "查看首次捕获错误，核对显示器和目标窗口后重启 Core。"},
    {"CORE_DETECTION_FAILED", "检测线程发生故障，Core 已安全停止。", "查看首次检测错误并核对模型、Runtime 和设备状态后重启 Core。"},
    {"CORE_CONTROL_WORKER_FAILED", "控制线程发生故障，Core 已安全停止。", "查看首次控制错误；确认输入与配置后再重启 Core。"},
    {"CORE_CONTROL_SERVER_FAILED", "Core 控制连接服务发生故障，Core 已安全停止。", "查看首次 Socket 错误和实例状态，确认旧实例已退出后重启。"}
};
}
QString ErrorPresenter::identifier(const QString &value) {
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9_.-]{1,128}\\z"));
    return pattern.match(value).hasMatch() ? value : QString{};
}
QString ErrorPresenter::redact(const QString &value, const std::vector<std::string> &secrets) {
    auto result = QString::fromStdString(runtime::redactLogText(value.toUtf8().toStdString(), secrets));
    // Drop the remainder of a line containing an absolute path, including space-containing user paths.
    static const QRegularExpression paths(QStringLiteral(R"((?:[A-Za-z]:[\\/]|\\\\|/(?:home|Users|tmp|var)/)[^\r\n]*)"));
    result.replace(paths, QStringLiteral("[PATH]"));
    static const QRegularExpression pem(QStringLiteral(R"(-----BEGIN [^-]*PRIVATE KEY-----[\s\S]*?(?:-----END [^-]*PRIVATE KEY-----|\z))"));
    result.replace(pem, QStringLiteral("[REDACTED]"));
    static const QRegularExpression bearer(QStringLiteral(R"(\bBearer\s+[^\s,;]+)"), QRegularExpression::CaseInsensitiveOption);
    result.replace(bearer, QStringLiteral("Bearer [REDACTED]"));
    return result.left(2048);
}
PresentedError ErrorPresenter::describe(const QString &raw, const QString &stage,
        const QString &instance, const QString &request, const QString &operation) {
    PresentedError result;
    result.eventId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto safe = QString::fromStdString(runtime::stableErrorCode(raw.toUtf8().toStdString(), "UNKNOWN_ERROR"));
    result.code = safe.section(QLatin1Char(':'), 0, 0);
    result.nativeCode = safe.contains(QLatin1Char(':')) ? safe.section(QLatin1Char(':'), 1) : QString{};
    result.stage = identifier(stage); if (result.stage.isEmpty()) result.stage = QStringLiteral("unknown");
    result.instanceId = identifier(instance); result.requestId = identifier(request); result.operationId = identifier(operation);
    const auto &c = result.code;
    const bool loaderStatus = c == QStringLiteral("CORE_PROCESS_EXITED")
        && (result.nativeCode == QStringLiteral("3221225781") || result.nativeCode == QStringLiteral("3221225595")
            || result.nativeCode == QStringLiteral("3221225794"));
    result.reason = tr("操作未完成；当前错误码尚无专用说明。");
    result.action = tr("保留当前数据，核对状态后重试；必要时导出诊断供排查。");
    if (c == QStringLiteral("CORE_PROCESS_EXITED") && !result.nativeCode.isEmpty())
        result.nativeDomain = loaderStatus ? QStringLiteral("NTSTATUS") : QStringLiteral("ExitStatus");
    if (c == QStringLiteral("CONTROL_AUTHENTICATION") || c == QStringLiteral("CTRL_AUTH_REJECTED")) {
        result.reason = tr("控制请求的身份验证未通过。");
        result.action = tr("在诊断页核对实例和版本，再连接对应版本的已验证实例；不要复制或手动编辑凭据。");
    } else if (c.contains(QStringLiteral("CREDENTIAL")) || c.contains(QStringLiteral("AUTHENTICATION")) || c.contains(QStringLiteral("AUTHORIZATION"))) {
        result.reason = tr("当前实例的凭据不可用或授权校验失败。");
        result.action = tr("重新连接同一版本的已验证实例；不要复制或手动编辑凭据文件。");
    } else if (c.contains(QStringLiteral("HARDWARE_BUSY")) || c.split(QLatin1Char('_')).contains(QStringLiteral("PORT")) || c.contains(QStringLiteral("ENDPOINT"))) {
        result.reason = tr("硬件资源或控制端口已被占用，或端点不符合当前协议。");
        result.action = tr("正常停止占用资源的 AIMe 实例，再通过当前面板启动或重新连接。");
    } else if (c.contains(QStringLiteral("GPU")) || c.contains(QStringLiteral("CUDA")) || c.contains(QStringLiteral("DRIVER")) || c.contains(QStringLiteral("HARDWARE"))) {
        result.reason = tr("GPU、驱动或硬件自检未通过。");
        result.action = tr("检查支持的 GPU 与驱动版本，关闭占用资源的实例后重新启动。");
    } else if (loaderStatus || c.contains(QStringLiteral("DLL")) || c.contains(QStringLiteral("PROVIDER")) || c.contains(QStringLiteral("LOADER")) || c.contains(QStringLiteral("INFERENCE"))) {
        result.reason = tr("运行库、推理提供程序加载或模型自检失败。");
        result.action = tr("使用完整的当前版本载荷，核对 Runtime 和 GPU 驱动；不要从其他版本复制 DLL。");
    } else if (!c.startsWith(QStringLiteral("PACKAGE_")) && (c.contains(QStringLiteral("MODEL")) || c.contains(QStringLiteral("CONTRACT")) || c.contains(QStringLiteral("MANIFEST")) || c.contains(QStringLiteral("HASH")))) {
        result.reason = tr("模型、契约或载荷的身份与完整性校验失败。");
        result.action = tr("重新取得完整且匹配的当前版本；开发模式重新构建并同步载荷。");
    } else if (c.contains(QStringLiteral("IDENTITY")) || c.contains(QStringLiteral("PROCESS")) || c.contains(QStringLiteral("FROZEN"))) {
        result.reason = tr("实例、进程或版本身份不匹配，已拒绝接管。");
        result.action = tr("通过对应版本面板正常停止旧实例，再连接或启动；不要按名称终止其他进程。");
    } else if (c.contains(QStringLiteral("REVISION")) || c.contains(QStringLiteral("CONFLICT")) || c.contains(QStringLiteral("CAS"))) {
        result.reason = tr("Core 或已保存配置发生变化，本次修改未能确认。");
        result.action = tr("刷新并比较运行值与草稿，处理冲突后重新应用；保留未保存草稿。");
    } else if (c.contains(QStringLiteral("LEASE")) || c.contains(QStringLiteral("PROTECTED")) || c.contains(QStringLiteral("LOCKED"))) {
        result.reason = tr("Benchmark 会话正在保护当前实例。");
        result.action = tr("先停止测试并等待 worker 完成收尾，再修改设置或停止 Core。");
    } else if (c.startsWith(QStringLiteral("STORE_")) || c.startsWith(QStringLiteral("SETTINGS_")) || c.contains(QStringLiteral("FILE_FAILED"))
            || (c.startsWith(QStringLiteral("DATA_")) && result.stage.startsWith(QStringLiteral("settings-")))) {
        result.reason = tr("配置或诊断文件读取、校验或提交失败。");
        result.action = tr("检查数据目录权限、磁盘空间与文件占用；保留草稿后重试保存，数据损坏时使用已验证历史恢复。");
        if (!result.nativeCode.isEmpty()) result.nativeDomain = QStringLiteral("QFileDevice");
    } else if (c.contains(QStringLiteral("PATH")) || c.contains(QStringLiteral("DIRECTORY")) || c.contains(QStringLiteral("BOUNDARY")) || c.startsWith(QStringLiteral("CTX_"))) {
        result.reason = tr("运行上下文、目录边界或路径访问校验失败。");
        result.action = tr("检查完整载荷、数据目录权限与磁盘空间；保留原配置并通过正式入口重新启动。");
    } else if (c.startsWith(QStringLiteral("PACKAGE_")) || c.startsWith(QStringLiteral("BENCH_RESULT_"))) {
        result.reason = tr("结果包的结构、版本或完整性校验未通过。");
        result.action = tr("保留原始结果，选择完整且受支持的报告；需要时使用显式迁移工具。");
    } else if (c.startsWith(QStringLiteral("BENCH_"))) {
        result.reason = tr("Benchmark 配置、能力协商或 worker 会话未完成。");
        result.action = tr("核对配置和采集能力，等待会话收尾；查看报告和所选日志后重试。");
    } else if (c.startsWith(QStringLiteral("CONTROL_"))) {
        result.reason = tr("控制请求、连接或协议响应未确认。");
        result.action = tr("重新连接并刷新当前实例状态；在确认前不要重复提交可能已执行的修改。");
    } else if (c.startsWith(QStringLiteral("PROFILE_"))) {
        result.reason = tr("Profile 参数或配置确认未通过。");
        result.action = tr("核对参数约束、运行状态和草稿，刷新后重新应用或重试保存。");
    } else if (c.startsWith(QStringLiteral("LOG_"))) {
        result.reason = tr("日志读取或写入失败，部分记录可能不可用。");
        result.action = tr("检查日志目录权限、磁盘空间与轮转状态，再选择现有记录导出。");
    } else if (c.startsWith(QStringLiteral("DIAGNOSTIC_"))) {
        result.reason = tr("诊断导出未完成。");
        result.action = tr("减少所选日志，检查数据目录权限和磁盘空间后重试。");
    } else if (c.startsWith(QStringLiteral("APP_")) || c.startsWith(QStringLiteral("CORE_"))) {
        result.reason = tr("Core 启动、初始化或运行失败。");
        result.action = tr("检查当前阶段对应的载荷与运行环境，查看所选日志后重新启动。");
    }
    if (!result.nativeCode.isEmpty() && result.nativeDomain.isEmpty()) result.nativeDomain = QStringLiteral("Win32");
    for (const auto &explanation : eventExplanations) {
        if (c != QString::fromLatin1(explanation.code)) continue;
        result.reason = tr(explanation.reason); result.action = tr(explanation.action); break;
    }
    return result;
}
PresentedError ErrorPresenter::describe(const runtime::ErrorEvent &event, const QString &instance) {
    runtime::validateErrorEvent(event);
    auto result = describe(QString::fromStdString(event.code), QString::fromLatin1(runtime::errorName(event.stage)),
        instance, QString::fromStdString(event.request_id), QString::fromStdString(event.operation_id));
    result.eventId = QString::fromStdString(event.event_id);
    result.nativeDomain = event.native_domain == runtime::NativeErrorDomain::None ? QString{} : QString::fromLatin1(runtime::errorName(event.native_domain));
    result.nativeCode = event.native_value ? QString::fromStdString(std::to_string(*event.native_value)) : QString{};
    result.event = event;
    if (event.result == runtime::ErrorResult::Cancelled) {
        result.reason = tr("操作已取消。");
        result.action = tr("按需重新发起操作；原事件证据可在详情中查看。");
    } else if (event.result == runtime::ErrorResult::Succeeded) {
        result.reason = tr("操作已完成；当前事件代码尚无专用说明。");
        result.action = tr("核对当前状态；必要时导出诊断了解事件详情。");
        if (event.code == "INPUT_BACKEND_READY") {
            result.reason = event.stage == runtime::ErrorStage::Initialize ? tr("输入后端已初始化。")
                : event.stage == runtime::ErrorStage::SwitchBackend ? tr("输入后端已切换。") : tr("输入后端已就绪。");
            result.action = tr("核对当前输入后端，再按需进行受控验证。");
        } else if (event.code == "INPUT_DESKTOP_OBSERVED" && event.stage == runtime::ErrorStage::Verify) {
            result.reason = tr("受控输入验证已观察到预期桌面效果。");
            result.action = tr("核对验证结果，再按需继续操作。");
        } else if (event.code == "INPUT_DISPATCH_FAILED" && event.state == runtime::ErrorState::Ready) {
            result.reason = tr("输入分发已恢复。");
            result.action = tr("核对输入状态，再按需继续操作。");
        }
    }
    return result;
}
QString ErrorPresenter::text(const PresentedError &error) {
    return tr("阶段：%1 · %2%3\n%4\n下一步：%5").arg(error.stage, error.code,
        error.nativeCode.isEmpty() ? QString{} : QStringLiteral(" (%1:%2)").arg(error.nativeDomain, error.nativeCode), error.reason, error.action);
}
}
