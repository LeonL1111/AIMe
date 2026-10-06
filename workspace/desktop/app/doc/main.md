# Desktop entry point

`main.cpp` starts the Qt Widgets desktop application, binds its validated runtime context and enters the Qt event loop.

Before constructing `QApplication`, an adjacent `release.json` selects packaged plugin paths. External platform, theme, QML and Qt configuration overrides are cleared; plugin paths resolve to the application directory and `platforms`. Qt DLLs are supplied beside the executable with `qt.conf`.

The application name is AIMe and the version comes from `BuildInfo`. `--context <file>` loads an explicit development/test/release context. `--workspace <directory>` supplies the developer/test owner. Ordinary packaged startup creates a fresh UUID and calls `createReleaseRuntimeContext`, which validates the neighboring manifest and uses the Windows Known Folder data slot. Every launch starts paused.

`MainWindow`, `ControlClient` and `PathService` provide the widgets, Core communication and validated paths. `bindRuntime` copies the context, launch filename and options into the desktop coordinators. The window is shown before `app.exec()`.

`--smoke-test` closes the window after 100 ms. `--control-smoke` performs read-only Core identity/status/parameter validation, with a six-second deadline. `--control-smoke-output <file>` selects an output beneath the validated logs directory. Invalid option combinations fail; these controlled modes return an exit status without an interactive error dialog. Ordinary startup failures use `ErrorPresenter` and a critical message box.

The entry point depends on Qt Core/Gui/Widgets, runtime context validation, the theme service, native desktop window and control client. Objects and signal callbacks remain on the GUI thread; it does not invoke Python during ordinary startup.
