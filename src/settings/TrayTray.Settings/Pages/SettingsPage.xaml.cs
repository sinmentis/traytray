using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using System.Reflection;
using TrayTray.Settings.Ipc;

namespace TrayTray.Settings.Pages;

public sealed partial class SettingsPage : UserControl
{
    private readonly ControllerService _svc;
    private readonly ToggleSwitch _enabled, _autostart, _winA, _symbols;
    private readonly Button _restoreNative;
    private readonly TextBlock _controllerVersion = Ui.Text("", "DescriptionStyle");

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
        RenderState();
        RenderSettings();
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
            _autostart.IsEnabled = _winA.IsEnabled = _symbols.IsEnabled = false;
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
        _symbols.IsOn = s.SymbolsAllowDownload;
        _autostart.IsEnabled = _winA.IsEnabled = _symbols.IsEnabled = true;
    }
}
