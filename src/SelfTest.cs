using System.IO;

namespace ZNative;

public static class SelfTest
{
    public static List<Game> SampleGames() =>
    [
        new() { Id = "steam:1", Name = "Jeu Steam", Source = Sources.Steam, Target = "steam://rungameid/1" },
        new() { Id = "custom:1", Name = "Jeu ajouté", Source = Sources.Custom, Target = @"C:\jeu.exe" },
        new() { Id = "epic:1", Name = "Jeu Epic à installer", Source = Sources.Epic, Target = "x", Installed = false }
    ];

    public static bool Run()
    {
        var root = Directory.CreateTempSubdirectory("z-native-test").FullName;
        try
        {
            var steam = Path.Combine(root, "steam");
            var second = Path.Combine(root, "second");
            var epic = Path.Combine(root, "epic");
            Directory.CreateDirectory(Path.Combine(steam, "steamapps"));
            Directory.CreateDirectory(Path.Combine(second, "steamapps"));
            Directory.CreateDirectory(epic);
            File.WriteAllText(Path.Combine(steam, "steamapps", "libraryfolders.vdf"),
                "\"libraryfolders\"\n{\n\"0\"\n{\n\"path\"\t\t\"" + second.Replace(@"\", @"\\") + "\"\n}\n}");
            File.WriteAllText(Path.Combine(steam, "steamapps", "appmanifest_10.acf"),
                "\"AppState\"\n{\n\"appid\"\t\"10\"\n\"name\"\t\"Un \\\"test\\\"\"\n}");
            File.WriteAllText(Path.Combine(steam, "steamapps", "appmanifest_228980.acf"),
                "\"AppState\"\n{\n\"appid\"\t\"228980\"\n\"name\"\t\"Redist\"\n}");
            File.WriteAllText(Path.Combine(second, "steamapps", "appmanifest_20.acf"),
                "\"AppState\"\n{\n\"appid\"\t\"20\"\n\"name\"\t\"Deux\"\n}");
            File.WriteAllText(Path.Combine(epic, "a.item"),
                "{\"AppName\":\"abc\",\"DisplayName\":\"Epic\",\"MainGameAppName\":\"abc\",\"LaunchExecutable\":\"a.exe\"}");
            File.WriteAllText(Path.Combine(epic, "b.item"),
                "{\"AppName\":\"dlc\",\"DisplayName\":\"DLC\",\"MainGameAppName\":\"abc\",\"LaunchExecutable\":\"\"}");
            File.WriteAllText(Path.Combine(epic, "c.item"), "{");

            var steamGames = GameScanner.ScanSteam(steam);
            var epicGames = GameScanner.ScanEpic(epic);
            var library = new CustomLibrary(Path.Combine(root, "data", "library.json"));
            library.Add(@"C:\Jeux\a.exe", "A");
            library.Add(@"C:\jeux\A.exe", "A2");
            var added = library.Load();
            library.Remove(added[0].Id);

            return steamGames.Select(game => game.Name).Order().SequenceEqual(new[] { "Deux", "Un \"test\"" }.Order())
                && epicGames is [{ Name: "Epic" }]
                && added is [{ Name: "A2" }]
                && library.Load().Count == 0
                && SteamStoreClient.Check()
                && EpicClient.Check()
                && GogClient.Check()
                && CheckSecrets(Path.Combine(root, "accounts", "a.bin"))
                && CheckMerge()
                && SteamUninstaller.Check(root);
        }
        finally
        {
            Directory.Delete(root, true);
        }
    }

    private static bool CheckSecrets(string file)
    {
        var store = new SecretStore(file);
        store.Save(new SavedAccount("Nom", "jeton-secret"));
        var hidden = !System.Text.Encoding.UTF8.GetString(File.ReadAllBytes(file)).Contains("jeton-secret");
        var loaded = store.Load();
        store.Clear();
        return hidden && loaded is { Name: "Nom", RefreshToken: "jeton-secret" } && store.Load() is null;
    }

    private static bool CheckMerge()
    {
        var owned = SampleGames().Select(game => game with { Installed = false, Cover = "https://i.test/c.jpg" });
        var merged = MainWindow.Merge([SampleGames()[0]], owned);
        return merged.Count == SampleGames().Count && merged[0] is { Installed: true, Id: "steam:1", Cover: not null };
    }
}
