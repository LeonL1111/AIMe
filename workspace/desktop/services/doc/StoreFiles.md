# StoreFiles

`aime::desktop::storage` is the shared bounded file layer used by ProfileService and SettingsStore. It depends on Qt Core, the validated RuntimeContext path checks and Windows file APIs. It writes only inside the selected data root, outside the package and protected baseline roots.

| Public utility | Contract |
| --- | --- |
| `SettingsOwner(const RuntimeContext &context)` | Acquires the Windows share-zero handle for `settings-owner.lock`; destruction releases it, and copying is prohibited. |
| `QString name(const fs::path &path)` | Converts a native Windows path for Qt file operations. |
| `QByteArray read(const RuntimeContext &context, const fs::path &path, qint64 maximumBytes = 1024 * 1024)` | Validates the path and reads within the supplied finite bound, checking read errors and file size. Default1 MiB; allowed bounds are1 byte through `maximumFileBytes=64 MiB`. Invalid bounds fail before I/O. |
| `void directory(const RuntimeContext &context, const fs::path &path)` | Checks the write boundary before and after creating directories. |
| `void atomicWrite(const RuntimeContext &context, const fs::path &path, const QByteArray &bytes, std::string_view kind, const WriteObserver &observe = {}, qint64 maximumBytes = 1024 * 1024)` | Validates the same finite bound and byte count, then performs an explicitly fallback-disabled QSaveFile replacement; any open/write/commit failure throws. Existing callers retain the1 MiB default. |
| `void immutableWrite(const RuntimeContext &context, const fs::path &path, const QByteArray &bytes, std::string_view kind, const WriteObserver &observe = {})` | Compares existing bytes or writes a unique pending file and publishes without replacing an existing target. Reads back the final bytes. |
| `WriteObserver` | Optional `std::function<void(std::string_view, QSaveFile *)>`, empty in production; receives `kind_opened`, `kind_partial`, `kind_written`, `kind_committed`, and for immutable publication `kind_published`. The non-owning device pointer is valid only during open/write callbacks; later phases pass null. |

File devices and handles have scope ownership. Each write chunk is flushed before observation, exposing actual temporary-file writes and detecting buffered write errors. Tests can set QSaveFile's write-error state through `cancelWriting`, making the real commit path fail. Observer exceptions unwind pending QSaveFile writes; process-termination tests deliberately stop after actual writes. A killed process may leave private pending files, which the Settings recovery layer ignores. Standard file failures produce `STORE_*` error codes. Consumers use immutable publication for Profile/history and atomic replacement only for active Settings.
