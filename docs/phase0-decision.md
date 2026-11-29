# Phase 0 checkpoint (2026-11-29)

Reference platform: Win11 Insider 26300.10075 x64, 2 monitors (3840×2160@144 dpi primary, 1920×1080@96 dpi secondary).
Legend: ✅ runtime-verified on this build · 🟡 partial · ⚪ not run · ❌ verified not working. Compilation counts as ⚪.

Evidence lives on the spike branches:

| Branch | Content |
|---|---|
| `sinmentis-recovery-and-resource-baseline` | `tools/recovery`, `tools/baseline` |
| `sinmentis-open-source-prior-art-audit` | `docs/prior-art.md` |
| `sinmentis-s1-icon-enumeration-sync` | `spikes/s1-icons/RESULTS.md` |
| `sinmentis-s2-s3-secondary-tray-embed` | `spikes/s2-embed/RESULTS.md` (S2, S3, S5), quiet baseline in `tools/baseline/results` |
| `sinmentis-s4-flyouts-active-monitor` | `spikes/s4-flyouts/RESULTS.md` |

## 1. Feature matrix (PRD → result on 26300)

| PRD item | Result | Mechanism |
|---|---|---|
| Tray embedded in any monitor's native taskbar (icons, overflow, IME, network/volume, clock, bell) | ✅ | Explorer hook DLL; MIT mod *taskbar-multi-tray* ported, symbols via PDB cache |
| Click / right-click menu / tooltip / live updates / overflow on secondary | ✅ | native XAML copy shares primary bindings |
| Hide primary tray in place (no `_SetStuckMonitor`), primary taskbar keeps working | ✅ | shrink primary stacks only after ≥1 usable copy exists |
| Always ≥1 tray entry (incl. no usable copy, unplug) | ✅ | re-evaluated every apply pass + WM_DISPLAYCHANGE |
| Monitor unplug → fallback, replug → restore (simulated + physical) | ✅ | fallback <4 s, restore +0.9–5 s |
| Do not change primary/secondary relationship | ✅ | |
| Icon list, state, counts; per-icon toggle; two-way sync with Windows | ✅ | `HKCU\Control Panel\NotifyIconSettings` (`IsPromoted`), no injection; 80–165 ms to taskbar, ~6 ms from Settings |
| Persistent "show all" incl. future icons, never override user hides | ✅ | absent=undecided→promote; 0=user hid→never touch; ledger for restore |
| Unmanageable icons labeled | ✅ system icons / 🟡 stale entries | UIA `SystemTrayIcon`; exe-missing filter |
| Taskbar drag ↔ sync | 🟡 | user drag 20:08: one icon's key write observed, second not conclusive |
| Quick Settings / volume / network on acting monitor | ✅ | ShellHost hook on `ControlCenterUtilities::GetPrimary*` (QS is hard-wired to primary on 26300) |
| Notification center / calendar on acting monitor | ✅ native for clicks; ❌ Win+N always primary | |
| IME keyboard-layout flyout + IME mode menu on acting monitor | ✅ | `IInputSwitchControl` COM from our process (no injection) |
| Win32 app tray menus on acting monitor | ✅ v4 apps; ❌ legacy (v0–3) apps follow the cursor | system limitation |
| Explorer restart / crash / ShellHost recycle | ✅ native in ≤7 s, TrayTray layout back in ≤14 s | re-inject agent (watchdog-gated) |
| Crash-loop protection, kill switch, emergency hotkey, restore native | ✅ | recovery tools (35/35 checks) |
| Mixed DPI change, auto-hide, full-screen, display power-off | ✅ | |
| Sleep/wake | 🟡 | machine entered Away Mode, not real S3/S0ix |
| Win11 23H2, Win10 22H2, ARM64 | ⚪ deferred (user, no hardware/VM) | |

## 2. Resources (measured, machine not idle: whole-machine CPU 20–22 %)

| Process | Stock (15 min) | With S3 active (30 min) |
|---|---|---|
| explorer.exe CPU avg / p95 | 0.144 % / 0.65 % | 0.110 % / 0.39 % |
| explorer handles / GDI / USER | 4882–5062 / 217–238 / 435–462 | 4822–4986 / 233–237 / 430–444 (flat) |
| Taskbar WM_NULL latency | 0.09–0.48 ms | 0.09–0.6 ms |
| Injected-vs-ejected (same moment) | — | +0.5 MB WS, +0.1 MB private, +5 handles, +1 thread |
| Out-of-proc pieces | watchdog 0.002 % CPU, 7.4 MB WS / 1.2 MB private; icon watcher (Rust) 0 % CPU, 11.8 MB WS / 1.9 MB private | |

Explorer private bytes jumped +290 MB in the stock window without TrayTray. WS and private bytes are not comparable across windows, so the targets below use same-moment deltas.

## 3. Architecture and stack recommendation

- **In-shell hook DLL (explorer + ShellHost, one DLL per process): C++20/C++/WinRT, forced.**
  - Reuses ~6.3 kLOC of MIT C++/WinRT (taskbar-multi-tray). Rust would be a full rewrite. .NET cannot run inside Explorer.
  - Hook library: unify on Detours (MIT, ARM64-capable). Retire MinHook (no ARM64).
- **Resident controller: one small C++ process.** It is the merge of watchdog, re-inject agent, injector, icon watcher and monitor model.
  - Rationale: the recovery tools, injector, agent and baseline are already C++ with a shared `tt_common`; one toolchain (MSVC only); the smallest footprint was measured in C++.
  - The Rust icon watcher is ~700 LOC with trivial registry logic, so porting it is cheap.
  - Rust-first would add a second toolchain plus FFI for the shared contract, with no reuse gain. Recorded as the alternative.
- **Settings UI: separate on-demand process, not resident.**
  - Recommendation: C# .NET 10 LTS + WinUI 3. It has the fastest path to a native-looking monitor map, icon list and settings, and its footprint only exists while open.
  - Alternative: C++ Win32 UI, which is smaller but costs more effort and looks dated.
- **IPC**: named pipe, controller is the source of truth. Config: one JSON file. Per-monitor config is keyed by the DisplayConfig device path; GDI names change (DISPLAY3→DISPLAY2 observed).

## 4. Proposed performance targets (to verify in Phase 1 on the reference machine)

| Metric | Target |
|---|---|
| Controller idle CPU (30 min avg) | ≤ 0.01 % of machine |
| Controller memory | private ≤ 5 MB, WS ≤ 15 MB |
| Explorer / ShellHost delta with hooks, same moment | private ≤ +5 MB, handles ≤ +50, threads ≤ +3; no upward trend in handles/GDI/USER over 30 min |
| Taskbar responsiveness | WM_NULL p99 ≤ 2 ms; no regression vs stock |
| Icon sync | Windows → TrayTray ≤ 100 ms; TrayTray → taskbar ≤ 500 ms; show-all new icon ≤ 1 s |
| Recovery | native tray ≤ 10 s after Explorer crash; TrayTray layout ≤ 15 s; hot-plug fallback ≤ 4 s, restore ≤ 5 s |
| Settings UI | not resident; started on demand |

## 5. Decisions needed (product)

| # | Topic | Options | Recommendation |
|---|---|---|---|
| D1 | Windows-update fragility. The hooks depend on 18+ private symbols; upstream already broke once on 26300 (#7746). | (a) strict allowlist: after an update TrayTray falls back to native until a new TrayTray release; (b) auto-adapt: symbols resolve and self-test passes → run, otherwise fall back | (b), with fallback to native always |
| D2 | Symbol source vs the "core features offline, no data upload" constraint. Auto-adapt needs PDBs from Microsoft's symbol server; the request contains only the system DLL's identity, no user data. | (a) bundled caches only (fully offline, needs TrayTray updates); (b) opt-in download from msdl.microsoft.com; (c) bundled + opt-in download | (c), download off by default and clearly explained |
| D3 | Win+A / Win+N hotkeys (Win+N not yet feasible) | (a) leave native (primary); (b) open on the monitor under the cursor if it shows a tray, otherwise the first tray monitor | (b) for Win+A; Win+N stays native and is documented |
| D4 | Legacy tray apps' menus follow the cursor | document as system limitation (only differs for non-mouse invocation) | accept and document |
| D5 | Stack | see §3 | C++ core + hook, C# .NET 10 WinUI 3 settings UI |

## 6. Open verification items (Phase 1)
- Real suspend/resume (hibernate test) and taskbar drag-sync re-check.
- Fixed by design in Phase 1:
  - The watchdog must stay up after a breaker trip, or the controller restarts it; `--clear-sentinel` must not leave a gap.
  - Merge the S2 and S4 hooks into one ShellHost module.
  - Replace upstream's index-based monitor selection.

## 7. Decisions (user, 2026-11-29)
- D1: auto-adapt (symbols resolve + self-test → run; else native).
- D2: bundled symbol caches + opt-in Microsoft symbol download, off by default.
- D3: Win+A follows the cursor's monitor if it shows a tray, else the first tray monitor; Win+N native, documented.
- D4: legacy tray-app menu placement is documented as a system limitation.
- D5: C++ resident controller + C++/WinRT hook DLL (Detours); C# .NET 10 WinUI 3 on-demand settings UI.
- §4 performance targets accepted.
- Win11 23H2 / Win10 22H2 / ARM64 validation deferred.