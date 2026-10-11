/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "../../desktop/models/ParameterEditModel.hpp"
#include "../../desktop/models/ParameterTableModel.hpp"
#include "../../desktop/ui/ParameterValueDelegate.hpp"
#include "CoreInstance.hpp"
#include "JsonSupport.hpp"
#include <QAbstractItemModelTester>
#include <QFile>
#include <QComboBox>
#include <QLineEdit>
#include <QRegularExpression>
#include <QtTest>
#include <cmath>
#include <limits>
#include <set>

class ParameterEditModelTests final : public QObject {
    Q_OBJECT
private:
    static std::size_t rowFor(const aime::desktop::ParameterTableModel &model,
                              const QString &name) {
        for (int row = 0; row < model.rowCount(); ++row) {
            if (model.index(row, aime::desktop::ParameterTableModel::NameColumn)
                    .data(aime::desktop::ParameterTableModel::ParameterNameRole).toString() == name)
                return static_cast<std::size_t>(row);
        }
        return static_cast<std::size_t>(-1);
    }

private slots:
    void completeOfflineDraftSurvivesFirstSnapshot() {
        aimer::TrackingConfig config;
        aime::desktop::ParameterEditModel edits(config);
        const auto defaults = config.defaultValues();
        QVERIFY(edits.loadSavedDraft(defaults, true));
        QCOMPARE(edits.dirtyCount(), 0);
        QVERIFY(edits.hasDraft());
        QVERIFY(!edits.loadSavedDraft(defaults, true));
        auto current = defaults;
        current["motion.ocm_history_capacity"] = std::int64_t{14};
        QVERIFY(edits.updateRuntimeSnapshot("new-core", 1, current));
        QCOMPARE(edits.draftValues(), defaults);
        QVERIFY(edits.hasConflicts());
        QVERIFY(edits.isConflicted("motion.ocm_history_capacity"));
        QVERIFY(edits.beginEditing("motion.ocm_history_capacity"));
        edits.endEditing("motion.ocm_history_capacity");
        QCOMPARE(edits.draftValues(), defaults);
        edits.discardDraft();
        QVERIFY(!edits.hasDraft()); QVERIFY(!edits.hasConflicts());
        QCOMPARE(edits.draftValues(), current);
        QVERIFY(edits.loadSavedDraft(current, true));
        QCOMPARE(edits.dirtyCount(), 0); QVERIFY(edits.hasDraft());
        QVERIFY(edits.acknowledgeApplied("new-core", 1, current));
        QVERIFY(!edits.hasDraft());
    }
    void catalogCoversEveryManifestParameter() {
        aimer::TrackingConfig config;
        aime::desktop::ParameterEditModel edits(config);
        QCOMPARE(edits.definitions().size(), std::size_t{133});
        QCOMPARE(edits.modules().size(), std::size_t{11});
        aime::desktop::ParameterTableModel table(edits);
        QAbstractItemModelTester tester(&table, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QFile fixture(QString::fromUtf8(AIME_PARAMETER_MANIFEST));
        const bool opened = fixture.open(QIODevice::ReadOnly);
        QVERIFY(opened);
        const auto manifest = aime::runtime::detail::objectFromJson(fixture.readAll().toStdString());
        QCOMPARE(table.rowCount(), 133);
        QCOMPARE(table.columnCount(), aime::desktop::ParameterTableModel::ColumnCount);
        std::set<QString> names;
        std::set<QString> modules;
        const QRegularExpression chineseText(QStringLiteral("[\\x{4e00}-\\x{9fff}]"));
        for (int row = 0; row < table.rowCount(); ++row) {
            const auto index = table.index(row, aime::desktop::ParameterTableModel::NameColumn);
            const auto name = index.data(aime::desktop::ParameterTableModel::ParameterNameRole).toString();
            QVERIFY(!name.isEmpty());
            QVERIFY(names.insert(name).second);
            const auto &expected = manifest.at("parameter_entries").at(row);
            QCOMPARE(name.toStdString(), expected.at("name").get<std::string>());
            QCOMPARE(index.data(aime::desktop::ParameterTableModel::ModuleRole).toString().toStdString(),
                expected.at("module").get<std::string>());
            const auto chinese = index.data().toString();
            QVERIFY(chinese.contains(chineseText));
            QVERIFY(!chinese.contains(name));
            const auto tooltip = index.data(Qt::ToolTipRole).toString();
            QVERIFY(tooltip.contains(name));
            QVERIFY(tooltip.contains(QStringLiteral("说明：")));
            QVERIFY(tooltip.contains(QStringLiteral("默认值：")));
            QVERIFY(index.data(aime::desktop::ParameterTableModel::SearchTextRole).toString().contains(chinese));
            const auto type = static_cast<aimer::TrackingParameterType>(index.data(aime::desktop::ParameterTableModel::TypeRole).toInt());
            QCOMPARE(std::string(aimer::toString(type)), expected.at("type").get<std::string>());
            const auto editable = table.flags(table.index(row, aime::desktop::ParameterTableModel::DraftColumn)).testFlag(Qt::ItemIsEditable);
            QCOMPARE(editable, !expected.at("read_only").get<bool>());
            const auto &definition = config.definitions().at(static_cast<std::size_t>(row));
            QVERIFY(definition.defaultValue == *edits.draftValue(definition.name));
            if (definition.type != aimer::TrackingParameterType::Boolean)
                QCOMPARE(table.index(row, aime::desktop::ParameterTableModel::DraftColumn)
                    .data(aime::desktop::ParameterTableModel::ExactTextRole).toString().toStdString(), definition.defaultText);
            modules.insert(index.data(aime::desktop::ParameterTableModel::ModuleRole).toString());
        }
        QCOMPARE(names.size(), std::size_t{133});
        QCOMPARE(modules.size(), std::size_t{11});
        for (std::size_t i = 0; i < config.modules().size(); ++i) {
            QCOMPARE(config.modules()[i].id, manifest.at("module_definitions").at(i).at("id").get<std::string>());
            QCOMPARE(config.modules()[i].labelZh, manifest.at("module_definitions").at(i).at("label_zh").get<std::string>());
        }
    }

    void compactDisplayKeepsExactEditorAndHash() {
        using Table = aime::desktop::ParameterTableModel;
        aimer::TrackingConfig config;
        aime::desktop::ParameterEditModel edits(config);
        auto current = config.defaultValues();
        const auto name = std::string("association.low_max_cost");
        const auto first = std::nextafter(0.55, 1.0);
        const auto second = std::nextafter(first, 1.0);
        current[name] = first;
        QVERIFY(edits.updateRuntimeSnapshot("precise-core", 1, current));
        QVERIFY(edits.setDraftValue(name, second));
        const auto currentHash = config.profileSha256(*edits.currentValues());
        const auto draftHash = config.profileSha256(edits.draftValues());
        Table table(edits);
        QAbstractItemModelTester tester(&table, QAbstractItemModelTester::FailureReportingMode::QtTest);
        const auto row = static_cast<int>(rowFor(table, QString::fromStdString(name)));
        const auto runtime = table.index(row, Table::CurrentColumn);
        const auto draft = table.index(row, Table::DraftColumn);
        QCOMPARE(runtime.data().toString(), QStringLiteral("0.55")); QCOMPARE(draft.data().toString(), QStringLiteral("0.55"));
        const auto firstText = QString::fromStdString(config.parameterText(name, first));
        const auto secondText = QString::fromStdString(config.parameterText(name, second));
        QVERIFY(firstText != secondText);
        QCOMPARE(runtime.data(Table::ExactTextRole).toString(), firstText);
        QCOMPARE(draft.data(Table::ExactTextRole).toString(), secondText);
        QCOMPARE(draft.data(Qt::EditRole).toDouble(), second);
        QCOMPARE(runtime.data(Table::CurrentValueRole).toDouble(), first);
        QVERIFY(draft.data(Qt::AccessibleDescriptionRole).toString().contains(secondText));
        QVERIFY(draft.data(Table::DirtyRole).toBool());
        for (int r = 0; r < table.rowCount(); ++r) for (int c = 0; c < Table::ColumnCount; ++c) {
            (void)table.index(r, c).data(); (void)table.index(r, c).data(Table::ExactTextRole);
            (void)table.index(r, c).data(Qt::AccessibleDescriptionRole);
        }
        QCOMPARE(config.profileSha256(*edits.currentValues()), currentHash);
        QCOMPARE(config.profileSha256(edits.draftValues()), draftHash);
        QSignalSpy changed(&table, &QAbstractItemModel::dataChanged);
        QVERIFY(!table.setData(draft, QStringLiteral("not-a-number")));
        QVERIFY(!changed.isEmpty());
        const auto roles = qvariant_cast<QList<int>>(changed.last().at(2));
        QVERIFY(roles.contains(Table::ExactTextRole)); QVERIFY(roles.contains(Qt::AccessibleDescriptionRole));
        QCOMPARE(draft.data().toString(), QStringLiteral("not-a-number"));
        QCOMPARE(draft.data(Table::ExactTextRole).toString(), QStringLiteral("not-a-number"));
        QCOMPARE(draft.data(Qt::EditRole).toString(), QStringLiteral("not-a-number"));
        QCOMPARE(config.profileSha256(edits.draftValues()), draftHash);
    }
    void chineseSearchKeepsCanonicalValues() {
        aimer::TrackingConfig config;
        aime::desktop::ParameterEditModel edits(config);
        const auto values = edits.draftValues();
        const auto before = config.profileSha256(values);
        aime::desktop::ParameterTableModel table(edits);
        aime::desktop::ParameterFilterProxyModel proxy;
        proxy.setSourceModel(&table);
        proxy.setSearchText(QStringLiteral("身体瞄点偏移比例"));
        QCOMPARE(proxy.rowCount(), 1);
        QCOMPARE(proxy.index(0, 0).data(aime::desktop::ParameterTableModel::ParameterNameRole).toString(),
            QStringLiteral("control.body_anchor_offset_ratio"));
        proxy.setSearchText(QStringLiteral("CONTROL.BODY_ANCHOR_OFFSET_RATIO"));
        QCOMPARE(proxy.rowCount(), 1);
        QVERIFY(proxy.index(0, 0).data(Qt::ToolTipRole).toString().contains(QStringLiteral("28%")));
        QVERIFY(proxy.index(0, 0).data(Qt::ToolTipRole).toString().contains(QStringLiteral("范围：-0.4～0.4")));
        proxy.setSearchText(QStringLiteral("归一化新息平方"));
        QCOMPARE(proxy.rowCount(), 3);
        for (const auto name : {"control.x_enabled", "control.y_enabled",
                                "control.x_tracking_ratio", "control.y_tracking_ratio"}) {
            proxy.setSearchText(QString::fromUtf8(name));
            QCOMPARE(proxy.rowCount(), 1);
            const auto index = proxy.index(0, 0);
            QVERIFY(index.data().toString().contains(name[8] == 'x' ? QStringLiteral("水平") : QStringLiteral("垂直")));
            QVERIFY(index.data(Qt::ToolTipRole).toString().contains(QString::fromUtf8(name)));
        }
        QCOMPARE(table.moduleLabel(QStringLiteral("observer")), QStringLiteral("状态观测器"));
        QCOMPARE(edits.draftValues(), values);
        QCOMPARE(config.profileSha256(edits.draftValues()), before);
        QCOMPARE(edits.dirtyCount(), 0);
    }

    void typedDraftsAndDerivedValues() {
        aimer::TrackingConfig config;
        aime::desktop::ParameterEditModel edits(config);
        QVERIFY(edits.setDraftValue("motion.ocm_history_capacity", std::int64_t{48}));
        QVERIFY(std::get_if<std::int64_t>(edits.draftValue("motion.ocm_history_capacity")));
        QCOMPARE(std::get<std::int64_t>(*edits.draftValue("motion.ocm_history_capacity")), std::int64_t{48});

        const double precise = std::nextafter(0.55, 1.0);
        QVERIFY(edits.setDraftValue("association.low_max_cost", precise));
        QCOMPARE(std::get<double>(*edits.draftValue("association.low_max_cost")), precise);
        QVERIFY(edits.setDraftValue("selection.body_first_head_fallback_enabled", true));
        QVERIFY(std::get<bool>(*edits.draftValue("selection.body_first_head_fallback_enabled")));

        QVERIFY(edits.setDraftValue("gmc.grid_size", std::int64_t{5}));
        QCOMPARE(std::get<std::int64_t>(*edits.draftValue("gmc.max_features")), std::int64_t{250});
        QVERIFY(edits.isReadOnly("gmc.max_features"));
        QVERIFY(!edits.isDirty("model.width"));
        QVERIFY(!edits.setDraftValue("model.width", std::int64_t{320}));
        QCOMPARE(edits.dirtyCount(), 5);
        QCOMPARE(edits.validateDraft().errors.size(), std::size_t{0});

        QVERIFY(!edits.setDraftValue("motion.ocm_history_capacity", 48.0));
        QVERIFY(!edits.setDraftValue("association.low_max_cost",
                                     std::numeric_limits<double>::infinity()));
        QVERIFY(!edits.setDraftValue("motion.ocm_history_capacity", std::int64_t{1000001}));
        QCOMPARE(std::get<std::int64_t>(*edits.draftValue("motion.ocm_history_capacity")), std::int64_t{48});
        edits.discardDraft();
        QCOMPARE(edits.dirtyCount(), 0);
        QCOMPARE(std::get<std::int64_t>(*edits.draftValue("gmc.max_features")), std::int64_t{160});
    }

    void refreshKeepsDraftAndTracksBaseCurrentRevision() {
        aimer::TrackingConfig config;
        aime::desktop::ParameterEditModel edits(config);
        QVERIFY(edits.setDraftValue("gmc.features_per_cell", std::int64_t{12}));
        QCOMPARE(std::get<std::int64_t>(*edits.draftValue("gmc.max_features")), std::int64_t{192});
        const auto base = config.defaultValues();
        QVERIFY(edits.updateRuntimeSnapshot(QStringLiteral("core-a"), 1, base));
        QVERIFY(edits.hasConflicts());
        QVERIFY(!edits.baseRevision().has_value());
        QVERIFY(edits.currentRevision().has_value());
        QCOMPARE(*edits.currentRevision(), std::uint64_t{1});
        QCOMPARE(edits.currentInstanceId(), QStringLiteral("core-a"));
        QCOMPARE(std::get<std::int64_t>(*edits.currentValue("gmc.features_per_cell")), std::int64_t{10});
        QCOMPARE(std::get<std::int64_t>(*edits.draftValue("gmc.features_per_cell")), std::int64_t{12});

        auto newer = base;
        newer["motion.ocm_history_capacity"] = std::int64_t{16};
        QVERIFY(edits.updateRuntimeSnapshot(QStringLiteral("core-a"), 2, newer));
        QCOMPARE(std::get<std::int64_t>(*edits.draftValue("motion.ocm_history_capacity")), std::int64_t{8});
        QCOMPARE(std::get<std::int64_t>(*edits.baseValue("motion.ocm_history_capacity")), std::int64_t{8});
        QVERIFY(edits.currentRevision().has_value());
        QCOMPARE(*edits.currentRevision(), std::uint64_t{2});
        QVERIFY(edits.isDirty("gmc.features_per_cell"));
        QVERIFY(edits.isConflicted("gmc.features_per_cell"));
        QCOMPARE(std::get<std::int64_t>(*edits.draftValue("gmc.features_per_cell")), std::int64_t{12});
        QVERIFY(!edits.updateRuntimeSnapshot(QStringLiteral("core-a"), 2, base));
        QVERIFY(!edits.updateRuntimeSnapshot(QStringLiteral("core-a"), 1, base));

        edits.discardDraft();
        QCOMPARE(edits.dirtyCount(), 0);
        QVERIFY(!edits.hasConflicts());
        QCOMPARE(edits.baseInstanceId(), QStringLiteral("core-a"));
        QVERIFY(edits.baseRevision().has_value());
        QCOMPARE(*edits.baseRevision(), std::uint64_t{2});
        QCOMPARE(std::get<std::int64_t>(*edits.baseValue("motion.ocm_history_capacity")), std::int64_t{16});
    }

    void acknowledgementsRebaseAndPreserveNewEdits() {
        aimer::TrackingConfig config;
        aime::desktop::ParameterEditModel edits(config);
        const auto original = config.defaultValues();
        QVERIFY(edits.updateRuntimeSnapshot(QStringLiteral("core-a"), 1, original));
        QVERIFY(edits.currentValues() && *edits.currentValues() == original);
        QVERIFY(edits.setDraftValue("association.low_max_cost", 0.7));
        const auto submitted = edits.draftValues();
        QCOMPARE(*edits.currentRevision(), std::uint64_t{1});
        QVERIFY(*edits.currentValues() == original);
        QVERIFY(edits.beginEditing("association.low_max_cost")); QVERIFY(edits.hasActiveEditor());
        QVERIFY(edits.setDraftValue("association.low_max_cost", 0.8));
        edits.setInvalidText("motion.ocm_history_capacity", QStringLiteral("bad"));
        QVERIFY(edits.acknowledgeApplied(QStringLiteral("core-a"), 2, submitted));
        QCOMPARE(*edits.currentRevision(), std::uint64_t{2});
        QVERIFY(*edits.currentValues() == submitted);
        QCOMPARE(std::get<double>(*edits.baseValue("association.low_max_cost")), 0.7);
        QCOMPARE(std::get<double>(*edits.draftValue("association.low_max_cost")), 0.8);
        QCOMPARE(edits.invalidText("motion.ocm_history_capacity"), QStringLiteral("bad"));
        QVERIFY(edits.hasActiveEditor()); QVERIFY(!edits.hasConflicts());
        QVERIFY(!edits.acknowledgeApplied(QStringLiteral("core-b"), 3, submitted));
        QVERIFY(edits.updateRuntimeSnapshot(QStringLiteral("core-a"), 4, original));
        QVERIFY(!edits.acknowledgeApplied(QStringLiteral("core-a"), 2, submitted));
        QCOMPARE(*edits.currentRevision(), std::uint64_t{4});
        edits.endEditing("association.low_max_cost"); QVERIFY(!edits.hasActiveEditor());
        edits.setRuntimeConnected(false);
        QVERIFY(!edits.acknowledgeApplied(QStringLiteral("core-a"), 5, submitted));
    }

    void runtimeIdentityHashesAndIntegerRevisions() {
        using Json = aime::runtime::detail::Json;
        aimer::TrackingConfig config;
        aime::desktop::ParameterEditModel edits(config);
        Json parameters = Json::object();
        for (const auto &[name, value] : config.defaultValues())
            std::visit([&](const auto &number) { parameters[name] = number; }, value);
        Json response = {{"ok", true}, {"protocol_schema", aime::runtime::controlProtocolSchema},
            {"instance_id", "core-a"}, {"revision", std::uint64_t{9007199254740993ULL}},
            {"manifest_sha256", config.snapshot()->manifestSha256()},
            {"profile_sha256", config.snapshot()->profileSha256()}, {"parameters", parameters}, {"locked", false}};
        const auto bytes = [](const Json &j) { return QByteArray::fromStdString(j.dump()); };
        QVERIFY(edits.acceptRuntimeResponse(bytes(response), QStringLiteral("core-a")));
        QCOMPARE(*edits.currentRevision(), std::uint64_t{9007199254740993ULL});
        QCOMPARE(*edits.baseRevision(), *edits.currentRevision());
        QVERIFY(!edits.runtimeLocked());
        response["locked"] = true;
        QVERIFY(edits.acceptRuntimeResponse(bytes(response), QStringLiteral("core-a")));
        QVERIFY(edits.runtimeLocked());
        QVERIFY(edits.setDraftValue("association.low_max_cost", 0.7));
        for (const auto &field : {"revision", "manifest_sha256", "profile_sha256", "instance_id", "parameters"}) {
            auto wrong = response;
            wrong[field] = "bad";
            QVERIFY(!edits.acceptRuntimeResponse(bytes(wrong), QStringLiteral("core-a")));
            QVERIFY(std::get<double>(*edits.draftValue("association.low_max_cost")) == 0.7);
            QCOMPARE(*edits.currentRevision(), std::uint64_t{9007199254740993ULL});
        }
        auto other = response;
        other["instance_id"] = "core-b"; other["revision"] = std::uint64_t{1};
        QVERIFY(edits.acceptRuntimeResponse(bytes(other), QStringLiteral("core-b")));
        QVERIFY(edits.hasConflicts());
        QCOMPARE(edits.baseInstanceId(), QStringLiteral("core-a"));
        edits.setRuntimeConnected(false);
        QVERIFY(edits.hasRuntimeSnapshot());
        QVERIFY(!edits.runtimeConnected());
        QVERIFY(edits.isDirty("association.low_max_cost"));
    }

    void openEditorPreservesRawInputDuringRefresh() {
        aimer::TrackingConfig config;
        aime::desktop::ParameterEditModel edits(config);
        const auto initial = config.defaultValues();
        QVERIFY(edits.updateRuntimeSnapshot(QStringLiteral("core-a"), 1, initial));
        aime::desktop::ParameterTableModel table(edits);
        aime::desktop::ParameterValueDelegate delegate(edits);
        const auto index = table.index(static_cast<int>(rowFor(table, QStringLiteral("association.low_max_cost"))),
            aime::desktop::ParameterTableModel::DraftColumn);
        QWidget parent;
        std::unique_ptr<QWidget> editor(delegate.createEditor(&parent, {}, index));
        delegate.setEditorData(editor.get(), index);
        auto *line = qobject_cast<QLineEdit *>(editor.get()); QVERIFY(line);
        line->setText(QStringLiteral("0.71234567890123456")); line->setSelection(2, 4);
        auto newer = initial; newer["association.low_max_cost"] = 0.65;
        QVERIFY(edits.updateRuntimeSnapshot(QStringLiteral("core-a"), 2, newer));
        delegate.setEditorData(editor.get(), index);
        QCOMPARE(line->text(), QStringLiteral("0.71234567890123456"));
        QCOMPARE(line->selectedText(), QStringLiteral("7123"));
        QCOMPARE(*edits.baseRevision(), std::uint64_t{1});
        delegate.setModelData(editor.get(), &table, index);
        QVERIFY(std::get<double>(*edits.draftValue("association.low_max_cost")) == 0.71234567890123456);
        QVERIFY(edits.hasConflicts());
        editor.reset();
        QVERIFY(edits.hasConflicts());
    }

    void invalidTypedTextAndConstraintDrafts() {
        aimer::TrackingConfig config;
        aime::desktop::ParameterEditModel edits(config);
        aime::desktop::ParameterTableModel table(edits);
        QSignalSpy rejected(&table, &aime::desktop::ParameterTableModel::editRejected);
        const auto integer = table.index(static_cast<int>(rowFor(table, QStringLiteral("motion.ocm_history_capacity"))),
            aime::desktop::ParameterTableModel::DraftColumn);
        for (const auto &text : {"", "9.0", "9223372036854775808", "-9223372036854775809", "1,000", "1e2", "+-2"})
            QVERIFY(!table.setData(integer, QString::fromLatin1(text)));
        QCOMPARE(rejected.size(), 7);
        QVERIFY(edits.hasInvalidText("motion.ocm_history_capacity"));
        QVERIFY(integer.data(Qt::AccessibleTextRole).toString().contains(QStringLiteral("输入错误")));
        QVERIFY(table.setData(integer, QStringLiteral("+48")));
        QCOMPARE(std::get<std::int64_t>(*edits.draftValue("motion.ocm_history_capacity")), std::int64_t{48});
        const auto floating = table.index(static_cast<int>(rowFor(table, QStringLiteral("association.low_max_cost"))),
            aime::desktop::ParameterTableModel::DraftColumn);
        for (const auto &text : {"NaN", "Infinity", "1,2", "1e9999", "0.55x", "+-0.2"})
            QVERIFY(!table.setData(floating, QString::fromLatin1(text)));
        QVERIFY(edits.hasInvalidText("association.low_max_cost"));
        const auto negative = table.index(static_cast<int>(rowFor(table, QStringLiteral("control.body_anchor_offset_ratio"))),
            aime::desktop::ParameterTableModel::DraftColumn);
        QVERIFY(!table.setData(negative, QStringLiteral("+-0.2")));
        const auto before = config.snapshot();
        QVERIFY(edits.setDraftValue("selection.score_distance_weight", 0.123));
        QVERIFY(!edits.validateDraft().ok());
        QVERIFY(config.snapshot() == before);
        edits.discardDraft();
        QVERIFY(edits.validateDraft().ok());
    }

    void filtersSortAndEditorsKeepStableNamesAndTypes() {
        aimer::TrackingConfig config;
        aime::desktop::ParameterEditModel edits(config);
        aime::desktop::ParameterTableModel source(edits);
        aime::desktop::ParameterFilterProxyModel proxy;
        proxy.setSourceModel(&source);
        QCOMPARE(proxy.rowCount(), 133);
        proxy.setModuleId(QStringLiteral("gmc"));
        proxy.setSearchText(QStringLiteral("grid_size"));
        QVERIFY(proxy.rowCount() >= 1);
        auto grid = proxy.mapFromSource(source.index(static_cast<int>(rowFor(source, QStringLiteral("gmc.grid_size"))),
            aime::desktop::ParameterTableModel::DraftColumn));
        QVERIFY(grid.isValid());
        QCOMPARE(grid.data(aime::desktop::ParameterTableModel::ParameterNameRole).toString(),
                 QStringLiteral("gmc.grid_size"));
        QVERIFY(proxy.setData(grid, QVariant::fromValue<qlonglong>(5), Qt::EditRole));
        QCOMPARE(std::get<std::int64_t>(*edits.draftValue("gmc.grid_size")), std::int64_t{5});
        QCOMPARE(std::get<std::int64_t>(*edits.draftValue("gmc.max_features")), std::int64_t{250});
        aimer::TrackingConfig::Values remote = config.defaultValues();
        QVERIFY(edits.updateRuntimeSnapshot(QStringLiteral("core-filter"), 1, remote));
        grid = proxy.mapFromSource(source.index(static_cast<int>(rowFor(source, QStringLiteral("gmc.grid_size"))),
            aime::desktop::ParameterTableModel::DraftColumn));
        QVERIFY(grid.isValid());
        QCOMPARE(grid.data(aime::desktop::ParameterTableModel::ParameterNameRole).toString(),
                 QStringLiteral("gmc.grid_size"));
        QCOMPARE(std::get<std::int64_t>(*edits.draftValue("gmc.grid_size")), std::int64_t{5});

        proxy.setSearchText(QString{});
        QVERIFY(proxy.rowCount() > 1);
        proxy.sort(aime::desktop::ParameterTableModel::NameColumn, Qt::AscendingOrder);
        QString previous;
        for (int row = 0; row < proxy.rowCount(); ++row) {
            const auto current = proxy.index(row, aime::desktop::ParameterTableModel::NameColumn)
                .data(aime::desktop::ParameterTableModel::ParameterNameRole).toString();
            if (!previous.isEmpty()) QVERIFY(previous <= current);
            previous = current;
        }
        const auto modelRow = rowFor(source, QStringLiteral("association.low_max_cost"));
        QVERIFY(modelRow < static_cast<std::size_t>(source.rowCount()));
        const auto floatIndex = source.index(static_cast<int>(modelRow),
            aime::desktop::ParameterTableModel::DraftColumn);
        const double precise = std::nextafter(0.55, 1.0);
        QVERIFY(source.setData(floatIndex, precise, Qt::EditRole));
        QVERIFY(source.data(floatIndex, aime::desktop::ParameterTableModel::DraftValueRole).toDouble() == precise);

        aime::desktop::ParameterValueDelegate delegate(edits);
        QWidget parent;
        std::unique_ptr<QWidget> editor(delegate.createEditor(&parent, {}, floatIndex));
        QVERIFY(qobject_cast<QLineEdit *>(editor.get()));
        delegate.setEditorData(editor.get(), floatIndex);
        auto *line = qobject_cast<QLineEdit *>(editor.get());
        QVERIFY(line->text().contains(QLatin1Char('.')));
        delegate.setModelData(editor.get(), &source, floatIndex);
        QCOMPARE(std::get<double>(*edits.draftValue("association.low_max_cost")), precise);

        const auto readOnlyRow = rowFor(source, QStringLiteral("gmc.max_features"));
        const auto readOnlyIndex = source.index(static_cast<int>(readOnlyRow),
            aime::desktop::ParameterTableModel::DraftColumn);
        QVERIFY(!(source.flags(readOnlyIndex) & Qt::ItemIsEditable));
        QCOMPARE(readOnlyIndex.data(Qt::DisplayRole).toString(), QStringLiteral("250"));
        QVERIFY(!source.setData(readOnlyIndex, QVariant::fromValue<qlonglong>(160), Qt::EditRole));

        const auto integerRow = rowFor(source, QStringLiteral("motion.ocm_history_capacity"));
        const auto integerIndex = source.index(static_cast<int>(integerRow),
            aime::desktop::ParameterTableModel::DraftColumn);
        QVERIFY(!source.setData(integerIndex,
            QVariant::fromValue<qlonglong>(9007199254740993LL), Qt::EditRole));
        QCOMPARE(std::get<std::int64_t>(*edits.draftValue("motion.ocm_history_capacity")), std::int64_t{8});
    }
};

QTEST_MAIN(ParameterEditModelTests)
#include "ParameterEditModelTests.moc"
