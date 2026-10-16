/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "SettingsStore.hpp"

namespace aime::desktop {
struct ImportedConfiguration {
    std::string profile_document;
    std::string values_json;
};
struct ConfigurationLoad {
    std::optional<CommittedSettings> current = std::nullopt;
    std::string notice;
};
// File-only service. Call from the existing coordinator's file worker.
class ConfigurationService final {
public:
    ConfigurationService(runtime::RuntimeContext context, const aimer::TrackingConfig &config,
        storage::WriteObserver observer = {});
    [[nodiscard]] ConfigurationLoad initialize() const;
    // Reads explicitly selected current/compatible Settings or legacy v1 and its unique Profile; never scans roots.
    [[nodiscard]] ImportedConfiguration readV1(const runtime::fs::path &settingsFile) const;
    // Compiled adapters supply an exact prior contract and a complete, side-effect-free validator.
    [[nodiscard]] bool migrateDev(const DataContracts &source,
        const std::vector<SettingsFieldUpdate> &updates, const CommittedSettingsValidator &sourceValidator) const;
    // Called only after Settings publication; failure does not undo the committed Settings.
    void recordCommitted(const CommittedSettings &settings) const;
private:
    [[nodiscard]] runtime::RuntimeContext catalogContext() const;
    runtime::RuntimeContext context_;
    const aimer::TrackingConfig &config_;
    storage::WriteObserver observer_;
};
}
