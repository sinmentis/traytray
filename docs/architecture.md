# Architecture

TrayTray has three components:

| Component | Path | Language | Lifetime |
|---|---|---|---|
| `traytray.exe` | `src/controller` | C++20, Win32 | Resident, single instance per session |
| `traytray_shell.dll` | `src/shellhook` | C++20, C++/WinRT, Detours | Loaded into `explorer.exe` and `ShellHost.exe` while TrayTray is active (tray layout or pinned apps on other taskbars), and into `sihost.exe` while pins are separate per taskbar |
| `TrayTray.Settings.exe` | `src/settings` | C# .NET 10, WinUI 3 (Native AOT) | Started on demand; exits when closed |

```
TrayTray.Settings.exe  --named pipe (JSON)-->  traytray.exe  --shared memory-->  traytray_shell.dll
                                                    |                              (explorer.exe, ShellHost.exe, sihost.exe)
                                                    +--> HKCU\Control Panel\NotifyIconSettings
```

## traytray.exe

- **Watchdog.** It owns recovery:
  - the emergency hotkey (Ctrl+Alt+Shift+F12) and `--restore`;
  - a crash-loop breaker: two Explorer deaths within 90 s of an injection pause TrayTray and keep the native taskbar;
  - restoring the native taskbar on exit.
- **Injection.** It loads `traytray_shell.dll` into the shell `explorer.exe` and every accessible `ShellHost.exe` in the session, and into `sihost.exe` while `taskbarPins` is `separate`.
  - It re-injects after an Explorer restart or a ShellHost recycle.
  - If remote `LoadLibraryW` exceeds its wait, the controller preserves the remote path and staged DLL until the load thread finishes; a pending marker prevents startup cleanup from deleting a DLL still needed by a live target.
  - Nothing is registered persistently, so restarting Explorer always returns the native taskbar.
- **Monitor model.** Monitors are identified by DisplayConfig target device path, which survives GDI renames such as `DISPLAY3` → `DISPLAY2`.
  - Effective layout = connected monitors ∩ configured monitors.
  - If no configured monitor is connected, the primary tray is shown.
- **Icon model.** Reads and watches `HKCU\Control Panel\NotifyIconSettings`. This is the same store Windows Settings uses, so Windows remains the source of truth. Only `IsPromoted` is written. "Show all" rules:
  - value absent (never decided) → promoted, and recorded in a ledger;
  - `0` (hidden by the user) → never changed;
  - restoring removes only ledger entries the user has not touched since.
- **Symbols.** The hooks need private symbols from shell binaries. Caches are resolved out of process in this order:
  1. the local cache in `%LOCALAPPDATA%\TrayTray\symbols`;
  2. bundled caches in `<exe dir>\symbols` (also replace a local cache that is smaller than the bundled one for the same image, so an update can add names);
  3. downloads from `msdl.microsoft.com` if allowed. Downloads default to on when there is no saved preference; a saved `false` is kept. The request contains only file identities.
- **Display language.** `uiLanguage` in `config.json` defaults to `system` (follow Windows) and accepts `en-US`, `zh-CN`, `ja-JP`, `es-ES`, or `de-DE`. The controller uses it for tray text immediately, and Settings reads it before loading WinUI resources on the next launch.
- **IPC.** Pipe `\\.\pipe\TrayTray.Control.<SessionId>`, current-user ACL, one JSON object per line. Methods include `getState`, `setLayout`, `getIcons`, `setIconPromoted`, `setShowAll`, `restoreIconPreferences`, `setEnabled`, `restoreNative`, `identifyMonitors`, `getSettings`/`setSettings` (`autostart`, `winAFollowsCursor`, `taskbarPins` = `off`|`shared`|`separate`, `symbolsAllowDownload`, `uiLanguage`), `getUpdateStatus`/`checkUpdate`/`installUpdate` (see [Updates](#updates)), and `subscribe`. Notifications: `stateChanged`, `iconsChanged`, `settingsChanged`, `updateStatus`.
- **Injection gate.** Hooks are loaded while TrayTray is enabled (not paused, crash breaker not tripped, no sentinel) and either the tray layout differs from native or `taskbarPins` is not `off`. A native tray layout with pins on runs the DLL in mode `Native` with only the pins feature active.

## traytray_shell.dll

- **In `explorer.exe`:**
  - Copies the notification area onto the selected taskbars, based on the MIT-licensed *Taskbar multi-tray* mod. The copy shares the primary tray's XAML bindings, so icons, tooltips, menus and live updates come from Windows itself.
  - Hides the primary tray in place without moving the taskbar.
  - **Pinned apps on other taskbars** (`pins_mod.cpp`, a port of the MIT-licensed *Independent taskbar per monitor* mod). While on, `RegGetValueW` calls from `taskbar.dll` read `MMTaskbarMode` as `0` (All taskbars); nothing is written. Window buttons are then filtered back (`CTaskListWnd::IsTaskAllowed`, `_TaskCreated`, a deferred prune, and a re-sync when a window changes monitors) to match the user's real value: `2` → only on the window's monitor, `1` → also on the primary. Pins: `shared` shows every pin on every taskbar. `separate` keeps a rule per app (a bit mask of taskbar numbers) and shows a pin only on its taskbars; pins without a rule stay on the primary. Pinning sets the rule to the taskbar of the jump list (or the cursor); the jump list of a pin that is not on this taskbar shows **Pin to taskbar** (`ShowJumpView` clears the pin flag briefly) and adds this taskbar. Each taskbar keeps its own button order (`GetVisualOrder`/`UpdateVisualTaskOrder`/`_CreateTBGroup`), and dragging a pin onto another taskbar moves it (`TaskListButton::OnDragStartedGesture`/`OnDragCompletedGesture` in `Taskbar.View.dll`, drop place read with UI Automation). Taskbar numbers follow the role, not the physical monitor (`pins_roles.h`): the primary is 1, the others 2, 3, ... from left to right, because Windows can report the same monitor under a new device ID. Rules and orders are stored in `HKCU\Software\TrayTray\TaskbarPins`; the Windows pin list stays one list. Clicking a pin of an app running elsewhere brings its window to the front (`CTaskBand::Launch`). Turning it on or off, or switching between `shared` and `separate`, broadcasts `WM_SETTINGCHANGE "TraySettings"` to Explorer's windows so the taskbars rebuild their buttons. It has its own symbol group: if one name is missing, only this feature is off.
- **In `ShellHost.exe`:** redirects Quick Settings to the monitor the user acted on, and Win+A to the monitor under the cursor.
- **In `sihost.exe`** (separate pins only): hooks the pin list (`twinui.pcshell.dll`: `CPinnedList::Modify`, `PinManager::PinItemFromTrustedCaller`). Before the jump list unpins an app globally or pins an app that is already pinned, it asks Explorer's message window (`WM_COPYDATA`); if the app is on other taskbars too, only this taskbar's rule changes and the Windows pin list (and its order) is left alone. Explorer has the same hooks for in-process pin changes.
- **IME switcher:** language-icon clicks are forwarded to `traytray.exe`, which opens the switcher anchored on the clicked monitor.
- **State:** read from `Local\TrayTray.ShellState`. Each instance reports real state in `Local\TrayTray.ShellStatus` (`ok`/`degraded`/`refused` + reason). The UI shows that state, not the requested one.
- **Self-unload.** The DLL turns off pinned apps on other taskbars (so `taskbar.dll` reads the real `MMTaskbarMode` again), restores the native UI, and unloads itself with `FreeLibraryAndExitThread` when any of these occurs:
  - the kill switch `Local\TrayTray.KillSwitch` is signaled;
  - the controller process exits;
  - `%LOCALAPPDATA%\TrayTray\disable` exists;
  - required symbols fail to resolve or fail the prologue self-test.
- **Tray guard:** the primary tray is hidden only while at least one copied tray is applied and visible.

## Updates

Updates run only when the user asks: **Check for updates** in **Settings > About**, which calls `checkUpdate`. Nothing contacts the network otherwise. The resident controller never loads WinHTTP; the network and file work runs in short-lived child modes of `traytray.exe`. Each child prints one JSON object per line to stdout, and a worker thread posts the lines to the controller window.

1. **Check** (`--update-check`). Reads `https://api.github.com/repos/sinmentis/traytray/releases/latest`. Drafts and pre-releases are ignored. An update is offered when the tag is a newer SemVer than `TT_VERSION` and the release has `TrayTray-<version>-win-x64.zip` and `SHA256SUMS.txt` under `https://github.com/sinmentis/traytray/releases/download/`.
2. **Download** (`--update-download`). Downloads both files over HTTPS into `%LOCALAPPDATA%\TrayTray\update\<version>\`, reporting `{"progress":N}`. It checks the ZIP's SHA-256 against `SHA256SUMS.txt`, then extracts it with the system `tar.exe`, which rejects absolute and `..` paths. The staged `traytray.exe` must report product version `<version>+…`, and `traytray_shell.dll` and `settings\TrayTray.Settings.exe` must be present.
3. **Hand-off.** The controller copies its own executable to `update\updater-<pid>.exe` and starts it, unelevated, with `--apply-update`. If the install directory is not writable, it first starts the **elevated helper** with `runas` (UAC). A cancelled prompt leaves TrayTray running with the update still offered. Clients then get `updateStatus` `installing`; the settings app closes itself, and the controller exits normally, which restores the native layout.
4. **Apply.** The updater waits for the controller to exit. It then waits up to 15 s for TrayTray processes whose image is one of the package's top-level items, and ends any still running; other programs in the same folder are not touched. Each top-level item is swapped in: the old item is renamed to `<name>.tt-old` and the new one copied in. The updater starts the new `traytray.exe` as the desktop user. The update is kept once the controller window appears, belongs to the new executable, and survives 8 s; the `.tt-old` items and the staging directory are then deleted. Otherwise the new files are removed, the `.tt-old` items renamed back, and the previous version started. WinGet portable installs (`WinGet\Packages\sinmentis.TrayTray_*`) are updated the same way rather than with `winget upgrade`, because GitHub Releases can be ahead of the WinGet catalog. WinGet keeps listing the older version until its own upgrade.
   - **Elevated helper** (`--update-swap`, install directory not writable, for example `Program Files`). It runs from the installed `traytray.exe`, not from the user-writable profile, and trusts nothing there. It copies the ZIP into an administrators-only `.tt-staging-<pid>` directory inside the installation and verifies the SHA-256 again, using the hash passed by the controller. It then extracts, validates and swaps there, and signals `Local\TrayTray.Update.<pid>.Swapped` (or `.Failed`). The unelevated updater starts and checks the new version, then sets `.Commit` or `.Rollback`. The helper never writes outside the installation, including logs. Its own old image cannot be deleted while it runs, so it is scheduled for deletion at restart and also removed by the next controller or update.
5. **Result.** The unelevated updater writes `update\result.json` (`{result: updated|rolledBack|failed, from, to, detail}`). The next controller reads it once and shows it as a notification. 60 s after start, it removes leftover updater copies, staging directories and `*.tt-old` items.

`updateStatus` / `getUpdateStatus` payload: `{state: idle|checking|upToDate|available|downloading|installing|error, current, latest, notesUrl, progress, error, detail, needsElevation}`. After a failed install the state returns to `available` with `error` set, so the user can retry. For testing, `TRAYTRAY_UPDATE_FEED=<base URL>` replaces the GitHub endpoints with `<base>/latest.json` and assets under `<base>/`; plain HTTP is accepted only for `127.0.0.1`/`localhost`. `TRAYTRAY_UPDATE_TEST_HELPER=1` runs the helper path without elevation. See `src/controller/tests/update-e2e.ps1`.

## Files

| Path | Content |
|---|---|
| `%APPDATA%\TrayTray\config.json` | Layout and settings |
| `HKCU\Software\TrayTray\TaskbarPins` | Separate pins: pin rules (`pinRules`), button order per taskbar (`pinOrder<n>`), `numbering=role` once the 2.6.0 per-monitor numbers (`monitorSlots`) were migrated |
| `%LOCALAPPDATA%\TrayTray\iconledger.json` | Icons promoted by "Show all" |
| `%LOCALAPPDATA%\TrayTray\symbols\` | Symbol caches |
| `%LOCALAPPDATA%\TrayTray\logs\` | Logs (local only) |
| `%LOCALAPPDATA%\TrayTray\disable` | Sentinel written by the crash-loop breaker or `--restore` |
| `%LOCALAPPDATA%\TrayTray\update\` | Update staging, the running updater copy and `result.json` (removed after use) |
