# Third-party code

| Directory | Upstream | Version | License | Used for |
|---|---|---|---|---|
| `detours/` | https://github.com/microsoft/Detours | commit 1dbd4ea281d73d478aa8d09a8b83fbd265f715f7 (`src/` only) | MIT (`detours/LICENSE.md`) | function hooks in `traytray_shell.dll` |
| `taskbar-multi-tray/` | Windhawk mod "Taskbar multi-tray" by EDM115, https://github.com/ramensoftware/windhawk-mods/blob/main/mods/taskbar-multi-tray.wh.cpp | 1.3.0 (pristine copy kept for diffing) | MIT (`taskbar-multi-tray/LICENSE.txt`) | base of `src/shellhook/multi_tray_mod.cpp` (local changes marked `TRAYTRAY`) |
| `taskbar-independent-per-monitor/` | Windhawk mod "Independent taskbar per monitor" by 2ndSky95, https://github.com/2ndSky95/taskbar-independent-per-monitor | 1.7.2, commit 7c143955bc3687db9982ac32d20b9485c7ac8575 (pristine copy kept for diffing) | MIT (`taskbar-independent-per-monitor/LICENSE.txt`) | base of `src/shellhook/pins_mod.cpp`: only the window filter, the `MMTaskbarMode` read override and the bring-to-front click are kept; per-taskbar pins, pin order, drag, jump list, animation, Windows 10 and the `sihost.exe`/`RuntimeBroker.exe` parts are removed |

Study-only, never copied: Windhawk engine/headers and m417z mods (GPL-3.0); the windhawk-mods#7746 gist (no license).
`src/shellhook/windhawk_utils.h` is an independently written stand-in for the API surface the mod calls.
