# TrayTray

Open-source (MIT), lightweight Windows multi-monitor tray manager. It lets you choose which monitors show the system tray, embedded in their native taskbars, including hiding the primary tray, without changing the primary monitor. It also syncs which icons are always shown, two-way with Windows.

Status: Phase 1, a working build on the latest Windows 11 (x64). Not released.
- Design decisions: [docs/phase0-decision.md](docs/phase0-decision.md)
- Component contract: [docs/contract.md](docs/contract.md)

## If your taskbar or tray is broken

TrayTray never persists anything into Explorer, so **restarting Explorer or signing out always returns the native taskbar**.

Faster options:
1. Press **Ctrl+Alt+Shift+F12**.
2. Run `traytray.exe --restore`.
3. Task Manager → Run new task → `explorer.exe`.
