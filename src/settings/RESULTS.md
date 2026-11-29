# Settings UI — results (2026-11-29, Win11 26300.10075 x64, 2 monitors)

✅ runtime-verified · 🟡 partial · ⚪ not run. "mock" = `src/settings/MockController` on `\\.\pipe\TrayTray.Control.mock` (real monitor + NotifyIconSettings data, in-memory setters); "real" = sibling `traytray.exe` on `\\.\pipe\TrayTray.Control.dev`, read-only.

| Item | Result | Evidence / notes |
|---|---|---|
| Build: `src\settings\build.cmd` → `build\bin\TrayTray.Settings.exe` | ✅ | .NET 10 Native AOT (runtime pinned to 10.0.15, NU1903), WinAppSDK 2.7.0 WinUI-only, self-contained, unpackaged. No .NET or WinAppSDK runtime install needed. ~53 MB on disk, 72 files |
| Startup, release AOT (process start → window / first frame / state rendered) | ✅ | 462–774 / 568–978 / 597–1046 ms over 5 runs (mock and real) |
| Memory while open | ✅ | 92 MB private / 113 MB WS on the Layout page; 135–139 MB private after visiting all pages (74–82 icons). Idle CPU 0.07 %. Process exits when the window closes (not resident) |
| Single instance | ✅ | 2nd launch exits in ~200 ms; existing window restored from minimized and foregrounded |
| Layout: map to scale incl. negative coords, numbered like `index` | ✅ | real layout (secondary at 1903,-1080) and canned 4-monitor layout (-1920,540 / 3840,-400) |
| Layout: toggle secondary tray (row switch and map tile button), hide-primary switch | ✅ | mock log shows `setLayout` payloads; UI re-renders from returned State |
| Layout: disconnected configured monitor greyed, id preserved in `setLayout`, Forget drops it | ✅ | mock `--scenario three` + `_mock disconnect` |
| Layout: "primary tray kept" warning, shell refused/degraded banner with reason, breaker banner, paused banner + Resume | ✅ | mock `_mock shell/breaker`; derived from State only |
| Layout: actual-state card (trays shown, shell hosts, features, notes, version) | ✅ | mock and real |
| Identify monitors | 🟡 | request sent and acknowledged by mock; overlays are drawn by the controller (not verified here) |
| Icons: list with PNG, name, publisher/path, state, counts, unmanageable label, filter | ✅ | mock (real registry data) and real controller |
| Icons: per-icon toggle re-reads result; rejected write snaps back | ✅ | `_mock rejectNextIconWrite` → switch returned to ON |
| Icons: external change / new icon arrive live (`iconsChanged`) | ✅ | `_mock externalIcon`, `_mock newIcon` |
| Icons: Show all (incl. future) and Restore Windows icon preferences | ✅ | counts 58/10 → 68/0 → 58/10 |
| Settings: pause/resume, restore native, autostart, Win+A, symbol download (off by default, explained) | ✅ | mock log shows `setEnabled` / `restoreNative` / `setSettings` |
| Controller failure → error InfoBar, UI shows re-read state | ✅ | `_mock failNext` on `setLayout` |
| Controller not running → banner + "Start TrayTray"; auto-connect when it appears; reconnect after controller restart | ✅ | stand-in `traytray.exe` started from the button; mock restart |
| zh-CN / en-US strings | ✅ | zh-CN by system language; `--lang en-US` |
| Follows system theme | 🟡 | dark only (OS theme not changed on the shared machine); all colors are theme resources |
| Real controller: setters through the UI | ⚪ | not run: needs a runtime slot (setters can inject / write `IsPromoted`) |
| Crash of pid 20236 (20:29, early skeleton build) | ✅ root-caused + fixed | Skeleton was built without `EnableMsixTooling`, so no `TrayTray.Settings.pri`; the first `x:Uid` XAML load fails fast in Microsoft.UI.Xaml.dll (0xc000027b, XamlParseException in `MainWindow` ctor). Reproduced on the current build by deleting the .pri. Fix: startup check shows a clear "reinstall" message and exits with code 2 (verified: no crash event); `build.cmd` fails if the .pri is missing. The current build was never affected |
| Mock never blocks the real controller | ✅ | mock default pipe is `TrayTray.Control.mock` (UI: `--pipe TrayTray.Control.mock`); first server instance uses `FirstPipeInstance` |
