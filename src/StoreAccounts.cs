using System.IO;
using System.Text.RegularExpressions;
using Microsoft.Win32;

namespace ZNative;

public sealed record StoreAccount(string Name, string Status, string Action, string Target);

public static class StoreAccounts
{
    public static List<StoreAccount> Read() => [ReadSteam(), ReadEpic(), ReadGog()];

    private static StoreAccount ReadSteam()
    {
        var path = GameScanner.FindSteamPath();
        if (path is null || !File.Exists(Path.Combine(path, "steam.exe")))
            return Missing(Sources.Steam, "https://store.steampowered.com/about/");
        var user = ReadSteamUser(Path.Combine(path, "config", "loginusers.vdf"));
        return user is null
            ? new StoreAccount(Sources.Steam, "Aucun compte connecté", "Se connecter", "steam://open/main")
            : new StoreAccount(Sources.Steam, "Compte : " + user, "Ouvrir", "steam://open/main");
    }

    public static string? ReadSteamUser(string file)
    {
        try
        {
            if (!File.Exists(file)) return null;
            string? first = null;
            foreach (Match block in Regex.Matches(File.ReadAllText(file), "\"\\d{17}\"\\s*\\{([^}]*)\\}"))
            {
                var text = block.Groups[1].Value;
                var name = GameScanner.ReadValues(text, "PersonaName").FirstOrDefault();
                if (string.IsNullOrEmpty(name)) continue;
                if (GameScanner.ReadValues(text, "MostRecent").FirstOrDefault() == "1") return name;
                first ??= name;
            }
            return first;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            return null;
        }
    }

    private static StoreAccount ReadEpic()
    {
        using var key = Registry.ClassesRoot.OpenSubKey(@"com.epicgames.launcher\shell\open\command");
        return key is null
            ? Missing(Sources.Epic, "https://store.epicgames.com/download")
            : new StoreAccount(Sources.Epic, "Application installée", "Se connecter", "com.epicgames.launcher://store");
    }

    private static StoreAccount ReadGog()
    {
        using var client = Registry.LocalMachine.OpenSubKey(@"SOFTWARE\WOW6432Node\GOG.com\GalaxyClient");
        using var paths = client?.OpenSubKey("paths");
        if (paths?.GetValue("client") is string folder)
        {
            var exe = Path.Combine(folder, client?.GetValue("clientExecutable") as string ?? "GalaxyClient.exe");
            if (File.Exists(exe)) return new StoreAccount(Sources.Gog, "Application installée", "Se connecter", exe);
        }
        return Missing(Sources.Gog, "https://www.gog.com/galaxy");
    }

    private static StoreAccount Missing(string name, string page) =>
        new(name, "Application non installée", "Installer", page);
}
