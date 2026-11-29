# Contributing

Bug reports, compatibility reports and pull requests are welcome.

## Reporting a bug

Use the [bug report form](https://github.com/sinmentis/traytray/issues/new?template=bug_report.yml) and include:
- Your Windows build (`winver`).
- Your monitor layout.
- The TrayTray version.
- The output of `traytray.exe --status`.
- Logs from `%LOCALAPPDATA%\TrayTray\logs`. They contain window titles of tray icons; review them before attaching.

Windows updates are the most common cause of breakage. If TrayTray stopped working after an update, the Settings window shows the reason; include it in the report.

## Development setup

- Visual Studio 2022 Build Tools with *Desktop development with C++* (MSVC v143, Windows SDK 10.0.26100)
- .NET 10 SDK
- `build.cmd` builds all components into `build\bin` and runs the unit tests
- `build.cmd test` builds and runs only the unit tests
- `build.cmd release` followed by `powershell -ExecutionPolicy Bypass -File tools\package.ps1` produces the release zip in `dist\`

| Component | Path | Build |
|---|---|---|
| Controller (`traytray.exe`) | `src/controller` | `src\controller\build.cmd` |
| Shell hook (`traytray_shell.dll`) | `src/shellhook` | `src\shellhook\build.cmd` |
| Settings (`TrayTray.Settings.exe`) | `src/settings` | `src\settings\build.cmd` |

[docs/architecture.md](docs/architecture.md) describes how they fit together.

## Testing changes to the shell hook

`traytray_shell.dll` runs inside Explorer. Before you test a build:
- Keep `traytray.exe --restore` and Ctrl+Alt+Shift+F12 at hand. Restarting Explorer always brings back the native taskbar.
- Inject only through `traytray.exe`, never from scripts.
- Test on a machine or VM you can afford to have the taskbar flicker on.

The settings UI can be developed without touching Explorer. Use the mock controller: `src\settings\build.cmd mock`, then `build\bin\settings\TrayTray.Settings.exe --pipe TrayTray.Control.mock`.

## Pull requests

- Keep each change focused, and describe what you tested and on which Windows build.
- Match the surrounding code style. C++ is C++20 with `/W4` in the controller.
- New third-party code must have an MIT-compatible license and be listed in `THIRD_PARTY_NOTICES.md`. GPL-licensed code (including most Windhawk mods) cannot be copied into this repository.
- By contributing, you agree that your contribution is licensed under the MIT License.
