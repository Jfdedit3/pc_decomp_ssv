using System.IO;

namespace ZNative;

public sealed record SteamInstallation(string Library, string AppId, string Folder)
{
    public string AppsFolder => Path.Combine(Library, "steamapps");
    public string Manifest => Path.Combine(AppsFolder, $"appmanifest_{AppId}.acf");
    public string Root => Path.Combine(AppsFolder, "common", Folder);
}

public static class SteamUninstaller
{
    public static SteamInstallation? Find(string? steamPath, string appId)
    {
        if (appId.Length == 0 || !appId.All(char.IsAsciiDigit)) return null;
        foreach (var library in GameScanner.FindSteamLibraries(steamPath))
        {
            var manifest = Path.Combine(library, "steamapps", $"appmanifest_{appId}.acf");
            if (!File.Exists(manifest)) continue;
            var folder = GameScanner.ReadValues(File.ReadAllText(manifest), "installdir").FirstOrDefault() ?? "";
            return new SteamInstallation(library, appId, SteamInstaller.CheckFolder(folder));
        }
        return null;
    }

    public static long Measure(SteamInstallation game) => Directory.Exists(game.Root)
        ? new DirectoryInfo(game.Root).EnumerateFiles("*", new EnumerationOptions
        {
            RecurseSubdirectories = true,
            IgnoreInaccessible = true,
            AttributesToSkip = FileAttributes.ReparsePoint
        }).Sum(file => file.Length)
        : 0;

    public static void Remove(SteamInstallation game)
    {
        var shared = Directory.EnumerateFiles(game.AppsFolder, "appmanifest_*.acf")
            .Where(file => !string.Equals(file, game.Manifest, StringComparison.OrdinalIgnoreCase))
            .SelectMany(file => GameScanner.ReadValues(File.ReadAllText(file), "installdir"))
            .Any(folder => string.Equals(folder, game.Folder, StringComparison.OrdinalIgnoreCase));
        string? trash = null;
        if (!shared && Directory.Exists(game.Root))
        {
            trash = Path.Combine(game.AppsFolder, "common", $"z-native-suppression-{game.AppId}-{Guid.NewGuid():N}");
            Directory.Move(game.Root, trash);
        }
        File.Delete(game.Manifest);
        File.Delete(SteamInstaller.ReadyMarker(game.Library, game.AppId));
        if (trash is not null) DeleteTree(trash);
    }

    private static void DeleteTree(string folder)
    {
        var info = new DirectoryInfo(folder);
        if (!info.Attributes.HasFlag(FileAttributes.ReparsePoint))
        {
            foreach (var file in info.EnumerateFiles("*", new EnumerationOptions
                     {
                         RecurseSubdirectories = true,
                         AttributesToSkip = FileAttributes.ReparsePoint
                     }))
            {
                if (file.IsReadOnly) file.IsReadOnly = false;
            }
            info.Delete(true);
            return;
        }
        info.Delete();
    }

    public static bool Check(string root)
    {
        var library = Path.Combine(root, "uninstall");
        var apps = Path.Combine(library, "steamapps");
        foreach (var folder in new[] { "Un", "Commun" })
        {
            Directory.CreateDirectory(Path.Combine(apps, "common", folder, "data"));
            File.WriteAllText(Path.Combine(apps, "common", folder, "data", "a.bin"), "12345");
        }
        File.SetAttributes(Path.Combine(apps, "common", "Un", "data", "a.bin"), FileAttributes.ReadOnly);
        void Write(string id, string folder) => File.WriteAllText(Path.Combine(apps, $"appmanifest_{id}.acf"),
            $"\"AppState\"\n{{\n\"appid\"\t\"{id}\"\n\"name\"\t\"Jeu\"\n\"installdir\"\t\"{folder}\"\n}}");
        Write("1", "Un");
        Write("2", "Commun");
        Write("3", "Commun");
        Write("4", "..");
        var first = Find(library, "1")!;
        var measured = Measure(first);
        using (File.Open(Path.Combine(first.Root, "data", "a.bin"), FileMode.Open, FileAccess.Read, FileShare.Read))
        {
            try
            {
                Remove(first);
                return false;
            }
            catch (IOException)
            {
                if (!File.Exists(first.Manifest) || !Directory.Exists(first.Root)) return false;
            }
        }
        Remove(first);
        Remove(Find(library, "2")!);
        var refused = false;
        try
        {
            Find(library, "4");
        }
        catch (IOException)
        {
            refused = true;
        }
        return measured == 5 && refused && !Directory.Exists(first.Root) && !File.Exists(first.Manifest)
            && File.Exists(Path.Combine(apps, "common", "Commun", "data", "a.bin"))
            && Directory.GetDirectories(Path.Combine(apps, "common")).Length == 1
            && Find(library, "2") is null && Find(library, "3") is not null;
    }
}
