using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml;
using Microsoft.Windows.AppLifecycle;
using System.Runtime.InteropServices;
using WinRT;

namespace TrayTray.Settings;

public static partial class Program
{
    /// <summary>Command line: [--page layout|icons|settings] [--lang en-US|zh-CN] [--pipe name] [--trace file]</summary>
    public static string Arg(string name)
    {
        var argv = Environment.GetCommandLineArgs();
        return argv.SkipWhile(a => !a.Equals(name, StringComparison.OrdinalIgnoreCase)).Skip(1).FirstOrDefault() ?? "";
    }

    [STAThread]
    private static int Main(string[] args)
    {
        ComWrappersSupport.InitializeComWrappers();
        if (RedirectToExistingInstance())
            return 0;

        if (Arg("--lang") is { Length: > 0 } lang)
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
}
