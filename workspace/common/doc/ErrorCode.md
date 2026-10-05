# Stable error code boundary

`aime::runtime::stableErrorCode(string_view text, string_view fallback)` is a header-only utility in ErrorCode.hpp. It returns the complete input only when it is a bounded machine code containing an underscore and uppercase ASCII letters/digits, optionally followed by a colon and 1–10 decimal status digits. Otherwise it returns the caller's trusted fallback.

The entire input is checked, including its suffix; arbitrary vendor exception text, paths and credentials cannot be carried along after a valid-looking prefix. Input is limited to 128 bytes and the code to 80 bytes. Numeric status values are kept as text without interpreting signedness or deriving an OS domain.

The function owns no shared state and is safe for concurrent callers. Core uses stage-specific fallbacks when publishing failed instance state. Desktop adapters preserve complete upstream codes and numeric statuses while ErrorPresenter supplies translated explanations.

```cpp
const auto code = aime::runtime::stableErrorCode(
    error.what(), "CORE_LOADER_FAILED");
instance.publish("failed", 0, code);
```
