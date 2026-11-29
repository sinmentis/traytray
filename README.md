# TrayTray — Windows 11 system tray on any monitor

Show the Windows 11 system tray on your second monitor, on every taskbar, or only on the display you use most. TrayTray puts the notification area inside the native taskbar. You can hide it on your primary monitor without changing which display Windows treats as primary.

![Diagram: the primary display keeps its taskbar while the second display shows the tray icons and clock](docs/images/windows-11-second-monitor-tray.svg)

## Install TrayTray on Windows 11

For a multi-monitor PC running **Windows 11 x64**, install with WinGet:

```powershell
winget install sinmentis.TrayTray
```

Prefer a portable copy? [Download the latest Windows x64 release](https://github.com/sinmentis/traytray/releases/latest). Choose `TrayTray-<version>-win-x64.zip`, not the debugging symbols archive. Extract the whole ZIP before running `traytray.exe` so its companion files stay together.

## Show the notification area on a second monitor

1. Launch TrayTray and open its settings.
2. In **Tray layout**, enable the display where you want the system tray.
3. Keep the primary tray visible to use both, or hide it for a secondary-only layout. At least one tray stays visible.

## How tray icons behave across monitors

**Open controls where you click.** Click the overflow arrow on your second display and the hidden icons open there. Quick Settings and tray menus also open on the monitor you clicked.

**Choose which icons stay visible.** Icon visibility is separate from monitor placement. Pin or hide an icon in TrayTray or in Windows **Settings > Personalization > Taskbar**; the change syncs both ways.

**Return to the Windows default.** Pause TrayTray or exit it to restore the native taskbar layout without changing your primary display.