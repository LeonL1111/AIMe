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
    } else if (c.contains(QStringLiteral("HARDWARE_BUSY")) || c.contains(QStringLiteral("PORT")) || c.contains(QStringLiteral("ENDPOINT"))) {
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
    return result;
}
QString ErrorPresenter::text(const PresentedError &error) {
    return tr("阶段：%1 · %2%3\n%4\n下一步：%5").arg(error.stage, error.code,
        error.nativeCode.isEmpty() ? QString{} : QStringLiteral(" (%1:%2)").arg(error.nativeDomain, error.nativeCode), error.reason, error.action);
}
}
