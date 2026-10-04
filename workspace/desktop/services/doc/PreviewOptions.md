# PreviewOptions

## Overview and Dependencies

`PreviewOptions.hpp` defines the nine original Core preview controls shared by Pages, MainWindow, AppController and ControlClient. It depends only on C++20 `<array>` and `<string_view>`. Preview rendering remains in the Core's Win32PreviewWindow/DebugPreviewRenderer.

## Public Data

| Member | Type | Meaning |
| --- | --- | --- |
| `PreviewOption::field` | `const char *` | Original boolean status field |
| `PreviewOption::command` | `const char *` | Original `set_preview_*` command |
| `PreviewOption::label` | `const char *` | Chinese Widgets label |
| `previewOptions` | `constexpr std::array<PreviewOption, 9>` | Master switch and eight overlay options in original order |

## Public Functions

`const PreviewOption *previewOption(std::string_view command)` returns the matching entry or null for any other command. Entries have static lifetime and callers must not modify them. All reads are thread-safe.

## Control Contract

Only actual QVariant booleans are accepted and serialized as JSON booleans. Widgets reflect fresh, authenticated Core status; an in-flight command keeps its last confirmed value. Missing or malformed fields appear partially checked and disabled. Timeout reconciliation reads status through the existing client and never repeats a mutation. Tracking and Benchmark parameter protection does not disable preview. Connection, freshness, start/stop and close gates still apply.
