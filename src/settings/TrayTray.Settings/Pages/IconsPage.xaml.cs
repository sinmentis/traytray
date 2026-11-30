using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media.Imaging;
using TrayTray.Settings.Ipc;

namespace TrayTray.Settings.Pages;

public sealed partial class IconsPage : UserControl
{
    private readonly ControllerService _svc;
    private readonly Dictionary<string, IconRow> _rows = new();
    private readonly ToggleSwitch _showAll;
    private bool _filterAutoExpanded;

    public IconsPage(ControllerService svc)
    {
        _svc = svc;
        InitializeComponent();

        WindowsTaskbarLink.Content = S.Get("OpenWindowsTaskbarSettings");

        _showAll = Ui.Switch(false, S.Get("ShowAll_Title"));
        _showAll.Toggled += async (_, _) =>
        {
            if (_svc.Icons?.ShowAll is { } cur && cur == _showAll.IsOn) return;
            _showAll.IsEnabled = false;
            try
            {
                if (_showAll.IsOn) await _svc.SetShowAll(true);
                else await _svc.RestoreIconPreferences();
            }
            finally { Render(); }
        };
        PolicyPanel.Children.Add(Ui.SettingRow(S.Get("ShowAll_Title"), S.Get("ShowAll_Description"), _showAll,
            Ui.Glyph("\uE7B3", size: 18)));

        _svc.IconsUpdated += Render;
        Render();
    }

    private void Render()
    {
        var icons = _svc.Icons;
        if (icons is null) return;

        _showAll.IsEnabled = icons.ShowAll is not null;
        _showAll.IsOn = icons.ShowAll ?? false;

        var seen = new HashSet<string>();
        var unique = new List<IconInfo>();
        foreach (var item in icons.Items)
            if (seen.Add(item.Id)) unique.Add(item);

        var totalManageable = unique.Count(i => i.Manageable);
        var promotedManageable = unique.Count(i => i.Manageable && i.Promoted);

        var filter = FilterBox.Text.Trim();
        var filtered = unique
            .Where(i => filter.Length == 0
                        || DisplayName(i).Contains(filter, StringComparison.CurrentCultureIgnoreCase)
                        || i.Exe.Contains(filter, StringComparison.OrdinalIgnoreCase)
                        || i.Publisher.Contains(filter, StringComparison.CurrentCultureIgnoreCase))
            .OrderBy(i => DisplayName(i), StringComparer.CurrentCultureIgnoreCase)
            .ToList();

        var manageableRoots = new List<UIElement>();
        var systemRoots = new List<UIElement>();
        foreach (var item in filtered)
        {
            if (!_rows.TryGetValue(item.Id, out var row))
            {
                row = new IconRow(this);
                _rows[item.Id] = row;
            }
            row.Update(item);
            if (item.Manageable) manageableRoots.Add(row.Root);
            else systemRoots.Add(row.Root);
        }

        // Only touch the visual tree when the order changed, so keyboard focus is kept.
        SyncChildren(IconList, manageableRoots);
        SyncChildren(SystemIconList, systemRoots);

        foreach (var gone in _rows.Keys.Where(k => !seen.Contains(k)).ToList()) _rows.Remove(gone);

        ListHeader.Text = filter.Length == 0
            ? S.F("IconsListSummary", totalManageable, promotedManageable)
            : S.F("IconsFilterSummary", manageableRoots.Count, totalManageable);

        SystemIconsExpander.Visibility = systemRoots.Count > 0 ? Visibility.Visible : Visibility.Collapsed;
        SystemIconsTitle.Text = S.F("SystemIconsHeader", systemRoots.Count);
        if (filter.Length > 0 && systemRoots.Count > 0 && !SystemIconsExpander.IsExpanded)
        {
            SystemIconsExpander.IsExpanded = true;
            _filterAutoExpanded = true;
        }
        else if (filter.Length == 0 && _filterAutoExpanded)
        {
            SystemIconsExpander.IsExpanded = false;
            _filterAutoExpanded = false;
        }

        EmptyText.Visibility = manageableRoots.Count == 0 && systemRoots.Count == 0
            ? Visibility.Visible
            : Visibility.Collapsed;
    }

    private static void SyncChildren(Panel panel, List<UIElement> next)
    {
        if (panel.Children.SequenceEqual(next)) return;
        panel.Children.Clear();
        foreach (var r in next) panel.Children.Add(r);
    }

    private void FilterBox_TextChanged(object sender, TextChangedEventArgs e) => Render();

    internal static string DisplayName(IconInfo i)
    {
        if (!string.IsNullOrWhiteSpace(i.Name)) return i.Name;
        if (!string.IsNullOrWhiteSpace(i.Tooltip)) return i.Tooltip.Split('\n')[0];
        if (!string.IsNullOrWhiteSpace(i.Exe)) return Path.GetFileNameWithoutExtension(i.Exe);
        return S.Get("UnnamedIcon");
    }

    internal Task SetPromoted(string id, bool on) => _svc.SetIconPromoted(id, on);

    /// <summary>One icon row; kept across updates so focus and images survive re-renders.</summary>
    private sealed class IconRow
    {
        private readonly IconsPage _page;
        private readonly Image _image = new() { Width = 24, Height = 24, VerticalAlignment = VerticalAlignment.Center };
        private readonly FontIcon _placeholder = Ui.Glyph("\uE7C3", "TextFillColorTertiaryBrush", 20);
        private readonly TextBlock _name = new() { TextTrimming = TextTrimming.CharacterEllipsis };
        private readonly TextBlock _detail = Ui.Text("", "DescriptionStyle");
        private readonly TextBlock _stateText = new() { VerticalAlignment = VerticalAlignment.Center, Foreground = Ui.Brush("TextFillColorSecondaryBrush") };
        private readonly ToggleSwitch _switch;
        private string _png = "";
        private IconInfo? _current;

        public Border Root { get; }

        public IconRow(IconsPage page)
        {
            _page = page;
            _detail.TextWrapping = TextWrapping.NoWrap;
            _detail.TextTrimming = TextTrimming.CharacterEllipsis;
            _switch = Ui.Switch(false, "");
            _switch.Toggled += OnToggled;

            var g = new Grid { ColumnSpacing = 16 };
            g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(28) });
            g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            g.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            var iconHost = new Grid();
            iconHost.Children.Add(_placeholder);
            iconHost.Children.Add(_image);
            g.Children.Add(iconHost);
            var texts = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
            texts.Children.Add(_name);
            texts.Children.Add(_detail);
            Grid.SetColumn(texts, 1);
            g.Children.Add(texts);
            var right = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 12 };
            right.Children.Add(_stateText);
            right.Children.Add(_switch);
            Grid.SetColumn(right, 2);
            g.Children.Add(right);
            Root = Ui.Card(g);
            Root.Padding = new Thickness(16, 8, 16, 8);
        }

        public void Update(IconInfo i)
        {
            _current = i;
            var name = DisplayName(i);
            _name.Text = name;
            var detail = new List<string>();
            if (!string.IsNullOrWhiteSpace(i.Publisher)) detail.Add(i.Publisher);
            if (!string.IsNullOrWhiteSpace(i.Exe)) detail.Add(Path.GetFileName(i.Exe));
            if (!i.Manageable && !string.IsNullOrWhiteSpace(i.Reason)) detail.Add(i.Reason);
            _detail.Text = string.Join(" · ", detail);
            _detail.Visibility = detail.Count > 0 ? Visibility.Visible : Visibility.Collapsed;

            var tip = new List<string> { string.IsNullOrWhiteSpace(i.Tooltip) ? name : i.Tooltip };
            if (!string.IsNullOrWhiteSpace(i.Exe)) tip.Add(i.Exe);
            ToolTipService.SetToolTip(Root, string.Join("\n", tip));

            _stateText.Text = !i.Manageable ? S.Get("State_Unmanaged") : S.Get("State_" + i.State switch
            {
                "promoted" => "promoted",
                "undecided" => "undecided",
                _ => "hidden",
            });
            _switch.Visibility = i.Manageable ? Visibility.Visible : Visibility.Collapsed;
            _switch.IsEnabled = i.Manageable;
            _switch.IsOn = i.Promoted;
            AutomationProperties.SetName(_switch, S.F("AlwaysShowX", name));
            ToolTipService.SetToolTip(_switch, S.Get("AlwaysShow_Tip"));
            Root.Opacity = i.Manageable ? 1 : 0.85;

            if (i.IconPng != _png)
            {
                _png = i.IconPng;
                _ = LoadImage(_png);
            }
        }

        private async Task LoadImage(string b64)
        {
            _image.Source = null;
            _placeholder.Visibility = Visibility.Visible;
            if (string.IsNullOrEmpty(b64)) return;
            try
            {
                var bytes = Convert.FromBase64String(b64);
                var bmp = new BitmapImage { DecodePixelWidth = 48 };
                using var stream = new MemoryStream(bytes);
                await bmp.SetSourceAsync(stream.AsRandomAccessStream());
                if (b64 != _png) return;
                _image.Source = bmp;
                _placeholder.Visibility = Visibility.Collapsed;
            }
            catch { }
        }

        private async void OnToggled(object sender, RoutedEventArgs e)
        {
            if (_current is null || !_current.Manageable || _switch.IsOn == _current.Promoted) return;
            _switch.IsEnabled = false;
            try { await _page.SetPromoted(_current.Id, _switch.IsOn); }
            finally
            {
                _switch.IsEnabled = true;
                // Re-render from what the controller re-read, even if the call failed.
                if (_current is not null) Update(_page._svc.Icons?.Items.FirstOrDefault(x => x.Id == _current.Id) ?? _current);
            }
        }
    }
}
