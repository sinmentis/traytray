using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using System.Reflection;
using TrayTray.Settings.Ipc;

namespace TrayTray.Settings.Pages;

public sealed partial class SettingsPage : UserControl
{
    private readonly ControllerService _svc;
    private readonly string _appVersion;
    private readonly ToggleSwitch _enabled, _autostart, _winA, _symbols;
    private readonly ComboBox _language = new() { MinWidth = 220, IsEnabled = false };
    private readonly ComboBox _pins = new() { MinWidth = 220 };
    private static readonly string[] PinsModes = { "off", "shared", "separate" };
    private readonly Button _restoreNative;
    private readonly TextBlock _controllerVersion = Ui.Text("", "DescriptionStyle");
    private readonly StackPanel _updatePanel = new() { Spacing = 8, Margin = new Thickness(0, 2, 0, 2), Visibility = Visibility.Collapsed };
    private readonly TextBlock _updateText = Ui.Text("");
    private readonly ProgressBar _updateProgress = new() { Width = 280, HorizontalAlignment = HorizontalAlignment.Left };
    private readonly Button _checkUpdate = new();
    private readonly Button _installUpdate = new();
    private readonly HyperlinkButton _releaseNotes = new() { Padding = new Thickness(0), VerticalAlignment = VerticalAlignment.Center };
    private bool _closing;
    private bool _savingSettings;

    public SettingsPage(ControllerService svc)
    {
        _svc = svc;
        _appVersion = typeof(App).Assembly.GetCustomAttribute<AssemblyInformationalVersionAttribute>()?.InformationalVersion ?? "";
        InitializeComponent();

        _enabled = Ui.Switch(true, S.Get("Enabled_Title"));
        _enabled.Toggled += async (_, _) =>
        {
            if (_svc.State is not { } st || st.Enabled == _enabled.IsOn) return;
            _enabled.IsEnabled = false;
            try { await _svc.SetEnabled(_enabled.IsOn); }
            finally { _enabled.IsEnabled = true; RenderState(); }
        };
        MasterPanel.Children.Add(Ui.SettingRow(S.Get("Enabled_Title"), S.Get("Enabled_Description"), _enabled,
            Ui.Glyph("\uE7F4", size: 18)));

        BuildLanguageSetting();
        _autostart = AddGeneralSetting("Autostart", "\uE7E8", (s, on) => s with { Autostart = on });
        BuildPinsSetting();
        _winA = AddGeneralSetting("WinA", "\uE945", (s, on) => s with { WinAFollowsCursor = on });

        // Collapsible troubleshooting & advanced expanders
        _restoreNative = new Button { Content = S.Get("RestoreNative_Button") };
        _restoreNative.Click += async (_, _) =>
        {
            _restoreNative.IsEnabled = false;
            try { await _svc.RestoreNative(); }
            finally { _restoreNative.IsEnabled = true; }
        };
        _symbols = BuildSettingSwitch("Symbols", (s, on) => s with { SymbolsAllowDownload = on });

        var troubleStack = new StackPanel();
        troubleStack.Children.Add(Ui.PlainRow(S.Get("RestoreNative_Title"), S.Get("RestoreNative_Description"),
            _restoreNative, Ui.Glyph("\uE777", size: 16)));
        troubleStack.Children.Add(Ui.Divider());
        troubleStack.Children.Add(Ui.PlainRow(S.Get("Symbols_Title"), S.Get("Symbols_Description"),
            _symbols, Ui.Glyph("\uE896", size: 16)));
        AdvancedPanel.Children.Add(Ui.SectionExpander(S.Get("TroubleshootingExpander"), "\uE90F", troubleStack));

        var limitsStack = new StackPanel { Spacing = 8 };
        foreach (var key in new[] { "Limit_WinN", "Limit_LegacyMenus", "Limit_PerMonitorIcons", "Limit_SystemIcons", "Limit_Updates" })
        {
            var row = Ui.Row(Ui.Glyph("\uE946", "TextFillColorSecondaryBrush"), Ui.Text(S.Get(key)));
            row.Children[0].SetValue(FrameworkElement.VerticalAlignmentProperty, VerticalAlignment.Top);
            ((FrameworkElement)row.Children[0]).Margin = new Thickness(0, 3, 0, 0);
            ((TextBlock)row.Children[1]).MaxWidth = 860;
            limitsStack.Children.Add(row);
        }
        AdvancedPanel.Children.Add(Ui.SectionExpander(S.Get("LimitationsExpander"), "\uE946", limitsStack));

        // Consolidated About card
        var aboutHeader = new Grid();
        aboutHeader.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        aboutHeader.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        var verStack = new StackPanel { Spacing = 2, VerticalAlignment = VerticalAlignment.Center };
        verStack.Children.Add(Ui.Text(S.F("About_AppVersion", _appVersion), "BodyStrongTextBlockStyle"));
        _controllerVersion.Visibility = Visibility.Collapsed;
        verStack.Children.Add(_controllerVersion);
        aboutHeader.Children.Add(verStack);
        var repoLink = new HyperlinkButton
        {
            Content = "github.com/sinmentis/traytray",
            NavigateUri = new Uri("https://github.com/sinmentis/traytray"),
            Padding = new Thickness(0),
            VerticalAlignment = VerticalAlignment.Center,
        };
        Grid.SetColumn(repoLink, 1);
        aboutHeader.Children.Add(repoLink);

        AboutPanel.Children.Add(aboutHeader);
        BuildUpdatePanel();
        AboutPanel.Children.Add(_updatePanel);
        AboutPanel.Children.Add(Ui.Text(S.Get("About_License"), "DescriptionStyle"));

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

    private ToggleSwitch BuildSettingSwitch(string key, Func<AppSettings, bool, AppSettings> apply)
    {
        var sw = Ui.Switch(false, S.Get(key + "_Title"));
        sw.IsEnabled = false;
        sw.Toggled += async (_, _) =>
        {
            if (_svc.Settings is not { } cur) return;
            await SaveSettings(apply(cur, sw.IsOn));
        };
        return sw;
    }

    // Pinned apps on other taskbars: off / the same on every taskbar / separate for each taskbar.
    private void BuildPinsSetting()
    {
        foreach (var m in PinsModes) _pins.Items.Add(S.Get("Pins_" + m));
        _pins.IsEnabled = false;
        AutomationProperties.SetName(_pins, S.Get("Pins_Title"));
        _pins.SelectionChanged += async (_, _) =>
        {
            if (_svc.Settings is not { } cur || _pins.SelectedIndex < 0) return;
            await SaveSettings(cur with { TaskbarPins = PinsModes[_pins.SelectedIndex] });
        };
        GeneralPanel.Children.Add(Ui.SettingRow(S.Get("Pins_Title"), S.Get("Pins_Description"), _pins,
            Ui.Glyph("\uE718", size: 18)));
    }

    private void BuildLanguageSetting()
    {
        foreach (var (tag, name) in AppLanguage.Options)
            _language.Items.Add(tag == AppLanguage.System ? S.Get("Language_System") : name);
        AutomationProperties.SetName(_language, S.Get("Language_Title"));
        _language.SelectionChanged += async (_, _) =>
        {
            if (_svc.Settings is not { UiLanguage: not null } cur || _language.SelectedIndex < 0) return;
            await SaveSettings(cur with { UiLanguage = AppLanguage.Options[_language.SelectedIndex].Tag });
        };
        GeneralPanel.Children.Add(Ui.SettingRow(S.Get("Language_Title"), S.Get("Language_Description"), _language,
            Ui.Glyph("\uE774", size: 18)));
    }

    private async Task SaveSettings(AppSettings next)
    {
        // Each request carries the full settings object; don't overlap writes.
        if (_savingSettings || next == _svc.Settings) return;
        _savingSettings = true;
        UpdateSettingsControls();
        try { await _svc.SetSettings(next); }
        finally
        {
            _savingSettings = false;
            RenderSettings();
        }
    }

    private ToggleSwitch AddGeneralSetting(string key, string glyph, Func<AppSettings, bool, AppSettings> apply)
    {
        var sw = BuildSettingSwitch(key, apply);
        GeneralPanel.Children.Add(Ui.SettingRow(S.Get(key + "_Title"), S.Get(key + "_Description"), sw,
            Ui.Glyph(glyph, size: 18)));
        return sw;
    }

    private void RenderState()
    {
        if (_svc.State is not { } st) return;
        _enabled.IsOn = st.Enabled;
        var diff = !string.IsNullOrEmpty(st.Version) && st.Version != _appVersion;
        _controllerVersion.Text = diff ? S.F("About_ControllerDiff", st.Version) : "";
        _controllerVersion.Visibility = diff ? Visibility.Visible : Visibility.Collapsed;
    }

    private void RenderSettings()
    {
        if (_svc.Settings is not { } s) return;
        _autostart.IsOn = s.Autostart;
        _winA.IsOn = s.WinAFollowsCursor;
        _pins.SelectedIndex = Math.Max(0, Array.IndexOf(PinsModes, s.TaskbarPins));
        _symbols.IsOn = s.SymbolsAllowDownload;
        _language.SelectedIndex = Array.FindIndex(AppLanguage.Options, language => language.Tag == s.UiLanguage);
        UpdateSettingsControls();
    }

    private void UpdateSettingsControls()
    {
        _autostart.IsEnabled = _winA.IsEnabled = _pins.IsEnabled = _symbols.IsEnabled = !_savingSettings;
        _language.IsEnabled = !_savingSettings && _svc.Settings?.UiLanguage is not null;
    }
}
