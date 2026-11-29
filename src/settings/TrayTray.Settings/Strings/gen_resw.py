# Generates Strings/en-US and Strings/zh-CN Resources.resw from one table.
# Usage: python src/settings/TrayTray.Settings/Strings/gen_resw.py
import os
from xml.sax.saxutils import escape

S = {
    # XAML x:Uid
    "NavLayout.Content": ("Tray layout", "托盘布局"),
    "NavIcons.Content": ("Icons", "图标"),
    "NavSettings.Content": ("Settings", "设置"),
    "LayoutTitle.Text": ("Tray layout", "托盘布局"),
    "IdentifyButton.Text": ("Identify", "标识显示器"),
    "LayoutIntro.Text": ("Choose which monitors show the system tray. Changes apply immediately; everything below shows what TrayTray reports as actually applied.",
                         "选择哪些显示器显示系统托盘。更改立即生效；下方显示的是 TrayTray 报告的实际生效状态。"),
    "MonitorsHeader.Text": ("Monitors", "显示器"),
    "ActualStateHeader.Text": ("Actual state", "实际状态"),
    "IconsTitle.Text": ("Icons", "图标"),
    "IconsIntro.Text": ("Choose which notification area icons are always shown on the taskbar.",
                        "选择哪些通知区域图标始终显示在任务栏上。"),
    "IconsSharedInfo.Message": ("Icon visibility is the same on every monitor and stays in sync with Windows Settings (Personalization > Taskbar > Other system tray icons). Hidden icons remain available from the overflow (^) button.",
                                "图标显示设置在所有显示器上相同，并与 Windows 设置（个性化 > 任务栏 > 其他系统托盘图标）双向同步。隐藏的图标仍可通过溢出（^）按钮访问。"),
    "IconsFilter.PlaceholderText": ("Filter by name or path", "按名称或路径筛选"),
    "IconsEmpty.Text": ("No icons reported yet.", "尚未报告任何图标。"),
    "SettingsTitle.Text": ("Settings", "设置"),
    "EnhancementHeader.Text": ("Enhancement", "增强功能"),
    "GeneralHeader.Text": ("General", "常规"),
    "LimitationsHeader.Text": ("Known limitations", "已知限制"),
    "AboutHeader.Text": ("About", "关于"),

    # Window / connection
    "AppTitle": ("TrayTray Settings", "TrayTray 设置"),
    "StartController": ("Start TrayTray", "启动 TrayTray"),
    "RequestFailed": ("TrayTray could not apply the change", "TrayTray 无法应用此更改"),
    "Conn_Connecting": ("Connecting to TrayTray…", "正在连接 TrayTray…"),
    "Conn_NotRunning": ("TrayTray is not running", "TrayTray 未运行"),
    "Conn_NotRunningHint": ("Settings can only be changed while TrayTray is running. The values shown may be out of date.",
                            "只有在 TrayTray 运行时才能更改设置。当前显示的内容可能已过时。"),
    "Conn_ControllerMissing": ("traytray.exe was not found next to this program ({0}). Start TrayTray manually.",
                               "在本程序所在目录中找不到 traytray.exe（{0}）。请手动启动 TrayTray。"),
    "Conn_Starting": ("Starting TrayTray…", "正在启动 TrayTray…"),
    "StartControllerFailed": ("Could not start TrayTray", "无法启动 TrayTray"),
    "On": ("On", "开"),
    "Off": ("Off", "关"),

    # Layout page
    "Breaker_Title": ("Enhancement stopped for safety", "为安全起见已停止增强"),
    "Breaker_Message": ("Explorer restarted repeatedly after TrayTray was applied, so TrayTray switched back to the native Windows layout. TrayTray keeps running; choose Resume to retry.",
                        "应用 TrayTray 后资源管理器多次重启，因此 TrayTray 已切换回 Windows 原生布局。TrayTray 仍在运行；选择“恢复”可重试。"),
    "Emergency_Title": ("Native layout restored", "已恢复原生布局"),
    "Emergency_Message": ("An emergency restore (Ctrl+Alt+Shift+F12 or \"traytray.exe --restore\") switched back to the native Windows layout. TrayTray keeps running; choose Resume to apply your layout again.",
                          "紧急恢复（Ctrl+Alt+Shift+F12 或 \"traytray.exe --restore\"）已切换回 Windows 原生布局。TrayTray 仍在运行；选择“恢复”可重新应用你的布局。"),
    "Resume": ("Resume", "恢复"),
    "Paused_Title": ("TrayTray is paused", "TrayTray 已暂停"),
    "Paused_Message": ("Windows' native layout is in use. Your configuration is kept.", "当前使用 Windows 原生布局。你的配置会被保留。"),
    "PrimaryKept_Title": ("The primary monitor's tray is still shown", "主显示器托盘仍在显示"),
    "PrimaryKept_Message": ("No other monitor currently shows a working tray, so TrayTray keeps the primary tray to make sure one tray is always available.",
                            "目前没有其他显示器上有可用的托盘，为确保始终至少有一个托盘，TrayTray 保留了主显示器托盘。"),
    "ShellRefused_Title": ("{0}: enhancement not applied", "{0}：未应用增强"),
    "ShellDegraded_Title": ("{0}: running with limited features", "{0}：部分功能可用"),
    "ShellRefused_Message": ("This Windows version is not supported yet; the native layout is used.", "暂不支持此 Windows 版本，正在使用原生布局。"),
    "ShellDegraded_Message": ("Some features are unavailable on this Windows version.", "此 Windows 版本上部分功能不可用。"),
    "PrimaryMonitor": ("Primary", "主显示器"),
    "NotConnected": ("Not connected", "未连接"),
    "MonitorN": ("Monitor {0}", "显示器 {0}"),
    "Forget": ("Forget", "忘记"),
    "Forget_Tip": ("Remove this monitor from the tray layout", "从托盘布局中移除此显示器"),
    "HidePrimaryTray": ("Hide native tray", "隐藏原生托盘"),
    "ShowTrayOn": ("Show tray on monitor {0}", "在显示器 {0} 上显示托盘"),
    "ShowTray": ("Show tray", "显示托盘"),
    "HidePrimary_Note": ("The primary monitor's tray is hidden only while at least one other monitor shows a working tray.",
                         "仅当至少有一个其他显示器显示可用托盘时，才会隐藏主显示器的托盘。"),
    "Status_DisconnectedConfigured": ("Its tray comes back automatically when it reconnects.", "重新连接后其托盘会自动恢复。"),
    "Status_Disconnected": ("Not part of the tray layout.", "不在托盘布局中。"),
    "Status_PrimaryHidden": ("Native tray hidden", "原生托盘已隐藏"),
    "Status_PrimaryKept": ("Native tray kept: no other usable tray", "保留原生托盘：没有其他可用托盘"),
    "Status_PrimaryShown": ("Native tray shown", "显示原生托盘"),
    "Status_TrayShown": ("Tray shown", "托盘已显示"),
    "Status_SelectedNotShown": ("Selected, but the tray is not shown (see Actual state)", "已选择，但托盘未显示（见“实际状态”）"),
    "Status_SelectedPaused": ("Selected (TrayTray is paused)", "已选择（TrayTray 已暂停）"),
    "Status_NoTray": ("No tray", "无托盘"),
    "Summary_Paused": ("Paused: Windows shows its native tray on the primary monitor only.", "已暂停：Windows 仅在主显示器上显示原生托盘。"),
    "Summary": ("A tray is shown on {0} monitor(s). {1}", "共有 {0} 个显示器显示托盘。{1}"),
    "Summary_PrimaryHidden": ("The primary monitor's native tray is hidden.", "主显示器的原生托盘已隐藏。"),
    "Summary_PrimaryShown": ("The primary monitor's native tray is shown.", "主显示器的原生托盘正在显示。"),
    "Shell_ok": ("working", "正常"),
    "Shell_degraded": ("limited", "部分可用"),
    "Shell_refused": ("not applied", "未应用"),
    "Shell_absent": ("not loaded", "未加载"),
    "Shell_Features": ("Active: ", "已启用："),
    "Shell_None": ("No shell component reported yet.", "尚无 Shell 组件报告状态。"),
    "ControllerVersion": ("TrayTray {0}", "TrayTray {0}"),
    "Host_explorer": ("Taskbar (Explorer)", "任务栏（资源管理器）"),
    "Host_shellhost": ("Quick Settings (ShellHost)", "快速设置（ShellHost）"),
    "Feature_trayCopy": ("tray on other monitors", "其他显示器托盘"),
    "Feature_hidePrimary": ("hide primary tray", "隐藏主托盘"),
    "Feature_quickSettings": ("Quick Settings on acting monitor", "快速设置跟随显示器"),
    "Feature_winA": ("Win+A follows cursor", "Win+A 跟随光标"),

    # Icons page
    "Count_Total": ("Icons", "图标总数"),
    "Count_Promoted": ("Always shown", "始终显示"),
    "Count_Hidden": ("Hidden", "已隐藏"),
    "Count_Unmanaged": ("Not manageable", "不可管理"),
    "ShowAll_Title": ("Show all icons, including ones added in the future", "显示所有图标（包括以后新增的图标）"),
    "ShowAll_Description": ("Icons that are hidden by default, and any app icon that appears later, are shown on the taskbar. Icons you hid on purpose stay hidden.",
                            "默认隐藏的图标以及以后出现的应用图标都会显示在任务栏上。你主动隐藏的图标仍保持隐藏。"),
    "RestorePrefs_Button": ("Restore", "还原"),
    "RestorePrefs_Title": ("Restore Windows icon preferences", "还原 Windows 图标偏好"),
    "RestorePrefs_Description": ("Hides again the icons that \"Show all\" made visible. Icons you changed yourself since then are kept as they are.",
                                 "重新隐藏由“显示所有图标”显示出来的图标。此后你自己更改过的图标保持不变。"),
    "IconsListHeader": ("Notification area icons ({0})", "通知区域图标（{0}）"),
    "UnnamedIcon": ("Unnamed icon", "未命名图标"),
    "Unmanageable": ("Can't be managed here", "无法在此管理"),
    "State_Unmanaged": ("Controlled by Windows", "由 Windows 控制"),
    "State_promoted": ("Always shown", "始终显示"),
    "State_hidden": ("Hidden", "已隐藏"),
    "State_undecided": ("Hidden (default)", "已隐藏（默认）"),
    "AlwaysShowX": ("Always show {0}", "始终显示 {0}"),
    "AlwaysShow_Tip": ("Always show on the taskbar of every monitor that has a tray", "在所有显示托盘的显示器任务栏上始终显示"),

    # Settings page
    "Enabled_Title": ("TrayTray enhancement", "TrayTray 增强"),
    "Enabled_Description": ("Off pauses TrayTray and returns to Windows' native layout. Your configuration is kept.",
                            "关闭后暂停 TrayTray 并恢复 Windows 原生布局，你的配置会被保留。"),
    "RestoreNative_Button": ("Restore native layout", "恢复原生布局"),
    "RestoreNative_Title": ("Restore native layout", "恢复原生布局"),
    "RestoreNative_Description": ("Immediately removes all TrayTray changes from the taskbar (same as Ctrl+Alt+Shift+F12). TrayTray keeps running; turn the enhancement back on to resume. Icon preferences are not changed.",
                                  "立即撤销 TrayTray 对任务栏的所有更改（等同于 Ctrl+Alt+Shift+F12）。TrayTray 保持运行；重新开启增强即可恢复。不会更改图标偏好。"),
    "Autostart_Title": ("Start with Windows", "开机启动"),
    "Autostart_Description": ("Start TrayTray when you sign in.", "登录时启动 TrayTray。"),
    "WinA_Title": ("Win+A opens Quick Settings on the monitor under the cursor", "Win+A 在光标所在显示器上打开快速设置"),
    "WinA_Description": ("Used when that monitor shows a tray; otherwise the first monitor with a tray is used.",
                         "当该显示器显示托盘时生效；否则使用第一个显示托盘的显示器。"),
    "Symbols_Title": ("Allow downloading Windows symbols", "允许下载 Windows 符号文件"),
    "Symbols_Description": ("After a Windows update, TrayTray may need matching symbol files to keep working. If allowed, TrayTray downloads them from Microsoft's public symbol server (msdl.microsoft.com). The request contains only the identity of Windows system files (name and build hash), no personal data. When off, only bundled symbols are used, and TrayTray falls back to the native layout after an unsupported update.",
                        "Windows 更新后，TrayTray 可能需要匹配的符号文件才能继续工作。允许后，TrayTray 会从微软公共符号服务器（msdl.microsoft.com）下载。请求中只包含 Windows 系统文件的标识（文件名和版本哈希），不含任何个人数据。关闭时只使用内置符号，遇到不支持的更新时会回退到原生布局。"),
    "Limit_WinN": ("Win+N always opens the notification center on the primary monitor (a Windows limitation). Clicking the clock or bell on another monitor opens it there.",
                   "Win+N 始终在主显示器上打开通知中心（Windows 限制）。在其他显示器上点击时钟或铃铛会在该显示器上打开。"),
    "Limit_LegacyMenus": ("Right-click menus of some older tray apps open at the mouse cursor rather than at their icon. This only matters when they are opened with the keyboard.",
                          "部分旧式托盘程序的右键菜单会在鼠标光标处弹出，而不是在其图标处。这只在使用键盘打开时才有区别。"),
    "Limit_PerMonitorIcons": ("Icon visibility is shared by all monitors; per-monitor icon rules are not supported.",
                              "所有显示器共享同一套图标显示设置，不支持按显示器单独设置图标。"),
    "Limit_SystemIcons": ("System icons (such as network, volume and battery) are controlled by Windows Settings and are listed as not manageable.",
                          "系统图标（如网络、音量、电池）由 Windows 设置控制，列为不可管理。"),
    "Limit_Updates": ("After an incompatible Windows update, TrayTray switches back to the native layout until it is compatible again.",
                      "如果 Windows 更新后不兼容，TrayTray 会切换回原生布局，直到再次兼容。"),
    "About_Version": ("TrayTray Settings {0}", "TrayTray 设置 {0}"),
    "About_License": ("Open source under the MIT License.", "基于 MIT 许可证开源。"),
    "About_ThirdParty": ("Third-party components: Microsoft Detours (MIT), taskbar-multi-tray (MIT), Windows App SDK (MIT), .NET (MIT).",
                         "第三方组件：Microsoft Detours（MIT）、taskbar-multi-tray（MIT）、Windows App SDK（MIT）、.NET（MIT）。"),
    "About_Emergency": ("If the taskbar ever misbehaves, press Ctrl+Alt+Shift+F12, run \"traytray.exe --restore\", or restart Explorer.",
                        "如果任务栏出现异常，请按 Ctrl+Alt+Shift+F12、运行 \"traytray.exe --restore\"，或重启资源管理器。"),
}

HEADER = """<?xml version="1.0" encoding="utf-8"?>
<!-- Generated by gen_resw.py; edit the table there. -->
<root>
  <resheader name="resmimetype"><value>text/microsoft-resx</value></resheader>
  <resheader name="version"><value>2.0</value></resheader>
  <resheader name="reader"><value>System.Resources.ResXResourceReader, System.Windows.Forms, Version=4.0.0.0, Culture=neutral, PublicKeyToken=b77a5c561934e089</value></resheader>
  <resheader name="writer"><value>System.Resources.ResXResourceWriter, System.Windows.Forms, Version=4.0.0.0, Culture=neutral, PublicKeyToken=b77a5c561934e089</value></resheader>
"""

here = os.path.dirname(os.path.abspath(__file__))
for idx, lang in enumerate(["en-US", "zh-CN"]):
    lines = [HEADER]
    for k, v in S.items():
        lines.append(f'  <data name="{escape(k)}" xml:space="preserve"><value>{escape(v[idx])}</value></data>\n')
    lines.append("</root>\n")
    os.makedirs(os.path.join(here, lang), exist_ok=True)
    with open(os.path.join(here, lang, "Resources.resw"), "w", encoding="utf-8", newline="\r\n") as f:
        f.write("".join(lines))
print(f"{len(S)} strings")
