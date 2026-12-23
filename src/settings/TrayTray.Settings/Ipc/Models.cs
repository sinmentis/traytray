using System.Text.Json.Nodes;

namespace TrayTray.Settings.Ipc;

// Parsed views of the contract payloads. Unknown fields are ignored; missing ones get safe defaults.

public sealed record MonitorInfo(
    string Id, int Index, string Name, bool Connected, bool Primary,
    int[]? Rect, int Dpi, bool ConfiguredTray, bool EffectiveTray)
{
    public int Width => Rect is { Length: 4 } r ? r[2] - r[0] : 0;
    public int Height => Rect is { Length: 4 } r ? r[3] - r[1] : 0;
}

public sealed record ShellHost(string Host, int Pid, string State, string[] Features, string Reason);

public sealed record ControllerState(
    bool Enabled,
    IReadOnlyList<MonitorInfo> Monitors,
    bool HidePrimaryTray,
    bool PrimaryHidden,
    int TraysShown,
    string[] Notes,
    IReadOnlyList<ShellHost> Shell,
    bool Sentinel,
    bool BreakerTripped,
    string Version)
{
    public static ControllerState Parse(JsonNode? n)
    {
        var monitors = new List<MonitorInfo>();
        foreach (var m in Arr(n?["monitors"]))
        {
            int[]? rect = null;
            if (m?["rect"] is JsonArray ra && ra.Count == 4)
                rect = ra.Select(v => Int(v)).ToArray();
            monitors.Add(new MonitorInfo(
                Str(m?["id"]), Int(m?["index"]), Str(m?["name"]),
                Bool(m?["connected"], true), Bool(m?["primary"]), rect, Int(m?["dpi"], 96),
                Bool(m?["configuredTray"]), Bool(m?["effectiveTray"])));
        }
        var shell = Arr(n?["shell"]).Select(s => new ShellHost(
            Str(s?["host"]), Int(s?["pid"]), Str(s?["state"]),
            Arr(s?["features"]).Select(f => Str(f)).ToArray(), Str(s?["reason"]))).ToList();
        var eff = n?["effective"];
        return new ControllerState(
            Bool(n?["enabled"], true), monitors, Bool(n?["hidePrimaryTray"]),
            Bool(eff?["primaryHidden"]), Int(eff?["traysShown"]),
            Arr(eff?["notes"]).Select(x => Str(x)).Where(x => x.Length > 0).ToArray(),
            shell, Bool(n?["safety"]?["sentinel"]), Bool(n?["safety"]?["breakerTripped"]),
            Str(n?["version"]));
    }

    internal static IEnumerable<JsonNode?> Arr(JsonNode? n) => n as JsonArray ?? [];
    internal static string Str(JsonNode? n) => n is JsonValue v && v.TryGetValue<string>(out var s) ? s : "";
    internal static int Int(JsonNode? n, int def = 0)
    {
        if (n is not JsonValue v) return def;
        if (v.TryGetValue<int>(out var i)) return i;
        if (v.TryGetValue<double>(out var d)) return (int)d;
        if (v.TryGetValue<long>(out var l)) return (int)l;
        return def;
    }
    internal static bool Bool(JsonNode? n, bool def = false) =>
        n is JsonValue v && v.TryGetValue<bool>(out var b) ? b : def;
}

public sealed record IconInfo(
    string Id, string Name, string Exe, string Publisher, string Tooltip, string IconPng,
    string State, bool Manageable, string Reason)
{
    public bool Promoted => State == "promoted";
}

public sealed record IconList(
    int Total, int Promoted, int Hidden, int Unmanaged, bool? ShowAll, IReadOnlyList<IconInfo> Items)
{
    public static IconList Parse(JsonNode? n)
    {
        var items = ControllerState.Arr(n?["items"]).Select(i => new IconInfo(
            ControllerState.Str(i?["id"]), ControllerState.Str(i?["name"]), ControllerState.Str(i?["exe"]),
            ControllerState.Str(i?["publisher"]), ControllerState.Str(i?["tooltip"]),
            ControllerState.Str(i?["iconPng"]), ControllerState.Str(i?["state"]),
            ControllerState.Bool(i?["manageable"], true), ControllerState.Str(i?["reason"]))).ToList();
        var c = n?["counts"];
        bool? showAll = n?["showAll"] is JsonValue v && v.TryGetValue<bool>(out var b) ? b : null;
        return new IconList(
            ControllerState.Int(c?["total"], items.Count),
            ControllerState.Int(c?["promoted"], items.Count(i => i.Manageable && i.Promoted)),
            ControllerState.Int(c?["hidden"], items.Count(i => i.Manageable && !i.Promoted)),
            ControllerState.Int(c?["unmanaged"], items.Count(i => !i.Manageable)),
            showAll, items);
    }
}

public sealed record AppSettings(bool Autostart, bool WinAFollowsCursor, string TaskbarPins, bool SymbolsAllowDownload,
    string? UiLanguage)
{
    public static AppSettings Parse(JsonNode? n) => new(
        ControllerState.Bool(n?["autostart"]),
        ControllerState.Bool(n?["winAFollowsCursor"], true),
        n?["taskbarPins"] is JsonValue p && p.TryGetValue<string>(out var pins) ? pins : "separate",
        ControllerState.Bool(n?["symbolsAllowDownload"], true),
        ControllerState.Str(n?["uiLanguage"]) is { Length: > 0 } lang ? lang : null);

    public JsonObject ToJson()
    {
        var settings = new JsonObject
        {
            ["autostart"] = Autostart,
            ["winAFollowsCursor"] = WinAFollowsCursor,
            ["taskbarPins"] = TaskbarPins,
            ["symbolsAllowDownload"] = SymbolsAllowDownload,
        };
        if (UiLanguage is not null) settings["uiLanguage"] = UiLanguage;
        return settings;
    }
}

/// <summary>"updateStatus" payload. State: idle, checking, upToDate, available, downloading, installing, error.</summary>
public sealed record UpdateStatus(
    string State, string Current, string Latest, string NotesUrl, int Progress,
    string Error, string Detail, bool NeedsElevation)
{
    public static UpdateStatus Parse(JsonNode? n) => new(
        ControllerState.Str(n?["state"]) is { Length: > 0 } s ? s : "idle",
        ControllerState.Str(n?["current"]), ControllerState.Str(n?["latest"]), ControllerState.Str(n?["notesUrl"]),
        ControllerState.Int(n?["progress"], -1), ControllerState.Str(n?["error"]), ControllerState.Str(n?["detail"]),
        ControllerState.Bool(n?["needsElevation"]));
}
