# TrayTray

[![CI](https://github.com/sinmentis/traytray/actions/workflows/ci.yml/badge.svg)](https://github.com/sinmentis/traytray/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/sinmentis/traytray?include_prereleases)](https://github.com/sinmentis/traytray/releases)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

TrayTray shows the Windows system tray on any monitor of a multi-monitor setup. You choose which taskbars show the notification area. The tray can also be hidden on the primary monitor, without changing which monitor is primary.

The tray appears inside the native Windows 11 taskbar, so icons, menus, tooltips and the clock behave as they normally do.

![TrayTray — Windows 11 system tray on any monitor](docs/images/social-preview.png)

## Features

- **Tray on any monitor.** Show the notification area on one, several or all taskbars, or hide it on the primary monitor. At least one tray always stays visible.
- **Panels open where you click.** Quick Settings, the IME switcher, the overflow area and tray menus open on the monitor where you clicked.
- **Icon visibility synced with Windows.** Choose which icons stay visible. Changes sync both ways with *Settings > Personalization > Taskbar*. An optional "Show all icons" policy also covers icons added later, and never re-shows an icon you hid.
- **Safe to stop.** Exit, pause, a crash or an unsupported Windows update all return the native taskbar. Nothing is installed into Explorer permanently.
- **Small.** The background process uses under 3 MB of memory and no measurable CPU. The settings window runs only while open.
- **Private.** No account, no telemetry, works offline.
- **Localized.** Follows your Windows display language: English, Simplified Chinese, Japanese, Spanish, and German.

## Screenshots

### Tray layout
Choose which monitors show the notification area and optionally hide the primary monitor's native tray.

![Tray layout settings](docs/images/settings-layout.png)

### Icons
Manage tray icon visibility in two-way sync with Windows Settings, including a persistent "Show all" policy.

![Icons settings](docs/images/settings-icons.png)

### Settings & recovery
Pause enhancement, restore the native taskbar, configure startup, and review known limitations.

![General settings](docs/images/settings-general.png)

## Requirements

- Windows 11, x64. Only the latest Windows 11 builds are tested so far; see [compatibility](docs/compatibility.md).
- Two or more monitors (it also runs on one, but has nothing to do).

## Install

### Using WinGet

```powershell
winget install sinmentis.TrayTray
```

### Manual (portable zip)

1. Download `TrayTray-<version>-win-x64.zip` from [Releases](https://github.com/sinmentis/traytray/releases) and check it against `SHA256SUMS.txt`.
2. Extract it to a folder you keep, e.g. `%LOCALAPPDATA%\Programs\TrayTray`.
3. Run `traytray.exe`. Nothing changes until you configure it: open **Settings** from the TrayTray icon in the tray (or run `traytray.exe` again).

Releases are not code-signed yet. Windows SmartScreen may warn on first launch; choose *More info > Run anyway*.

To uninstall, choose **Exit** in the TrayTray menu. Then delete the folder, plus `%APPDATA%\TrayTray` and `%LOCALAPPDATA%\TrayTray`.

## If the taskbar looks wrong

TrayTray never persists changes into Explorer. Any of these restores the native taskbar:

1. Press **Ctrl+Alt+Shift+F12**.
2. Run `traytray.exe --restore`.
3. Restart Explorer (Task Manager > Windows Explorer > Restart), or sign out and back in.

After `--restore` or an automatic safety stop, use **Resume** in Settings or run `traytray.exe --clear-sentinel` to turn TrayTray back on.

## Command line

| Command | Effect |
|---|---|
| `traytray.exe` | Start TrayTray; if it is already running, open Settings |
| `traytray.exe --status` | Print the current state |
| `traytray.exe --restore` | Return to the native taskbar and keep TrayTray off |
| `traytray.exe --clear-sentinel` | Allow TrayTray to turn back on after a restore |
| `traytray.exe --quit` | Restore the native taskbar and exit |

## Building

Requirements: Visual Studio 2022 Build Tools (MSVC v143, Windows SDK 10.0.26100) and the .NET 10 SDK.

```cmd
build.cmd
```

Binaries go to `build\bin`; `build.cmd release` followed by `tools\package.ps1` produces the release zip. See [CONTRIBUTING.md](CONTRIBUTING.md) for the development workflow, and [docs/architecture.md](docs/architecture.md) for how it works.

## License

[MIT](LICENSE). Third-party components are listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

The tray copy builds on the [Taskbar multi-tray](https://github.com/ramensoftware/windhawk-mods/blob/main/mods/taskbar-multi-tray.wh.cpp) Windhawk mod by EDM115 (MIT).
