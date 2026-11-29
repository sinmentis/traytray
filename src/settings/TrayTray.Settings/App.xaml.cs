using Microsoft.UI.Xaml;
using System.Diagnostics;
using TrayTray.Settings.Ipc;

namespace TrayTray.Settings;

public partial class App : Application
{
    public static new App? Current => Application.Current as App;
    private MainWindow? _window;
    private ControllerService? _svc;
    private string? _tracePath;

    public App()
    {
        InitializeComponent();
        UnhandledException += (_, e) =>
        {
            // A settings UI should never take down the session over one failed handler: log and keep going.
            try
            {
                var dir = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "TrayTray");
                Directory.CreateDirectory(dir);
                File.AppendAllText(Path.Combine(dir, "settings-ui.log"), $"{DateTime.Now:O} {e.Exception}\n");
            }
            catch { }
            e.Handled = true;
        };
    }

    protected override void OnLaunched(LaunchActivatedEventArgs args)
    {
        _tracePath = Program.Arg("--trace") is { Length: > 0 } t ? t : null;

        _svc = new ControllerService(SynchronizationContext.Current!);
        _window = new MainWindow(_svc, Program.Arg("--page"));
        _window.Closed += (_, _) => _svc.Stop();
        _window.Activate();

        if (_tracePath is not null)
        {
            Trace("windowActivated");
            void OnRendering(object? s, object e)
            {
                Microsoft.UI.Xaml.Media.CompositionTarget.Rendering -= OnRendering;
                Trace("firstFrame");
            }
            Microsoft.UI.Xaml.Media.CompositionTarget.Rendering += OnRendering;
            void OnState()
            {
                _svc.StateUpdated -= OnState;
                _window.DispatcherQueue.TryEnqueue(Microsoft.UI.Dispatching.DispatcherQueuePriority.Low,
                    () => Trace("stateRendered"));
            }
            _svc.StateUpdated += OnState;
        }
        _svc.Start();
    }

    private void Trace(string what)
    {
        try
        {
            var ms = (DateTime.Now - Process.GetCurrentProcess().StartTime).TotalMilliseconds;
            File.AppendAllText(_tracePath!, $"{what} {ms:F0}\n");
        }
        catch { }
    }

    public void ActivateMainWindow()
    {
        _window?.DispatcherQueue.TryEnqueue(() => _window.BringToFront());
    }
}
