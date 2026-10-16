# ProfileCoordinator

`aime::desktop::ProfileCoordinator` coordinates native Profile preparation, authenticated Core CAS confirmation and atomic Settings publication. It exposes runtime and disk progress separately to the Qt Widgets window.

## Dependencies and ownership

The QObject borrows one GUI-thread `ParameterEditModel` and `TrackingConfig`, observes a caller-owned `ControlClient` with `QPointer`, and owns a single-thread `QThreadPool` and a deadline timer. The model and configuration outlive it. Its optional `WriteObserver` is a file-fault test seam; production uses an empty observer.

File jobs capture immutable values, context and references. They construct their own native configuration and file services, then deliver results through `QMetaObject::invokeMethod` with `Qt::QueuedConnection`. They never touch a widget or model. All public APIs and signals belong to the GUI thread. The window waits for active transactions before closing; destruction waits for the remaining file job before releasing the result receiver.

## Public API

| Method | Contract |
| --- | --- |
| Constructor `(model, config, parent, observer)` | Creates a coordinator with borrowed model/configuration and QObject ownership |
| `bind(client, context)` | Binds once and asynchronously validates committed Settings and its exact Profile reference |
| `applyDraft()` | Freezes a valid, conflict-free complete draft at its original base revision and applies/saves it |
| `applyDraftAndPreferences(values)` | Freezes the same complete parameter draft together with validated basic settings and hotkeys; confirms both before saving |
| `applyPreferences(values)` | Requires settled tracking drafts, validates complete Settings preferences and confirms the current Profile/basic settings before saving |
| `saveBenchmarkDraft(draft)` | Saves only the original ten-field Benchmark draft, offline or online; retains the committed Profile reference, preparing native defaults on first use; retries from DraftUnsaved |
| `restoreSaved()` | Explicitly applies loaded committed configuration, or native defaults on first use, with the current revision |
| `importV1(settingsFile)` | Validates the selected old configuration and original Profile hash in the file worker, explicitly converts a pinned legacy Profile, then confirms current CAS/basic settings and saves only to the current slot |
| `canImport()` | Requires applicable Core and settled parameter drafts; the window additionally gates basic editors |
| `importTrackingDraft(profileFile)` | Validates bounded JSON or a safe native analysis ZIP on the file worker, explicitly converts approved legacy identity and loads a complete tracking-only draft; never sends CAS or saves Settings |
| `cancelTrackingImport()` | Requests thread-safe cancellation of the active tracking import; busy status remains until the worker actually finishes |
| `canCancelTrackingImport()` | Indicates a live import worker that has not yet been asked to cancel |
| `restoreTrackingDefaults()` | Loads current manifest defaults into a complete tracking draft without changing Core or preferences |
| `canLoadTrackingDraft()` | Allows offline validation/preview after Settings load; refuses busy/recovery/unsaved states, existing drafts/editors and runtime/Benchmark protection |
| `exportSavedProfile(destination)` | Exports the successfully committed Profile through ProfileService; a dirty or applied-unsaved runtime does not replace that saved identity |
| `canExportSavedProfile()` | Requires a loaded saved commit and no active file/transaction work; a writable Core is not required |
| `retrySave()` | Reconfirms the previously applied instance/revision/values/preferences and retries only Settings publication |
| `configureStartup(context)` | Configures a newly owned, already paused instance in the same data domain; refuses active or invalid parameter editing |
| `state()`, `stateText()` | Return transaction state and its user-facing description |
| `isBusy()` | Includes pending file, CAS, confirmation and basic-setting work |
| `isLoaded()` | Indicates that initial file validation has completed, including a recovery error |
| `canApply()` | Requires writable authenticated Core, current base, no lock/conflict/active editor and valid draft |
| `canRetrySave()` | Requires AppliedUnsaved and matching current runtime identity/revision/complete values |
| `canResume()` | Requires settled configuration and clean, valid parameter editing; the window additionally checks basic editor drafts and close intent |
| `preferences()` | Returns the loaded or successfully committed complete preferences as UTF-8 JSON |

## States and signals

Tracking import and export use `Preparing` with operation-specific progress text.
`trackingDraftLoaded(path)` is emitted only after a complete verified import is
accepted into the tracking draft; current and legacy inputs share this signal.
The source path is captured before completion notifications can start another job.
Import captures the current instance/revision and entire draft; a changed snapshot,
new edit or protection arriving before file completion rejects the result and
keeps existing values. Invalid/oversized input and cancellation before selection
never apply or save anything. Offline drafts remain subject to the ordinary
instance/revision conflict checks after connection; no automatic rebasing or
merging is performed. An explicitly loaded complete draft remains pending even
when it equals the offline/default baseline; first connection cannot overwrite
it. The window's close, resume, quick-edit and cancellation gates use `hasDraft`
rather than a synthetic count of modified fields.
Defaults and imports preserve basic settings, hotkeys and
the Benchmark draft. The ordinary explicit `applyDraft` transaction is the only
path from these drafts to Core and committed Settings.

Export snapshots the saved file rather than the draft or uncommitted runtime.
It emits `trackingProfileExported(path, documentSha256)` after verified publication,
or `errorOccurred(code, "profile-export")` on failure. Completion restores the
previous coordinator state and error, including `AppliedUnsaved`/`DraftUnsaved`,
so export cannot conceal a failed save or disable its recovery. Core connection
failure does not interrupt these read-only file operations. Legacy conversion
identity is emitted only after the complete validated tracking draft is accepted;
that event is not an application or save confirmation.

Import cancellation, timeout and destruction set the worker's shared atomic
cancellation flag. The existing archive reader polls it at bounded reads; the
coordinator rejects any cancelled result and releases busy status only on actual
worker completion. Explicit user cancellation restores the previous settled
state/error and emits `trackingImportCancelled()` without creating a new failure;
timeout retains its failure state. Timeout is not implemented by abandoning a
live ZIP reader.

`profileConverted(identity)` records a validated legacy-to-current conversion
after the existing import guards accept its application transaction. The bounded
identity contains original and target raw, canonical and manifest hashes, not
source paths or credentials. MainWindow writes it to the existing RuntimeLog
module `profile.conversion`; it proves validation/conversion, not successful Core
application or Settings publication. Current imports preserve their exact bytes
and emit no conversion event. Save failure retains confirmed current values and
the existing `AppliedUnsaved` retry behavior.

`State` is registered with `Q_ENUM`: `Loading`, `Idle`, `Refreshing`, `Preparing`, `Applying`, `Confirming`, `Basics`, `Saving`, `AppliedUnsaved`, `DraftUnsaved`, `Conflict`, `RecoveryRequired`.

`applySingleParameter(name, value)` refuses an existing parameter draft, active editor, invalid/read-only field, lock, protected Benchmark or concurrent transaction. It first requests a complete authenticated snapshot after the click, rechecks identity and editing state, changes only the specified typed value, then uses the same immutable Profile/CAS/confirmation/Settings transaction as `applyDraft()`. Replies requested before the click cannot start the transaction. `Refreshing` is busy; repeated clicks are refused. Settings failure remains `AppliedUnsaved`, preserving the confirmed runtime value for a save-only retry.

Benchmark draft publication validates Settings and uses the loaded document SHA as an optimistic concurrency check. It leaves Core parameters/basic settings unchanged and sends no Core command. Failure becomes DraftUnsaved and blocks apply/resume; the page retains edits for explicit save retry. A close-time failure cancels the close request and keeps the window available.

`changed()` reports state or model changes. `loaded(valid)` reports initial validation. `startupFinished(confirmed)` reports the startup configuration result; it does not send resume itself.

## Operation sequence

1. Validate and freeze the complete typed values and preferences. Prepare and read back an immutable original-format Profile in the file thread.
2. Recheck the original instance/revision, then send the original `apply_tracking_parameters` command. Require the expected no-op or incremented revision and exact canonical/manifest hashes.
3. Read the complete parameters and compare every typed value. Only confirmed values rebase the model; edits made while the request was in flight remain drafts.
4. When applying basic preferences, temporarily disable voice and key tracking, then confirm target, sensitivity and strength. A Core with `key_tracking_hold.v1` receives the complete action bindings and tracking trigger through the existing atomic configuration command. The compatibility path clears and restores the supported action bindings with individual confirmations; the additional mode binding requires `key_tracking_toggle.v1`. Final confirmation compares the complete supported set. Float preferences are compared at Core's original float precision.
5. Confirm both parameters and status, then commit Settings with the loaded document's expected raw SHA. Reconfirm the complete live configuration after the file commit before settling or reporting successful startup.

CAS uncertainty uses the client's full-parameter re-read and never resubmits CAS. A rejected/mismatched/external revision becomes Conflict, with no automatic rollback. A Settings failure becomes AppliedUnsaved; retry does not resend CAS or basic-setting commands. Explicit restoration is a new CAS against the latest revision.

运行模式热键只改变 Core 的 `key_tracking_enabled`，状态轮询和普通退出不自动保存。显式偏好或完整配置事务以新鲜的确认快照为基础保存当前偏好；绑定草稿只在明确应用时参与该事务，不能被其它开关操作提交。

Initial corruption becomes RecoveryRequired, preserves the original files and holds startup paused. The coordinator never selects orphan Profiles as recovery candidates. File input/output remains subject to A17 size, path, ownership and atomic-publication limits. Operation codes are stable, input-free text; credentials are never surfaced.

ConfigurationService supplies compatible dev reuse and validated release first-use inheritance during Load. Import preserves original Profile bytes and rejects edits or runtime changes during reading. After successful Settings commit, release catalog publication is attempted independently: an index failure is a notice and does not misreport the committed Settings as unsaved.

Failed first-use inheritance becomes RecoveryRequired and emits `loaded(false)`;
neither startup configuration nor resume is available. Only
`canAdoptDefaultConfiguration()` permits the explicit
`adoptDefaultConfiguration()` action: an authenticated paused Core, settled
editors, current complete parameter snapshot and no Benchmark protection are
required. This action applies and confirms complete default tracking/basic
settings through the existing transaction, then saves the current slot. It does
not resume Core or overwrite the source slot. A save failure stays
AppliedUnsaved and uses the existing save-only retry. The original inheritance
reason remains visible. Own-slot corruption does not permit this action.
`canRestoreSaved()` and `restoreSaved()` reject unresolved inheritance without a
current commit, including default adoption's AppliedUnsaved state; another
restore transaction cannot bypass its paused save-only retry.

`needsDefaultConfigurationChoice()` identifies only an unresolved inheritance
failure with no current commit. The window permits explicit managed-Core startup
in that state, but not automatic startup or configuration. The recovery
transaction checks paused status during preparation, basic acknowledgements,
final confirmation and save-only retry; loss of that condition is an error, not
a successful recovery. Untouched unknown basic-input displays do not block the
full default transaction; edited candidates still do.
If the new commit exists but its final runtime confirmation fails, ordinary
parameter application, tracking-draft loading and resume remain blocked. Explicit restoration requires a paused
Core and retains the recovery transaction's pause checks until confirmation.

## External communication and example

The client carries authenticated, routed UTF-8 JSON plus LF over loopback TCP, with one request in flight. The coordinator's transaction deadline is 30 seconds; individual network budgets remain the client's bounded command/large-response budgets. File work is local to the validated data domain.

```cpp
#include "ProfileCoordinator.hpp"
#include <QDebug>

void bindProfiles(aime::desktop::ProfileCoordinator &operations,
                  aime::desktop::ControlClient &client,
                  const aime::runtime::RuntimeContext &context) {
    QObject::connect(&operations, &aime::desktop::ProfileCoordinator::changed,
                     &operations, [&operations] { qInfo() << operations.stateText(); });
    operations.bind(client, context);
}
```
