/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE file
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#include "GeneratedTrackingConfig.hpp"
#include "AimRegionPolicy.hpp"
#include "TrackingConfig.hpp"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
void require(const bool condition, const std::string &message) {
    if (!condition) throw std::runtime_error(message);
}

[[nodiscard]] bool hasError(
    const std::vector<aimer::TrackingConfigError> &errors,
    const aimer::TrackingConfigErrorCode code) {
    for (const auto &error : errors) {
        if (error.code == code) return true;
    }
    return false;
}

void testDefaultSnapshotAndDefinitions() {
    aimer::TrackingConfig config;
    const auto snapshot = config.snapshot();

    require(snapshot != nullptr, "default snapshot must exist");
    require(snapshot->revision() == 1, "default revision must be one");
    require(config.definitions().size() == 133,
            "all 133 tracking definitions must be generated");
    require(snapshot->values().size() == config.definitions().size(),
            "default snapshot must contain every definition");
    require(snapshot->manifestSha256() ==
                aimer::generated_tracking_config::manifestSha256,
            "manifest SHA-256 must match the generated contract");
    require(snapshot->profileSha256() ==
                aimer::generated_tracking_config::defaultProfileSha256,
            "default profile SHA-256 must match the generated contract");
    require(snapshot->pendingResetScopes().empty(),
            "default snapshot must not request module resets");
    require(snapshot->integer("model.width") == 320,
            "model width default mismatch");
    require(std::abs(snapshot->floating("confidence.high") - 0.60) < 1.0e-12,
            "high-confidence default mismatch");
    require(!snapshot->boolean("postprocess.external_nms"),
            "external NMS default mismatch");
    require(!snapshot->boolean(
                "selection.body_first_head_fallback_enabled"),
            "head/body adaptive targeting must default to disabled");
    require(std::abs(snapshot->floating(
                         "control.body_anchor_offset_ratio") - 0.22) < 1.0e-12,
            "body anchor default mismatch");
    require(std::abs(snapshot->floating(
                         "observer.measurement_box_height_reference") - 64.0) <
                1.0e-12 &&
                std::abs(snapshot->floating(
                             "observer.measurement_box_height_floor") - 16.0) <
                    1.0e-12 &&
                std::abs(snapshot->floating("control.bandwidth_min") - 20.0) <
                    1.0e-12 &&
                std::abs(snapshot->floating("control.bandwidth_max") - 70.0) <
                    1.0e-12,
            "A14 observer and controller clamp defaults mismatch");
    require(config.validate(snapshot->values()).ok(),
            "generated defaults must pass full validation");

    std::size_t readOnlyCount = 0;
    std::size_t booleanCount = 0;
    std::size_t integerCount = 0;
    std::size_t floatCount = 0;
    for (const auto &definition : config.definitions()) {
        if (definition.readOnly) ++readOnlyCount;
        switch (definition.type) {
        case aimer::TrackingParameterType::Boolean: ++booleanCount; break;
        case aimer::TrackingParameterType::Integer: ++integerCount; break;
        case aimer::TrackingParameterType::Float: ++floatCount; break;
        }
        require(!definition.name.empty() && !definition.labelZh.empty() &&
                    !definition.module.empty() && !definition.unit.empty(),
                "generated definition metadata must be complete");
    }
    require(readOnlyCount == 14, "read-only definition count mismatch");
    require(booleanCount == 4 && integerCount == 13 && floatCount == 116,
            "generated parameter type counts mismatch");
    bool bandwidthConstraintFound = false;
    for (const auto &constraint :
         aimer::generated_tracking_config::constraintDefinitions) {
        if (constraint.id == "control.bandwidth_order") {
            bandwidthConstraintFound =
                constraint.type == "less_equal" &&
                constraint.parameters ==
                    "control.bandwidth_min|control.bandwidth_max";
        }
    }
    require(aimer::generated_tracking_config::constraintDefinitions.size() == 11 &&
                bandwidthConstraintFound,
            "generated bandwidth ordering constraint mismatch");
}

void testAxisParameterContract() {
    aimer::TrackingConfig config;
    const auto original = config.snapshot();
    require(original->boolean("control.x_enabled") && original->boolean("control.y_enabled") &&
                original->floating("control.x_tracking_ratio") == 1.0 &&
                original->floating("control.y_tracking_ratio") == 1.0,
            "both axes must default to enabled with unit demand ratios");
    for (const auto name : {"control.x_tracking_ratio", "control.y_tracking_ratio"}) {
        for (const double value : {0.5, 1.0, 1.5}) {
            auto parameters = config.defaultValues();
            parameters.at(name) = value;
            require(config.validate(parameters).ok(), "axis ratio boundaries must be accepted");
        }
        for (const double value : {0.49, 1.51}) {
            auto parameters = config.defaultValues();
            parameters.at(name) = value;
            require(hasError(config.validate(parameters).errors, aimer::TrackingConfigErrorCode::OutOfRange),
                    "axis ratio outside approved range must be rejected");
        }
        for (const double value : {std::numeric_limits<double>::quiet_NaN(),
                                   std::numeric_limits<double>::infinity(),
                                   -std::numeric_limits<double>::infinity()}) {
            auto parameters = config.defaultValues();
            parameters.at(name) = value;
            require(hasError(config.validate(parameters).errors, aimer::TrackingConfigErrorCode::NonFiniteValue),
                    "axis ratio must reject non-finite values");
        }
    }
    for (const auto name : {"control.x_enabled", "control.y_enabled"}) {
        auto parameters = config.defaultValues();
        parameters.at(name) = std::int64_t{1};
        require(hasError(config.validate(parameters).errors, aimer::TrackingConfigErrorCode::TypeMismatch),
                "axis enable must reject integer aliases");
    }
    auto parameters = config.defaultValues();
    parameters.at("control.x_enabled") = false;
    parameters.at("control.y_tracking_ratio") = 1.5;
    const auto applied = config.replaceAll(parameters, original->revision());
    require(applied.ok() && applied.applied &&
                applied.snapshot->pendingResetScopes().contains(aimer::TrackingResetScope::All) &&
                original->boolean("control.x_enabled") &&
                !applied.snapshot->boolean("control.x_enabled"),
            "axis edits must use the existing atomic full-reset transaction");
}

void testAimRegionPolicyMapping() {
    struct Expected {
        std::string_view target;
        int requestedClassId;
        aimer::TargetFamily family;
        aimer::RequestedAimRegion region;
        int bodyClassId;
        int headClassId;
        std::uint32_t exactMask;
        std::uint32_t adaptiveMask;
    };
    constexpr Expected cases[] = {
        {"ct", 0, aimer::TargetFamily::Ct,
         aimer::RequestedAimRegion::Body, 0, 1, 0x1U, 0x3U},
        {"ct_head", 1, aimer::TargetFamily::Ct,
         aimer::RequestedAimRegion::Head, 0, 1, 0x2U, 0x3U},
        {"t", 2, aimer::TargetFamily::T,
         aimer::RequestedAimRegion::Body, 2, 3, 0x4U, 0xCU},
        {"t_head", 3, aimer::TargetFamily::T,
         aimer::RequestedAimRegion::Head, 2, 3, 0x8U, 0xCU},
    };

    for (const Expected &expected : cases) {
        const auto exact = aimer::resolveAimRegionPolicy(expected.target, false);
        const auto adaptive = aimer::resolveAimRegionPolicy(expected.target, true);
        require(exact.requestedClassId == expected.requestedClassId &&
                    exact.family == expected.family &&
                    exact.requestedRegion == expected.region &&
                    exact.bodyClassId == expected.bodyClassId &&
                    exact.headClassId == expected.headClassId &&
                    exact.allowedClassMask == expected.exactMask,
                "exact target policy mapping mismatch");
        require(adaptive.requestedClassId == expected.requestedClassId &&
                    adaptive.allowedClassMask == expected.adaptiveMask &&
                    adaptive.allowsClass(expected.bodyClassId) &&
                    adaptive.allowsClass(expected.headClassId),
                "adaptive target policy mapping mismatch");
    }

    const auto ct = aimer::resolveAimRegionPolicy("ct", true);
    const auto ctHead = aimer::resolveAimRegionPolicy("ct_head", true);
    const auto t = aimer::resolveAimRegionPolicy("t", true);
    require(aimer::sameEffectiveTargetFamily(ct, ctHead),
            "CT target aliases must share one effective family when adaptive");
    require(!aimer::sameEffectiveTargetFamily(ct, t),
            "CT and T must remain distinct effective families");
    require(aimer::targetFamilyName(ct.family) == "ct" &&
                aimer::requestedAimRegionName(ctHead.requestedRegion) == "head",
            "aim-region policy names mismatch");

    bool rejected = false;
    try {
        static_cast<void>(aimer::resolveAimRegionPolicy("enemy", true));
    } catch (const std::invalid_argument &) {
        rejected = true;
    }
    require(rejected, "unknown target options must be rejected");

    aimer::TrackingConfig config;
    require(aimer::resolveAimRegionPolicy("ct_head", *config.snapshot())
                .allowedClassMask == 0x2U,
            "snapshot policy must use the disabled default");
    auto values = config.defaultValues();
    values.at("selection.body_first_head_fallback_enabled") = true;
    values.at("control.body_anchor_offset_ratio") = -0.40;
    const auto applied = config.replaceAll(values, config.snapshot()->revision());
    require(applied.ok() && applied.applied &&
                applied.snapshot->pendingResetScopes().contains(
                    aimer::TrackingResetScope::All),
            "adaptive/body-height changes must request a full reset");
    require(aimer::resolveAimRegionPolicy("ct_head", *applied.snapshot)
                .allowedClassMask == 0x3U,
            "snapshot policy must expose the adaptive CT mask");
}

void testAtomicReplacementAndOldSnapshotLifetime() {
    aimer::TrackingConfig config;
    const auto original = config.snapshot();
    auto values = config.defaultValues();
    values.at("association.low_max_cost") = 0.75;
    values.at("motion.ocm_history") = 80.0;

    const auto applied = config.replaceAll(values, original->revision());
    require(applied.ok() && applied.applied,
            "valid full profile must be atomically applied");
    require(applied.snapshot->revision() == original->revision() + 1,
            "successful replacement must increment revision once");
    require(applied.changedParameters.size() == 2,
            "replacement must report exactly the changed parameters");
    require(applied.snapshot->profileSha256() != original->profileSha256(),
            "changed profile must have a different SHA-256");
    require(applied.snapshot->pendingResetScopes().contains(
                aimer::TrackingResetScope::Tracker) &&
                applied.snapshot->pendingResetScopes().contains(
                    aimer::TrackingResetScope::Observer),
            "changed modules must be present in the pending reset set");
    require(std::abs(original->floating("association.low_max_cost") - 0.55) <
                1.0e-12,
            "old immutable snapshot must retain its original value");
    require(std::abs(applied.snapshot->floating("association.low_max_cost") -
                     0.75) < 1.0e-12,
            "replacement snapshot must expose the new value");

    const auto noOp = config.replaceAll(values, applied.snapshot->revision());
    require(noOp.ok() && !noOp.applied && noOp.changedParameters.empty(),
            "identical full profile must be an accepted no-op");
    require(noOp.snapshot == applied.snapshot,
            "accepted no-op must preserve snapshot identity and revision");
}

void testPythonProfileHashContract() {
    aimer::TrackingConfig config;
    auto values = config.defaultValues();
    values.at("association.low_max_cost") = 0.56;
    const auto applied = config.replaceAll(values, config.snapshot()->revision());
    require(applied.ok() && applied.applied,
            "cross-language profile hash fixture must apply");
    require(applied.snapshot->profileSha256() ==
                "FAD9F0307A7CAB388836D5F20049FC685576A9154228093A1864B312B6018648",
            "C++ and Python canonical profile hashes must match");
}

void testInvalidPackagesLeaveCurrentSnapshotUnchanged() {
    aimer::TrackingConfig config;
    const auto initial = config.snapshot();

    auto constraintFailure = config.defaultValues();
    constraintFailure.at("association.low_max_cost") = 0.75;
    constraintFailure.at("confidence.high") = 0.10;
    const auto rejected = config.replaceAll(
        constraintFailure, initial->revision());
    require(!rejected.ok() && !rejected.applied,
            "cross-field constraint failure must reject the whole package");
    require(hasError(rejected.errors,
                     aimer::TrackingConfigErrorCode::ConstraintViolation),
            "constraint rejection must be explicit");
    require(config.snapshot() == initial,
            "constraint rejection must not publish a partial snapshot");

    auto boxOrderFailure = config.defaultValues();
    boxOrderFailure.at("observer.measurement_box_height_floor") = 80.0;
    boxOrderFailure.at("observer.measurement_box_height_reference") = 64.0;
    const auto boxOrderResult = config.replaceAll(
        boxOrderFailure, initial->revision());
    require(hasError(boxOrderResult.errors,
                     aimer::TrackingConfigErrorCode::ConstraintViolation),
            "measurement box-height ordering must be enforced");

    auto scaleOrderFailure = config.defaultValues();
    scaleOrderFailure.at("observer.measurement_scale_min") = 2.0;
    scaleOrderFailure.at("observer.measurement_scale_max") = 1.0;
    const auto scaleOrderResult = config.replaceAll(
        scaleOrderFailure, initial->revision());
    require(hasError(scaleOrderResult.errors,
                     aimer::TrackingConfigErrorCode::ConstraintViolation),
            "measurement scale ordering must be enforced");

    auto outOfRange = config.defaultValues();
    outOfRange.at("confidence.high") = 2.0;
    const auto rangeResult = config.replaceAll(outOfRange, initial->revision());
    require(hasError(rangeResult.errors,
                     aimer::TrackingConfigErrorCode::OutOfRange),
            "range failure must be explicit");
    require(config.snapshot() == initial,
            "range failure must not replace the current snapshot");

    auto readOnlyChange = config.defaultValues();
    readOnlyChange.at("model.width") = std::int64_t{640};
    const auto readOnlyResult = config.replaceAll(
        readOnlyChange, initial->revision());
    require(hasError(readOnlyResult.errors,
                     aimer::TrackingConfigErrorCode::ReadOnlyChanged),
            "read-only change must be rejected explicitly");

    auto bandwidthChange = config.defaultValues();
    bandwidthChange.at("control.bandwidth_min") = 80.0;
    const auto bandwidthResult = config.replaceAll(
        bandwidthChange, initial->revision());
    require(hasError(bandwidthResult.errors,
                     aimer::TrackingConfigErrorCode::ReadOnlyChanged),
            "bandwidth bounds must remain read-only");

    auto wrongType = config.defaultValues();
    wrongType.at("confidence.high") = std::int64_t{1};
    const auto typeResult = config.replaceAll(wrongType, initial->revision());
    require(hasError(typeResult.errors,
                     aimer::TrackingConfigErrorCode::TypeMismatch),
            "variant type mismatch must be rejected explicitly");

    auto nonFinite = config.defaultValues();
    nonFinite.at("confidence.high") =
        std::numeric_limits<double>::quiet_NaN();
    const auto finiteResult = config.replaceAll(nonFinite, initial->revision());
    require(hasError(finiteResult.errors,
                     aimer::TrackingConfigErrorCode::NonFiniteValue),
            "non-finite float must be rejected explicitly");

    auto incomplete = config.defaultValues();
    incomplete.erase("confidence.high");
    incomplete.emplace("unknown.parameter", 1.0);
    const auto completenessResult = config.replaceAll(
        incomplete, initial->revision());
    require(hasError(completenessResult.errors,
                     aimer::TrackingConfigErrorCode::MissingParameter) &&
                hasError(completenessResult.errors,
                         aimer::TrackingConfigErrorCode::UnknownParameter),
            "full replacement must reject missing and unknown parameters");

    auto derivedFailure = config.defaultValues();
    derivedFailure.at("gmc.grid_size") = std::int64_t{5};
    const auto derivedResult = config.replaceAll(
        derivedFailure, initial->revision());
    require(hasError(derivedResult.errors,
                     aimer::TrackingConfigErrorCode::ConstraintViolation),
            "derived fixed-contract mismatch must reject the package");

    auto valid = config.defaultValues();
    valid.at("association.low_max_cost") = 0.65;
    const auto conflict = config.replaceAll(valid, initial->revision() + 1);
    require(hasError(conflict.errors,
                     aimer::TrackingConfigErrorCode::RevisionConflict),
            "stale base revision must be rejected explicitly");
    require(config.snapshot() == initial,
            "every rejected package must leave the snapshot unchanged");
}

void testReadOnlyDerivedValueFollowsEditableCapacity() {
    aimer::TrackingConfig config;
    auto values = config.defaultValues();
    values.at("gmc.grid_size") = std::int64_t{5};
    values.at("gmc.max_features") = std::int64_t{250};

    const auto result = config.replaceAll(values, config.snapshot()->revision());
    require(result.ok() && result.applied,
            "formula-derived read-only value must follow editable dependencies");
    require(result.snapshot->integer("gmc.max_features") == 250,
            "derived GMC feature capacity mismatch");
    require(result.snapshot->pendingResetScopes().contains(
                aimer::TrackingResetScope::Gmc),
            "GMC capacity change must request a GMC reset");

    auto forged = values;
    forged.at("gmc.max_features") = std::int64_t{251};
    const auto rejected = config.replaceAll(forged, result.snapshot->revision());
    require(hasError(rejected.errors,
                     aimer::TrackingConfigErrorCode::ConstraintViolation),
            "derived read-only value must not be directly forgeable");
    require(config.snapshot() == result.snapshot,
            "invalid derived value must leave the valid snapshot unchanged");
}

void testGeneratedModulesAndDerivedValues() {
    aimer::TrackingConfig config;
    require(config.modules().size() == 11,
            "generated tracking module catalog must contain 11 modules");
    std::set<std::string> moduleIds;
    for (const auto &module : config.modules()) {
        require(!module.id.empty() && !module.labelZh.empty(),
                "tracking modules need stable IDs and localized labels");
        require(moduleIds.insert(module.id).second,
                "tracking module IDs must be unique");
    }
    auto values = config.defaultValues();
    values.at("gmc.grid_size") = std::int64_t{5};
    config.recalculateDerivedValues(values);
    require(std::get<std::int64_t>(values.at("gmc.max_features")) == 250,
            "derived feature capacity must follow editable inputs");
    require(config.validate(values).ok(),
            "recalculated derived values must satisfy the generated constraints");
    const auto beforeOverflow = values;
    values.at("gmc.grid_size") = (std::numeric_limits<std::int64_t>::max)();
    const auto invalid = values;
    bool rejected = false;
    try {
        config.recalculateDerivedValues(values);
    } catch (const std::overflow_error &) {
        rejected = true;
    }
    require(rejected && values == invalid,
            "derived overflow must reject atomically without partial mutation");
    require(config.snapshot()->profileSha256() == config.profileSha256(config.defaultValues()),
            "module and draft helpers must not mutate the active configuration");
    static_cast<void>(beforeOverflow);
}

void testConcurrentReadersSeeWholeSnapshots() {
    aimer::TrackingConfig config;
    auto profileA = config.defaultValues();
    auto profileB = profileA;
    profileB.at("association.low_max_cost") = 0.65;
    profileB.at("association.identity_margin") = 0.18;

    std::atomic<bool> stop{false};
    std::atomic<bool> failed{false};
    std::vector<std::thread> readers;
    for (int index = 0; index < 6; ++index) {
        readers.emplace_back([&] {
            while (!stop.load(std::memory_order_acquire)) {
                const auto observed = config.snapshot();
                const double cost = observed->floating(
                    "association.low_max_cost");
                const double margin = observed->floating(
                    "association.identity_margin");
                const bool isA = std::abs(cost - 0.55) < 1.0e-12 &&
                    std::abs(margin - 0.08) < 1.0e-12;
                const bool isB = std::abs(cost - 0.65) < 1.0e-12 &&
                    std::abs(margin - 0.18) < 1.0e-12;
                if ((!isA && !isB) || observed->values().size() != 133 ||
                    observed->manifestSha256().empty() ||
                    observed->profileSha256().empty()) {
                    failed.store(true, std::memory_order_release);
                    break;
                }
            }
        });
    }

    for (int iteration = 0; iteration < 200; ++iteration) {
        const auto current = config.snapshot();
        const auto &profile = iteration % 2 == 0 ? profileB : profileA;
        const auto result = config.replaceAll(profile, current->revision());
        require(result.ok() && result.applied,
                "writer must publish every alternating full profile");
    }
    stop.store(true, std::memory_order_release);
    for (std::thread &reader : readers) reader.join();
    require(!failed.load(std::memory_order_acquire),
            "concurrent readers observed a torn configuration snapshot");
}
} // namespace

int main() {
    try {
        testDefaultSnapshotAndDefinitions();
        testAxisParameterContract();
        testAimRegionPolicyMapping();
        testAtomicReplacementAndOldSnapshotLifetime();
        testPythonProfileHashContract();
        testInvalidPackagesLeaveCurrentSnapshotUnchanged();
        testReadOnlyDerivedValueFollowsEditableCapacity();
        testGeneratedModulesAndDerivedValues();
        testConcurrentReadersSeeWholeSnapshots();
        std::cout << "TrackingConfigTests passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << "TrackingConfigTests failed: " << error.what() << '\n';
        return 1;
    }
}
