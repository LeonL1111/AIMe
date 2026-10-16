/*
Required Notice: Copyright (c) 2026 AIMe
Full license: PolyForm Noncommercial License 1.0.0
Complete license text located at repository root LICENSE
https://polyformproject.org/licenses/noncommercial/1.0.0
*/
#pragma once
#include "DataMigration.hpp"
#include "ProfileService.hpp"
#include <optional>

namespace aime::desktop {
inline constexpr std::string_view desktopSettingsSchema = "aime.v2.desktop-settings.v1";
struct DesktopSettings {
    std::uint64_t commit_sequence = 0;
    ProfileReference profile;
    // Strictly validated user preferences; never contains runtime identity or credentials.
    std::string values_json;
};
struct CommittedSettings {
    DesktopSettings settings;
    std::string document_sha256;
};
struct SettingsRecovery {
    std::optional<CommittedSettings> current = std::nullopt;
    std::vector<CommittedSettings> history;
    std::vector<std::string> rejected_history;
    std::string current_error;
    std::string history_error;
};
class SettingsStore final {
public:
    SettingsStore(runtime::RuntimeContext context, const aimer::TrackingConfig &config,
        storage::WriteObserver observer = {});
    [[nodiscard]] static DataContracts contracts(const aimer::TrackingConfig &config);
    // Exact current/registered prior definitions only; decoding adds prior-version defaults in memory.
    [[nodiscard]] static bool canReadContracts(std::string_view contract, const aimer::TrackingConfig &config);
    [[nodiscard]] static std::string defaultValues();
    [[nodiscard]] static std::string validateValues(std::string_view values);
    [[nodiscard]] DesktopSettings decode(std::string_view document) const;
    // Read-only cross-slot source validation; own-slot recovery keeps the current manifest.
    [[nodiscard]] DesktopSettings decodeForInheritance(std::string_view document) const;
    [[nodiscard]] std::string encode(const DesktopSettings &settings) const;
    [[nodiscard]] SettingsRecovery inspect() const;
    // Empty expected hash requires no current Settings. Otherwise an exact optimistic compare.
    [[nodiscard]] CommittedSettings commit(const ProfileReference &profile, std::string_view values,
        std::string_view expectedDocumentSha256) const;
    // Explicit choice from validated history; never scans Profiles or pending files.
    [[nodiscard]] CommittedSettings restore(std::string_view historyDocumentSha256,
        std::string_view expectedCurrentDocumentSha256) const;
private:
    [[nodiscard]] DesktopSettings decodeDocument(std::string_view document, bool inheritance) const;
    runtime::RuntimeContext context_;
    const aimer::TrackingConfig &config_;
    ProfileService profiles_;
    storage::WriteObserver observer_;
};
}
