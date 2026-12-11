# Compatibility

## Tested

| Windows | Architecture | Status |
|---|---|---|
| Windows 11 Insider build 26300.10075 | x64 | Tested on two monitors with mixed DPI (3840×2160 at 150 % and 1920×1080 at 100 %) |
| Windows 11 Insider build 26300.10248 | x64 | Bundled symbol caches; hooks verified on three monitors |
| Windows 11 24H2 / 25H2 (26100.x) | x64 | Not yet tested |
| Windows 11 23H2 | x64 | Not yet tested |
| Windows 10 22H2 | x64 | Not supported |
| Windows 11 | ARM64 | Not supported |

TrayTray hooks private parts of the Windows shell. After a Windows update, it checks that every required symbol still resolves and passes a self-test. If not, it leaves the native taskbar untouched and reports why in Settings.

## Feature status (build 26300.10075)

| Feature | Status |
|---|---|
| Tray on selected monitors, inside the native taskbar | Works |
| Hide the primary monitor's tray, keep its taskbar | Works |
| Click, right-click menu, tooltip, live updates, overflow on secondary taskbars | Works |
| Quick Settings (network, volume) opens on the monitor that was clicked | Works |
| Win+A opens Quick Settings on the monitor under the cursor | Works |
| Clock / notification center opens on the clicked monitor | Works (native behavior) |
| IME indicator: mode menu and language switcher on the clicked monitor | Works; the switcher uses a compact layout |
| Icon visibility, two-way sync with Windows Settings | Works |
| "Show all app icons automatically", including icons added later | Works; turning it off restores auto-shown icons while keeping manual changes |
| Recovery after an Explorer crash | Native taskbar in under 1 s; TrayTray layout in about 15 s |
| Monitor disconnect / reconnect | Best effort; verified on one setup |
| Sleep / resume | Best effort; not verified |
| Dragging icons in/out of overflow on a copied tray | Not verified |
| Pinned apps on other taskbars (window buttons per `MMTaskbarMode`) | Works with "Taskbar where window is open" (`2`), with or without a copied tray; off / same / separate switch live |
| Separate pins: pin on one taskbar, pin an app already pinned elsewhere, unpin from one taskbar, drag a pin to another taskbar | Works (automated test on two monitors) |
| Pinned apps: "Main taskbar and taskbar where window is open" (`1`), Explorer restart, monitor hot-plug, "Combine taskbar buttons" other than never | Not verified |
| Pinned apps: clicking a pin brings the running app's window to the front | Not verified |

## Known limitations

- **Win+N:** always opens the notification center on the primary monitor.
- **Older tray apps:** apps that use the legacy notify-icon API (`NOTIFYICON_VERSION` < 4) place their context menu at the mouse cursor. Real clicks are unaffected; keyboard invocation can open the menu on another monitor.
- **Shared icon settings:** icon visibility is the same for every monitor. Per-monitor icon rules are out of scope.
- **Separate pins are TrayTray's own record.** Windows keeps one pin list; pins without an assigned taskbar (pinned before, or by an installer) stay on the main taskbar. "Properties" of a pin is shared by all taskbars. Pins belong to a taskbar's role (main, then the others from left to right), not to a physical monitor: after changing which monitor is the main one, or rearranging monitors, the pins stay with the role. Other taskbar mods that filter task buttons (for example Windhawk's *Independent taskbar per monitor*) conflict with this feature; turn one of them off.

## Resource use (measured on the tested build)

| Metric | Result |
|---|---|
| `traytray.exe` CPU, 30 min average | 0.005 % |
| `traytray.exe` private memory | under 3 MB |
| Explorer / ShellHost memory and handles with hooks loaded | No measurable increase; no growth over 30 min |
| Taskbar message latency (p99) | under 2 ms |
| `TrayTray.Settings.exe` | About 100 MB while open; not resident |
