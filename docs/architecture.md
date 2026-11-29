# Architecture

TrayTray has three components:

| Component | Path | Language | Lifetime |
|---|---|---|---|
| `traytray.exe` | `src/controller` | C++20, Win32 | Resident, single instance per session |
| `traytray_shell.dll` | `src/shellhook` | C++20, C++/WinRT, Detours | Loaded into `explorer.exe` and `ShellHost.exe` while TrayTray is active |
| `TrayTray.Settings.exe` | `src/settings` | C# .NET 10, WinUI 3 (Native AOT) | Started on demand; exits when closed |

```
TrayTray.Settings.exe  --named pipe (JSON)-->  traytray.exe  --shared memory-->  traytray_shell.dll
                                                    |                              (explorer.exe, ShellHost.exe)
                                                    +--> HKCU\Control Panel\NotifyIconSettings
```

## traytray.exe

- **Watchdog.** It owns recovery:
  - the emergency hotkey (Ctrl+Alt+Shift+F12) and `--restore`;
  - a crash-loop breaker: two Explorer deaths within 90 s of an injection turn the enhancement off and keep the native taskbar;
  - stopping the enhancement on exit.
- **Injection.** It loads `traytray_shell.dll` into the shell `explorer.exe` and every accessible `ShellHost.exe` in the session.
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
  2. bundled caches in `<exe dir>\symbols`;
  3. optionally, downloads from `msdl.microsoft.com`. This is off by default; the request contains only file identities.
- **IPC.** Pipe `\\.\pipe\TrayTray.Control.<SessionId>`, current-user ACL, one JSON object per line. Methods include `getState`, `setLayout`, `getIcons`, `setIconPromoted`, `setShowAll`, `restoreIconPreferences`, `setEnabled`, `restoreNative`, `identifyMonitors`, `getSettings`/`setSettings`, and `subscribe`.

## traytray_shell.dll

- **In `explorer.exe`:**
  - Copies the notification area onto the selected taskbars, based on the MIT-licensed *Taskbar multi-tray* mod. The copy shares the primary tray's XAML bindings, so icons, tooltips, menus and live updates come from Windows itself.
  - Hides the primary tray in place without moving the taskbar.
- **In `ShellHost.exe`:** redirects Quick Settings to the monitor the user acted on, and Win+A to the monitor under the cursor.
- **IME switcher:** language-icon clicks are forwarded to `traytray.exe`, which opens the switcher anchored on the clicked monitor.
- **State:** read from `Local\TrayTray.ShellState`. Each instance reports real state in `Local\TrayTray.ShellStatus` (`ok`/`degraded`/`refused` + reason). The UI shows that state, not the requested one.
- **Self-unload.** The DLL restores the native UI and unloads itself with `FreeLibraryAndExitThread` when any of these occurs:
  - the kill switch `Local\TrayTray.KillSwitch` is signaled;
  - the controller process exits;
  - `%LOCALAPPDATA%\TrayTray\disable` exists;
  - required symbols fail to resolve or fail the prologue self-test.
- **Tray guard:** the primary tray is hidden only while at least one copied tray is applied and visible.

## Files

| Path | Content |
|---|---|
| `%APPDATA%\TrayTray\config.json` | Layout and settings |
| `%LOCALAPPDATA%\TrayTray\iconledger.json` | Icons promoted by "Show all" |
| `%LOCALAPPDATA%\TrayTray\symbols\` | Symbol caches |
| `%LOCALAPPDATA%\TrayTray\logs\` | Logs (local only) |
| `%LOCALAPPDATA%\TrayTray\disable` | Sentinel written by the crash-loop breaker or `--restore` |
