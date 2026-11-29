# traytray_shell.dll — results

Build: `src\shellhook\build.cmd` → `build\bin\traytray_shell.dll` (+ dev tool `build\bin\shelldev.exe`).
Platform: Win11 Insider 26300.10075 x64, 2 monitors (#1 primary 3840×2160 @144 dpi, #2 1920×1080 @96 dpi).
Legend: ✅ runtime-verified on this build · 🟡 partial · ❌ fails · ⚪ not run.
Runtime slots 2026-11-29 21:03–21:12 and 21:18–21:22: injected with tools\recovery `traytray-inject` (watchdog running, snapshot taken),
ShellState written by `shelldev host`, Explorer pid 20816 the whole time (no restart, no crash), `--health` HEALTHY after.
"Offline" = `shelldev selftest`: renamed test processes load the DLL into themselves (no shell process touched).
Screenshots stay local (`%LOCALAPPDATA%\TrayTray\dev\ev`, personal screen content).

| # | Capability | Result | Evidence / how |
|---|---|---|---|
| E1 | Tray copied on the monitor flagged MonShowTray (rect match): icons, IME 英/拼, network, volume; native clock kept | ✅ | UIA on Shell_SecondaryTrayWnd: 1 → 15 elements; screenshot; status ok, features TrayCopy/Overflow |
| E1b | App icon right-click menu on the copy | ✅ | `#32768` at (3558,-242) on #2 |
| E2 | Primary tray hidden in place (taskbar rect unchanged, clock stays), copy keeps IME/system icons | ✅ | screenshot; status primaryHidden=1, trays=1 |
| E3 | ≥1 tray guard (tray=none + hidePrimary) | ✅ | primary back to 16 elements; status Degraded "primary tray kept visible: no usable copied tray" |
| E4 | Mode Native ↔ Active | ✅ | native: secondary 1 element, primary 16; active again: 15 / hidden |
| E5 | Hot-plug fallback/restore with rect-based selection | ⚪ | same mod path ✅ in S5 (index-based); not re-run (would move the user's windows) |
| Q1 | Copied control-center click → Quick Settings on #2 | ✅ | ControlCenterWindow (3439,-1080) 384×1032, full #2 work area; also real user clicks during the slot |
| Q2 | Win+A (D3): cursor on #2 → #2; cursor on #1, primary tray visible → native; primary hidden → first tray monitor (#2) | ✅ | hook log `cursor monitor shows the tray` / `first tray monitor` + window rects |
| I1 | IME right click on the copy → IME mode menu on #2 | ✅ | menu 设置/显示语言栏/发送反馈 at the copied indicator (native call already uses the copy's coordinates) |
| I2 | IME left click on the copied language icon → keyboard-layout flyout on #2 | 🟡 | slot 2 (21:18–21:22): press detected on the copy (icon in NonActivatableStack on 26300), but `IInputSwitchControl::ShowInputSwitch` called inside explorer opens the flyout on the **primary** (client type 2) or nothing (3), hr=0 both. Out of process the anchor is honored (S4 ✅). Built: DLL hands the anchor to traytray.exe via `tt::ImeRequest` (contract addition, reference server in `shelldev host`); without it the in-proc fallback opens it on the primary. End-to-end ⚪ until the controller serves ImeRequest |
| X1 | Kill switch → native restored, self-unload | ✅ | 0.4 s, secondary back to 1 element, HEALTHY, re-inject into the same Explorer works |
| X2 | Controller exit → native restored, self-unload (explorer + ShellHost) | ✅ | 0.5 s, HEALTHY |
| X3 | Refusal on unexpected host; D1 symbol resolution + prologue/.pdata sanity, all-or-nothing | ✅ offline + ✅ runtime | taskbar.dll 10/10, ControlCenter.dll 4/4 resolved on 26300 |
| P1 | Same-moment delta (injected vs just unloaded) | ✅ | explorer private +0.0 MB, WS +0.3 MB, handles +4, threads +3; ShellHost private +0.2 MB, handles +11, threads +1 |
| P2 | Taskbar WM_NULL (300 samples, injected) | ✅ | p99 0.32 ms primary / 0.29 ms secondary (target ≤ 2 ms) |
| P3 | 30-min trend | ⚪ | |

Known limitations (stated, not faked): Win+N opens on the primary (D3); legacy (non-v4) tray-app menus follow the cursor (D4);
with an empty overflow there is no chevron on any taskbar (native behavior); the primary clock stays visible when the primary
tray is hidden (each taskbar has its own clock natively); some ShellHost.exe instances deny injection access (they don't host
ControlCenter.dll; skip them).

## Bundled symbol caches (`symbols/`, repo root)

Trimmed to the names in `src/shellhook/symbol_list.h` (the same constants the hook code resolves), 26300.10075:
taskbar.dll 10/10, systemtray.dll 6/6, controlcenter.dll 4/4; taskbar.view.dll 0/6 (those moved to SystemTray.dll in
2604.x; the DLL only reads Taskbar.View.dll before that) and explorer.exe/shellhost.exe as empty files (nothing needed;
they stop the controller from resolving them). Total 2,284 bytes (full caches: 67 MB).
Regenerate for a new Windows build, on that build: `build\bin\shelldev.exe bundle symbols` (uses the full caches in
`%LOCALAPPDATA%\TrayTray\symbols`, building them from Microsoft's public PDBs if absent; exits non-zero if a required
name is missing). New identities are added next to the existing files.

| # | Check | Result | How |
|---|---|---|---|
| B1 | Controller uses only the bundle | ✅ offline | empty isolated `%LOCALAPPDATA%`, `traytray.exe --prepare-symbols` (no `--download`) → 6× "using bundled cache", 0 PDBs, exit 0 |
| B2 | DLL resolves every listed name from the trimmed caches | ✅ offline | `shelldev selftest` in the same isolated profile: taskbar.dll 10/10, SystemTray.dll 6/6 (loaded into the test process), ControlCenter.dll 4/4, no missing/rejected symbol, all hooks installed and removed |

