# MouseController

`MouseController` retains the original input simulator API, driver selection order and relative movement semantics. Core explicitly initializes it with the adopted RuntimeContext's input DLL path and frozen r2 SHA before starting input/control work.

| API | Behavior |
| --- | --- |
| `static MouseController &getInstance(const std::filesystem::path &dllFile = {}, std::string_view expectedSha256 = {})` | First use requires an absolute checked DLL path and matching SHA. Loads only that file and verifies its actual module origin and required exports. Later no-argument calls borrow the initialized singleton. Changing its path or using a closed backend is rejected. |
| `void close() noexcept` | Destroys the input backend, releases the module and clears borrowed function pointers. Idempotent. Call after input/control threads stop and before releasing the hardware instance mutex. |
| `bool MoveRelative(int dx, int dy) const` | Zero movement succeeds without injection; otherwise uses the original relative movement export and returns its result. |
| `void fire() const` | Preserves the existing compatibility entry point's disabled behavior. |
| `const std::string &getActiveDriverName() const` | Returns the selected driver's name while the singleton is alive. |

Copy/move construction and assignment are deleted. Initialization uses C++ function-local static synchronization. The owning Core controls shutdown; `close` must not overlap movement calls. The singleton destructor calls the same idempotent cleanup. Driver choices and movement calculations use the original implementation.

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

```cpp
#include "MouseController.hpp"
#include "RuntimeContext.hpp"

void initializeInput(const aime::runtime::RuntimeContext &context, std::string_view adoptedSha) {
    auto &input = MouseController::getInstance(context.runtime_root / L"IbInputSimulator.dll", adoptedSha);
    input.close();
}
```
