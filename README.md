# TrayTray — Windows 11 system tray on any monitor

Show the Windows 11 system tray on your second monitor, on every taskbar, or only on the display you use most. TrayTray puts the notification area inside the native taskbar. You can hide it on your primary monitor without changing which display Windows treats as primary. It also shows your pinned apps on every taskbar, not just the primary one.

![Diagram: the primary display keeps its taskbar while the second display shows the tray icons and clock](docs/images/windows-11-second-monitor-tray.svg)

## Install TrayTray on Windows 11

For a multi-monitor PC running **Windows 11 x64**, install with WinGet:

```powershell
winget install sinmentis.TrayTray
```

Prefer a portable copy? [Download the latest Windows x64 release](https://github.com/sinmentis/traytray/releases/latest). Choose `TrayTray-<version>-win-x64.zip`, not the debugging symbols archive. Extract the whole ZIP before running `traytray.exe` so its companion files stay together.

### Update TrayTray

Choose **Check for updates** in the tray icon menu or in **Settings > About**. If a newer release is available, choose **Update now** (**Update to &lt;version&gt;** in Settings). TrayTray downloads it from GitHub Releases and verifies its SHA-256 checksum. It then closes, replaces its files and starts again. If the new version does not start, the previous one is restored. A copy installed with WinGet is updated the same way, so it gets a new release as soon as it is on GitHub. A copy in a folder that needs administrator rights, such as `Program Files`, asks for permission first. TrayTray never checks for updates on its own.

## Show the notification area on a second monitor

1. Launch TrayTray and open its settings.
2. In **Tray layout**, enable the display where you want the system tray.
3. Keep the primary tray visible to use both, or hide it for a secondary-only layout. At least one tray stays visible.

## How tray icons behave across monitors

**Open controls where you click.** Click the overflow arrow on your second display and the hidden icons open there. Quick Settings and tray menus also open on the monitor you clicked.

**Choose which icons stay visible.** Icon visibility is separate from monitor placement. Pin or hide an icon in TrayTray or in Windows **Settings > Personalization > Taskbar**; the change syncs both ways.

**Return to the Windows default.** Pause TrayTray or exit it to restore the native taskbar layout without changing your primary display.

## Pinned apps on your second monitor's taskbar

When **Show my taskbar apps on** is set to anything other than **All taskbars**, Windows 11 shows pinned apps only on the primary taskbar. Choosing **All taskbars** fixes that, but then every open window gets a button on every monitor.

TrayTray shows your pinned apps on every taskbar and keeps window buttons where your Windows setting puts them. This is on by default; turn it off in **Settings > Show pinned apps on every taskbar**.

- **Same pins everywhere.** Pin and unpin as usual; every taskbar shows the same list.
- **Window buttons follow your Windows setting.** With **Taskbar where window is open**, a window's button appears only on its monitor. With **Main taskbar and taskbar where window is open**, the primary taskbar also shows every window.
- **Clicking a pin switches to a running app.** If the app is already open on another monitor, clicking its pin brings that window to the front. Shift+click or middle-click opens a new window.
- **Nothing is written to your settings.** TrayTray never changes the Windows setting itself. Pausing or exiting puts the native taskbar back.

This works even if you don't move the tray to another monitor. It needs **Show my taskbar on all displays** turned on.