using System.Diagnostics;
using System.Text.Json;

namespace TrayTray.Settings;

internal static class AppLanguage
{
    public const string System = "system";
    public static readonly (string Tag, string Name)[] Options =
    [
        (System, ""),
        ("en-US", "English"),
        ("zh-CN", "简体中文"),
        ("ja-JP", "日本語"),
        ("es-ES", "Español"),
        ("de-DE", "Deutsch"),
    ];

    // Load before initializing WinUI so both x:Uid and ResourceLoader use the override.
    public static string Load()
    {
        var root = Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);
        if (root.Length == 0) root = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        var path = Path.Combine(root, "TrayTray", "config.json");
        try
        {
            using var file = File.Open(path, FileMode.Open, FileAccess.Read, FileShare.Read | FileShare.Delete);
            using var json = JsonDocument.Parse(file);
            if (json.RootElement.ValueKind == JsonValueKind.Object &&
                json.RootElement.TryGetProperty("uiLanguage", out var entry) &&
                entry.ValueKind == JsonValueKind.String &&
                entry.GetString() is { } tag && Options.Any(language => language.Tag == tag))
                return tag;
        }
        catch (FileNotFoundException) { }
        catch (DirectoryNotFoundException) { }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or JsonException)
        {
            Trace.TraceWarning($"Could not read the TrayTray display language: {ex.Message}");
        }
        return System;
    }
}
