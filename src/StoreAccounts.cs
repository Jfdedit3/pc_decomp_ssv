using System.IO;
using Microsoft.Win32;

namespace ZNative;

public sealed record StoreAccount(string Name, string Status, string Action);

public static class Launchers
{
    public static bool IsInstalled(string source)
    {
        var scheme = source switch
        {
            Sources.Steam => "steam",
            Sources.Epic => "com.epicgames.launcher",
            Sources.Gog => "goggalaxy",
            _ => ""
        };
        if (scheme.Length == 0) return true;
        using var key = Registry.ClassesRoot.OpenSubKey(scheme + @"\shell\open\command");
        return key is not null;
    }

    public static string DownloadPage(string source) => source switch
    {
        Sources.Steam => "https://store.steampowered.com/about/",
        Sources.Epic => "https://store.epicgames.com/download",
        _ => "https://www.gog.com/galaxy"
    };
}
