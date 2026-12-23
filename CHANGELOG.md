# Changelog

All notable changes to this project are documented in this file.
The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project uses [Semantic Versioning](https://semver.org/).

## [Unreleased]

## [2.7.0] - 2026-12-24

### Added
- **Settings > Display language** can follow Windows or use English, Simplified Chinese, Japanese, Spanish, or German. The tray menu updates immediately; reopen Settings to apply the change to that window.

### Changed
- TrayTray now downloads matching Windows symbols from Microsoft's public symbol server when needed by default. Existing configurations with downloads turned off stay off; enable **Allow downloading Windows symbols** in Settings if you want automatic recovery after a Windows update.

## [2.6.2] - 2026-12-11

### Fixed
- Bundled symbol caches for the Windows 11 26300.10248 shell (December 2026 update, KB5137299): `taskbar.dll`, `twinui.pcshell.dll` and `explorer.exe`. Without them the hook DLL unloaded itself on this build when symbol downloads were off, so TrayTray kept running but did nothing.

## [2.6.1] - 2026-12-01

### Fixed
- Separate pins could disappear from the main taskbar when Windows reported the same monitor under a new device ID (another port, dock or wake from sleep). Taskbars are now numbered by role: the main taskbar is 1, the others 2, 3, ... from left to right. Rules and button orders saved by 2.6.0 are moved over once; those of monitors that are not connected go to the main taskbar.

## [2.6.0] - 2026-11-30

### Added
- Separate pins for each taskbar (**Settings > Pinned apps on other taskbars**: **Off** / **Same on every taskbar** / **Separate for each taskbar**, default **Separate**). Pinning or unpinning from a taskbar's jump list applies only to that taskbar, an app can be pinned on several taskbars, each taskbar keeps its own button order, and a pin can be dragged onto another taskbar to move it. Apps pinned before stay on the main taskbar. The Windows pin list is not changed; the per-taskbar rules live in `HKCU\Software\TrayTray\TaskbarPins`.
- `traytray_shell.dll` is also loaded into `sihost.exe` while pins are separate, so that unpinning from one taskbar does not unpin the app everywhere (pin-list hooks in `twinui.pcshell.dll`).

### Changed
- `getSettings`/`setSettings` use `taskbarPins` (`"off"`/`"shared"`/`"separate"`) instead of `pinsOnAllTaskbars`; `ShellState.taskbarPins` replaces `pinsOnAllTaskbars`. New feature names `pinsSeparate` and `pinList`, new host `sihost`.
- The pins port now keeps the per-taskbar pins, order, drag, jump list and pin-list parts of the upstream mod (previously reduced to the window filter).

## [2.5.0] - 2026-11-30

### Changed
- Redesigned the Settings UI and tray menu for clarity across all 5 supported languages (`en-US`, `zh-CN`, `ja-JP`, `es-ES`, `de-DE`):
  - Replaced "TrayTray enhancement" with a top-level **Enable multi-monitor tray** toggle in **Settings** and **Pause TrayTray** / **Resume TrayTray** in the tray menu.
  - **Tray layout**: unified primary and secondary displays under a positive **Show tray** toggle, made all connected displays clickable directly on the monitor map, moved **Identify** into the map card, and replaced the always-open status card with a **Runtime status** expander that opens automatically when degraded or refused.
  - **Icons**: turning off **Show all app icons automatically** now automatically restores auto-promoted icons while keeping manual changes; folded icon counts into the list header and grouped Windows-controlled system icons into a collapsible section with a shortcut to Windows Taskbar settings.
  - **Settings**: grouped **Reset taskbar**, Windows symbol downloads, and **Known limitations** under **Advanced** expanders, and deduplicated matching controller/UI version labels in **About**.
- Simplified the system tray right-click menu: removed redundant `Identify monitors` and `Restore native taskbar` items, and show **Update to &lt;version&gt;** in the tray menu only when an update is available or in progress.

### Removed
- Standalone **Restore Windows icon preferences** button in **Icons** (replaced by toggling off **Show all app icons automatically**).

## [2.4.0] - 2026-11-30

### Added
- Pinned apps on every taskbar (on by default, **Settings > Show pinned apps on every taskbar**). Window buttons keep following Windows' "Show my taskbar apps on" setting, and clicking a pin of an app running on another monitor brings its window to the front. Works with or without a copied tray. Based on the MIT-licensed Windhawk mod *Independent taskbar per monitor* by 2ndSky95.

### Changed
- Shell contract version 2 (`ShellState.pinsOnAllTaskbars`, `FeatPinsAllTaskbars`); `getSettings`/`setSettings` accept `pinsOnAllTaskbars`.
- The shell component now also loads when only pinned apps on every taskbar is wanted (native tray layout).
- A local symbol cache copied from an older, smaller bundle is replaced by the newer bundled cache, so updates can add symbol names.

## [2.3.0] - 2026-11-30

### Added
- One-click update (**Check for updates** in the tray menu and in **Settings > About**). TrayTray checks GitHub Releases only when asked. It downloads the release ZIP, verifies it against `SHA256SUMS.txt`, replaces its files and restarts. If the new version does not start, it rolls back. Installs that need administrator rights ask for UAC permission. WinGet installs also update from GitHub Releases, which can be ahead of the WinGet catalog. New IPC methods `getUpdateStatus`, `checkUpdate`, `installUpdate` and the `updateStatus` notification support this.

## [2.2.0] - 2026-11-30

### Fixed
- Resolve symlinks in `ExePath()` so launching `traytray.exe` through a WinGet portable link still finds `traytray_shell.dll`, `settings\`, and `symbols\`.

### Added
- WinGet package installation support (`winget install sinmentis.TrayTray`).

## [2.1.0] - 2026-11-30

### Changed
- Redesigned the application and active system tray icon in Windows 11 Fluent style (`assets/traytray.ico`).
- Sped up CI and local builds: PR CI runs unit tests only (`build.cmd test`), C++ builds use parallel compilation (`/MP`) without duplicate core compilation, and release builds cache NuGet packages.

## [2.0.0] - 2026-11-30

### Added
- Multi-language support across Settings UI and system tray menu/notifications: English (`en-US`), Simplified Chinese (`zh-CN`), Japanese (`ja-JP`), Spanish (`es-ES`), and German (`de-DE`). Follows the Windows display language automatically, or can be overridden via `--lang`.

## [1.0.0] - 2026-11-30

First stable release. Tested on Windows 11 build 26300.10075 (x64); see [docs/compatibility.md](docs/compatibility.md).

### Added
- Dedicated 1280×640 social preview image and full-resolution README screenshots for all Settings pages.

### Changed
- Promoted from `0.1.0` preview to `1.0.0`.

## [0.1.0] - 2026-11-30

First preview release. Tested only on Windows 11 build 26300.10075 (x64); see [docs/compatibility.md](docs/compatibility.md).

### Added
- Show the notification area on selected monitors, inside their native taskbars.
- Hide the notification area on the primary monitor while keeping its taskbar. At least one tray always stays visible.
- Quick Settings, the IME switcher, the overflow area and tray menus open on the monitor that was clicked. Win+A follows the cursor.
- Icon visibility management, synced both ways with Windows Settings. Includes an optional "Show all icons" policy that respects icons you hid.
- Recovery: emergency hotkey (Ctrl+Alt+Shift+F12), `--restore`, crash-loop protection, automatic re-injection after Explorer restarts.
- Settings window in English and Simplified Chinese.

[Unreleased]: https://github.com/sinmentis/traytray/compare/v2.7.0...HEAD
[2.7.0]: https://github.com/sinmentis/traytray/releases/tag/v2.7.0
[2.6.2]: https://github.com/sinmentis/traytray/releases/tag/v2.6.2
[2.6.1]: https://github.com/sinmentis/traytray/releases/tag/v2.6.1
[2.6.0]: https://github.com/sinmentis/traytray/releases/tag/v2.6.0
[2.5.0]: https://github.com/sinmentis/traytray/releases/tag/v2.5.0
[2.4.0]: https://github.com/sinmentis/traytray/releases/tag/v2.4.0
[2.3.0]: https://github.com/sinmentis/traytray/releases/tag/v2.3.0
[2.2.0]: https://github.com/sinmentis/traytray/releases/tag/v2.2.0
[2.1.0]: https://github.com/sinmentis/traytray/releases/tag/v2.1.0
[2.0.0]: https://github.com/sinmentis/traytray/releases/tag/v2.0.0
[1.0.0]: https://github.com/sinmentis/traytray/releases/tag/v1.0.0
[0.1.0]: https://github.com/sinmentis/traytray/releases/tag/v0.1.0
