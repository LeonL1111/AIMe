/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "AnalysisPackageReader.hpp"
#include "JsonSupport.hpp"
#include <QCryptographicHash>
#include <QStringDecoder>
#include <QStringList>
#include <windows.h>
#include <mz.h>
#include <mz_strm.h>
#include <mz_zip.h>
#include <zlib.h>
#include <array>
#include <algorithm>
#include <exception>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <type_traits>

namespace aime::desktop {
namespace {
using runtime::detail::Json;
constexpr std::uint64_t memberLimit = 2ULL * 1024 * 1024 * 1024;
constexpr std::uint64_t totalLimit = 4ULL * 1024 * 1024 * 1024;
constexpr std::size_t jsonLimit = 1024 * 1024;
constexpr std::size_t memberCountLimit = 128;
[[noreturn]] void fail(const char *code) { throw std::runtime_error(code); }
void checkCancel(const PackageCancellation &cancelled) {
    if (cancelled && cancelled()) fail("PACKAGE_CANCELLED");
}
void check(int32_t status, const char *code) { if (status != MZ_OK) fail(code); }
struct InputGuard {
    HANDLE handle = INVALID_HANDLE_VALUE;
    explicit InputGuard(const runtime::fs::path &path) {
        handle = CreateFileW(runtime::detail::windowsApiPath(path).c_str(), GENERIC_READ,
            FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (handle == INVALID_HANDLE_VALUE) fail("PACKAGE_INPUT_OPEN");
        BY_HANDLE_FILE_INFORMATION info = {};
        if (!GetFileInformationByHandle(handle, &info) || info.nNumberOfLinks != 1
                || (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))) {
            CloseHandle(handle); handle = INVALID_HANDLE_VALUE; fail("PACKAGE_INPUT_TYPE");
        }
    }
    ~InputGuard() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
    InputGuard(const InputGuard &) = delete;
    InputGuard &operator=(const InputGuard &) = delete;
};
void deleteZip(void *value) { mz_zip_close(value); mz_zip_delete(&value); }
// Poll on compressed input as well as expanded output; no exception crosses the C callback boundary.
struct CancellableStream {
    mz_stream header;
    HANDLE handle;
    const PackageCancellation *cancelled;
    bool stopped = false;
    std::exception_ptr exception = nullptr;
    DWORD last_error = ERROR_SUCCESS;
    static CancellableStream &self(void *value) { return *static_cast<CancellableStream *>(value); }
    static int32_t isOpen(void *value) { return self(value).handle != INVALID_HANDLE_VALUE ? MZ_OK : MZ_OPEN_ERROR; }
    static int32_t read(void *value, void *buffer, int32_t size) {
        auto &input = self(value);
        try { if (*input.cancelled && (*input.cancelled)()) input.stopped = true; }
        catch (...) { input.exception = std::current_exception(); input.stopped = true; }
        if (input.stopped) return MZ_READ_ERROR;
        if (size < 0) return MZ_PARAM_ERROR;
        DWORD read = 0;
        if (!ReadFile(input.handle, buffer, static_cast<DWORD>((std::min)(size, int32_t{64 * 1024})), &read, nullptr)) {
            input.last_error = GetLastError(); return MZ_READ_ERROR;
        }
        return static_cast<int32_t>(read);
    }
    static int64_t tell(void *value) {
        LARGE_INTEGER offset = {}, position = {};
        auto &input = self(value);
        if (!SetFilePointerEx(input.handle, offset, &position, FILE_CURRENT)) {
            input.last_error = GetLastError(); return MZ_TELL_ERROR;
        }
        return position.QuadPart;
    }
    static int32_t seek(void *value, int64_t distance, int32_t origin) {
        if (origin != MZ_SEEK_SET && origin != MZ_SEEK_CUR && origin != MZ_SEEK_END) return MZ_PARAM_ERROR;
        LARGE_INTEGER offset = {}; offset.QuadPart = distance;
        auto &input = self(value);
        if (!SetFilePointerEx(input.handle, offset, nullptr, static_cast<DWORD>(origin))) {
            input.last_error = GetLastError(); return MZ_SEEK_ERROR;
        }
        return MZ_OK;
    }
    static int32_t error(void *value) { return self(value).stopped || self(value).last_error != ERROR_SUCCESS ? MZ_READ_ERROR : MZ_OK; }
    inline static mz_stream_vtbl interface = {nullptr, isOpen, read, nullptr, tell, seek, nullptr,
        error, nullptr, nullptr, nullptr, nullptr};
    CancellableStream(HANDLE file, const PackageCancellation &cancel) : header{&interface, nullptr}, handle(file), cancelled(&cancel) {}
    void rethrow() const {
        if (exception) std::rethrow_exception(exception);
        if (stopped) fail("PACKAGE_CANCELLED");
    }
};
static_assert(std::is_standard_layout_v<CancellableStream>);
struct Archive {
    InputGuard guard;
    CancellableStream input;
    std::unique_ptr<void, decltype(&deleteZip)> zip{mz_zip_create(), deleteZip};
    bool opened = false;
    explicit Archive(const runtime::fs::path &path, const PackageCancellation &cancelled) : guard(path), input(guard.handle, cancelled) {
        if (!zip) fail("PACKAGE_MEMORY");
        check(mz_zip_set_recover(zip.get(), 0), "PACKAGE_ZIP_OPEN");
        opened = mz_zip_open(zip.get(), &input, MZ_OPEN_MODE_READ) == MZ_OK;
        input.rethrow();
    }
    void checked(int32_t status, const char *code) const { input.rethrow(); check(status, code); }
};
QString decodeName(std::string_view bytes, bool utf8) {
    if (utf8) {
        QStringDecoder decoder(QStringDecoder::Utf8);
        QString text = decoder(QByteArrayView(bytes.data(), static_cast<qsizetype>(bytes.size())));
        if (decoder.hasError()) fail("PACKAGE_PATH_ENCODING");
        return text;
    }
    const auto length = MultiByteToWideChar(437, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
    if (length <= 0) fail("PACKAGE_PATH_ENCODING");
    std::wstring wide(static_cast<std::size_t>(length), L'\0');
    if (MultiByteToWideChar(437, 0, bytes.data(), static_cast<int>(bytes.size()), wide.data(), length) != length)
        fail("PACKAGE_PATH_ENCODING");
    return QString::fromStdWString(wide);
}
std::string safeName(const QString &text) {
    if (text.isEmpty() || text.startsWith(u'/') || text.contains(u'\\') || text.contains(QChar(0))
            || text.contains(u':')) fail("PACKAGE_PATH");
    auto candidate = text;
    const bool directory = candidate.endsWith(u'/');
    if (directory) candidate.chop(1);
    if (candidate.isEmpty()) fail("PACKAGE_PATH");
    for (const auto &part : candidate.split(u'/'))
        if (part.isEmpty() || part == u"." || part == u"..") fail("PACKAGE_PATH");
    return text.toUtf8().toStdString();
}
// Uppercase expansion followed by folding also detects Unicode multi-character aliases.
QString collisionKey(const std::string &name) { return QString::fromUtf8(name).toUpper().toCaseFolded(); }
std::string digest(const Json &value) {
    if (!value.is_string()) fail("PACKAGE_HASH_TYPE");
    auto text = value.get<std::string>();
    if (text.size() != 64 || text.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
        fail("PACKAGE_HASH");
    std::transform(text.begin(), text.end(), text.begin(), [](char ch) {
        return ch >= 'A' && ch <= 'F' ? static_cast<char>(ch + ('a' - 'A')) : ch;
    });
    return text;
}
struct Member {
    std::int64_t offset;
    std::uint64_t size;
    std::string raw_name;
    std::uint16_t flags;
    std::uint16_t method;
    std::uint64_t compressed_size;
    std::uint32_t crc;
};
std::map<std::string, Member> metadata(Archive &archive, const PackageCancellation &cancelled) {
    std::uint64_t declared = 0;
    check(mz_zip_get_number_entry(archive.zip.get(), &declared), "PACKAGE_ZIP_METADATA");
    if (declared > memberCountLimit) fail("PACKAGE_MEMBER_COUNT");
    std::map<std::string, Member> members;
    std::set<QString> seen;
    std::uint64_t total = 0, count = 0;
    auto status = mz_zip_goto_first_entry(archive.zip.get());
    while (status == MZ_OK) {
        checkCancel(cancelled);
        if (++count > memberCountLimit) fail("PACKAGE_MEMBER_COUNT");
        mz_zip_file *info = nullptr;
        check(mz_zip_entry_get_info(archive.zip.get(), &info), "PACKAGE_ZIP_METADATA");
        if (!info || !info->filename || info->compressed_size < 0 || info->uncompressed_size < 0
                || info->disk_number != 0) fail("PACKAGE_ZIP_METADATA");
        const std::string raw(info->filename, info->filename_size);
        const auto name = safeName(decodeName(raw, (info->flag & (1 << 11)) != 0));
        if (!seen.insert(collisionKey(name)).second) fail("PACKAGE_DUPLICATE_MEMBER");
        if (((info->external_fa >> 16) & 0170000) == 0120000 || (info->linkname && *info->linkname))
            fail("PACKAGE_SYMLINK");
        if ((info->flag & (1 | 64)) || info->aes_version || info->aes_strength) fail("PACKAGE_ENCRYPTED");
        if (info->compression_method != 0 && info->compression_method != 8 && info->compression_method != 12
                && info->compression_method != 14 && info->compression_method != 93) fail("PACKAGE_METHOD");
        const auto size = static_cast<std::uint64_t>(info->uncompressed_size);
        if (name.ends_with('/')) {
            if (size != 0) fail("PACKAGE_DIRECTORY_DATA");
        } else {
            if (size > memberLimit) fail("PACKAGE_MEMBER_SIZE");
            total += size;
            if (total > totalLimit) fail("PACKAGE_TOTAL_SIZE");
            const auto compressed = static_cast<std::uint64_t>((std::max)(std::int64_t{1}, info->compressed_size));
            if (size > jsonLimit && compressed <= memberLimit && size > compressed * 250ULL)
                fail("PACKAGE_COMPRESSION_RATIO");
            members.emplace(name, Member{mz_zip_get_entry(archive.zip.get()), size, raw, info->flag, info->compression_method,
                static_cast<std::uint64_t>(info->compressed_size), info->crc});
        }
        status = mz_zip_goto_next_entry(archive.zip.get());
    }
    archive.input.rethrow();
    if (status != MZ_END_OF_LIST || count != declared) fail("PACKAGE_ZIP_METADATA");
    return members;
}
struct ReadMember { std::string bytes; std::string sha256; std::uint64_t size; };
ReadMember readMember(Archive &archive, const Member &member, bool retain, const PackageCancellation &cancelled) {
    checkCancel(cancelled);
    if (retain && member.size > jsonLimit) fail("PACKAGE_JSON_SIZE");
    archive.checked(mz_zip_goto_entry(archive.zip.get(), member.offset), "PACKAGE_ZIP_METADATA");
    if (member.method == MZ_COMPRESS_METHOD_LZMA) {
        archive.checked(mz_zip_entry_read_open(archive.zip.get(), 1, nullptr), "PACKAGE_MEMBER_READ");
        std::array<std::uint8_t, 9> properties = {};
        const auto count = mz_zip_entry_read(archive.zip.get(), properties.data(), static_cast<int32_t>(properties.size()));
        archive.input.rethrow();
        archive.checked(mz_zip_entry_read_close(archive.zip.get(), nullptr, nullptr, nullptr), "PACKAGE_MEMBER_READ");
        if (count != 9 || properties[2] != 5 || properties[3] != 0 || properties[4] >= 9 * 5 * 5)
            fail("PACKAGE_LZMA_PROPERTIES");
        const auto dictionary = std::uint32_t{properties[5]} | (std::uint32_t{properties[6]} << 8)
            | (std::uint32_t{properties[7]} << 16) | (std::uint32_t{properties[8]} << 24);
        if (dictionary > 64 * 1024 * 1024) fail("PACKAGE_DECODER_MEMORY");
        archive.checked(mz_zip_goto_entry(archive.zip.get(), member.offset), "PACKAGE_ZIP_METADATA");
    }
    archive.checked(mz_zip_entry_read_open(archive.zip.get(), 0, nullptr), "PACKAGE_MEMBER_READ");
    mz_zip_file *local = nullptr;
    archive.checked(mz_zip_entry_get_local_info(archive.zip.get(), &local), "PACKAGE_LOCAL_HEADER");
    if (!local || !local->filename || std::string_view(local->filename, local->filename_size) != member.raw_name
            || local->flag != member.flags || local->compression_method != member.method)
        fail("PACKAGE_LOCAL_HEADER");
    QCryptographicHash hash(QCryptographicHash::Sha256);
    std::array<char, 64 * 1024> buffer{};
    ReadMember result = {{}, {}, 0};
    auto crc = crc32(0, nullptr, 0);
    for (;;) {
        checkCancel(cancelled);
        const auto size = mz_zip_entry_read(archive.zip.get(), buffer.data(), static_cast<int32_t>(buffer.size()));
        archive.input.rethrow();
        if (size < 0) fail("PACKAGE_MEMBER_READ");
        if (size == 0) break;
        result.size += static_cast<std::uint64_t>(size);
        if (result.size > member.size || result.size > memberLimit) fail("PACKAGE_MEMBER_SIZE");
        hash.addData(QByteArrayView(buffer.data(), size));
        crc = crc32(crc, reinterpret_cast<const Bytef *>(buffer.data()), static_cast<uInt>(size));
        if (retain) {
            if (result.size > jsonLimit) fail("PACKAGE_JSON_SIZE");
            result.bytes.append(buffer.data(), static_cast<std::size_t>(size));
        }
    }
    void *compressed = nullptr;
    int64_t consumed = 0;
    check(mz_zip_entry_get_compress_stream(archive.zip.get(), &compressed), "PACKAGE_MEMBER_READ");
    check(mz_stream_get_prop_int64(compressed, MZ_STREAM_PROP_TOTAL_IN, &consumed), "PACKAGE_MEMBER_READ");
    archive.checked(mz_zip_entry_read_close(archive.zip.get(), nullptr, nullptr, nullptr), "PACKAGE_MEMBER_CRC");
    if (crc != member.crc) fail("PACKAGE_MEMBER_CRC");
    if (consumed < 0 || static_cast<std::uint64_t>(consumed) != member.compressed_size) fail("PACKAGE_COMPRESSED_SIZE");
    if (result.size != member.size) fail("PACKAGE_MEMBER_SIZE");
    result.sha256 = hash.result().toHex().toStdString();
    return result;
}
AnalysisPackage readBenchmarkPackage(Archive &archive, const std::map<std::string, Member> &members,
        std::string packageBytes, const Json &package, const aimer::TrackingConfig &config,
        const runtime::fs::path &path, const PackageCancellation &cancelled) {
    const auto references = BenchmarkResultReader::references(packageBytes);
    if (!package.contains("schema_version") || package["schema_version"] != references.at("package").version)
        fail("PACKAGE_BENCHMARK_VERSION");
    const bool current = std::all_of(references.begin(), references.end(),
        [](const auto &item) { return item.second.version.starts_with("1."); });
    std::map<std::string, std::pair<std::string, Json>> descriptions = {
        {"run.json", {"result", "aime.benchmark.result"}},
        {"parameter_profile.json", {"profile", "aimer.v1.23.tracking-profile.v1"}},
        {"parameter_snapshot.json", {"parameter-snapshot", "original"}},
        {"samples_spec.json", {"samples-definition", "aime.benchmark.samples"}},
        {"metrics_spec.json", {"metrics-definition", "aime.benchmark.metrics"}},
        {"performance_telemetry.json", {"performance", "aimer.v1.16.performance.v1"}},
        {"summary.md", {"derived-summary", nullptr}}};
    for (const auto *stream : {"metrics", "tracking_trace", "tracking_episodes", "selection_candidates", "acquisition_trace", "raw_input_trace"}) {
        const std::string csv = std::string(stream) + ".csv";
        descriptions.emplace(csv, std::pair<std::string, Json>{"csv", nullptr});
        descriptions.emplace(csv + ".meta.json", std::pair<std::string, Json>{"csv-meta", "aime.benchmark.samples"});
    }
    if (!package.contains("members") || !package["members"].is_array()) fail("PACKAGE_FILES");
    std::set<QString> seen;
    std::map<std::string, std::pair<std::string, std::uint64_t>> expected;
    for (const auto &entry : package["members"]) {
        if (!entry.is_object() || !entry.contains("path") || !entry["path"].is_string()
                || !entry.contains("sha256") || !entry.contains("size") || !entry["size"].is_number_integer()
                || (!entry["size"].is_number_unsigned() && entry["size"].get<std::int64_t>() < 0)) fail("PACKAGE_FILES");
        const auto name = safeName(QString::fromUtf8(entry["path"].get<std::string>()));
        if (name == "package.json" || (current && name.find('/') != std::string::npos) || !seen.insert(collisionKey(name)).second)
            fail("PACKAGE_FILES");
        if (current) {
            if (!references.at("package").recognized && !descriptions.contains(name)) {
                if (name.ends_with(".csv") && entry.value("role", Json{}) == "csv" && entry.value("schema", Json{}) == nullptr)
                    descriptions.emplace(name, std::pair<std::string, Json>{"csv", nullptr});
                else if (name.ends_with(".csv.meta.json") && entry.value("role", Json{}) == "csv-meta"
                        && entry.value("schema", Json{}) == "aime.benchmark.samples")
                    descriptions.emplace(name, std::pair<std::string, Json>{"csv-meta", "aime.benchmark.samples"});
            }
            if (!descriptions.contains(name) || entry.value("role", Json{}) != descriptions.at(name).first
                    || entry.value("schema", Json{}) != descriptions.at(name).second) fail("PACKAGE_MEMBER_ROLE");
        }
        expected.emplace(name, std::pair{digest(entry["sha256"]), entry["size"].get<std::uint64_t>()});
    }
    if (current && expected.size() != descriptions.size()) fail("PACKAGE_FILE_SET");
    if (current) {
        for (const auto &[name, description] : descriptions) {
            if (description.first == "csv" && !expected.contains(name + ".meta.json")) fail("PACKAGE_CSV_METADATA");
            if (description.first == "csv-meta" && !expected.contains(name.substr(0, name.size() - 10)))
                fail("PACKAGE_CSV_METADATA");
        }
    }
    if (expected.size() + 1 != members.size()) fail("PACKAGE_FILE_SET");
    std::map<std::string, std::string> documents;
    std::vector<VerifiedPackageMember> verified;
    for (const auto &[name, specification] : expected) {
        if (!members.contains(name) || members.at(name).size != specification.second) fail("PACKAGE_FILE_SIZE");
        const bool retain = current && descriptions.contains(name) && name.ends_with(".json");
        auto value = readMember(archive, members.at(name), retain, cancelled);
        if (value.sha256 != specification.first) fail("PACKAGE_FILE_HASH");
        if (retain) documents.emplace(name, std::move(value.bytes));
        verified.push_back({name, value.sha256, value.size});
    }
    if (!current) {
        auto result = BenchmarkResultReader::unsupportedPackage(packageBytes);
        return {AnalysisPackageFormat::Benchmark, std::move(packageBytes), {}, std::nullopt,
                std::move(verified), std::move(result)};
    }
    if (!documents.contains("parameter_profile.json")) fail("PACKAGE_PROFILE_MISSING");
    if (!documents.contains("run.json")) fail("PACKAGE_RESULT_MISSING");
    auto result = BenchmarkResultReader::read(documents.at("run.json"),
        current ? documents.at("metrics_spec.json") : std::string{});
    const auto run = runtime::detail::objectFromJson(documents.at("run.json"), "BENCH");
    if (package.value("benchmark_versions", Json{}) != run.value("benchmark_versions", Json{})
            || package.value("source", Json{}) != run.value("source", Json{})) fail("PACKAGE_RESULT_IDENTITY");
    if (current) {
        if (package.value("state", Json{}) != run.value("state", Json{})) fail("PACKAGE_RESULT_STATE");
        if (!run.contains("artifacts") || !run["artifacts"].is_array() || run["artifacts"].size() + 2 != expected.size())
            fail("PACKAGE_RESULT_ARTIFACTS");
        std::set<std::string> artifactNames;
        for (const auto &artifact : run["artifacts"]) {
            if (!artifact.is_object() || !artifact.contains("path") || !artifact["path"].is_string()) fail("PACKAGE_RESULT_ARTIFACTS");
            const auto name = artifact["path"].get<std::string>();
            if (name == "run.json" || name == "summary.md" || !expected.contains(name) || !artifactNames.insert(name).second
                    || artifact.value("role", Json{}) != descriptions.at(name).first
                    || artifact.value("sha256", Json{}) != expected.at(name).first
                    || artifact.value("size", Json{}) != expected.at(name).second) fail("PACKAGE_RESULT_ARTIFACTS");
        }
        const auto samples = runtime::detail::objectFromJson(documents.at("samples_spec.json"), "BENCH");
        if (samples.value("schema", Json{}) != "aime.benchmark.samples"
                || samples.value("schema_version", Json{}) != references.at("samples").version) fail("PACKAGE_SAMPLES_DEFINITION");
        if (references.at("samples").recognized && runtime::sha256Text(documents.at("samples_spec.json"))
                != "2ca2ac4c1135c9d131e3230cc1faf786ebdd626926567a76bb98cf6e5e70515c") fail("PACKAGE_SAMPLES_DEFINITION_HASH");
        if (!samples.contains("streams") || !samples["streams"].is_array()) fail("PACKAGE_SAMPLES_DEFINITION");
        std::set<std::string> streams, streamFiles;
        for (const auto &stream : samples["streams"]) {
            if (!stream.is_object() || !stream.contains("file") || !stream["file"].is_string()
                    || !stream.contains("stream_id") || !stream["stream_id"].is_string() || !stream.contains("fields"))
                fail("PACKAGE_SAMPLES_DEFINITION");
            const auto csv = stream["file"].get<std::string>();
            const auto id = stream["stream_id"].get<std::string>();
            if (!streams.insert(id).second || !streamFiles.insert(csv).second
                    || !documents.contains(csv + ".meta.json") || !expected.contains(csv))
                fail("PACKAGE_SAMPLES_DEFINITION");
            const auto sidecar = runtime::detail::objectFromJson(documents.at(csv + ".meta.json"), "BENCH");
            if (sidecar.value("benchmark_versions", Json{}) != package["benchmark_versions"]
                    || sidecar.value("source", Json{}) != package["source"] || sidecar.value("schema", Json{}) != "aime.benchmark.samples"
                    || sidecar.value("schema_version", Json{}) != references.at("samples").version
                    || sidecar.value("file", Json{}) != csv || sidecar.value("stream_id", Json{}) != id
                    || sidecar.value("fields", Json{}) != stream["fields"]
                    || sidecar.value("csv_sha256", Json{}) != expected.at(csv).first
                    || sidecar.value("csv_size", Json{}) != expected.at(csv).second
                    || sidecar.value("state", Json{}) != package["state"]) fail("PACKAGE_CSV_METADATA");
            if (!run.contains("collection") || run["collection"].value("samples_schema_version", Json{}) != references.at("samples").version
                    || !run["collection"].contains("fields") || run["collection"]["fields"].value(id, Json{}) != stream["fields"])
                fail("PACKAGE_COLLECTION");
        }
        const auto csvCount = std::count_if(descriptions.begin(), descriptions.end(),
            [](const auto &item) { return item.second.first == "csv"; });
        if (streams.size() != static_cast<std::size_t>(csvCount)) fail("PACKAGE_SAMPLES_DEFINITION");
        const auto performance = runtime::detail::objectFromJson(documents.at("performance_telemetry.json"), "BENCH");
        if (performance.value("schema", Json{}) != "aimer.v1.16.performance.v1"
                || performance.value("benchmark_versions", Json{}) != package["benchmark_versions"]
                || performance.value("source", Json{}) != package["source"]
                || performance.value("collection", Json{}) != run["collection"]) fail("PACKAGE_PERFORMANCE_IDENTITY");
    }
    checkCancel(cancelled);
    auto profileBytes = documents.at("parameter_profile.json");
    auto profile = aimer::ProfileCodec::decodeCompatible(profileBytes, config, runtime::pathToUtf8(path.stem()));
    if (current) {
        const auto &source = package.at("source");
        if (source.value("profile_document_sha256", Json{}) != runtime::sha256Text(profileBytes)
                || !source.contains("profile_canonical_sha256") || digest(source["profile_canonical_sha256"]) != digest(Json(profile.profileSha256))
                || !source.contains("parameter_manifest_sha256") || digest(source["parameter_manifest_sha256"]) != digest(Json(profile.manifestSha256)))
            fail("PACKAGE_PROFILE_IDENTITY");
    }
    return {AnalysisPackageFormat::Benchmark, std::move(packageBytes), std::move(profileBytes),
            std::move(profile), std::move(verified), std::move(result)};
}
}
AnalysisPackageFormat AnalysisPackageReader::dispatch(std::string_view schema) {
    if (schema == "aimer.v1.23.analysis-package.v1") return AnalysisPackageFormat::LegacyV123;
    if (schema == "aime.benchmark.analysis-package") return AnalysisPackageFormat::Benchmark;
    fail("PACKAGE_SCHEMA");
}
bool AnalysisPackageReader::isZip(const runtime::fs::path &path) {
    const PackageCancellation cancelled;
    Archive archive(runtime::checkedAbsolutePath(path), cancelled);
    return archive.opened;
}
AnalysisPackage AnalysisPackageReader::read(const runtime::fs::path &path,
        const aimer::TrackingConfig &config, const PackageCancellation &cancelled) {
    checkCancel(cancelled);
    Archive archive(runtime::checkedAbsolutePath(path), cancelled);
    if (!archive.opened) fail("PACKAGE_ZIP_OPEN");
    const auto members = metadata(archive, cancelled);
    const auto manifest = members.find("package.json");
    if (manifest == members.end()) fail("PACKAGE_MANIFEST_MISSING");
    auto packageBytes = readMember(archive, manifest->second, true, cancelled).bytes;
    const auto package = runtime::detail::objectFromJson(packageBytes, "PACKAGE");
    if (!package.contains("schema") || !package["schema"].is_string()) fail("PACKAGE_SCHEMA");
    const auto format = dispatch(package["schema"].get<std::string>());
    if (format == AnalysisPackageFormat::Benchmark)
        return readBenchmarkPackage(archive, members, std::move(packageBytes), package, config, path, cancelled);
    if (!package.contains("version") || package["version"] != Json("v1.23")) fail("PACKAGE_VERSION");
    if (!package.contains("manifest_sha256")) fail("PACKAGE_PARAMETER_MANIFEST");
    const auto packageManifest = digest(package["manifest_sha256"]);
    if (packageManifest != digest(Json(config.snapshot()->manifestSha256())) &&
        packageManifest != digest(Json(aimer::legacyTrackingManifestSha256)))
        fail("PACKAGE_PARAMETER_MANIFEST");
    if (!package.contains("files") || !package["files"].is_array()) fail("PACKAGE_FILES");
    std::set<QString> seen;
    std::map<std::string, std::pair<std::string, std::optional<std::uint64_t>>> expected;
    for (const auto &entry : package["files"]) {
        if (!entry.is_object() || !entry.contains("path") || !entry["path"].is_string()
                || !entry.contains("sha256")) fail("PACKAGE_FILES");
        for (const auto &[key, value] : entry.items())
            if (key != "path" && key != "sha256" && key != "size") fail("PACKAGE_FILES");
        const auto name = safeName(QString::fromUtf8(entry["path"].get<std::string>()));
        if (name.ends_with('/') || name == "package.json") fail("PACKAGE_FILES");
        if (!seen.insert(collisionKey(name)).second) fail("PACKAGE_DUPLICATE_FILE");
        std::optional<std::uint64_t> size = std::nullopt;
        if (entry.contains("size") && !entry["size"].is_null()) {
            const auto &value = entry["size"];
            if (!value.is_number_integer() || (value.is_number_integer() && !value.is_number_unsigned() && value.get<std::int64_t>() < 0))
                fail("PACKAGE_FILE_SIZE");
            size = value.get<std::uint64_t>();
        }
        expected.emplace(name, std::pair{digest(entry["sha256"]), size});
    }
    if (expected.size() + 1 != members.size()) fail("PACKAGE_FILE_SET");
    for (const auto &[name, spec] : expected) if (!members.contains(name)) fail("PACKAGE_FILE_SET");
    std::string profileBytes, runBytes, performanceBytes, resultError;
    std::vector<VerifiedPackageMember> verified;
    for (const auto &[name, spec] : expected) {
        const auto &member = members.at(name);
        if (spec.second && *spec.second != member.size) fail("PACKAGE_FILE_SIZE");
        const bool historicalResult = name == "run.json" || name == "performance_telemetry.json";
        const bool retainResult = historicalResult && member.size <= 1024 * 1024;
        if (historicalResult && !retainResult) resultError = "BENCH_LEGACY_JSON_SIZE";
        auto value = readMember(archive, member, name == "parameter_profile.json" || retainResult, cancelled);
        if (value.sha256 != spec.first) fail("PACKAGE_FILE_HASH");
        if (name == "parameter_profile.json") profileBytes = std::move(value.bytes);
        else if (name == "run.json") runBytes = std::move(value.bytes);
        else if (name == "performance_telemetry.json") performanceBytes = std::move(value.bytes);
        verified.push_back({name, value.sha256, value.size});
    }
    if (!expected.contains("parameter_profile.json")) fail("PACKAGE_PROFILE_MISSING");
    checkCancel(cancelled);
    auto profile = aimer::ProfileCodec::decodeCompatible(profileBytes, config, runtime::pathToUtf8(path.stem()));
    if (packageManifest != digest(Json(profile.manifestSha256))) fail("PACKAGE_PARAMETER_MANIFEST");
    std::optional<BenchmarkResult> result = std::nullopt;
    if (resultError.empty() && (!runBytes.empty() || !performanceBytes.empty())) {
        try { result = BenchmarkResultReader::read(runBytes.empty() ? "{}" : runBytes, {}, performanceBytes); }
        catch (const Json::exception &error) { resultError = error.what(); }
        catch (const std::runtime_error &error) { resultError = error.what(); }
    }
    if (!resultError.empty()) {
        result = BenchmarkResultReader::read("{}");
        result->read_error = std::move(resultError);
    }
    return {format, std::move(packageBytes), std::move(profileBytes), std::move(profile), std::move(verified), std::move(result)};
}
}
