using System.IO;
using System.Text.Json;
using System.Text.RegularExpressions;
using Microsoft.Win32;

namespace ZNative;

public static class GameScanner
{
    private static readonly HashSet<string> IgnoredSteamApps = ["228980"];

    public static List<Game> ScanAll()
    {
        var games = new List<Game>();
        Collect(games, () => ScanSteam(FindSteamPath()));
        Collect(games, () => ScanEpic(Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.CommonApplicationData),
            "Epic", "EpicGamesLauncher", "Data", "Manifests")));
        Collect(games, ScanGog);
        return games;
    }

    private static void Collect(List<Game> games, Func<List<Game>> scan)
    {
        try
        {
            games.AddRange(scan());
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or System.Security.SecurityException)
        {
        }
    }

    public static string? FindSteamPath()
    {
        using var key = Registry.CurrentUser.OpenSubKey(@"Software\Valve\Steam");
        return key?.GetValue("SteamPath") as string;
    }

    public static List<string> FindSteamLibraries(string? steamPath)
    {
        if (string.IsNullOrEmpty(steamPath) || !Directory.Exists(steamPath)) return [];
        var libraries = new List<string> { Path.GetFullPath(steamPath) };
        var index = Path.Combine(steamPath, "steamapps", "libraryfolders.vdf");
        if (File.Exists(index))
        {
            libraries.AddRange(ReadValues(File.ReadAllText(index), "path")
                .Where(path => Path.IsPathFullyQualified(path) && Directory.Exists(path)).Select(Path.GetFullPath));
        }
        return [.. libraries.Distinct(StringComparer.OrdinalIgnoreCase)];
    }

    public static List<Game> ScanSteam(string? steamPath)
    {
        var games = new Dictionary<string, Game>();
        foreach (var library in FindSteamLibraries(steamPath))
        {
            var folder = Path.Combine(library, "steamapps");
            if (!Directory.Exists(folder)) continue;
            foreach (var manifest in Directory.EnumerateFiles(folder, "appmanifest_*.acf"))
            {
                var text = File.ReadAllText(manifest);
                var id = ReadValues(text, "appid").FirstOrDefault();
                var name = ReadValues(text, "name").FirstOrDefault();
                if (string.IsNullOrEmpty(id) || !id.All(char.IsAsciiDigit) || string.IsNullOrEmpty(name)) continue;
                if (IgnoredSteamApps.Contains(id)) continue;
                games[id] = new Game
                {
                    Id = "steam:" + id,
                    Name = name,
                    Source = Sources.Steam,
                    Target = "steam://rungameid/" + id,
                    Cover = $"https://cdn.cloudflare.steamstatic.com/steam/apps/{id}/header.jpg"
                };
            }
        }
        return [.. games.Values];
    }

    public static IEnumerable<string> ReadValues(string text, string key) =>
        Regex.Matches(text, "\"" + Regex.Escape(key) + "\"\\s+\"((?:\\\\.|[^\"\\\\])*)\"", RegexOptions.IgnoreCase)
            .Select(match => Regex.Replace(match.Groups[1].Value, @"\\(.)", "$1"));

    public static List<Game> ScanEpic(string manifestFolder)
    {
        var games = new List<Game>();
        if (!Directory.Exists(manifestFolder)) return games;
        foreach (var file in Directory.EnumerateFiles(manifestFolder, "*.item"))
        {
            try
            {
                using var document = JsonDocument.Parse(File.ReadAllText(file));
                var root = document.RootElement;
                var app = ReadString(root, "AppName");
                var name = ReadString(root, "DisplayName");
                var main = ReadString(root, "MainGameAppName");
                if (app.Length == 0 || name.Length == 0) continue;
                if (main.Length > 0 && main != app) continue;
                if (ReadString(root, "LaunchExecutable").Length == 0) continue;
                games.Add(new Game
                {
                    Id = "epic:" + app,
                    Name = name,
                    Source = Sources.Epic,
                    Target = $"com.epicgames.launcher://apps/{Uri.EscapeDataString(app)}?action=launch&silent=true"
                });
            }
            catch (JsonException)
            {
            }
        }
        return games;
    }

    private static string ReadString(JsonElement element, string name) =>
        element.TryGetProperty(name, out var value) && value.ValueKind == JsonValueKind.String
            ? value.GetString() ?? ""
            : "";

    public static string? FindGogUninstaller(string id)
    {
        using var key = Registry.LocalMachine.OpenSubKey(@"SOFTWARE\WOW6432Node\GOG.com\Games\" + id);
        var command = (key?.GetValue("uninstallCommand") as string)?.Trim().Trim('"');
        return File.Exists(command) ? command : null;
    }

    private static List<Game> ScanGog()
    {
        var games = new List<Game>();
        using var root = Registry.LocalMachine.OpenSubKey(@"SOFTWARE\WOW6432Node\GOG.com\Games");
        if (root is null) return games;
        foreach (var id in root.GetSubKeyNames())
        {
            using var key = root.OpenSubKey(id);
            var name = key?.GetValue("gameName") as string;
            var exe = key?.GetValue("exe") as string;
            var parent = key?.GetValue("dependsOn") as string;
            if (string.IsNullOrEmpty(name) || !string.IsNullOrEmpty(parent) || !File.Exists(exe)) continue;
            games.Add(new Game
            {
                Id = "gog:" + id,
                Name = name,
                Source = Sources.Gog,
                Target = exe,
                WorkingDirectory = key?.GetValue("workingDir") as string ?? Path.GetDirectoryName(exe) ?? ""
            });
        }
        return games;
    }
}
