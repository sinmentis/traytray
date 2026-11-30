using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using TrayTray.Settings.Ipc;

namespace TrayTray.Settings.Pages;

public sealed partial class LayoutPage : UserControl
{
    private readonly ControllerService _svc;
    private bool _busy;
    private bool _hadIssue;

    public LayoutPage(ControllerService svc)
    {
        _svc = svc;
        InitializeComponent();
        _svc.StateUpdated += Render;
        ActualThemeChanged += (_, _) => Render();
        Render();
    }

    private void Render()
    {
        var st = _svc.State;
        if (st is null) return;
        RenderStatusBars(st);
        RenderMap(st);
        RenderMonitorList(st);
        RenderActualState(st);
    }

    // ---- Status banners derived from the controller's reported state ----

    private void RenderStatusBars(ControllerState st)
    {
        StatusBars.Children.Clear();
        if (st.BreakerTripped || st.Sentinel)
        {
            // Both pause TrayTray while config stays enabled; Resume clears the breaker/sentinel.
            var resume = new Button { Content = S.Get("Resume") };
            resume.Click += async (_, _) => await Run(() => _svc.SetEnabled(true));
            StatusBars.Children.Add(st.BreakerTripped
                ? Ui.Bar(InfoBarSeverity.Error, S.Get("Breaker_Title"), S.Get("Breaker_Message"), resume)
                : Ui.Bar(InfoBarSeverity.Warning, S.Get("Emergency_Title"), S.Get("Emergency_Message"), resume));
            return;
        }
        if (!st.Enabled)
        {
            var resume = new Button { Content = S.Get("Resume") };
            resume.Click += async (_, _) => await Run(() => _svc.SetEnabled(true));
            StatusBars.Children.Add(Ui.Bar(InfoBarSeverity.Informational, S.Get("Paused_Title"), S.Get("Paused_Message"), resume));
            return;
        }
        if (st.HidePrimaryTray && !st.PrimaryHidden)
        {
            StatusBars.Children.Add(Ui.Bar(InfoBarSeverity.Warning, S.Get("PrimaryKept_Title"), S.Get("PrimaryKept_Message")));
        }
        foreach (var h in st.Shell.Where(h => h.State is "refused" or "degraded"))
        {
            var refused = h.State == "refused";
            StatusBars.Children.Add(Ui.Bar(
                refused ? InfoBarSeverity.Warning : InfoBarSeverity.Informational,
                S.F(refused ? "ShellRefused_Title" : "ShellDegraded_Title", HostName(h.Host)),
                string.IsNullOrEmpty(h.Reason) ? S.Get(refused ? "ShellRefused_Message" : "ShellDegraded_Message") : h.Reason));
        }
    }

    // ---- Monitor map, drawn to scale from the physical rects ----

    private void Map_SizeChanged(object sender, SizeChangedEventArgs e)
    {
        if (_svc.State is { } st) RenderMap(st);
    }

    private void RenderMap(ControllerState st)
    {
        Map.Children.Clear();
        var mons = st.Monitors.Where(m => m.Connected && m.Rect is not null && m.Width > 0 && m.Height > 0).ToList();
        if (mons.Count == 0 || Map.ActualWidth <= 0) return;

        int minX = mons.Min(m => m.Rect![0]), minY = mons.Min(m => m.Rect![1]);
        int maxX = mons.Max(m => m.Rect![2]), maxY = mons.Max(m => m.Rect![3]);
        double scale = Math.Min(Map.ActualWidth / (maxX - minX), Map.ActualHeight / (maxY - minY));
        double offX = (Map.ActualWidth - (maxX - minX) * scale) / 2;
        double offY = (Map.ActualHeight - (maxY - minY) * scale) / 2;

        foreach (var m in mons.OrderBy(m => m.Index))
        {
            double x = offX + (m.Rect![0] - minX) * scale, y = offY + (m.Rect[1] - minY) * scale;
            double w = Math.Max(m.Width * scale - 4, 8), h = Math.Max(m.Height * scale - 4, 8);
            var tile = BuildTile(st, m, w, h);
            Canvas.SetLeft(tile, x + 2);
            Canvas.SetTop(tile, y + 2);
            Map.Children.Add(tile);
        }
    }

    private FrameworkElement BuildTile(ControllerState st, MonitorInfo m, double w, double h)
    {
        var selected = m.ConfiguredTray;
        var grid = new Grid();
        var number = new TextBlock
        {
            Text = m.Index.ToString(),
            FontSize = Math.Clamp(h * 0.32, 12, 40),
            FontWeight = Ui.SemiBold,
            Margin = new Thickness(10, 4, 0, 0),
        };
        grid.Children.Add(number);
        if (selected && w > 40 && h > 30)
        {
            grid.Children.Add(new FontIcon
            {
                Glyph = "\uE73E",
                FontSize = Math.Clamp(h * 0.12, 10, 16),
                HorizontalAlignment = HorizontalAlignment.Right,
                VerticalAlignment = VerticalAlignment.Top,
                Margin = new Thickness(0, 8, 10, 0),
                Foreground = Ui.Brush("AccentTextFillColorPrimaryBrush"),
            });
        }
        if (h > 70 && w > 120)
        {
            var label = new StackPanel { Margin = new Thickness(10, 0, 10, Math.Max(6, h * 0.1) + 6), VerticalAlignment = VerticalAlignment.Bottom };
            label.Children.Add(new TextBlock { Text = m.Name, TextTrimming = TextTrimming.CharacterEllipsis, Style = Ui.Style("CaptionTextBlockStyle") });
            label.Children.Add(Ui.Text(m.Primary ? S.Get("PrimaryMonitor") : $"{m.Width}×{m.Height}", "CaptionTextBlockStyle", secondary: true));
            grid.Children.Add(label);
        }

        // Taskbar strip with a tray marker on the right when the tray is effectively shown there.
        var bar = new Grid
        {
            Height = Math.Clamp(h * 0.09, 4, 14),
            VerticalAlignment = VerticalAlignment.Bottom,
            Background = Ui.Brush("ControlStrongFillColorDisabledBrush"),
        };
        if (m.EffectiveTray || (selected && !m.EffectiveTray))
        {
            bar.Children.Add(new Border
            {
                Width = Math.Max(10, w * 0.2),
                HorizontalAlignment = HorizontalAlignment.Right,
                Background = m.EffectiveTray ? Ui.Brush("AccentFillColorDefaultBrush") : null,
                BorderBrush = m.EffectiveTray ? null : Ui.Brush("SystemFillColorCautionBrush"),
                BorderThickness = new Thickness(m.EffectiveTray ? 0 : 1.5),
            });
        }
        grid.Children.Add(bar);

        var tile = new Border
        {
            Width = w,
            Height = h,
            CornerRadius = new CornerRadius(4),
            Background = Ui.Brush(selected ? "SubtleFillColorTertiaryBrush" : "SubtleFillColorSecondaryBrush"),
            BorderBrush = Ui.Brush(selected ? "AccentFillColorDefaultBrush" : "ControlStrongStrokeColorDefaultBrush"),
            BorderThickness = new Thickness(selected ? 2 : 1),
            Child = grid,
        };
        ToolTipService.SetToolTip(tile, $"{m.Index}. {m.Name}\n{m.Width}×{m.Height}  ({m.Rect![0]}, {m.Rect[1]})\n{TrayStatusText(st, m)}");

        // All connected monitor tiles are interactive buttons for direct manipulation & keyboard access.
        var button = new Button
        {
            Content = tile,
            Padding = new Thickness(0),
            BorderThickness = new Thickness(0),
            Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent),
            CornerRadius = new CornerRadius(4),
        };
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(button,
            S.F("ShowTrayOn", m.Index) + ": " + S.Get(m.ConfiguredTray ? "On" : "Off"));
        button.Click += async (_, _) =>
        {
            if (m.Primary) await TogglePrimary(!m.ConfiguredTray);
            else await ToggleMonitor(m.Id, !m.ConfiguredTray);
        };
        return button;
    }

    // ---- Monitor rows with the actual controls ----

    private void RenderMonitorList(ControllerState st)
    {
        MonitorList.Children.Clear();
        foreach (var m in st.Monitors.OrderBy(m => m.Connected ? 0 : 1).ThenBy(m => m.Index))
        {
            var badge = new Border
            {
                Width = 32, Height = 32, CornerRadius = new CornerRadius(16),
                Background = Ui.Brush(m.Connected ? "AccentFillColorDefaultBrush" : "ControlFillColorDisabledBrush"),
                VerticalAlignment = VerticalAlignment.Center,
                Child = new TextBlock
                {
                    Text = m.Index > 0 ? m.Index.ToString() : "–",
                    HorizontalAlignment = HorizontalAlignment.Center,
                    VerticalAlignment = VerticalAlignment.Center,
                    FontWeight = Ui.SemiBold,
                    Foreground = Ui.Brush(m.Connected ? "TextOnAccentFillColorPrimaryBrush" : "TextFillColorDisabledBrush"),
                },
            };

            var details = new List<string>();
            if (m.Primary) details.Add(S.Get("PrimaryMonitor"));
            if (m.Connected)
            {
                if (m.Width > 0) details.Add($"{m.Width}×{m.Height}");
                if (m.Dpi > 0) details.Add($"{m.Dpi * 100 / 96}%");
            }
            else details.Add(S.Get("NotConnected"));
            var status = TrayStatusText(st, m);
            var needsSecondLine = !m.Connected
                || (m.Primary && st.HidePrimaryTray && !st.PrimaryHidden && st.Enabled)
                || (!m.Primary && m.ConfiguredTray && !m.EffectiveTray);
            var title = string.IsNullOrEmpty(m.Name) ? S.F("MonitorN", m.Index) : m.Name;
            var description = needsSecondLine
                ? string.Join(" · ", details) + "\n" + status
                : string.Join(" · ", details) + " · " + status;

            FrameworkElement control;
            if (!m.Connected)
            {
                if (m.ConfiguredTray)
                {
                    var remove = new Button { Content = S.Get("Remove") };
                    ToolTipService.SetToolTip(remove, S.Get("Remove_Tip"));
                    remove.Click += async (_, _) => await ToggleMonitor(m.Id, false);
                    control = remove;
                }
                else control = new TextBlock();
            }
            else if (m.Primary)
            {
                var showOnPrimary = !st.HidePrimaryTray;
                var sw = Ui.Switch(showOnPrimary, S.F("ShowTrayOn", m.Index));
                sw.Toggled += async (_, _) =>
                {
                    if (sw.IsOn == showOnPrimary) return;
                    await TogglePrimary(sw.IsOn);
                };
                control = sw;
            }
            else
            {
                var sw = Ui.Switch(m.ConfiguredTray, S.F("ShowTrayOn", m.Index));
                sw.Toggled += async (_, _) =>
                {
                    if (sw.IsOn == m.ConfiguredTray) return;
                    await ToggleMonitor(m.Id, sw.IsOn);
                };
                control = sw;
            }

            var row = Ui.SettingRow(title, description, control, badge);
            if (!m.Connected) row.Opacity = 0.6;
            MonitorList.Children.Add(row);
        }
        if (st.Monitors.Count(m => m.Connected) > 1 || st.HidePrimaryTray)
        {
            var note = Ui.Text(S.Get("HidePrimary_Note"), "DescriptionStyle");
            note.Margin = new Thickness(2, 4, 0, 0);
            MonitorList.Children.Add(note);
        }
    }

    private static string TrayStatusText(ControllerState st, MonitorInfo m)
    {
        if (!m.Connected)
            return S.Get(m.ConfiguredTray ? "Status_DisconnectedConfigured" : "Status_Disconnected");
        if (m.Primary)
        {
            if (st.PrimaryHidden) return S.Get("Status_PrimaryHidden");
            return S.Get(st.HidePrimaryTray && st.Enabled ? "Status_PrimaryKept" : "Status_PrimaryShown");
        }
        if (m.EffectiveTray) return S.Get("Status_TrayShown");
        if (m.ConfiguredTray) return S.Get(st.Enabled ? "Status_SelectedNotShown" : "Status_SelectedPaused");
        return S.Get("Status_NoTray");
    }

    // ---- Collapsible runtime status expander ----

    private void RenderActualState(ControllerState st)
    {
        var paused = !st.Enabled || st.BreakerTripped || st.Sentinel;
        var hasIssue = st.Shell.Any(h => h.State is "degraded" or "refused");

        if (paused)
        {
            StateGlyph.Glyph = st.BreakerTripped || st.Sentinel ? "\uE7BA" : "\uE769";
            StateGlyph.Foreground = Ui.Brush(st.BreakerTripped || st.Sentinel ? "SystemFillColorCautionBrush" : "TextFillColorSecondaryBrush");
            SummaryText.Text = S.Get("Summary_Paused");
        }
        else if (hasIssue)
        {
            StateGlyph.Glyph = "\uE7BA";
            StateGlyph.Foreground = Ui.Brush("SystemFillColorCautionBrush");
            SummaryText.Text = S.F("Summary_Active", st.TraysShown);
        }
        else
        {
            StateGlyph.Glyph = "\uE73E";
            StateGlyph.Foreground = Ui.Brush("SystemFillColorSuccessBrush");
            SummaryText.Text = S.F("Summary_Active", st.TraysShown);
        }

        if (hasIssue && !_hadIssue) StateExpander.IsExpanded = true;
        _hadIssue = hasIssue;

        ShellList.Children.Clear();
        foreach (var h in st.Shell)
        {
            var (glyph, brush, key) = h.State switch
            {
                "ok" => ("\uE73E", "SystemFillColorSuccessBrush", "Shell_ok"),
                "degraded" => ("\uE7BA", "SystemFillColorCautionBrush", "Shell_degraded"),
                "refused" => ("\uE711", "SystemFillColorCriticalBrush", "Shell_refused"),
                _ => ("\uE9CE", "TextFillColorSecondaryBrush", "Shell_absent"),
            };
            var texts = new StackPanel { Spacing = 0 };
            var head = HostName(h.Host) + " — " + S.Get(key);
            if (h.Pid > 0) head += $"  (PID {h.Pid})";
            texts.Children.Add(Ui.Text(head));
            if (h.Features.Length > 0)
                texts.Children.Add(Ui.Text(S.Get("Shell_Features") + string.Join(", ", h.Features.Select(FeatureName)), "DescriptionStyle"));
            if (!string.IsNullOrEmpty(h.Reason))
                texts.Children.Add(Ui.Text(h.Reason, "DescriptionStyle"));
            var row = Ui.Row(Ui.Glyph(glyph, brush), texts);
            row.Children[0].SetValue(FrameworkElement.VerticalAlignmentProperty, VerticalAlignment.Top);
            ((FrameworkElement)row.Children[0]).Margin = new Thickness(0, 3, 0, 0);
            ShellList.Children.Add(row);
        }
        if (st.Shell.Count == 0)
            ShellList.Children.Add(Ui.Text(S.Get("Shell_None"), "DescriptionStyle"));

        NotesList.Children.Clear();
        foreach (var n in st.Notes)
            NotesList.Children.Add(Ui.Text("• " + n, "DescriptionStyle"));
    }

    private static string HostName(string host) => host switch
    {
        "explorer" => S.Get("Host_explorer"),
        "shellhost" => S.Get("Host_shellhost"),
        "sihost" => S.Get("Host_sihost"),
        _ => host,
    };

    private static string FeatureName(string f)
    {
        var s = S.Get("Feature_" + f);
        return s == "Feature_" + f ? f : s;
    }

    // ---- Actions ----

    private static List<string> SelectedSecondaryIds(ControllerState st) =>
        st.Monitors.Where(m => m.ConfiguredTray && !m.Primary).Select(m => m.Id).ToList();

    private async Task TogglePrimary(bool showOnPrimary)
    {
        var st = _svc.State;
        if (st is null) return;
        await Run(() => _svc.SetLayout(SelectedSecondaryIds(st), !showOnPrimary));
    }

    private async Task ToggleMonitor(string id, bool on)
    {
        var st = _svc.State;
        if (st is null) return;
        var ids = SelectedSecondaryIds(st);
        ids.Remove(id);
        if (on) ids.Add(id);
        await Run(() => _svc.SetLayout(ids, st.HidePrimaryTray));
    }

    private async void Identify_Click(object sender, RoutedEventArgs e) => await _svc.IdentifyMonitors();

    /// <summary>Runs one controller call at a time; the page re-renders from the result.</summary>
    private async Task Run(Func<Task> action)
    {
        if (_busy) return;
        _busy = true;
        MonitorList.IsHitTestVisible = false;
        Map.IsHitTestVisible = false;
        try { await action(); }
        finally
        {
            _busy = false;
            MonitorList.IsHitTestVisible = true;
            Map.IsHitTestVisible = true;
            Render();
        }
    }
}
