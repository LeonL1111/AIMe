/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "../../desktop/services/AnalysisPackageReader.hpp"
#include "../../desktop/services/ProfileService.hpp"
#include "JsonSupport.hpp"
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>
#include <set>
#include <windows.h>

namespace dt = aime::desktop;
namespace rt = aime::runtime;
using rt::detail::Json;
namespace {
rt::fs::path fixture(const std::string &name) { return rt::pathFromUtf8(AIME_ARCHIVE_FIXTURES) / rt::pathFromUtf8(name); }
template<class F> void rejects(F operation, std::string_view expected) {
    bool rejected = false;
    try { operation(); }
    catch (const std::exception &error) {
        rejected = true;
        QVERIFY2(std::string_view(error.what()).starts_with(expected), error.what());
    }
    QVERIFY2(rejected, "Invalid package accepted");
}
}
class AnalysisPackageReaderTests final : public QObject {
    Q_OBJECT
private slots:
    void historicalOperationReadback() {
        const auto root = rt::pathFromUtf8(AIME_HISTORY_FIXTURES);
        const auto index = rt::detail::objectFromFile(root / L"index.json");
        const aimer::TrackingConfig config;
        for (const auto &row : index["cases"]) {
            const auto input = root / rt::pathFromUtf8(row["path"].get<std::string>());
            const auto before = rt::sha256File(input);
            dt::BenchmarkResult result;
            if (row["current"].get<bool>()) {
                const auto package = dt::AnalysisPackageReader::read(input, config);
                QVERIFY(package.result.has_value());
                QVERIFY(package.profile.has_value());
                result = *package.result;
                QCOMPARE(result.read_state, dt::BenchmarkReadState::Current);
                QVERIFY(result.definition_verified);
                const auto run = rt::detail::objectFromJson(result.run_document);
                const auto &origin = run["legacy_payload"]["analysis_provenance"];
                QVERIFY(origin["operation"] == row["operation"]);
                QVERIFY(origin["analysis_id"] == row["analysis_id"]);
                QVERIFY(run["verdicts"] == row["verdicts"]);
                QCOMPARE(rt::sha256Text(result.run_document), row["result_sha256"].get<std::string>());
                if (row.contains("profile_parameters")) {
                    QCOMPARE(package.profile->parameters.size(), std::size_t{133});
                    Json parameters = Json::object();
                    for (const auto &[name, value] : package.profile->parameters)
                        parameters[name] = std::visit([](auto item) { return Json(item); }, value);
                    QVERIFY(parameters == row["profile_parameters"]);
                    for (const auto *key : {"parameter_manifest_sha256", "profile_document_sha256", "profile_canonical_sha256"})
                        QVERIFY(run["source"][key] == row["profile_source"][key]);
                    QCOMPARE(rt::sha256Text(package.profile_document), run["source"]["profile_document_sha256"].get<std::string>());
                    QCOMPARE(config.profileSha256(package.profile->parameters),
                        package.profile->profileSha256);
                }
            } else {
                QFile file(QString::fromStdString(rt::pathToUtf8(input)));
                if (!file.open(QIODevice::ReadOnly)) QFAIL("History fixture read failed");
                const auto bytes = file.readAll();
                QCOMPARE(file.error(), QFileDevice::NoError);
                result = dt::BenchmarkResultReader::read(bytes.toStdString());
                QCOMPARE(result.read_state, dt::BenchmarkReadState::Unversioned);
                QVERIFY(!result.definition_verified);
            }
            QCOMPARE(result.metrics.size(), row["metrics"].size());
            for (const auto &metric : result.metrics) {
                const auto &recorded = row["metrics"][metric.metric_id];
                const auto &expected = row["current"].get<bool>() ? recorded["value"] : recorded;
                if (expected.is_null()) QVERIFY(!metric.value);
                else {
                    QVERIFY(metric.value.has_value());
                    const auto actual = std::visit([](auto number) { return Json(number); }, *metric.value);
                    QVERIFY2(actual == expected, metric.metric_id.c_str());
                }
                if (row["current"].get<bool>()) {
                    QCOMPARE(metric.unit, recorded["unit"].get<std::string>());
                    QCOMPARE(metric.status, recorded["status"].get<std::string>());
                }
            }
            QCOMPARE(rt::sha256File(input), before);
        }
    }
    void realWorkerPackageReadback() {
        const auto directory = qEnvironmentVariable("AIME_B03_REAL_PACKAGES");
        if (directory.isEmpty()) QSKIP("Real worker packages are verified in the integration environment");
        const aimer::TrackingConfig config;
        unsigned packages = 0;
        std::set<std::string> states;
        const auto root = rt::pathFromUtf8(directory.toUtf8().toStdString());
        for (const auto &entry : rt::fs::recursive_directory_iterator(root)) {
            if (!entry.is_regular_file() || entry.path().filename() != "analysis_package.zip") continue;
            const auto before = rt::sha256File(entry.path());
            const auto package = dt::AnalysisPackageReader::read(entry.path(), config);
            QVERIFY(package.result.has_value());
            QCOMPARE(package.result->read_state, dt::BenchmarkReadState::Current);
            QVERIFY(package.result->definition_verified);
            QCOMPARE(package.result->metrics.size(), std::size_t{79});
            QCOMPARE(package.members.size(), std::size_t{19});
            QCOMPARE(rt::sha256Text(package.profile_document),
                Json::parse(package.result->source_document).at("profile_document_sha256").get<std::string>());
            QCOMPARE(rt::sha256File(entry.path()), before);
            states.insert(package.result->state); ++packages;
        }
        QVERIFY(packages >= 3);
        QCOMPARE(states, (std::set<std::string>{"complete", "interrupted", "failed"}));
    }
    void benchmarkPackages_data() {
        QTest::addColumn<QString>("name"); QTest::addColumn<QString>("error");
        QTest::addColumn<QString>("state"); QTest::addColumn<bool>("verified"); QTest::addColumn<int>("metricCount");
        const auto index = rt::detail::objectFromFile(fixture("benchmark-index.json"));
        for (const auto &row : index["cases"]) {
            const auto name = row["path"].get<std::string>();
            QTest::newRow(name.c_str()) << QString::fromStdString(name) << QString::fromStdString(row["error"].get<std::string>())
                << QString::fromStdString(row["state"].get<std::string>()) << row["verified"].get<bool>() << row["metric_count"].get<int>();
        }
    }
    void benchmarkPackages() {
        QFETCH(QString, name); QFETCH(QString, error); QFETCH(QString, state); QFETCH(bool, verified); QFETCH(int, metricCount);
        const aimer::TrackingConfig config;
        const auto input = fixture(name.toStdString());
        const auto before = rt::sha256File(input);
        if (error.isEmpty()) {
            const auto package = dt::AnalysisPackageReader::read(input, config);
            QCOMPARE(package.format, dt::AnalysisPackageFormat::Benchmark);
            QCOMPARE(package.members.size(), name == QStringLiteral("b03-major-layout.zip") ? std::size_t{1}
                : name == QStringLiteral("b03-minor-stream.zip") ? std::size_t{21} : std::size_t{19});
            QVERIFY(package.result.has_value());
            QCOMPARE(package.result->definition_verified, verified);
            QCOMPARE(package.result->metrics.size(), static_cast<std::size_t>(metricCount));
            QCOMPARE(package.result->read_state, state == QStringLiteral("unsupported")
                ? dt::BenchmarkReadState::UnsupportedMajor : dt::BenchmarkReadState::Current);
            const auto baseline = rt::detail::objectFromFile(fixture("index.json"));
            if (state == QStringLiteral("unsupported")) QVERIFY(!package.profile);
            else {
                QVERIFY(package.profile.has_value());
                const bool legacy = name == QStringLiteral("b03-legacy-129.zip");
                QCOMPARE(package.profile->profileSha256,
                    baseline[legacy ? "legacy_profile_sha256" : "profile_sha256"].get<std::string>());
                QCOMPARE(rt::sha256Text(package.profile_document),
                    baseline[legacy ? "legacy_profile_document_sha256" : "profile_document_sha256"].get<std::string>());
                if (legacy) {
                    QCOMPARE(package.profile->parameters.size(), std::size_t{129});
                    QCOMPARE(package.profile->manifestSha256, baseline["legacy_manifest_sha256"].get<std::string>());
                    const auto source = Json::parse(package.result->source_document);
                    QCOMPARE(source["profile_document_sha256"].get<std::string>(),
                        baseline["legacy_profile_document_sha256"].get<std::string>());
                    QCOMPARE(QString::fromStdString(source["parameter_manifest_sha256"].get<std::string>()).toUpper(),
                        QString::fromStdString(baseline["legacy_manifest_sha256"].get<std::string>()));
                }
            }
            QVERIFY(!rt::fs::exists(fixture("executed-marker")));
            if (name == QStringLiteral("b03-current.zip"))
                for (const auto &metric : package.result->metrics) QVERIFY(!metric.value);
        } else rejects([&] { (void)dt::AnalysisPackageReader::read(input, config); }, error.toStdString());
        QCOMPARE(rt::sha256File(input), before);
    }
    void packages_data() {
        QTest::addColumn<QString>("name"); QTest::addColumn<QString>("error");
        const auto index = rt::detail::objectFromFile(fixture("index.json"));
        for (const auto &row : index["cases"]) {
            const auto name = row["path"].get<std::string>();
            QTest::newRow(name.c_str()) << QString::fromUtf8(name) << QString::fromUtf8(row["error"].get<std::string>());
        }
    }
    void packages() {
        QFETCH(QString, name); QFETCH(QString, error);
        const aimer::TrackingConfig config;
        const auto input = fixture(name.toStdString());
        const auto before = rt::sha256File(input);
        if (error.isEmpty()) {
            const auto value = dt::AnalysisPackageReader::read(input, config);
            const auto index = rt::detail::objectFromFile(fixture("index.json"));
            QCOMPARE(value.format, dt::AnalysisPackageFormat::LegacyV123);
            QVERIFY(value.profile.has_value());
            QCOMPARE(value.profile->profileSha256, index["profile_sha256"].get<std::string>());
            QCOMPARE(rt::sha256Text(value.profile_document), index["profile_document_sha256"].get<std::string>());
            QVERIFY(!value.members.empty());
            QVERIFY(dt::AnalysisPackageReader::isZip(input));
            if (name == QStringLiteral("legacy-large-result.zip") || name == QStringLiteral("legacy-malformed-result.zip")) {
                QVERIFY(value.result.has_value()); QVERIFY(!value.result->read_error.empty());
                dt::ProfileService profiles(rt::RuntimeContext{}, config);
                QCOMPARE(profiles.readImport(input).document, value.profile_document);
            }
        } else rejects([&] { (void)dt::AnalysisPackageReader::read(input, config); }, error.toStdString());
        QCOMPARE(rt::sha256File(input), before);
    }
    void importAndPublishOriginalBytes() {
        const aimer::TrackingConfig config;
        QTemporaryDir temporary; QVERIFY(temporary.isValid());
        rt::RuntimeContext context;
        context.mode = "test";
        context.data_root = rt::fs::path(temporary.path().toStdWString()) / L"数据 空格";
        context.package_root = rt::fs::path(temporary.path().toStdWString()) / "package";
        dt::storage::directory(context, context.data_root);
        const dt::ProfileService service(context, config);
        const auto original = service.readImport(fixture("profile.json"));
        const auto archive = service.readImport(fixture("valid-method-14.zip"));
        QCOMPARE(original.document, archive.document);
        const auto reference = service.prepare(archive.document);
        QCOMPARE(service.load(reference).profileSha256, original.profile.profileSha256);
        QCOMPARE(rt::sha256File(context.data_root / rt::pathFromUtf8(reference.relative_profile_path)), reference.document_sha256);
        auto longName = QString(180, u'x') + QStringLiteral(".json");
        const auto renamed = rt::fs::path(temporary.path().toStdWString()) / longName.toStdWString();
        QVERIFY(QFile::copy(dt::storage::name(fixture("profile.json")), dt::storage::name(renamed)));
        const auto imported = service.readImport(renamed);
        QCOMPARE(imported.profile.sourceName, aimer::ProfileCodec::decode(original.document, config, std::string(180, 'x')).sourceName);
        rejects([&] { (void)service.readImport(fixture("broken.zip")); }, "PACKAGE_ZIP_OPEN");
        rejects([&] { (void)service.readImport(fixture("profile.json"), [] { return true; }); }, "PACKAGE_CANCELLED");
    }
    void legacyImportRetainsIdentityUntilExplicitConversion() {
        const aimer::TrackingConfig config;
        const auto snapshot = config.snapshot();
        const auto index = rt::detail::objectFromFile(fixture("index.json"));
        QTemporaryDir temporary; QVERIFY(temporary.isValid());
        rt::RuntimeContext context;
        context.mode = "test";
        context.data_root = rt::fs::path(temporary.path().toStdWString()) / L"data";
        context.package_root = rt::fs::path(temporary.path().toStdWString()) / L"package";
        const dt::ProfileService service(context, config);
        const auto original = service.readImport(fixture("legacy-profile.json"));
        for (const auto *name : {"legacy-profile.json", "legacy-129.zip", "b03-legacy-129.zip"}) {
            const auto path = fixture(name);
            const auto rawHash = rt::sha256File(path);
            const auto imported = service.readImport(path);
            QCOMPARE(imported.document, original.document);
            QCOMPARE(imported.profile.parameters.size(), std::size_t{129});
            QCOMPARE(imported.profile.parameters, original.profile.parameters);
            QCOMPARE(imported.profile.profileSha256, index["legacy_profile_sha256"].get<std::string>());
            QCOMPARE(imported.profile.manifestSha256, index["legacy_manifest_sha256"].get<std::string>());
            QCOMPARE(rt::sha256Text(imported.document), index["legacy_profile_document_sha256"].get<std::string>());
            QVERIFY(!rt::fs::exists(context.data_root));
            rejects([&] { (void)service.prepare(imported.document); }, "PROFILE_MANIFEST_HASH_MISMATCH");
            QVERIFY(!rt::fs::exists(context.data_root));
            rejects([&] { (void)service.readImport(path, [] { return true; }); }, "PACKAGE_CANCELLED");
            QCOMPARE(rt::sha256File(path), rawHash);
        }
        for (const auto &entry : {
                std::pair{"legacy-package-current-profile.zip", "PACKAGE_PARAMETER_MANIFEST"},
                std::pair{"current-package-legacy-profile.zip", "PACKAGE_PARAMETER_MANIFEST"},
                std::pair{"legacy-profile-bad-hash.json", "PROFILE_PROFILE_HASH_MISMATCH"},
                std::pair{"legacy-profile-bad-hash.zip", "PROFILE_PROFILE_HASH_MISMATCH"},
                std::pair{"legacy-file-bad-hash.zip", "PACKAGE_FILE_HASH"},
                std::pair{"legacy-unknown-manifest.zip", "PACKAGE_PARAMETER_MANIFEST"}}) {
            const auto path = fixture(entry.first);
            const auto rawHash = rt::sha256File(path);
            rejects([&] { (void)service.readImport(path); }, entry.second);
            QCOMPARE(rt::sha256File(path), rawHash);
            QVERIFY(!rt::fs::exists(context.data_root));
        }
        for (const auto &entry : {
                std::pair{"non-default", "9D1ECCF838E533CCF0B5406A9079780BAEB1C9D1123BDE87CA35D67B7CD9C932"},
                std::pair{"head-body", "72D3C137CD0D04F60CF238255FFC3336F5622730AA0963F86FBA9FE03A16DA7C"},
                std::pair{"derived", "E19C80F401236A5BB18558CD1B3B8E07159A9E4B76CF3045662FB9A76391FDE7"}}) {
            const auto prefix = std::string("legacy-") + entry.first;
            const auto jsonHash = rt::sha256File(fixture(prefix + ".json"));
            const auto archiveHash = rt::sha256File(fixture(prefix + ".zip"));
            const auto json = service.readImport(fixture(prefix + ".json"));
            const auto archive = service.readImport(fixture(prefix + ".zip"));
            QCOMPARE(json.document, archive.document);
            QCOMPARE(json.profile.parameters, archive.profile.parameters);
            QCOMPARE(json.profile.profileSha256, std::string(entry.second));
            QCOMPARE(json.profile.manifestSha256, original.profile.manifestSha256);
            QCOMPARE(rt::sha256File(fixture(prefix + ".json")), jsonHash);
            QCOMPARE(rt::sha256File(fixture(prefix + ".zip")), archiveHash);
            QVERIFY(!rt::fs::exists(context.data_root));
        }
        const auto converted = aimer::ProfileCodec::convertForApplication(
            original.document, config, "2026-10-10T09:00:00Z", original.profile.sourceName);
        const auto reference = service.prepare(aimer::ProfileCodec::encode(converted, config));
        QCOMPARE(service.load(reference).parameters, config.defaultValues());
        QCOMPARE(reference.manifest_sha256, snapshot->manifestSha256());
        QCOMPARE(original.profile.manifestSha256, index["legacy_manifest_sha256"].get<std::string>());
        QCOMPARE(config.snapshot(), snapshot);
    }
    void streamingInputCancellationAndCleanup() {
        const aimer::TrackingConfig config;
        const auto path = fixture("valid-empty-blocks.zip");
        std::size_t polls = 0;
        (void)dt::AnalysisPackageReader::read(path, config, [&] { ++polls; return false; });
        QVERIFY(polls > 600); // Empty Deflate blocks require input polls despite zero expanded bytes.
        std::size_t current = 0;
        QElapsedTimer timer; timer.start();
        rejects([&] { (void)dt::AnalysisPackageReader::read(path, config, [&] { return ++current > polls / 2; }); }, "PACKAGE_CANCELLED");
        QVERIFY(timer.elapsed() < 3000);
        DWORD before = 0, after = 0;
        QVERIFY(GetProcessHandleCount(GetCurrentProcess(), &before));
        for (int i = 0; i < 50; ++i) {
            int count = 0;
            rejects([&] { (void)dt::AnalysisPackageReader::read(fixture("valid-stream.zip"), config,
                [&] { return ++count > 150; }); }, "PACKAGE_CANCELLED");
        }
        QVERIFY(GetProcessHandleCount(GetCurrentProcess(), &after));
        QVERIFY(after <= before + 2);
        int exceptionPolls = 0;
        rejects([&] { (void)dt::AnalysisPackageReader::read(path, config, [&]() -> bool {
            if (++exceptionPolls > 150) throw std::runtime_error("CANCEL_CALLBACK");
            return false;
        }); }, "CANCEL_CALLBACK");
    }
    void sourceIsReadOnlyDuringStreaming() {
        const aimer::TrackingConfig config;
        const auto path = fixture("valid-stream.zip");
        bool attempted = false;
        (void)dt::AnalysisPackageReader::read(path, config, [&] {
            if (!attempted && dt::AnalysisPackageReader::isZip(path)) {
                // The outer read guard is already held by the time the callback observes the ZIP.
                const auto writer = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (writer != INVALID_HANDLE_VALUE) { CloseHandle(writer); return false; }
                attempted = true;
            }
            return false;
        });
        QVERIFY(attempted);
    }
    void versionDispatch() {
        QCOMPARE(dt::AnalysisPackageReader::dispatch("aimer.v1.23.analysis-package.v1"), dt::AnalysisPackageFormat::LegacyV123);
        QCOMPARE(dt::AnalysisPackageReader::dispatch("aime.benchmark.analysis-package"), dt::AnalysisPackageFormat::Benchmark);
        rejects([] { (void)dt::AnalysisPackageReader::dispatch("unknown"); }, "PACKAGE_SCHEMA");
    }
};
QTEST_GUILESS_MAIN(AnalysisPackageReaderTests)
#include "AnalysisPackageReaderTests.moc"
