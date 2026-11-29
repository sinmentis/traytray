using System.IO.Pipes;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace TrayTray.Settings.Ipc;

public enum ConnectionStatus { Connecting, Connected, NotRunning }

public sealed class ControllerException(string code, string message) : Exception(message)
{
    public string Code { get; } = code;
}

/// <summary>
/// Client side of the controller pipe (docs/architecture.md): UTF-8, one JSON object per line,
/// requests carry an id, notifications have none. Reconnects automatically.
/// </summary>
public sealed class ControllerClient
{
    public static string PipeName =>
        Program.Arg("--pipe") is { Length: > 0 } p
            ? p
            : "TrayTray.Control." + System.Diagnostics.Process.GetCurrentProcess().SessionId;

    private readonly SynchronizationContext _ui;
    private readonly CancellationTokenSource _cts = new();
    private readonly SemaphoreSlim _writeLock = new(1, 1);
    private readonly Dictionary<int, TaskCompletionSource<JsonNode?>> _pending = new();
    private readonly object _gate = new();
    private NamedPipeClientStream? _pipe;
    private int _nextId;

    public ConnectionStatus Status { get; private set; } = ConnectionStatus.Connecting;

    /// <summary>Raised on the UI thread.</summary>
    public event Action<ConnectionStatus>? StatusChanged;
    /// <summary>Raised on the UI thread with (method, params).</summary>
    public event Action<string, JsonNode?>? Notification;

    public ControllerClient(SynchronizationContext ui)
    {
        _ui = ui;
    }

    public void Start() => _ = Task.Run(RunAsync);

    public void Stop()
    {
        _cts.Cancel();
        lock (_gate) _pipe?.Dispose();
    }

    private async Task RunAsync()
    {
        var token = _cts.Token;
        while (!token.IsCancellationRequested)
        {
            var pipe = new NamedPipeClientStream(".", PipeName, PipeDirection.InOut, PipeOptions.Asynchronous);
            try
            {
                await pipe.ConnectAsync(1000, token);
            }
            catch
            {
                await pipe.DisposeAsync();
                if (token.IsCancellationRequested) return;
                SetStatus(ConnectionStatus.NotRunning);
                try { await Task.Delay(1500, token); } catch { return; }
                continue;
            }

            lock (_gate) _pipe = pipe;
            SetStatus(ConnectionStatus.Connected);
            try { await ReadLoopAsync(pipe, token); } catch { }
            lock (_gate)
            {
                _pipe = null;
                foreach (var tcs in _pending.Values)
                    tcs.TrySetException(new ControllerException("disconnected", "Connection to TrayTray was lost."));
                _pending.Clear();
            }
            await pipe.DisposeAsync();
            if (token.IsCancellationRequested) return;
            SetStatus(ConnectionStatus.Connecting);
            try { await Task.Delay(500, token); } catch { return; }
        }
    }

    private async Task ReadLoopAsync(NamedPipeClientStream pipe, CancellationToken token)
    {
        using var reader = new StreamReader(pipe, new UTF8Encoding(false), false, 64 * 1024, leaveOpen: true);
        while (!token.IsCancellationRequested)
        {
            var line = await reader.ReadLineAsync(token);
            if (line is null) return;
            if (line.Length == 0) continue;
            JsonNode? msg;
            try { msg = JsonNode.Parse(line); } catch (JsonException) { continue; }
            if (msg is not JsonObject obj) continue;

            if (obj["id"] is JsonValue idv && idv.TryGetValue<int>(out var id))
            {
                TaskCompletionSource<JsonNode?>? tcs;
                lock (_gate) { _pending.Remove(id, out tcs); }
                if (tcs is null) continue;
                if (obj["error"] is JsonObject err)
                    tcs.TrySetException(new ControllerException(
                        err["code"]?.ToString() ?? "error", err["message"]?.ToString() ?? "Unknown error"));
                else
                    tcs.TrySetResult(obj["result"]?.DeepClone());
            }
            else if (obj["method"]?.ToString() is { } method)
            {
                var p = obj["params"]?.DeepClone();
                _ui.Post(_ => Notification?.Invoke(method, p), null);
            }
        }
    }

    public async Task<JsonNode?> CallAsync(string method, JsonObject? parameters = null, int timeoutMs = 10000)
    {
        NamedPipeClientStream? pipe;
        var tcs = new TaskCompletionSource<JsonNode?>(TaskCreationOptions.RunContinuationsAsynchronously);
        int id;
        lock (_gate)
        {
            pipe = _pipe;
            if (pipe is null)
                throw new ControllerException("notConnected", "TrayTray is not running.");
            id = ++_nextId;
            _pending[id] = tcs;
        }
        var request = new JsonObject
        {
            ["id"] = id,
            ["method"] = method,
            ["params"] = parameters ?? new JsonObject(),
        };
        var bytes = Encoding.UTF8.GetBytes(request.ToJsonString() + "\n");
        await _writeLock.WaitAsync();
        try
        {
            await pipe.WriteAsync(bytes);
            await pipe.FlushAsync();
        }
        catch (Exception ex)
        {
            lock (_gate) _pending.Remove(id);
            throw new ControllerException("disconnected", ex.Message);
        }
        finally { _writeLock.Release(); }

        using var timeout = new CancellationTokenSource(timeoutMs);
        using var reg = timeout.Token.Register(() =>
        {
            lock (_gate) _pending.Remove(id);
            tcs.TrySetException(new ControllerException("timeout", $"No answer to '{method}' in time."));
        });
        return await tcs.Task;
    }

    private void SetStatus(ConnectionStatus status)
    {
        if (Status == status) return;
        Status = status;
        _ui.Post(_ => StatusChanged?.Invoke(status), null);
    }
}
