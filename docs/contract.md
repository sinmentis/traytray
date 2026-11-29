# TrayTray component contract (Phase 1)

Scope: latest Win11 (reference build 26300.x64). Decisions: `docs/phase0-decision.md`.
This file fixes the interfaces between the three components. Components may add fields; breaking changes need the coordinator's approval.

## Components and layout

| Path | Artifact | Language | Owner |
|---|---|---|---|
| `src/common/` | shared headers/helpers (`tt_common.*` recovery contract, `tt_shell_contract.h`) | C++ | shared |
| `src/controller/` | `traytray.exe`: resident, single instance | C++20, Win32 | controller session |
| `src/shellhook/` | `traytray_shell.dll`, the one DLL injected into explorer.exe **and** ShellHost.exe; behavior depends on the host | C++20, C++/WinRT, Detours | shell-hook session |
| `src/settings/` | `TrayTray.Settings.exe`: on-demand settings UI | C# .NET 10, WinUI 3 (unpackaged) | settings session |
| `tools/` | dev tools: recovery CLI, baseline harness, symbol prep | C++ | as needed |
| `third_party/` | vendored deps with their LICENSE files (Detours MIT, taskbar-multi-tray MIT) | | |
| `build.cmd` | builds everything into `build\bin\` (each component has `src\<c>\build.cmd`) | | |

The build uses MSVC 14.44 + SDK 26100 via `vcvars64.bat`, plus `dotnet` for the settings UI. No CMake/vcpkg requirement.

## Process model and safety (mandatory)

- **`traytray.exe` is the watchdog.**
  - It holds `Local\TrayTray.Controller` + `Local\TrayTray.Watchdog`.
  - Emergency hotkey Ctrl+Alt+Shift+F12 → restore native.
  - Crash-loop breaker: ≥2 Explorer deaths within 90 s of an injection → sentinel + kill switch, and stay running in native mode with a visible notice.
  - It never exits because of a trip; this fixes the Phase 0 watchdog gap.
- **Hook DLL lifetime is tied to the controller.** The DLL unloads itself when any of these happens:
  - `Local\TrayTray.KillSwitch` is signaled.
  - The `controllerPid` process exits. This means a controller crash restores native.
  - `%LOCALAPPDATA%\TrayTray\disable` exists.
  - The host build/symbols fail the self-test (D1).
- **Unloading**: always self-unload via `FreeLibraryAndExitThread` after restoring native UI. Never remote-FreeLibrary.
- **Injection**: non-persistent only. The controller injects into the shell explorer.exe and every ShellHost.exe in the session, and re-injects on restart/recycle.
- **No network inside shell processes.** Symbol download (D2, opt-in, off by default) happens only in the controller, into the symbol cache dir.
- **Always ≥1 usable tray.** The controller computes the layout; the DLL enforces it again at apply time: the primary is hidden only if ≥1 copied tray is applied and visible.

## Controller ↔ hook DLL: shared memory (`src/common/tt_shell_contract.h`)

- `Local\TrayTray.ShellState` (controller writes, DLLs read):
  - Fields: mode, `hidePrimaryTray`, `winAFollowsCursor`, monitors with physical rects plus `MonShowTray`/`MonPrimary` flags, and `symbolCacheDir`.
  - The DLL matches a taskbar to a monitor via `MonitorFromWindow` → `rcMonitor` equality.
  - Monitor identity (device paths) stays in the controller; the DLL only sees rects.
- `Local\TrayTray.ShellStatus` (each DLL instance claims a slot by pid):
  - Fields: host kind, state Ok/Degraded/Refused, working feature bits, applied generation, trays shown, primary hidden, and a reason string.
  - The controller surfaces this in IPC `getState` as real, observed state (PRD: report actual state).
- Change notification: a per-reader auto-reset event `Local\TrayTray.ShellStateChanged.<pid>` and `Local\TrayTray.ShellStatusChanged`.

## Settings UI ↔ controller: named pipe JSON

- Pipe `\\.\pipe\TrayTray.Control.<SessionId>`, current-user ACL. UTF-8, one JSON object per line.
- Request `{"id":1,"method":"getState","params":{}}`
- Response `{"id":1,"result":{...}}` or `{"id":1,"error":{"code":"...","message":"..."}}`
- Notification (no id) `{"method":"stateChanged","params":{...}}` / `iconsChanged`. The client subscribes with `subscribe`.

| Method | Params | Result / effect |
|---|---|---|
| `getState` | — | see State below |
| `setLayout` | `{trayMonitors: [monitorId] , hidePrimaryTray: bool}` | stores config, applies, returns State |
| `identifyMonitors` | `{ms?: 3000}` | controller shows large numbered overlays on every monitor (number = `index` in State) |
| `getIcons` | — | `{showAll: bool, counts:{total, promoted, hidden, unmanaged}, items:[Icon]}` |
| `setIconPromoted` | `{id, promoted: bool}` | writes `IsPromoted` (Windows is the source of truth; the result reflects the re-read value) |
| `setShowAll` | `{enabled: bool}` | persistent policy, applies to future icons; never overrides `IsPromoted=0` |
| `restoreIconPreferences` | — | undo show-all via the ledger; skips entries the user changed since |
| `setEnabled` | `{enabled: bool}` | pause/resume enhancement (pause = native layout, hooks unloaded) |
| `restoreNative` | — | pause + kill switch; the controller stays running |
| `getSettings` / `setSettings` | `{autostart, winAFollowsCursor, symbolsAllowDownload}` | autostart can be a stub in Phase 1 |
| `subscribe` | — | start receiving notifications on this connection |

State:
```json
{
  "enabled": true,
  "monitors": [{"id": "<DisplayConfig target device path>", "index": 1, "name": "DELL U2720Q",
                "connected": true, "primary": true, "rect": [0,0,3840,2160], "dpi": 144,
                "configuredTray": true, "effectiveTray": true}],
  "hidePrimaryTray": true,
  "effective": {"primaryHidden": true, "traysShown": 1, "notes": ["..."]},
  "shell": [{"host": "explorer", "pid": 1, "state": "ok|degraded|refused|absent", "features": ["trayCopy", "hidePrimary"], "reason": ""}],
  "safety": {"sentinel": false, "breakerTripped": false},
  "version": "0.1.0"
}
```
Icon: `{"id": "<NotifyIconSettings subkey>", "name": "...", "exe": "C:\\...", "publisher": "...", "tooltip": "...", "iconPng": "<base64>", "state": "promoted|hidden|undecided", "manageable": true, "reason": ""}`.
`undecided` is shown as hidden, because Windows' default is hidden. System icons (UIA `SystemTrayIcon`) are listed with `manageable:false`.

## Config: `%APPDATA%\TrayTray\config.json` (controller-owned)

```json
{"version": 1, "enabled": true, "trayMonitors": ["<device path>"], "hidePrimaryTray": false,
 "icons": {"showAll": false}, "winAFollowsCursor": true, "symbolsAllowDownload": false, "autostart": false}
```

- Monitor ids are DisplayConfig target device paths (stable across GDI renames).
- Disconnected monitors stay in `trayMonitors`. Effective layout = connected ∩ configured. If that is empty, the primary tray is shown regardless of `hidePrimaryTray`.
- Default when there is no config: native layout plus TrayTray's own tray icon. No hidden changes on first run.
- Show-all ledger: `%LOCALAPPDATA%\TrayTray\iconledger.json`.

## TrayTray's own entry

`traytray.exe` shows its own notification icon. Its menu has: Settings, Pause/Resume, Restore native layout, Exit. If TrayTray's tray UI is unavailable, the Ctrl+Alt+Shift+F12 hotkey and `traytray.exe --restore` remain available.

## Runtime testing rule

Shell injection on the shared machine requires a runtime slot granted by the coordinator. Use only the controller (or `tools/recovery` while the controller is not ready) to inject.

## Clarifications (v1.1, 2026-11-29)
- `getIcons`, `iconsChanged` params, and the results of `setIconPromoted`/`setShowAll`/`restoreIconPreferences` all carry the getIcons shape, including top-level `showAll`.
- `setLayout.trayMonitors` holds ids of **non-primary** monitors that should show a tray copy, including configured-but-disconnected ones. The primary's tray is governed only by `hidePrimaryTray`; a current-primary id in `trayMonitors` is ignored.
- Configured-but-disconnected monitors stay in `State.monitors` with `connected:false` and `rect` = last known or null. For the primary, `configuredTray` = `!hidePrimaryTray`.
- Result shapes: `setLayout`/`setEnabled`/`restoreNative` → State; `setSettings`/`getSettings` → settings object. Notifications: `stateChanged`/`iconsChanged`/`settingsChanged` carry the full payload; clients may also re-fetch.