# TrayTray — Windows 11 system tray on any monitor

Show the Windows 11 system tray on your second monitor, on every taskbar, or only on the display you use most. TrayTray puts the notification area inside the native taskbar. You can hide it on your primary monitor without changing which display Windows treats as primary. It also shows your pinned apps on every taskbar, not just the primary one.

![Diagram: the primary display keeps its taskbar while the second display shows the tray icons and clock](docs/images/windows-11-second-monitor-tray.svg)

## Install TrayTray on Windows 11

For a multi-monitor PC running **Windows 11 x64**, install with WinGet:

```powershell
winget install sinmentis.TrayTray
```

Prefer a portable copy? [Download the latest Windows x64 release](https://github.com/sinmentis/traytray/releases/latest). Choose `TrayTray-<version>-win-x64.zip`, not the debugging symbols archive. Extract the whole ZIP before running `traytray.exe` so its companion files stay together.

TrayTray follows the Windows display language by default. In **Settings > Display language**, you can choose English, Simplified Chinese, Japanese, Spanish, or German instead. Reopen Settings to apply the change to that window.

TrayTray downloads matching system symbols from Microsoft when needed, unless **Allow downloading Windows symbols** is already off in your saved settings.

### Update TrayTray

Choose **Check for updates** in **Settings > About**. If a newer release is available, choose **Update to &lt;version&gt;** (also shown in the tray icon menu). TrayTray downloads it from GitHub Releases and verifies its SHA-256 checksum. It then closes, replaces its files and starts again. If the new version does not start, the previous one is restored. A copy installed with WinGet is updated the same way, so it gets a new release as soon as it is on GitHub. A copy in a folder that needs administrator rights, such as `Program Files`, asks for permission first. TrayTray never checks for updates on its own.

## Show the notification area on a second monitor

1. Launch TrayTray and open its settings.
2. In **Tray layout**, click a display on the layout map or turn on **Show tray** for the monitor where you want the system tray (use **Identify** on the map if you want on-screen display numbers).
3. Keep **Show tray** on for your primary display to use both, or turn it off for a secondary-only layout. At least one tray stays visible.

## How tray icons behave across monitors

**Open controls where you click.** Click the overflow arrow on your second display and the hidden icons open there. Quick Settings and tray menus also open on the monitor you clicked.

**Choose which icons stay visible.** Icon visibility is separate from monitor placement. Show or hide app icons in **Icons** or in Windows **Settings > Personalization > Taskbar**; the change syncs both ways. Turn on **Show all app icons automatically** to show hidden and newly added app icons while keeping icons you hid on purpose hidden. Turning it off puts those auto-shown icons back.

**Return to the Windows default.** Turn off **Enable multi-monitor tray** in **Settings**, choose **Pause TrayTray** from the tray menu, or exit TrayTray to restore the native taskbar layout without losing your configuration or changing your primary display.

## Pinned apps on your second monitor's taskbar

When **Show my taskbar apps on** is set to anything other than **All taskbars**, Windows 11 shows pinned apps only on the primary taskbar. Choosing **All taskbars** fixes that, but then every open window gets a button on every monitor.

TrayTray shows your pinned apps on your other taskbars and keeps window buttons where your Windows setting puts them. Choose how in **Settings > Pinned apps on other taskbars**:

- **Separate for each taskbar** (default). Each taskbar has its own pins, like its own main taskbar:
  - Right-click an app on a taskbar and choose **Pin to taskbar** or **Unpin from taskbar**; it applies only to that taskbar. An app can be pinned on several taskbars.
  - Each taskbar keeps its own order of buttons, also after a restart.
  - Drag a pin onto another taskbar to move it there.
  - Apps you pinned before stay on the main taskbar; pin them on the others as you like.
  - Pins belong to the taskbar's place, not to a physical monitor: the main taskbar keeps its pins, and the other taskbars are matched from left to right. Swapping a monitor or plugging it into another port does not lose them.
- **Same on every taskbar.** Every taskbar shows the same pins. Pin and unpin as usual.
- **Off.** The Windows default.

In both modes:

- **Window buttons follow your Windows setting.** With **Taskbar where window is open**, a window's button appears only on its monitor. With **Main taskbar and taskbar where window is open**, the primary taskbar also shows every window.
- **Clicking a pin switches to a running app.** If the app is already open on another monitor, clicking its pin brings that window to the front. Shift+click or middle-click opens a new window.
- **Your Windows settings stay as they are.** TrayTray never changes the Windows setting itself, and the Windows pin list stays one list (separate pins are TrayTray's own record of which taskbar shows what). Pausing or exiting puts the native taskbar back.

This works even if you don't move the tray to another monitor. It needs **Show my taskbar on all displays** turned on.

## Support

If TrayTray is useful to you, you can buy me a coffee on Ko-fi.

[![Support me on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/sinmentis)
