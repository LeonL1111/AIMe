# BenchmarkResultsView

## Class overview and dependencies

`aime::desktop::BenchmarkResultsView` is the QWidget report viewer embedded in the Benchmark page. It uses Qt Widgets/Core, BenchmarkMetricModel, BenchmarkResultReader and the native minizip-backed AnalysisPackageReader. Opening a report is available independently of a live Core connection.

The empty viewer shows only its purpose and open action; cancellation and progress appear during a read. Loaded content initially presents an overview, followed by metric filtering, source/original-verdict details and original data. The overview retains recorded verdicts and shows independently recorded X/Y policy from the identity-verified original package Profile. Missing legacy axis fields are not reconstructed from application defaults. Full Profile bytes and version definitions remain in the details; definition digests use display-only 16-character groups with continuous original values retained in raw data. Native widgets retain keyboard navigation and accessible names/descriptions; file paths and imported text use plain-text rendering.

## Public methods and signals

| API | Contract |
| --- | --- |
| `BenchmarkResultsView(QWidget *parent = nullptr)` | Creates a parent-owned viewer with its owned model, proxy and controls. |
| `~BenchmarkResultsView()` | Cancels and joins an outstanding owned reader thread before destroying child objects. |
| `loadPath(const QString &path)` | Starts one asynchronous read; an active read is cancelled and the latest requested path is retained for serial loading. Superseded results do not emit terminal signals. Supports ZIP, JSON, CSV and Markdown. |
| `displayResult(BenchmarkResult result, const QString &path = {}, const QString &preview = {})` | GUI-thread delivery of an owned report. Null preview selects original JSON; a supplied preview is explicitly labeled as bounded historical text. |
| `loading() const noexcept` | Reports whether an owned read is active. |
| `metricModel() const noexcept` | Borrows the owned model for GUI-thread access. |
| `reportLoaded()` | Emitted after a successful GUI delivery; observers may update dependent display state or destroy the view. |
| `reportFailed(const QString &error)` | Emitted with the explicit read error; prior content/path remain displayed, or a first-read failure retains the empty state. |

## File handling and compatibility

ZIPs use the existing exclusive-handle path/member/hash/CRC validation. JSON is limited to 1 MiB; a supported result may load the adjacent metrics_spec.json under the same limit. Standalone CSV/Markdown is classified unversioned, hashed in full with a 2 GiB limit and previewed up to 64 KiB. Preview bytes are never used to reconstruct metrics. Files are opened read-only; the viewer neither extracts files nor launches a worker/Core process.

Unknown majors display only safe source/unsupported status, with the raw-data tab disabled by content policy. Recognized and unverified definitions are explicitly distinguished. Original pass/fail text is shown as the report's recorded decision, never recalculated. Optional legacy-result parse errors remain visible while an independently validated old Profile can still be imported through ProfileService.

## Ownership, lifecycle and thread safety

All public methods and signals belong to the GUI thread. A single QThread reads into a shared-owned private job; cancellation is atomic and polled every 64 KiB. A queued finished callback transfers the DTO to the GUI. The old thread is scheduled for deletion before reentrant model notifications, a QPointer checks receiver lifetime, and terminal signals are the last callback actions. File reading never touches widgets or models.

The pending path has one slot. A new session report replaces an older in-progress history read and starts after that reader exits. Explicit cancellation and destruction clear the pending path. Closing after a Benchmark session waits for this latest report to complete successfully.

## Usage example

```cpp
#include "BenchmarkResultsView.hpp"
#include <QApplication>
#include <QDebug>

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    aime::desktop::BenchmarkResultsView view;
    QObject::connect(&view, &aime::desktop::BenchmarkResultsView::reportFailed,
                     &view, [](const QString &error) { qWarning() << error; });
    view.resize(1120, 700);
    view.show();
    if (argc == 2) view.loadPath(QString::fromLocal8Bit(argv[1]));
    return app.exec();
}
```
