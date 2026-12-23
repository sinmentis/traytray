using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml;
using Microsoft.Windows.AppLifecycle;
using System.Runtime.InteropServices;
using WinRT;

namespace TrayTray.Settings;

public static partial class Program
{
    /// <summary>Command line: [--page layout|icons|settings] [--lang system|en-US|zh-CN|ja-JP|es-ES|de-DE] [--pipe name] [--trace file]</summary>
    public static string Arg(string name)
    {
        var argv = Environment.GetCommandLineArgs();
        return argv.SkipWhile(a => !a.Equals(name, StringComparison.OrdinalIgnoreCase)).Skip(1).FirstOrDefault() ?? "";
    }

    [STAThread]
    private static int Main(string[] args)
    {
        // Without the app's resource index every XAML load (x:Uid) fails with a fail-fast in
        // Microsoft.UI.Xaml.dll. That is a broken install; say so instead of crashing.
        var pri = Path.Combine(AppContext.BaseDirectory, "TrayTray.Settings.pri");
        if (!File.Exists(pri))
        {
            MessageBoxW(0, $"TrayTray Settings is incomplete: {pri} is missing. Please reinstall TrayTray.\n\nTrayTray 设置文件不完整：缺少 {pri}。请重新安装 TrayTray。",
                "TrayTray", 0x10);
            return 2;
        }

        ComWrappersSupport.InitializeComWrappers();
        if (RedirectToExistingInstance())
            return 0;

        var lang = Arg("--lang");
        if (lang.Length == 0) lang = AppLanguage.Load();
        if (lang != AppLanguage.System)
            Microsoft.Windows.Globalization.ApplicationLanguages.PrimaryLanguageOverride = lang;

        Application.Start(p =>
        {
            var context = new DispatcherQueueSynchronizationContext(DispatcherQueue.GetForCurrentThread());
            SynchronizationContext.SetSynchronizationContext(context);
            _ = new App();
        });
        return 0;
    }

    // Single instance per user: a second launch activates the existing window and exits.
    private static bool RedirectToExistingInstance()
    {
        var main = AppInstance.FindOrRegisterForKey("TrayTray.Settings");
        if (main.IsCurrent)
        {
            main.Activated += (_, _) => App.Current?.ActivateMainWindow();
            return false;
        }
        AllowSetForegroundWindow(main.ProcessId);
        var args = AppInstance.GetCurrent().GetActivatedEventArgs();
        var done = new ManualResetEventSlim();
        Task.Run(async () =>
        {
            try { await main.RedirectActivationToAsync(args); }
            catch { }
            finally { done.Set(); }
        });
        done.Wait(TimeSpan.FromSeconds(5));
        return true;
    }

    [LibraryImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static partial bool AllowSetForegroundWindow(uint pid);

    [LibraryImport("user32.dll", StringMarshalling = StringMarshalling.Utf16)]
    private static partial int MessageBoxW(nint hwnd, string text, string caption, uint type);
}
