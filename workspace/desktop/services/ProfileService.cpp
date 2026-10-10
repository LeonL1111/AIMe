/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "ProfileService.hpp"
#include "SettingsStore.hpp"
#include <stdexcept>
#include <utility>
#include <QFile>

namespace aime::desktop {
namespace {
bool hash(std::string_view value, std::string_view alphabet) {
    return value.size() == 64 && value.find_first_not_of(alphabet) == std::string_view::npos;
}
aimer::TrackingProfile decodeProfile(std::string_view text, const aimer::TrackingConfig &config) {
    try { return aimer::ProfileCodec::decode(text, config); }
    catch (const std::invalid_argument &error) { throw std::runtime_error(error.what()); }
}
}
ProfileService::ProfileService(runtime::RuntimeContext context, const aimer::TrackingConfig &config,
        storage::WriteObserver observer) : context_(std::move(context)), config_(config), observer_(std::move(observer)) {}
void ProfileService::validateReference(const ProfileReference &reference) {
    if (!hash(reference.document_sha256, "0123456789abcdef")
            || !hash(reference.profile_sha256, "0123456789ABCDEF")
            || !hash(reference.manifest_sha256, "0123456789ABCDEF")
            || reference.relative_profile_path != "profiles/" + reference.document_sha256 + ".json")
        throw std::runtime_error("STORE_PROFILE_REFERENCE");
}
ProfileReference ProfileService::prepare(std::string_view document) const {
    const auto profile = decodeProfile(document, config_);
    const auto raw = runtime::sha256Text(document);
    const ProfileReference reference{"profiles/" + raw + ".json", raw, profile.profileSha256, profile.manifestSha256};
    storage::directory(context_, context_.data_root / "profiles");
    storage::immutableWrite(context_, context_.data_root / runtime::pathFromUtf8(reference.relative_profile_path),
        QByteArray(document.data(), static_cast<qsizetype>(document.size())), "profile", observer_);
    (void)load(reference);
    return reference;
}
aimer::TrackingProfile ProfileService::load(const ProfileReference &reference) const {
    validateReference(reference);
    const auto bytes = storage::read(context_, context_.data_root / runtime::pathFromUtf8(reference.relative_profile_path));
    const std::string_view text(bytes.constData(), static_cast<std::size_t>(bytes.size()));
    if (runtime::sha256Text(text) != reference.document_sha256) throw std::runtime_error("STORE_PROFILE_RAW_HASH");
    auto profile = decodeProfile(text, config_);
    if (profile.profileSha256 != reference.profile_sha256 || profile.manifestSha256 != reference.manifest_sha256)
        throw std::runtime_error("STORE_PROFILE_HASH");
    return profile;
}
ImportedProfileDocument ProfileService::readImport(const runtime::fs::path &path,
        const PackageCancellation &cancelled) const {
    const auto cancel = [&] { if (cancelled && cancelled()) throw std::runtime_error("PACKAGE_CANCELLED"); };
    cancel();
    const auto selected = runtime::checkedAbsolutePath(path);
    if (AnalysisPackageReader::isZip(selected)) {
        try {
            auto package = AnalysisPackageReader::read(selected, config_, cancelled);
            if (!package.profile) throw std::runtime_error("PACKAGE_PROFILE_UNSUPPORTED");
            return {std::move(package.profile_document), std::move(*package.profile)};
        } catch (const std::invalid_argument &error) { throw std::runtime_error(error.what()); }
    }
    if (QString::fromStdWString(selected.extension().native()).compare(QStringLiteral(".zip"), Qt::CaseInsensitive) == 0)
        throw std::runtime_error("PACKAGE_ZIP_OPEN");
    QFile file(storage::name(selected));
    if (!file.open(QIODevice::ReadOnly) || file.size() < 0 || file.size() > 1024 * 1024)
        throw std::runtime_error("PROFILE_IMPORT_READ");
    const auto declared = file.size();
    std::string bytes;
    while (!file.atEnd()) {
        cancel();
        const auto chunk = file.read(64 * 1024);
        if (chunk.isEmpty() || bytes.size() + static_cast<std::size_t>(chunk.size()) > 1024 * 1024)
            throw std::runtime_error("PROFILE_IMPORT_READ");
        bytes.append(chunk.constData(), static_cast<std::size_t>(chunk.size()));
    }
    if (file.error() != QFileDevice::NoError || static_cast<qint64>(bytes.size()) != declared || file.size() != declared)
        throw std::runtime_error("PROFILE_IMPORT_READ");
    cancel();
    aimer::TrackingProfile profile;
    try { profile = aimer::ProfileCodec::decodeCompatible(bytes, config_, runtime::pathToUtf8(selected.stem())); }
    catch (const std::invalid_argument &error) { throw std::runtime_error(error.what()); }
    return {std::move(bytes), std::move(profile)};
}
ProfileReference ProfileService::exportSaved(const runtime::fs::path &destination) const {
    const auto selected = runtime::checkedAbsolutePath(destination);
    auto output = context_;
    output.data_root = selected.parent_path();
    for (const auto &root : {context_.package_root, context_.data_root, context_.state_root,
            context_.logs_root, context_.benchmark_root, context_.cache_root, context_.temp_root,
            context_.runtime_root, context_.model_file.parent_path(), context_.contracts_dir})
        if (!root.empty()) output.protected_roots.push_back(root);
    runtime::requireWritablePath(output, selected);
    ProfileReference reference;
    QByteArray bytes;
    {
        const storage::SettingsOwner owner(context_);
        const auto settingsFile = context_.data_root / "settings.json";
        runtime::requireWritablePath(context_, settingsFile);
        if (!QFile::exists(storage::name(settingsFile))) throw std::runtime_error("PROFILE_EXPORT_NO_SAVED");
        try {
            reference = SettingsStore(context_, config_).decode(storage::read(context_, settingsFile).toStdString()).profile;
            (void)load(reference);
            bytes = storage::read(context_, context_.data_root /
                runtime::pathFromUtf8(reference.relative_profile_path));
            if (runtime::sha256Text(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size()))) !=
                    reference.document_sha256)
                throw std::runtime_error("STORE_PROFILE_RAW_HASH");
        } catch (const std::runtime_error &) {
            throw std::runtime_error("PROFILE_EXPORT_SAVED_INVALID");
        }
    }
    runtime::fs::path pending;
    const auto observe = [&](const std::string_view phase, QSaveFile *file) {
        if (phase == "profile_export_opened")
            pending = runtime::fs::path(file->fileName().toStdWString());
        if (observer_) observer_(phase, file);
    };
    try {
        storage::immutableWrite(output, selected, bytes, "profile_export", observe);
    } catch (...) {
        if (!pending.empty() && QFile::exists(storage::name(pending))) {
            runtime::requireWritablePath(output, pending);
            if (!QFile::remove(storage::name(pending)))
                throw std::runtime_error("PROFILE_EXPORT_PENDING_CLEANUP");
        }
        throw;
    }
    return reference;
}
}
