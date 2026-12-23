// Dev-only mock of traytray.exe's settings pipe (docs/architecture.md). Serves real monitor and
// NotifyIconSettings data read-only; every setter only changes in-memory state.
//
//   MockController [--scenario real|three] [--latency ms]
//   MockController send <method> [json-params]        (one request, prints the response)
//   MockController send _mock {"action":"..."}        (simulate external events, see Mock())
using System.IO.Pipes;
using System.Runtime.InteropServices;
using System.Security.AccessControl;
using System.Security.Principal;
using System.Text;
using System.Text.Json.Nodes;
using Microsoft.Win32;

// Never uses the real pipe name by default, so it cannot block traytray.exe; point the UI at it with
// `TrayTray.Settings.exe --pipe TrayTray.Control.mock`.
var pipeName = args.SkipWhile(a => a != "--pipe").Skip(1).FirstOrDefault() ?? "TrayTray.Control.mock";
args = args.Where((a, i) => a != "--pipe" && (i == 0 || args[i - 1] != "--pipe")).ToArray();

if (args.Length >= 2 && args[0] == "send")
{
    try
    {
        using var c = new NamedPipeClientStream(".", pipeName, PipeDirection.InOut);
        c.Connect(5000);
        var req = new JsonObject { ["id"] = 1, ["method"] = args[1], ["params"] = args.Length > 2 ? JsonNode.Parse(args[2]) : new JsonObject() };
        c.Write(Encoding.UTF8.GetBytes(req.ToJsonString() + "\n"));
        using var r = new StreamReader(c);
        string? line;
        while ((line = r.ReadLine()) is not null)
        {
            if (JsonNode.Parse(line)?["id"] is null) continue;
            Console.WriteLine(line.Length > 2000 ? line[..2000] + "…" : line);
            break;
        }
        return 0;
    }
    catch (Exception e)
    {
        Console.Error.WriteLine("send failed: " + e.Message);
        return 1;
    }
}

string Opt(string n, string d) => args.SkipWhile(a => a != n).Skip(1).FirstOrDefault() ?? d;
var mock = new Mock(Opt("--scenario", "real"), int.Parse(Opt("--latency", "120")));
Console.WriteLine($"MockController on \\\\.\\pipe\\{pipeName} ({mock.Monitors.Count} monitors, {mock.Icons.Count} icons)");

var sec = new PipeSecurity();
sec.AddAccessRule(new PipeAccessRule(WindowsIdentity.GetCurrent().User!, PipeAccessRights.FullControl, AccessControlType.Allow));
var first = true;
while (true)
{
    // FirstPipeInstance on the first server makes a second mock (or a running traytray.exe) fail loudly.
    var server = NamedPipeServerStreamAcl.Create(pipeName, PipeDirection.InOut, NamedPipeServerStream.MaxAllowedServerInstances,
        PipeTransmissionMode.Byte, PipeOptions.Asynchronous | (first ? PipeOptions.FirstPipeInstance : 0), 0, 0, sec);
    first = false;
    await server.WaitForConnectionAsync();
    _ = Task.Run(() => mock.Serve(server));
}

sealed class Mon
{
    public string Id = "", Name = "";
    public int Index, Dpi = 96;
    public bool Connected = true, Primary;
    public int[]? Rect;
}

sealed class Icon
{
    public string Id = "", Name = "", Exe = "", Publisher = "", Tooltip = "", Png = "", Reason = "";
    public string State = "undecided";
    public bool Manageable = true;
}

sealed class Conn(Stream s)
{
    public readonly Stream Stream = s;
    public readonly SemaphoreSlim Lock = new(1, 1);
    public bool Subscribed;
    public async Task Send(JsonNode msg)
    {
        var b = Encoding.UTF8.GetBytes(msg.ToJsonString() + "\n");
        await Lock.WaitAsync();
        try { await Stream.WriteAsync(b); await Stream.FlushAsync(); }
        catch { }
        finally { Lock.Release(); }
    }
}

sealed class Mock
{
    public readonly List<Mon> Monitors = new();
    public readonly List<Icon> Icons = new();
    readonly List<Conn> _conns = new();
    readonly HashSet<string> _ledger = new();
    readonly object _g = new();
    readonly int _latency;
    string _pins = "separate", _uiLanguage = "system";
    bool _enabled = true, _hidePrimary, _showAll, _autostart, _winA = true, _symbols = true, _breaker, _rejectNextIcon;
    string _shellState = "ok", _shellReason = "";
    (string code, string msg)? _failNext;
    readonly List<string> _trayMonitors = new();

    public Mock(string scenario, int latency)
    {
        _latency = latency;
        if (scenario == "three") CannedMonitors(); else RealMonitors();
        LoadIcons();
    }

    // ---------------- protocol ----------------

    public async Task Serve(NamedPipeServerStream pipe)
    {
        var conn = new Conn(pipe);
        lock (_g) _conns.Add(conn);
        Console.WriteLine("client connected");
        try
        {
            using var reader = new StreamReader(pipe, new UTF8Encoding(false));
            string? line;
            while ((line = await reader.ReadLineAsync()) is not null)
            {
                JsonObject? req;
                try { req = JsonNode.Parse(line) as JsonObject; } catch { continue; }
                if (req is null) continue;
                var id = req["id"]?.DeepClone();
                var method = req["method"]?.ToString() ?? "";
                var p = req["params"] as JsonObject ?? new JsonObject();
                JsonObject resp;
                try
                {
                    var (result, notify) = await Handle(conn, method, p);
                    resp = new JsonObject { ["id"] = id, ["result"] = result };
                    Console.WriteLine($"{method} {p.ToJsonString()} -> ok");
                    await conn.Send(resp);
                    foreach (var n in notify) await Broadcast(n);
                    continue;
                }
                catch (MockError e)
                {
                    resp = new JsonObject { ["id"] = id, ["error"] = new JsonObject { ["code"] = e.Code, ["message"] = e.Message } };
                    Console.WriteLine($"{method} -> error {e.Code}");
                }
                await conn.Send(resp);
            }
        }
        catch (IOException) { }
        finally
        {
            lock (_g) _conns.Remove(conn);
            Console.WriteLine("client disconnected");
            await pipe.DisposeAsync();
        }
    }

    sealed class MockError(string code, string message) : Exception(message) { public string Code = code; }

    async Task Broadcast(string what)
    {
        JsonNode payload;
        lock (_g) payload = what == "stateChanged" ? State() : what == "iconsChanged" ? IconsResult()
            : what == "updateStatus" ? UpdateResult() : SettingsResult();
        List<Conn> targets;
        lock (_g) targets = _conns.Where(c => c.Subscribed).ToList();
        foreach (var c in targets)
            await c.Send(new JsonObject { ["method"] = what, ["params"] = payload.DeepClone() });
    }

    async Task<(JsonNode result, string[] notify)> Handle(Conn conn, string method, JsonObject p)
    {
        if (method.StartsWith("set") || method.StartsWith("restore"))
        {
            await Task.Delay(_latency);
            lock (_g)
            {
                if (_failNext is { } f) { _failNext = null; throw new MockError(f.code, f.msg); }
            }
        }
        lock (_g)
        {
            switch (method)
            {
                case "subscribe": conn.Subscribed = true; return (new JsonObject(), []);
                case "getState": return (State(), []);
                case "getIcons": return (IconsResult(), []);
                case "getSettings": return (SettingsResult(), []);
                case "identifyMonitors":
                    Console.WriteLine("  (would show numbered overlays: " + string.Join(", ", Monitors.Where(m => m.Connected).Select(m => m.Index)) + ")");
                    return (new JsonObject(), []);
                case "setLayout":
                    _trayMonitors.Clear();
                    var primaryId = Monitors.FirstOrDefault(m => m.Primary)?.Id;
                    foreach (var x in p["trayMonitors"] as JsonArray ?? [])
                        if (x?.ToString() is { } s && s != primaryId && !_trayMonitors.Contains(s)) _trayMonitors.Add(s);
                    _hidePrimary = p["hidePrimaryTray"]?.GetValue<bool>() ?? false;
                    return (State(), ["stateChanged"]);
                case "setEnabled":
                    _enabled = p["enabled"]?.GetValue<bool>() ?? true;
                    if (_enabled) _breaker = false;
                    return (State(), ["stateChanged"]);
                case "restoreNative":
                    _enabled = false;
                    return (State(), ["stateChanged"]);
                case "setIconPromoted":
                {
                    var icon = Icons.FirstOrDefault(i => i.Id == p["id"]?.ToString()) ?? throw new MockError("notFound", "Unknown icon id.");
                    if (!icon.Manageable) throw new MockError("notManageable", "This icon is controlled by Windows.");
                    if (_rejectNextIcon) _rejectNextIcon = false; // simulate Windows not taking the write
                    else icon.State = p["promoted"]?.GetValue<bool>() == true ? "promoted" : "hidden";
                    _ledger.Remove(icon.Id);
                    return (IconsResult(), ["iconsChanged"]);
                }
                case "setShowAll":
                    _showAll = p["enabled"]?.GetValue<bool>() ?? false;
                    if (_showAll) ApplyShowAll();
                    return (IconsResult(), ["iconsChanged"]);
                case "restoreIconPreferences":
                    _showAll = false;
                    foreach (var i in Icons.Where(i => _ledger.Contains(i.Id) && i.State == "promoted")) i.State = "undecided";
                    _ledger.Clear();
                    return (IconsResult(), ["iconsChanged"]);
                case "setSettings":
                    if (p.ContainsKey("uiLanguage") &&
                        (p["uiLanguage"] is not JsonValue value || !value.TryGetValue<string>(out var tag) ||
                         tag is not ("system" or "en-US" or "zh-CN" or "ja-JP" or "es-ES" or "de-DE")))
                        throw new MockError("invalid_params", "Expected uiLanguage \"system\" or a supported language tag.");
                    _uiLanguage = p["uiLanguage"]?.GetValue<string>() ?? _uiLanguage;
                    _autostart = p["autostart"]?.GetValue<bool>() ?? _autostart;
                    _winA = p["winAFollowsCursor"]?.GetValue<bool>() ?? _winA;
                    _pins = p["taskbarPins"]?.GetValue<string>() ?? _pins;
                    _symbols = p["symbolsAllowDownload"]?.GetValue<bool>() ?? _symbols;
                    return (SettingsResult(), ["settingsChanged"]);
                case "_mock": return MockAction(p);
                case "getUpdateStatus": return (UpdateResult(), []);
                case "checkUpdate":
                    if (_updState is "checking" or "downloading" or "installing") return (UpdateResult(), []);
                    _updState = "checking"; _updError = "";
                    _ = SimulateUpdate(false);
                    return (UpdateResult(), []);
                case "installUpdate":
                    if (_updState != "available") throw new MockError("failed", "no update is ready to install; check for updates first");
                    _updState = "downloading"; _updProgress = 0; _updError = "";
                    _ = SimulateUpdate(true);
                    return (UpdateResult(), []);
                default: throw new MockError("unknownMethod", $"Unknown method '{method}'.");
            }
        }
    }

    (JsonNode, string[]) MockAction(JsonObject p)
    {
        var action = p["action"]?.ToString();
        switch (action)
        {
            case "disconnect":
            {
                var idx = p["index"]?.GetValue<int>() ?? 2;
                var m = Monitors.First(m => m.Index == idx);
                m.Connected = !m.Connected;
                return (new JsonObject { ["connected"] = m.Connected }, ["stateChanged"]);
            }
            case "shell":
                _shellState = p["state"]?.ToString() ?? "ok";
                _shellReason = p["reason"]?.ToString() ?? "";
                return (new JsonObject(), ["stateChanged"]);
            case "breaker":
                _breaker = true; _enabled = false;
                return (new JsonObject(), ["stateChanged"]);
            case "externalIcon":
            {
                var icon = Icons.First(i => i.Manageable && (p["id"] is null || i.Id == p["id"]!.ToString()));
                icon.State = icon.State == "promoted" ? "hidden" : "promoted";
                _ledger.Remove(icon.Id);
                return (new JsonObject { ["id"] = icon.Id, ["state"] = icon.State }, ["iconsChanged"]);
            }
            case "newIcon":
            {
                var icon = new Icon { Id = "{mock-" + Guid.NewGuid().ToString("N")[..8] + "}", Name = "New app " + DateTime.Now.ToString("HH:mm:ss"), Exe = @"C:\Apps\new.exe" };
                Icons.Add(icon);
                if (_showAll) ApplyShowAll();
                return (new JsonObject { ["id"] = icon.Id, ["state"] = icon.State }, ["iconsChanged"]);
            }
            case "rejectNextIconWrite": _rejectNextIcon = true; return (new JsonObject(), []);
            case "update":
                // Outcome of the next checkUpdate/installUpdate: available | upToDate | network | checksum | elevationCancelled
                _updOutcome = p["outcome"]?.ToString() ?? "available";
                return (new JsonObject(), []);
            case "failNext":
                _failNext = (p["code"]?.ToString() ?? "applyFailed", p["message"]?.ToString() ?? "Simulated failure.");
                return (new JsonObject(), []);
            default: throw new MockError("badAction", "Unknown mock action.");
        }
    }

    void ApplyShowAll()
    {
        // absent = undecided -> promote and remember; 0 = user hid -> never touch.
        foreach (var i in Icons.Where(i => i.Manageable && i.State == "undecided"))
        {
            i.State = "promoted";
            _ledger.Add(i.Id);
        }
    }

    // ---------------- updates ----------------

    string _updState = "idle", _updError = "", _updOutcome = "available";
    int _updProgress = -1;

    async Task SimulateUpdate(bool install)
    {
        await Task.Delay(800);
        if (!install)
        {
            lock (_g)
            {
                (_updState, _updError) = _updOutcome switch
                {
                    "upToDate" => ("upToDate", ""),
                    "network" => ("error", "network"),
                    _ => ("available", ""),
                };
            }
            await Broadcast("updateStatus");
            return;
        }
        for (var pct = 10; pct <= 100; pct += 10)
        {
            await Task.Delay(250);
            lock (_g) _updProgress = pct;
            await Broadcast("updateStatus");
        }
        lock (_g)
        {
            if (_updOutcome is "checksum" or "elevationCancelled") { _updState = "available"; _updError = _updOutcome; _updProgress = -1; }
            else _updState = "installing";
        }
        await Broadcast("updateStatus");
    }

    JsonObject UpdateResult() => new()
    {
        ["state"] = _updState,
        ["current"] = "0.1.0",
        ["latest"] = _updState is "idle" or "checking" or "upToDate" or "error" ? "" : "9.9.9",
        ["notesUrl"] = "https://github.com/sinmentis/traytray/releases/latest",
        ["progress"] = _updProgress,
        ["error"] = _updError,
        ["detail"] = _updError.Length > 0 ? "simulated " + _updError + " failure" : "",
        ["needsElevation"] = false,
    };

    // ---------------- payloads ----------------

    JsonObject State()
    {
        var shellOk = _shellState is "ok" or "degraded";
        var copies = _enabled && shellOk
            ? Monitors.Where(m => m.Connected && !m.Primary && _trayMonitors.Contains(m.Id)).ToList()
            : [];
        var primaryHidden = _enabled && shellOk && _hidePrimary && copies.Count > 0;
        var notes = new JsonArray();
        if (_enabled && _hidePrimary && copies.Count == 0) notes.Add("primary tray kept: no usable tray copy");
        foreach (var m in Monitors.Where(m => !m.Connected && _trayMonitors.Contains(m.Id)))
            notes.Add($"monitor {m.Name} is disconnected; its tray returns on reconnect");
        if (_enabled && !shellOk) notes.Add("shell hook refused; native layout in use");

        var mons = new JsonArray();
        foreach (var m in Monitors)
        {
            mons.Add(new JsonObject
            {
                ["id"] = m.Id, ["index"] = m.Index, ["name"] = m.Name, ["connected"] = m.Connected, ["primary"] = m.Primary,
                ["rect"] = m.Rect is null ? null : new JsonArray(m.Rect.Select(v => (JsonNode)v).ToArray()),
                ["dpi"] = m.Dpi,
                ["configuredTray"] = m.Primary ? !_hidePrimary : _trayMonitors.Contains(m.Id),
                ["effectiveTray"] = m.Primary ? (m.Connected && !primaryHidden) : copies.Contains(m),
            });
        }
        // Configured ids we have never seen (e.g. from another machine) still appear, disconnected.
        foreach (var id in _trayMonitors.Where(id => Monitors.All(m => m.Id != id)))
            mons.Add(new JsonObject { ["id"] = id, ["index"] = 0, ["name"] = "", ["connected"] = false, ["primary"] = false, ["rect"] = null, ["configuredTray"] = true, ["effectiveTray"] = false });

        var explorerFeatures = new JsonArray();
        if (_enabled && shellOk) { explorerFeatures.Add("trayCopy"); explorerFeatures.Add("hidePrimary"); if (_pins != "off") explorerFeatures.Add("pinsAllTaskbars"); if (_pins == "separate") { explorerFeatures.Add("pinsSeparate"); explorerFeatures.Add("pinList"); } }
        var shHostFeatures = new JsonArray();
        if (_enabled && shellOk) { shHostFeatures.Add("quickSettings"); if (_winA) shHostFeatures.Add("winA"); }
        return new JsonObject
        {
            ["enabled"] = _enabled,
            ["monitors"] = mons,
            ["hidePrimaryTray"] = _hidePrimary,
            ["effective"] = new JsonObject { ["primaryHidden"] = primaryHidden, ["traysShown"] = copies.Count + (primaryHidden ? 0 : 1), ["notes"] = notes },
            ["shell"] = new JsonArray(
                new JsonObject { ["host"] = "explorer", ["pid"] = _enabled ? 4242 : 0, ["state"] = _enabled ? _shellState : "absent", ["features"] = explorerFeatures, ["reason"] = _enabled ? _shellReason : "" },
                new JsonObject { ["host"] = "shellhost", ["pid"] = _enabled ? 4343 : 0, ["state"] = _enabled ? (_shellState == "refused" ? "refused" : "ok") : "absent", ["features"] = shHostFeatures, ["reason"] = "" }),
            ["safety"] = new JsonObject { ["sentinel"] = false, ["breakerTripped"] = _breaker },
            ["version"] = "0.1.0-mock",
        };
    }

    JsonObject IconsResult()
    {
        var items = new JsonArray();
        foreach (var i in Icons)
            items.Add(new JsonObject
            {
                ["id"] = i.Id, ["name"] = i.Name, ["exe"] = i.Exe, ["publisher"] = i.Publisher, ["tooltip"] = i.Tooltip,
                ["iconPng"] = i.Png, ["state"] = i.State, ["manageable"] = i.Manageable, ["reason"] = i.Reason,
            });
        var m = Icons.Where(i => i.Manageable).ToList();
        return new JsonObject
        {
            ["showAll"] = _showAll,
            ["counts"] = new JsonObject
            {
                ["total"] = Icons.Count, ["promoted"] = m.Count(i => i.State == "promoted"),
                ["hidden"] = m.Count(i => i.State != "promoted"), ["unmanaged"] = Icons.Count - m.Count,
            },
            ["items"] = items,
        };
    }

    JsonObject SettingsResult() => new()
    {
        ["autostart"] = _autostart, ["winAFollowsCursor"] = _winA, ["taskbarPins"] = _pins, ["symbolsAllowDownload"] = _symbols,
        ["uiLanguage"] = _uiLanguage,
    };

    // ---------------- data sources ----------------

    void CannedMonitors()
    {
        Monitors.Add(new Mon { Id = @"\\?\DISPLAY#DEL41B8#mock-primary", Index = 1, Name = "DELL U2720Q", Primary = true, Rect = [0, 0, 3840, 2160], Dpi = 144 });
        Monitors.Add(new Mon { Id = @"\\?\DISPLAY#GSM5B7F#mock-left", Index = 2, Name = "LG 24MP88", Rect = [-1920, 540, 0, 1620], Dpi = 96 });
        Monitors.Add(new Mon { Id = @"\\?\DISPLAY#AUS27AF#mock-right", Index = 3, Name = "ASUS PA278", Rect = [3840, -400, 6400, 1040], Dpi = 96 });
        Monitors.Add(new Mon { Id = @"\\?\DISPLAY#SAM0F99#mock-tv", Index = 4, Name = "Samsung TV", Connected = false, Rect = null });
        _trayMonitors.Add(@"\\?\DISPLAY#SAM0F99#mock-tv");
    }

    void RealMonitors()
    {
        SetProcessDpiAwarenessContext(-4);
        var list = new List<Mon>();
        EnumDisplayMonitors(0, 0, (h, _, _, _) =>
        {
            var mi = new MONITORINFOEX { cbSize = Marshal.SizeOf<MONITORINFOEX>() };
            if (!GetMonitorInfo(h, ref mi)) return true;
            GetDpiForMonitor(h, 0, out var dx, out _);
            var dd = new DISPLAY_DEVICE { cb = Marshal.SizeOf<DISPLAY_DEVICE>() };
            var name = mi.szDevice;
            var id = @"\\?\mock#" + mi.szDevice;
            if (EnumDisplayDevices(mi.szDevice, 0, ref dd, 1))
            {
                name = dd.DeviceString;
                if (!string.IsNullOrEmpty(dd.DeviceID)) id = dd.DeviceID;
            }
            list.Add(new Mon
            {
                Id = id, Name = name, Primary = (mi.dwFlags & 1) != 0, Dpi = (int)dx,
                Rect = [mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right, mi.rcMonitor.bottom],
            });
            return true;
        }, 0);
        int idx = 1;
        foreach (var m in list.OrderByDescending(m => m.Primary).ThenBy(m => m.Rect![0])) { m.Index = idx++; Monitors.Add(m); }
    }

    void LoadIcons()
    {
        using var root = Registry.CurrentUser.OpenSubKey(@"Control Panel\NotifyIconSettings");
        foreach (var sub in root?.GetSubKeyNames() ?? [])
        {
            using var k = root!.OpenSubKey(sub);
            if (k is null) continue;
            var exe = k.GetValue("ExecutablePath") as string ?? "";
            var resolved = ResolveKnownFolder(exe);
            var promoted = k.GetValue("IsPromoted");
            var icon = new Icon
            {
                Id = sub, Exe = resolved, Tooltip = (k.GetValue("InitialTooltip") as string ?? "").Trim(),
                Png = k.GetValue("IconSnapshot") is byte[] b ? Convert.ToBase64String(b) : "",
                State = promoted is int v ? (v != 0 ? "promoted" : "hidden") : "undecided",
            };
            try
            {
                if (File.Exists(resolved))
                {
                    var fvi = System.Diagnostics.FileVersionInfo.GetVersionInfo(resolved);
                    icon.Name = fvi.FileDescription?.Trim() ?? "";
                    icon.Publisher = fvi.CompanyName?.Trim() ?? "";
                }
                else if (resolved.Length > 0)
                {
                    icon.Manageable = false;
                    icon.Reason = "app not installed anymore (stale Windows entry)";
                }
            }
            catch { }
            if (icon.Name.Length == 0) icon.Name = icon.Tooltip.Split('\n')[0];
            Icons.Add(icon);
        }
        Icons.Add(new Icon { Id = "system:network", Name = "Network / 网络", Manageable = false, Reason = "system icon, set in Windows Settings > Personalization > Taskbar", State = "promoted" });
        Icons.Add(new Icon { Id = "system:volume", Name = "Volume / 音量", Manageable = false, Reason = "system icon, set in Windows Settings > Personalization > Taskbar", State = "promoted" });
    }

    static string ResolveKnownFolder(string path)
    {
        var map = new Dictionary<string, Environment.SpecialFolder>(StringComparer.OrdinalIgnoreCase)
        {
            ["{6D809377-6AF0-444B-8957-A3773F02200E}"] = Environment.SpecialFolder.ProgramFiles,
            ["{7C5A40EF-A0FB-4BFC-874A-C0F2E0B9FA8E}"] = Environment.SpecialFolder.ProgramFilesX86,
            ["{F38BF404-1D43-42F2-9305-67DE0B28FC23}"] = Environment.SpecialFolder.Windows,
            ["{1AC14E77-02E7-4E5D-B744-2EB1AE5198B7}"] = Environment.SpecialFolder.System,
        };
        foreach (var (guid, folder) in map)
            if (path.StartsWith(guid, StringComparison.OrdinalIgnoreCase))
                return Environment.GetFolderPath(folder) + path[guid.Length..];
        return path;
    }

    // ---------------- interop ----------------

    delegate bool MonitorEnumProc(nint hMonitor, nint hdc, nint rect, nint data);
    [StructLayout(LayoutKind.Sequential)] struct RECT { public int left, top, right, bottom; }
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct MONITORINFOEX
    {
        public int cbSize; public RECT rcMonitor, rcWork; public uint dwFlags;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string szDevice;
    }
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct DISPLAY_DEVICE
    {
        public int cb;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string DeviceName;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string DeviceString;
        public uint StateFlags;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string DeviceID;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string DeviceKey;
    }
    [DllImport("user32.dll")] static extern bool EnumDisplayMonitors(nint hdc, nint clip, MonitorEnumProc proc, nint data);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern bool GetMonitorInfo(nint h, ref MONITORINFOEX mi);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern bool EnumDisplayDevices(string device, uint i, ref DISPLAY_DEVICE dd, uint flags);
    [DllImport("shcore.dll")] static extern int GetDpiForMonitor(nint h, int type, out uint x, out uint y);
    [DllImport("user32.dll")] static extern bool SetProcessDpiAwarenessContext(nint ctx);
}
