using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using System.Diagnostics;
using TrayTray.Settings.Ipc;
using TrayTray.Settings.Pages;

namespace TrayTray.Settings;

public sealed partial class MainWindow : Window
{
    private readonly ControllerService _svc;
    private readonly Dictionary<string, FrameworkElement> _pages = new();
    private readonly Button _startButton;

    public MainWindow(ControllerService svc, string startPage)
    {
        _svc = svc;
        InitializeComponent();
        Title = S.Get("AppTitle");
        AppTitleBar.Title = S.Get("AppTitle");
        ExtendsContentIntoTitleBar = true;
        SetTitleBar(AppTitleBar);
        AppWindow.TitleBar.PreferredHeightOption = TitleBarHeightOption.Tall;
        var iconPath = Path.Combine(AppContext.BaseDirectory, "TrayTray.ico");
        if (File.Exists(iconPath)) AppWindow.SetIcon(iconPath);

        var scale = GetDpiForWindow(WinRT.Interop.WindowNative.GetWindowHandle(this)) / 96.0;
        AppWindow.Resize(new Windows.Graphics.SizeInt32((int)(1040 * scale), (int)(760 * scale)));

        _startButton = new Button { Content = S.Get("StartController") };
        _startButton.Click += StartController_Click;

        _svc.StatusChanged += _ => UpdateConnectionBar();
        _svc.StateUpdated += UpdateConnectionBar;
        _svc.Error += msg =>
        {
            ErrorBar.Title = S.Get("RequestFailed");
            ErrorBar.Message = msg;
            ErrorBar.IsOpen = true;
        };
        UpdateConnectionBar();

        var item = Nav.MenuItems.OfType<NavigationViewItem>()
                       .FirstOrDefault(i => (string)i.Tag == startPage)
                   ?? (NavigationViewItem)Nav.MenuItems[0];
        Nav.SelectedItem = item;
    }

    public void BringToFront()
    {
        if (AppWindow.Presenter is OverlappedPresenter { State: OverlappedPresenterState.Minimized } p)
            p.Restore();
        Activate();
        SetForegroundWindow(WinRT.Interop.WindowNative.GetWindowHandle(this));
    }

    private void Nav_SelectionChanged(NavigationView sender, NavigationViewSelectionChangedEventArgs args)
    {
        if (args.SelectedItem is not NavigationViewItem { Tag: string tag }) return;
        if (!_pages.TryGetValue(tag, out var page))
        {
            page = tag switch
            {
                "icons" => new IconsPage(_svc),
                "settings" => new SettingsPage(_svc),
                _ => new LayoutPage(_svc),
            };
            _pages[tag] = page;
        }
        PageHost.Content = page;
        PageScroller.ChangeView(null, 0, null, true);
    }

    private void UpdateConnectionBar()
    {
        var connected = _svc.Status == ConnectionStatus.Connected;
        PageHost.IsEnabled = connected && _svc.State is not null;
        ConnectionBar.ActionButton = null;
        switch (_svc.Status)
        {
            case ConnectionStatus.Connected:
                ConnectionBar.IsOpen = false;
                break;
            case ConnectionStatus.Connecting:
                ConnectionBar.Severity = InfoBarSeverity.Informational;
                ConnectionBar.Title = S.Get("Conn_Connecting");
                ConnectionBar.Message = "";
                ConnectionBar.IsOpen = true;
                break;
            case ConnectionStatus.NotRunning:
                ConnectionBar.Severity = InfoBarSeverity.Warning;
                ConnectionBar.Title = S.Get("Conn_NotRunning");
                if (File.Exists(ControllerPath))
                {
                    ConnectionBar.Message = S.Get("Conn_NotRunningHint");
                    ConnectionBar.ActionButton = _startButton;
                }
                else
                {
                    ConnectionBar.Message = S.F("Conn_ControllerMissing", ControllerPath);
                }
                ConnectionBar.IsOpen = true;
                break;
        }
        if (connected) ErrorBar.IsOpen = ErrorBar.IsOpen && _svc.State is not null;
    }

    private static string ControllerPath => Path.Combine(AppContext.BaseDirectory, "traytray.exe");

    private void StartController_Click(object sender, RoutedEventArgs e)
    {
        try
        {
            Process.Start(new ProcessStartInfo(ControllerPath)
            {
                UseShellExecute = true,
                WorkingDirectory = AppContext.BaseDirectory,
            });
            ConnectionBar.Severity = InfoBarSeverity.Informational;
            ConnectionBar.Title = S.Get("Conn_Starting");
            ConnectionBar.Message = "";
            ConnectionBar.ActionButton = null;
        }
        catch (Exception ex)
        {
            ErrorBar.Title = S.Get("StartControllerFailed");
            ErrorBar.Message = ex.Message;
            ErrorBar.IsOpen = true;
        }
    }

    [System.Runtime.InteropServices.DllImport("user32.dll")]
    private static extern uint GetDpiForWindow(nint hwnd);

    [System.Runtime.InteropServices.DllImport("user32.dll")]
    private static extern bool SetForegroundWindow(nint hwnd);
}
