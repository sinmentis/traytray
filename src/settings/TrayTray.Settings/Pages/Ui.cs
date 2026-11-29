using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Media;

namespace TrayTray.Settings.Pages;

/// <summary>Small helpers for building UI in code with theme resources.</summary>
internal static class Ui
{
    public static Brush Brush(string key) =>
        Application.Current.Resources.TryGetValue(key, out var v) && v is Brush b ? b : new SolidColorBrush(Microsoft.UI.Colors.Gray);

    public static Style Style(string key) => (Style)Application.Current.Resources[key];

    public static TextBlock Text(string text, string? style = null, bool secondary = false)
    {
        var t = new TextBlock { Text = text, TextWrapping = TextWrapping.Wrap };
        if (style is not null) t.Style = Style(style);
        if (secondary) t.Foreground = Brush("TextFillColorSecondaryBrush");
        return t;
    }

    public static Border Card(UIElement child) => new() { Style = Style("CardStyle"), Child = child };

    public static FontIcon Glyph(string glyph, string? brush = null, double size = 14)
    {
        var f = new FontIcon { Glyph = glyph, FontSize = size };
        if (brush is not null) f.Foreground = Brush(brush);
        return f;
    }

    public static StackPanel Row(params UIElement[] children)
    {
        var p = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
        foreach (var c in children) p.Children.Add(c);
        return p;
    }

    /// <summary>A label + ToggleSwitch pair for the right side of a settings row.</summary>
    public static ToggleSwitch Switch(bool on, string accessibleName)
    {
        var s = new ToggleSwitch
        {
            IsOn = on,
            OnContent = S.Get("On"),
            OffContent = S.Get("Off"),
            MinWidth = 0,
            VerticalAlignment = VerticalAlignment.Center,
        };
        AutomationProperties.SetName(s, accessibleName);
        return s;
    }

    /// <summary>Card row: title + description on the left, a control on the right.</summary>
    public static Border SettingRow(string title, string? description, FrameworkElement control, UIElement? icon = null)
    {
        var g = new Grid { ColumnSpacing = 16 };
        g.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        g.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        g.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        if (icon is not null) g.Children.Add(icon);
        var texts = new StackPanel { Spacing = 2, VerticalAlignment = VerticalAlignment.Center };
        texts.Children.Add(Text(title));
        if (!string.IsNullOrEmpty(description)) texts.Children.Add(Text(description, "DescriptionStyle"));
        Grid.SetColumn(texts, 1);
        g.Children.Add(texts);
        control.VerticalAlignment = VerticalAlignment.Center;
        Grid.SetColumn(control, 2);
        g.Children.Add(control);
        return Card(g);
    }

    public static InfoBar Bar(InfoBarSeverity severity, string title, string message, ButtonBase? action = null) => new()
    {
        Severity = severity,
        Title = title,
        Message = message,
        IsOpen = true,
        IsClosable = false,
        ActionButton = action,
    };

    public static Windows.UI.Text.FontWeight SemiBold => FontWeights.SemiBold;
}
