# Phase 1 results (2026-11-29)

Reference platform: Win11 Insider 26300.10075 x64; #1 primary 3840×2160 @144 dpi, #2 1920×1080 @96 dpi above-right.
Everything below ran through the real Settings UI (UI Automation) against the real `traytray.exe` injecting the real
`traytray_shell.dll`, unless noted. Legend: ✅ runtime-verified · 🟡 partial / best effort · ⚪ not run · ❌ fails.
This file supersedes the ⚪/🟡 rows of the per-component `RESULTS.md` files.

Build and run:
- `build.cmd` builds everything into `build\bin` and runs `traytray-tests.exe` (61/61).
- Run `build\bin\traytray.exe`, then open Settings from its tray icon (or `TrayTray.Settings.exe`).
- Recovery: Ctrl+Alt+Shift+F12, `traytray.exe --restore`, `traytray.exe --quit`.
- E2E helpers (dev only): `tools\e2e\e2e.psm1` (UIA, window shots, IPC), `tools\e2e\wmnull.ps1`, `build\bin\traytray-testicon.exe`.
- Screenshots and logs stay local in `%LOCALAPPDATA%\TrayTray\dev\ev\p1`, `...\logs`, and `...\baseline`.

## PRD capability checklist

| Capability | Result | Evidence | Notes |
|---|---|---|---|
| Layout page: monitor map to scale, numbered like Identify | ✅ | UIA dump + window shot | |
| Identify monitors | ✅ | overlays `TrayTray.IdentifyOverlay` on #1 and #2 | |
| Show the tray on #2 (icons, overflow chevron, IME 英/拼, network, volume, clock) | ✅ | UI toggle → copy visible on #2 in 0.59 s (UIA 9 → 34 elements) | |
| Hide the primary tray in place | ✅ | UI toggle → `primaryHidden` in 0.2 s | primary clock stays (each taskbar has its own) |
| ≥1-tray guard with feedback | ✅ | #2 off while "hide primary" on → primary back in 0.11 s; banner "主显示器托盘仍在显示" | |
| Config persists, re-applied on start | ✅ | quit → start from the UI's "启动 TrayTray" button → layout back | |
| Disconnected monitor shown greyed, config kept by device path | 🟡 | mock UI ✅ (settings RESULTS), layout unit tests ✅ | runtime hot-plug not run (user decision: best effort) |
| Hot-plug fallback/restore | 🟡 | Phase 0 S5 (simulated + one physical unplug ✅), unit tests ✅ | best effort; not re-verified in Phase 1 |
| Sleep/wake | 🟡 | Phase 0: Away Mode only | best effort; not re-verified in Phase 1 |
| App icon click on #2 | ✅ | test icon: `NIN_SELECT` anchor (3270,-24) on #2 | |
| App icon right-click menu on #2 | ✅ | test icon `#32768` at (3270,-52) on #2 | legacy v0–3 apps follow the cursor (D4) |
| Tooltips on #2 | ✅ | test icon tip, volume tip, WeChat hover card on #2 | |
| Overflow on #2 | ✅ | `TopLevelWindowForOverflowXamlIsland` at (3201,-130) | |
| Quick Settings from the copied network/volume button | ✅ | QS on #2, hook log "armed by copied control-center click" | |
| Win+A (D3) | ✅ | cursor on #2 → #2; cursor on #1 + primary hidden → first tray monitor (#2) | Win+N stays primary (documented) |
| IME left click → keyboard-layout switcher on #2 (`tt::ImeRequest`) | ✅ | DLL → controller → `Shell_InputSwitchTopLevelWindow` (3354,-178,3654,-48), owner traytray.exe; 3/3 open + light dismiss | 🟡 cosmetic: compact variant, no "键盘布局" header or "更多键盘设置" footer (same in spike S4) |
| IME right click → mode menu on #2 | ✅ | 设置/显示语言栏/发送反馈 menu on #2 | |
| Icons page counts (total/shown/hidden/unmanaged) | ✅ | 76/57/13/6, system icons labeled unmanageable | |
| Per-icon toggle (own test icon only) | ✅ | registry 105 ms, visible on the #2 copy 231 ms | |
| Windows → TrayTray sync | ✅ | external `IsPromoted` write → `iconsChanged` 52 ms | |
| Show all incl. future icons | ✅ | undecided icon promoted; a new icon promoted 6 ms after its key appeared, on the #2 copy 540 ms after launch | scoped to `traytray-testicon.exe` via `TRAYTRAY_SHOWALL_ONLY` |
| User-hidden icons respected | ✅ | `IsPromoted=0` icon stayed hidden under show-all and restore | |
| Restore Windows icon preferences | ✅ | ledger entries re-hidden; explicit user choices untouched; ledger emptied | |
| Taskbar drag ↔ sync | 🟡 | synthetic mouse input cannot start a tray drag, even on the native primary | Phase 0: partial |
| Settings: pause/resume | ✅ | native in 0.31 s (0 modules) / re-applied in 0.53 s | |
| Settings: restore native layout | ✅ | 0.85 s, kill switch, controller keeps running | |
| Settings: start at login | ✅ | Run key written, then removed (reverted) | |
| Settings: Win+A follows cursor | ✅ | `winAFollowsCursor` 1 → 0 → 1 in ShellState | |
| Settings: symbol download off by default | ✅ | stays off; config `symbolsAllowDownload:false` | |
| TrayTray tray icon menu | ✅ | Settings / Identify / Pause↔Resume / Restore / Exit on #2; Pause and Resume work | zh-CN/en follows Windows |
| Emergency hotkey Ctrl+Alt+Shift+F12 | ✅ | native in 0.52 s, no Explorer restart; banner + Resume | |
| `traytray.exe --restore` | ✅ | 0.52 s, HEALTHY, no restart; Resume from banner 0.95 s | |
| Exit restores native | ✅ | `--quit`: 0.63 s, 0 modules, HEALTHY | |
| Explorer crash → native, then TrayTray layout | ✅ | native taskbar 0.6 s, layout 14.3 s | within target, small margin |
| ShellHost recycle → re-inject | ✅ | 3.4 s | the test killed ShellHost on purpose at 22:47:29 (`Process.Kill`, exit code 0xFFFFFFFF). No WER/Application Error event; the DLL log is clean up to the kill. The natural recycle at 22:02:08 (exit 0) was also re-injected |
| Settings UI not resident | ✅ | separate process; exits on close | |
| Win11 23H2 / Win10 22H2 / ARM64 | ⚪ | deferred (Phase 0 decision) | |

## Performance targets (docs/phase0-decision.md §4)

Machine was not idle (whole-machine CPU 32–38 % avg). Representative config: tray on #2, primary tray hidden, Settings UI closed.
Run 1 (22:08, 30 min) found the controller CPU over target (5 s ShellHost poll); fixed; run 2 (22:47, 30 min) re-measured.

| Target | Measured | Result |
|---|---|---|
| Controller idle CPU ≤ 0.01 % (30 min avg) | 0.005 % (run 2; run 1 0.020 % before the poll fix) | ✅ |
| Controller private ≤ 5 MB, WS ≤ 15 MB | private 1.9–2.8 MB, WS 2.1–3.3 MB avg; handles 178–224 flat | ✅ |
| Explorer/ShellHost same-moment delta: private ≤ +5 MB, handles ≤ +50, threads ≤ +3 | explorer −0.8 MB, −138 handles (native relayout noise), ±0 threads; ShellHost ±0 MB, −16 handles, ±0 threads (shellhook P1: +0.0 MB, +4 handles, +3 threads) | ✅ |
| No upward handle/GDI/USER trend over 30 min | explorer flat after warm-up (run 1: 4278–4317 handles / 222–223 GDI / 411–418 USER from min 5; run 2: one step at min 5, then 4437–4508 / 256 / 445–455); ShellHost flat | ✅ |
| Taskbar WM_NULL p99 ≤ 2 ms, no regression | 30 min: p99 1.76 ms primary / 0.96 ms #2. A/B 2 min each: injected 0.99 / 0.44 ms vs paused 0.85 / 0.72 ms | ✅ |
| Icon sync: Windows → TrayTray ≤ 100 ms | 52 ms | ✅ |
| TrayTray → taskbar ≤ 500 ms | 105 ms registry, 231 ms visible on the #2 copy | ✅ |
| Show-all new icon ≤ 1 s | 6 ms after its key appeared (540 ms from process start to visible) | ✅ |
| Explorer crash: native ≤ 10 s, layout ≤ 15 s | 0.6 s / 14.3 s | ✅ (small margin) |
| Hot-plug fallback ≤ 4 s, restore ≤ 5 s | not re-run (Phase 0 S5: < 4 s / 0.9–5 s) | 🟡 best effort |
| Settings UI not resident | separate on-demand process | ✅ |

## Fixed during integration
- Controller serves `tt::ImeRequest`. It shows the switcher after the button is released, because a switcher shown on
  press is dismissed by the release. The DLL grants the controller foreground so the switcher light-dismisses.
- Unmanaged system icons are read from all taskbars. Before, hiding the primary dropped them (6 → 3).
- Tray menu, tooltip and notices follow the Windows language (zh/en). The menu opens at the v4 anchor.
- Settings UI: an emergency restore shows its own banner with Resume. Before, it showed the crash-breaker text and
  asked to re-enable an already-enabled switch.
- ShellHost discovery polls every 2 s for 60 s after a shell process exits, otherwise every 30 s (was 5 s; cost 0.02 % CPU).
- `--status` reports "taskbars OK, TrayTray hooks loaded" instead of UNHEALTHY while active.

## Open items
- Drag-sync re-check needs a human drag (🟡).
- Hot-plug and sleep: best effort per user decision; Phase 0 evidence only.
- IME switcher from TrayTray is the compact variant (cosmetic).
- One resume took 7.8 s: the DLL's in-process InputSwitch probe blocked 6.7 s once, right after a ShellHost recycle.
  Normal is 0.1 s; not reproduced.
- Explorer-crash layout recovery is 14.3 s against a 15 s target. Most of it is the deliberate 6 s settle delay plus apply retries.
