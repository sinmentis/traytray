# traytray.exe — Phase 1 results (Win11 Insider 26300.10075 x64, 2 monitors)

✅ runtime-verified on this build · 🟡 partial · ⚪ not run. Build: `src\controller\build.cmd` → `build\bin\traytray.exe` (423 KB, static CRT) + `traytray-tests.exe` (61/61).
Logs: `%LOCALAPPDATA%\TrayTray\logs\controller.log`. Test scripts: `tests\ipc.ps1`, `tests\icons-rt.ps1`, `tests\rt-inject.ps1`.

| Capability | Result | Evidence |
|---|---|---|
| Unit tests: layout/fallback, show-all + ledger restore, config round-trip, IPC parsing, JSON | ✅ 61/61 | `traytray-tests.exe` |
| IPC pipe per contract v1.1 (all methods, errors, subscribe + stateChanged/iconsChanged/settingsChanged) | ✅ <50 ms per call | `tests\ipc.ps1` |
| Pipe is never shared: refuses a squatted name, retries every 5 s | ✅ | sibling mock held the name |
| Monitor model: DisplayConfig device-path ids, names, physical rects, DPI, index | ✅ | getState |
| setLayout: primary id ignored, disconnected kept (`connected:false`, `rect:null`), ShellState flags written | ✅ | `--status` dump |
| Effective layout: empty connected∩configured → primary shown; unplug/replug | ✅ unit · ⚪ runtime hot-plug (needs display switch, user approval) | |
| `effectiveTray` from real ShellStatus (paused/no hook → native); `requestedTray` added | ✅ with real DLL | `tests\rt-e2e.ps1` |
| identifyMonitors overlays (centered, numbered, auto-close) | ✅ | screenshots |
| Config `%APPDATA%\TrayTray\config.json`, ledger, autostart Run key | ✅ | |
| Pause / resume / restoreNative (no hooks loaded) | ✅ healthy → no Explorer restart | |
| Icons: NotifyIconSettings enumeration, FileDescription name, PNG snapshot, stale filter | ✅ (stale filter vs Settings per item ⚪) | 84 keys → 71 listed |
| Windows → TrayTray sync (Settings-style IsPromoted write → iconsChanged) | ✅ 49 ms | `tests\icons-rt.ps1` |
| Show-all new icon (NIM_ADD → IsPromoted=1) | ✅ key +90 ms, promote +1 ms | own GUID test icons only |
| User hide (IsPromoted=0) never overridden; restore via ledger skips user changes | ✅ | |
| Restore → Explorer writes IsPromoted=0 on live icons (deleted value) | ✅ observed; accepted (coordinator) | |
| TrayTray → Windows toggle (setIconPromoted) | ✅ | |
| System icons via UIA child process (`manageable:false`) | ✅ (chevron not separable) | |
| Symbol caches: offline gate, bundled copy, opt-in msdl download, S2 format | ✅ byte-identical to S2 | `--prepare-symbols` |
| Inject explorer + all ShellHost, re-inject after Explorer crash / ShellHost recycle | ⚪ slot queued | `tests\rt-inject.ps1` |
| Crash-loop breaker (stays running), `--clear-sentinel` without gap, hotkey, exit | ⚪ slot queued | |
| Idle CPU / memory | 🟡 3.7 min: CPU 0.001 %, private 2.4–2.6 MB, WS 15.7 MB (trim added, re-run pending) | `tools\baseline` |
