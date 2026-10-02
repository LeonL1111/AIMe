/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at workspace/LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "RuntimeContext.hpp"
#include <functional>
#include <vector>

namespace aime::desktop {
struct DataContracts {
    std::string settings_schema;
    std::string settings_definition_sha256;
    std::string profile_schema;
    std::string parameters_manifest_sha256;
};
struct SettingsFieldUpdate {
    std::string json_pointer;
    std::string value_json;
    std::string operation = "replace";
};
using CommittedSettingsValidator = std::function<void(std::string_view, const DataContracts &)>;
std::string dataContractsJson(const DataContracts &contracts);
std::string dataCompatibilityId(const DataContracts &contracts);
// The validator must verify Settings and every referenced Profile under the supplied contract.
// A17/A19 callers provide their codec; this function owns the single Settings commit and backup.
bool migrateCommittedSettings(const runtime::RuntimeContext &context,
    const DataContracts &source, const DataContracts &target,
    const std::vector<SettingsFieldUpdate> &updates, const CommittedSettingsValidator &validate);
}
