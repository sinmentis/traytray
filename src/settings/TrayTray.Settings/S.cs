using Microsoft.Windows.ApplicationModel.Resources;

namespace TrayTray.Settings;

/// <summary>Localized strings from Strings/&lt;lang&gt;/Resources.resw.</summary>
internal static class S
{
    private static ResourceLoader? _loader;

    public static string Get(string key)
    {
        try
        {
            _loader ??= new ResourceLoader();
            var s = _loader.GetString(key);
            return string.IsNullOrEmpty(s) ? key : s;
        }
        catch
        {
            return key;
        }
    }

    public static string F(string key, params object[] args) => string.Format(Get(key), args);
}
