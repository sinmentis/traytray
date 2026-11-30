using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using System.Reflection;
using TrayTray.Settings.Ipc;

namespace TrayTray.Settings.Pages;

public sealed partial class SettingsPage : UserControl
{
    private readonly ControllerService _svc;
    private readonly ToggleSwitch _enabled, _autostart, _winA, _pins, _symbols;
    private readonly Button _restoreNative;
    private readonly TextBlock _controllerVersion = Ui.Text("", "DescriptionStyle");
    private readonly StackPanel _updatePanel = new() { Spacing = 8, Margin = new Thickness(0, 4, 0, 4), Visibility = Visibility.Collapsed };
    private readonly TextBlock _updateText = Ui.Text("");
    private readonly ProgressBar _updateProgress = new() { Width = 280, HorizontalAlignment = HorizontalAlignment.Left };
    private readonly Button _checkUpdate = new();
    private readonly Button _installUpdate = new();
    private readonly HyperlinkButton _releaseNotes = new() { Padding = new Thickness(0), VerticalAlignment = VerticalAlignment.Center };
    private bool _closing;

    public SettingsPage(ControllerService svc)
    {
        _svc = svc;
        InitializeComponent();

        _enabled = Ui.Switch(true, S.Get("Enabled_Title"));
        _enabled.Toggled += async (_, _) =>
        {
            if (_svc.State is not { } st || st.Enabled == _enabled.IsOn) return;
            _enabled.IsEnabled = false;
            try { await _svc.SetEnabled(_enabled.IsOn); }
            finally { _enabled.IsEnabled = true; RenderState(); }
        };
        EnhancementPanel.Children.Add(Ui.SettingRow(S.Get("Enabled_Title"), S.Get("Enabled_Description"), _enabled,
            Ui.Glyph("\uE768", size: 18)));

        _restoreNative = new Button { Content = S.Get("RestoreNative_Button") };
        _restoreNative.Click += async (_, _) =>
        {
            _restoreNative.IsEnabled = false;
            try { await _svc.RestoreNative(); }
            finally { _restoreNative.IsEnabled = true; }
        };
        EnhancementPanel.Children.Add(Ui.SettingRow(S.Get("RestoreNative_Title"), S.Get("RestoreNative_Description"),
            _restoreNative, Ui.Glyph("\uE777", size: 18)));

        _autostart = AddSetting("Autostart", "\uE7E8", (s, on) => s with { Autostart = on });
        _winA = AddSetting("WinA", "\uE7F4", (s, on) => s with { WinAFollowsCursor = on });
        _pins = AddSetting("Pins", "\uE718", (s, on) => s with { PinsOnAllTaskbars = on });
        _symbols = AddSetting("Symbols", "\uE896", (s, on) => s with { SymbolsAllowDownload = on });

        foreach (var key in new[] { "Limit_WinN", "Limit_LegacyMenus", "Limit_PerMonitorIcons", "Limit_SystemIcons", "Limit_Updates" })
            LimitationsPanel.Children.Add(Ui.Row(Ui.Glyph("\uE946", "TextFillColorSecondaryBrush"), Ui.Text(S.Get(key))));
        foreach (var child in LimitationsPanel.Children.OfType<StackPanel>())
        {
            child.Children[0].SetValue(FrameworkElement.VerticalAlignmentProperty, VerticalAlignment.Top);
            ((FrameworkElement)child.Children[0]).Margin = new Thickness(0, 3, 0, 0);
            ((TextBlock)child.Children[1]).MaxWidth = 860;
        }

        var version = typeof(App).Assembly.GetCustomAttribute<AssemblyInformationalVersionAttribute>()?.InformationalVersion ?? "";
        AboutPanel.Children.Add(Ui.Text(S.F("About_Version", version), "BodyStrongTextBlockStyle"));
        AboutPanel.Children.Add(_controllerVersion);
        BuildUpdatePanel();
        AboutPanel.Children.Add(_updatePanel);
        AboutPanel.Children.Add(Ui.Text(S.Get("About_License")));
        AboutPanel.Children.Add(Ui.Text(S.Get("About_ThirdParty"), "DescriptionStyle"));
        AboutPanel.Children.Add(Ui.Text(S.Get("About_Emergency"), "DescriptionStyle"));
        AboutPanel.Children.Add(new HyperlinkButton
        {
            Content = "github.com/sinmentis/traytray",
            NavigateUri = new Uri("https://github.com/sinmentis/traytray"),
            Padding = new Thickness(0),
        });

        _svc.StateUpdated += RenderState;
        _svc.SettingsUpdated += RenderSettings;
        _svc.UpdateStatusUpdated += RenderUpdate;
        RenderState();
        RenderSettings();
        RenderUpdate();
    }

    private void BuildUpdatePanel()
    {
        _checkUpdate.Content = S.Get("Update_Check");
        _checkUpdate.Click += async (_, _) =>
        {
            _checkUpdate.IsEnabled = false;
            try { await _svc.CheckForUpdates(); }
            finally { RenderUpdate(); }
        };
        _installUpdate.Style = Ui.Style("AccentButtonStyle");
        _installUpdate.Click += async (_, _) =>
        {
            _installUpdate.IsEnabled = false;
            try { await _svc.InstallUpdate(); }
            finally { RenderUpdate(); }
        };
        _releaseNotes.Content = S.Get("Update_ReleaseNotes");
        _updatePanel.Children.Add(_updateText);
        _updatePanel.Children.Add(_updateProgress);
        _updatePanel.Children.Add(Ui.Row(_checkUpdate, _installUpdate, _releaseNotes));
    }

    private static string UpdateError(UpdateStatus u) => u.Error switch
    {
        "network" => S.Get("UpdateErr_Network"),
        "noRelease" => S.Get("UpdateErr_NoRelease"),
        "checksum" => S.Get("UpdateErr_Checksum"),
        "extract" or "badPackage" => S.Get("UpdateErr_Package"),
        "elevationCancelled" => S.Get("UpdateErr_ElevationCancelled"),
        _ => S.F("UpdateErr_Failed", u.Detail),
    };

    private async void RenderUpdate()
    {
        if (_svc.Update is not { } u)
        {
            _updatePanel.Visibility = Visibility.Collapsed;
            return;
        }
        _updatePanel.Visibility = Visibility.Visible;
        var busy = u.State is "checking" or "downloading" or "installing";
        var available = u.State == "available";
        var text = u.State switch
        {
            "checking" => S.Get("Update_Checking"),
            "upToDate" => S.F("Update_UpToDate", u.Current),
            "available" => S.F("Update_Available", u.Latest, u.Current),
            "downloading" when u.Progress < 0 => S.Get("Update_Preparing"),
            "downloading" => S.F("Update_Downloading", u.Progress),
            "installing" => S.Get("Update_Installing"),
            "error" => UpdateError(u),
            _ => S.Get("Update_Idle"),
        };
        if (available && u.NeedsElevation) text += " " + S.Get("Update_NeedsAdmin");
        if (available && u.Error.Length > 0) text += "\n" + UpdateError(u);
        _updateText.Text = text;

        _updateProgress.Visibility = busy ? Visibility.Visible : Visibility.Collapsed;
        _updateProgress.IsIndeterminate = u.State != "downloading" || u.Progress < 0;
        _updateProgress.Value = Math.Clamp(u.Progress, 0, 100);
        _checkUpdate.Visibility = busy || available ? Visibility.Collapsed : Visibility.Visible;
        _checkUpdate.IsEnabled = true;
        _installUpdate.Visibility = available ? Visibility.Visible : Visibility.Collapsed;
        _installUpdate.Content = S.F("Update_Install", u.Latest);
        _installUpdate.IsEnabled = true;
        var notes = Uri.TryCreate(u.NotesUrl, UriKind.Absolute, out var uri) && uri.Scheme == Uri.UriSchemeHttps;
        _releaseNotes.NavigateUri = notes ? uri : null;
        _releaseNotes.Visibility = notes && (available || u.State == "downloading") ? Visibility.Visible : Visibility.Collapsed;

        // The updater replaces this app's files; close so it does not have to wait for us.
        if (u.State == "installing" && !_closing)
        {
            _closing = true;
            await Task.Delay(1500);
            Application.Current.Exit();
        }
    }

    private ToggleSwitch AddSetting(string key, string glyph, Func<AppSettings, bool, AppSettings> apply)
    {
        var sw = Ui.Switch(false, S.Get(key + "_Title"));
        sw.IsEnabled = false;
        sw.Toggled += async (_, _) =>
        {
            if (_svc.Settings is not { } cur) return;
            var next = apply(cur, sw.IsOn);
            if (next == cur) return;
            // One write at a time: each request carries the full settings object.
            _autostart.IsEnabled = _winA.IsEnabled = _pins.IsEnabled = _symbols.IsEnabled = false;
            try { await _svc.SetSettings(next); }
            finally { RenderSettings(); }
        };
        GeneralPanel.Children.Add(Ui.SettingRow(S.Get(key + "_Title"), S.Get(key + "_Description"), sw,
            Ui.Glyph(glyph, size: 18)));
        return sw;
    }

    private void RenderState()
    {
        if (_svc.State is not { } st) return;
        _enabled.IsOn = st.Enabled;
        _controllerVersion.Text = string.IsNullOrEmpty(st.Version) ? "" : S.F("ControllerVersion", st.Version);
    }

    private void RenderSettings()
    {
        if (_svc.Settings is not { } s) return;
        _autostart.IsOn = s.Autostart;
        _winA.IsOn = s.WinAFollowsCursor;
        _pins.IsOn = s.PinsOnAllTaskbars;
        _symbols.IsOn = s.SymbolsAllowDownload;
        _autostart.IsEnabled = _winA.IsEnabled = _pins.IsEnabled = _symbols.IsEnabled = true;
    }
}
