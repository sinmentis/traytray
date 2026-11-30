using System.Text.Json.Nodes;

namespace TrayTray.Settings.Ipc;

/// <summary>
/// Holds the last state reported by the controller. The UI renders only from here;
/// every setter re-reads what the controller returns instead of assuming success.
/// All members are used on the UI thread.
/// </summary>
public sealed class ControllerService
{
    private readonly ControllerClient _client;

    public ControllerState? State { get; private set; }
    public IconList? Icons { get; private set; }
    public AppSettings? Settings { get; private set; }
    public UpdateStatus? Update { get; private set; }
    public ConnectionStatus Status => _client.Status;

    public event Action? StateUpdated;
    public event Action? IconsUpdated;
    public event Action? SettingsUpdated;
    public event Action? UpdateStatusUpdated;
    public event Action<ConnectionStatus>? StatusChanged;
    /// <summary>A request failed; the argument is a user-facing message.</summary>
    public event Action<string>? Error;

    public ControllerService(SynchronizationContext ui)
    {
        _client = new ControllerClient(ui);
        _client.StatusChanged += OnStatusChanged;
        _client.Notification += OnNotification;
    }

    public void Start() => _client.Start();
    public void Stop() => _client.Stop();

    private async void OnStatusChanged(ConnectionStatus status)
    {
        StatusChanged?.Invoke(status);
        if (status != ConnectionStatus.Connected) return;
        try
        {
            await _client.CallAsync("subscribe");
            ApplyState(await _client.CallAsync("getState"));
            ApplyIcons(await _client.CallAsync("getIcons"));
            ApplySettings(await _client.CallAsync("getSettings"));
        }
        catch (ControllerException ex) { Report(ex); }
        // Controllers without the updater report method_not_found; the update card then stays hidden.
        try { ApplyUpdate(await _client.CallAsync("getUpdateStatus")); }
        catch (ControllerException) { }
    }

    private async void OnNotification(string method, JsonNode? p)
    {
        try
        {
            switch (method)
            {
                case "stateChanged":
                    ApplyState(p?["monitors"] is not null ? p : await _client.CallAsync("getState"));
                    break;
                case "iconsChanged":
                    ApplyIcons(p?["items"] is not null ? p : await _client.CallAsync("getIcons"));
                    break;
                case "settingsChanged":
                    ApplySettings(p?["autostart"] is not null ? p : await _client.CallAsync("getSettings"));
                    break;
                case "updateStatus":
                    ApplyUpdate(p);
                    break;
            }
        }
        catch (ControllerException ex) { Report(ex); }
    }

    public Task SetLayout(IEnumerable<string> trayMonitors, bool hidePrimaryTray) =>
        StateCall("setLayout", new JsonObject
        {
            ["trayMonitors"] = new JsonArray(trayMonitors.Select(id => (JsonNode)JsonValue.Create(id)!).ToArray()),
            ["hidePrimaryTray"] = hidePrimaryTray,
        });

    public Task SetEnabled(bool enabled) => StateCall("setEnabled", new JsonObject { ["enabled"] = enabled });
    public Task RestoreNative() => StateCall("restoreNative");

    public async Task IdentifyMonitors()
    {
        try { await _client.CallAsync("identifyMonitors", new JsonObject { ["ms"] = 3000 }); }
        catch (ControllerException ex) { Report(ex); }
    }

    public Task SetIconPromoted(string id, bool promoted) =>
        IconsCall("setIconPromoted", new JsonObject { ["id"] = id, ["promoted"] = promoted });
    public Task SetShowAll(bool enabled) => IconsCall("setShowAll", new JsonObject { ["enabled"] = enabled });
    public Task RestoreIconPreferences() => IconsCall("restoreIconPreferences");

    public Task CheckForUpdates() => UpdateCall("checkUpdate");
    public Task InstallUpdate() => UpdateCall("installUpdate");

    private async Task UpdateCall(string method)
    {
        try { ApplyUpdate(await _client.CallAsync(method)); }
        catch (ControllerException ex)
        {
            Report(ex);
            try { ApplyUpdate(await _client.CallAsync("getUpdateStatus")); }
            catch (ControllerException) { UpdateStatusUpdated?.Invoke(); }
        }
    }

    public async Task SetSettings(AppSettings settings)
    {
        try
        {
            var r = await _client.CallAsync("setSettings", settings.ToJson());
            ApplySettings(r?["autostart"] is not null ? r : await _client.CallAsync("getSettings"));
        }
        catch (ControllerException ex) { Report(ex); await Resync(); }
    }

    private async Task StateCall(string method, JsonObject? p = null)
    {
        try
        {
            var r = await _client.CallAsync(method, p);
            ApplyState(r?["monitors"] is not null ? r : await _client.CallAsync("getState"));
        }
        catch (ControllerException ex) { Report(ex); await Resync(); }
    }

    private async Task IconsCall(string method, JsonObject? p = null)
    {
        try
        {
            var r = await _client.CallAsync(method, p);
            ApplyIcons(r?["items"] is not null ? r : await _client.CallAsync("getIcons"));
        }
        catch (ControllerException ex) { Report(ex); await Resync(); }
    }

    // After a failure, re-render from whatever the controller reports now (or the last known state).
    private async Task Resync()
    {
        try
        {
            ApplyState(await _client.CallAsync("getState"));
            ApplyIcons(await _client.CallAsync("getIcons"));
            ApplySettings(await _client.CallAsync("getSettings"));
        }
        catch (ControllerException)
        {
            StateUpdated?.Invoke();
            IconsUpdated?.Invoke();
            SettingsUpdated?.Invoke();
        }
    }

    private void ApplyState(JsonNode? n) { State = ControllerState.Parse(n); StateUpdated?.Invoke(); }

    private void ApplyIcons(JsonNode? n)
    {
        var icons = IconList.Parse(n);
        // Keep the last known show-all value if this payload does not carry it.
        if (icons.ShowAll is null && Icons?.ShowAll is { } prev) icons = icons with { ShowAll = prev };
        Icons = icons;
        IconsUpdated?.Invoke();
    }

    private void ApplySettings(JsonNode? n) { Settings = AppSettings.Parse(n); SettingsUpdated?.Invoke(); }

    private void ApplyUpdate(JsonNode? n)
    {
        if (n?["state"] is null) return;
        Update = UpdateStatus.Parse(n);
        UpdateStatusUpdated?.Invoke();
    }

    private void Report(ControllerException ex)
    {
        if (ex.Code is "notConnected" or "disconnected") return; // shown by the connection banner
        Error?.Invoke(ex.Message);
    }
}
