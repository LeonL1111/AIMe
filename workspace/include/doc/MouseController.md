# MouseController

`MouseController` retains the input simulator exports and relative movement semantics. Core first loads the adopted RuntimeContext's input DLL path with the frozen r2 SHA, then explicitly initializes Logitech on every startup. Windows Standard Input is initialized only after the current instance receives the user's confirmed backend request.

| API | Behavior |
| --- | --- |
| `static MouseController &getInstance(const std::filesystem::path &dllFile = {}, std::string_view expectedSha256 = {})` | First use requires an absolute checked DLL path and matching SHA. Loads only that file and verifies its actual module origin and required exports, without initializing a driver. Later no-argument calls borrow the loaded singleton, including after a driver failure. Changing its path or borrowing a closed library is rejected. |
| `MouseInitializationResult initialize(aime::runtime::InputBackend backend)` | Accepts only `Logitech` or `Windows`, destroys the previous attempt and initializes exactly the requested backend. A failure leaves the actual backend `None`; another explicit call can retry within the same loaded library. |
| `MouseInitializationResult getInitializationResult() const` | Returns the latest attempted initialization result by value, including requested backend, stable error code and the original Ib domain/value. Success retains Ib status zero. |
| `aime::runtime::InputBackend getActiveBackend() const` | Returns the actual successful backend by value, or `None` while unavailable or closed. |
| `void close() noexcept` | Serializes with driver calls, destroys the last attempt, releases the module and clears function pointers. Idempotent and final. The owning Core calls it after workers stop and before releasing the hardware instance mutex. |
| `bool MoveRelative(int dx, int dy) const` | Rejects unavailable or closed drivers and concurrent initialization/destruction. A ready driver's zero movement succeeds without injection; nonzero movement uses the original relative export and returns its result. |
| `void fire() const` | Preserves the existing compatibility entry point's disabled behavior. |
| `std::string getActiveDriverName() const` | Returns a copy of the successful driver's name, or an empty string when unavailable or closed. |

Copy/move construction and assignment are deleted. Trusted loading uses C++ function-local static synchronization. A mutex serializes initialization, destruction, movement and state snapshots; movement uses a nonblocking lock so a switch cannot accumulate waiting input. Failed attempts remain eligible for destruction before retry or close. The singleton destructor calls the same idempotent cleanup. No backend thread or cross-startup backend preference is created.

Trusted path/SHA failures remain fatal. Actual Win32 load, module-query and export failures throw `MouseLibraryError` with a stable code and the immediately captured Win32 value. Module-origin mismatch carries no invented native value. Driver initialization returns `Send::Error` in the `IbInputSimulator` domain; device-not-found and device-open-failed have distinct stable codes, and Ib library failures remain distinguishable by their original numeric values. The initialization call never reads `GetLastError` and never tries another backend automatically.

Initialization success establishes API readiness only. It does not establish device-endpoint ownership, observed desktop movement or game acceptance. The automatic tests use private function injection compiled only into `MouseControllerTests`; production retains its mandatory DLL integrity checks. The explicit `--movement-smoke` test uses a foreground diagnostic window and cursor restoration, and initializes Windows for that requested diagnostic only.

The caller gets the expected input DLL SHA from its compiled Core identity header. Input library identity contributes to the Core component/r2 identity and stays separate from the GPU inference cache fingerprint.

## Per-axis tracking dispatch

The control loop applies each tracking demand ratio once to calibrated position error and
trusted external velocity before the existing shared bandwidth, damping and vector safety
limits. Disabling an axis clears its demand, rate, fractional residual and direction brake;
reenabling waits for fresh demand rather than replaying the cleared state.

`RuntimeState::dispatchTrackingMovement` uses the parameter transaction mutex to serialize
the final synchronous driver call with profile publication, output-permission changes,
pause, target generation and shutdown. The caller binds the profile revision, reset
generation and independent output-permission revision before calculating its movement.
The final check rejects stale plans, unavailable input, unsafe preview, an unheld enabled
trigger, pause and shutdown, and masks disabled coordinates again at the dispatch boundary.
Input starts unavailable and is marked available after successful initialization. A driver
rejection closes that permission until an explicit reinitialization makes it available.

The result distinguishes `Dispatched`, `Blocked`, `StalePlan` and `DriverRejected`, with a
stable reason. Only `DriverRejected` carries `INPUT_DISPATCH_FAILED`; normal blocking and
zero movement have no error code. Permission changes use their own revision and do not
change the algorithm generation or Profile. The callback must not re-enter parameter or
output-permission methods. Successful movement and the pending-command predictor record
the same final dispatched coordinates; rejected or failed calls do not enter successful-output
prediction.

Profile changes retain previously successful command history while resetting the existing
shared tracking/control state, including joint axis, calibration and prediction changes.
Each successful command captures its immutable dispatch configuration, estimated effect
time and history expiry. Prediction uses that command's calibration and timing rather than
reinterpreting it using the new profile. The bounded queue removes observed or expired
commands individually, including when changing delays makes their effect order differ.
Retaining history does not replay output. Explicit pause and reset-generation paths retain
their original cleanup behavior.

Both axes enabled with ratios of 1.0 preserve the original controller's frozen 500-tick
offline trajectory. The supported 0.5–1.5 ratio range is tested using synthetic closed loops,
signed velocity reversal and the shared rate/acceleration limits. These checks do not
establish real-game tracking quality or replace hardware calibration.

## Usage example

Core caches the requested and active backend, input-state revision, lifecycle stage, native result and evidence state in `RuntimeState`. Status reads do not lock the input DLL. `set_input_backend` accepts `backend` (`logitech` or `windows_standard`), `base_revision`, bounded `operation_id` and boolean `confirmed`; Windows requires `confirmed=true`. `get_input_backend_operation` takes the same `operation_id` to query an accepted request after a timeout. The current operation is retained until replaced; an unknown ID never returns another operation's result.

The existing Core lifecycle loop owns Destroy/Init. Acceptance closes output at the final dispatch boundary before returning, invalidates old plans and permits one pending or running operation. Initialization runs without the parameter or general state locks; completion commits its actual result and a new revision. Failure keeps output closed, success preserves pause, and shutdown prevents a late completion reopening output. Benchmark ownership rejects a new switch. API acceptance is reported separately from observed desktop or game effect.

```cpp
#include "MouseController.hpp"
#include "RuntimeContext.hpp"

MouseInitializationResult initializeInput(const aime::runtime::RuntimeContext &context, std::string_view adoptedSha) {
    auto &input = MouseController::getInstance(context.runtime_root / L"IbInputSimulator.dll", adoptedSha);
    return input.initialize(aime::runtime::InputBackend::Logitech);
}
```
