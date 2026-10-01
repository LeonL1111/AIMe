# PathService

## Overview and dependencies

`aime::desktop::PathService` is a final C++ value service that adapts the shared RuntimeContext API to Qt `QString`. The desktop entry point uses it before showing the selected data location; GUI tests exercise the same four native context fixtures. It links Qt Core and `aime_runtime`, with no QObject inheritance or meta-object state.

## Public methods

#### `static PathService load(const QString &contextFile, const runtime::LoadOptions &options)`

Converts the launch path to UTF-16 and delegates all schema, identity and path checks to `runtime::loadRuntimeContext`. Returns an owning value on success; propagates validation exceptions on failure.

#### `const runtime::RuntimeContext &context() const noexcept`

Returns a read-only reference to the validated snapshot. The reference remains valid for the service's lifetime.

#### `QString dataRoot() const`

Returns the canonical mode-derived data root as a Unicode Qt string.

#### `QString stateRoot() const`

Returns the current instance's canonical state directory.

#### `QString checkedWritePath(const QString &path) const`

Validates protection and data/payload boundaries, then returns the canonical Unicode path. Throws on invalid encoding, unsafe filesystem aliases or a forbidden destination. It does not open or write files.

## Ownership, lifecycle and thread safety

The service owns its RuntimeContext by value and uses normal C++ copy/move/destruction. It holds no QObject, parent-owned pointer or live OS handle. Public operations are synchronous and read-only; separate instances or concurrent const access require no service-level synchronization. Filesystem changes can invalidate a previously checked path; callers check again immediately before a write. Widget updates using the returned strings remain GUI-thread operations.

## Interactions

`load` delegates to the common implementation; path getters only convert the validated UTF-16 paths. `checkedWritePath` delegates to `requireWritablePath` and `checkedAbsolutePath`. The service does not load Settings, discover old roots or start Core/worker processes.

## Usage example

```cpp
#include "PathService.hpp"
#include <exception>
#include <iostream>

int wmain(int argc, wchar_t **argv) {
    if (argc != 3) return 2;
    try {
        aime::runtime::LoadOptions options;
        options.consumer_file = aime::runtime::currentExecutable();
        options.developer_root = std::filesystem::path(argv[2]);
        const auto service = aime::desktop::PathService::load(QString::fromWCharArray(argv[1]), options);
        const auto destination = service.checkedWritePath(service.dataRoot() + QStringLiteral("/settings.json"));
        std::cout << destination.toUtf8().constData() << '\n';
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
```
