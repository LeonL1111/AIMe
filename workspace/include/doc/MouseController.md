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

## Usage example

```cpp
#include "MouseController.hpp"
#include "RuntimeContext.hpp"

void initializeInput(const aime::runtime::RuntimeContext &context, std::string_view adoptedSha) {
    auto &input = MouseController::getInstance(context.runtime_root / L"IbInputSimulator.dll", adoptedSha);
    input.close();
}
```
