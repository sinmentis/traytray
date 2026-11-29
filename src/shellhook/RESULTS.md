# traytray_shell.dll — results

Build: `src\shellhook\build.cmd` → `build\bin\traytray_shell.dll` (+ dev tool `build\bin\shelldev.exe`).
Platform: Win11 Insider 26300.10075 x64, 2 monitors. Legend: ✅ runtime-verified on this build · 🟡 partial · ⚪ not run.
"Offline" = `shelldev selftest`: renamed test processes (`explorer.exe`/`ShellHost.exe`/`other.exe`) load the DLL into
themselves; real system DLLs (taskbar.dll, ControlCenter.dll, InputSwitch.dll) are hooked there, no shell process is touched.

| # | Capability | Result | Evidence / how |
|---|---|---|---|
| X1 | Refuse + self-unload on unexpected host | ✅ offline | selftest `[other]`: state Refused, module gone |
| X2 | D1: required symbols from the cache for the loaded image identity, prologue/.pdata sanity, all-or-nothing | ✅ offline | taskbar.dll 10/10, ControlCenter.dll 4/4 resolved + detoured in test processes |
| X3 | Unload on controller exit, hooks removed, prologues restored | ✅ offline | selftest: unload ≤ 0.3 s; patched bytes restored |
| X4 | Unload on kill switch | ✅ offline (incidental) | another session signaled the kill switch during an early selftest; log `stopping: kill switch`, 13 hooks detached |
| X5 | Mode Native ↔ Active | 🟡 offline | Native switch observed (ShellState written by the controller session); restore path only on a taskbar-less process |
| Q1 | ShellHost: Quick Settings rect/work area/DPI answer the armed monitor; native when unarmed/expired; native after unload | ✅ offline | selftest `[shellhost]` calls the hooked `ControlCenterUtilities::GetPrimary*` directly |
| I1 | IME: InputSwitch `ShowInputSwitch`/`ClickImeModeItem` detoured and restored | ✅ offline | selftest `[explorer]` |
| E1 | Tray copy on MonShowTray monitors (rect match), click/menu/tooltip/updates/overflow | ⚪ | runtime slot pending |
| E2 | Primary tray hidden in place; ≥1 tray guard; hot-plug fallback/restore | ⚪ | runtime slot pending |
| Q2 | Copied control-center click → QS on that monitor; Win+A per D3 | ⚪ | runtime slot pending |
| I2 | Copied IME left/right click → flyout/menu on that monitor | ⚪ | runtime slot pending |
| P1 | Same-moment resource delta, WM_NULL p99 | ⚪ | runtime slot pending |

Known limitations (stated, not faked): Win+N opens on the primary (D3); legacy (non-v4) tray-app menus follow the cursor (D4);
IME flyout redirect applies to mouse invocations on a copy (keyboard/touch-less invocations keep native placement);
the primary clock/notification button stays visible when the primary tray is hidden (every taskbar has its own clock natively).
