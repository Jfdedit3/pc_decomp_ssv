using System.IO;

namespace ZNative;

public static class SelfTest
{
    public static List<Game> SampleGames() =>
    [
        new() { Id = "steam:1", Name = "Jeu Steam", Source = Sources.Steam, Target = "steam://rungameid/1" },
        new() { Id = "custom:1", Name = "Jeu ajouté", Source = Sources.Custom, Target = @"C:\jeu.exe" }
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

            var users = Path.Combine(root, "loginusers.vdf");
            File.WriteAllText(users,
                "\"users\"\n{\n\"76561190000000001\"\n{\n\"PersonaName\"\t\"Ancien\"\n\"MostRecent\"\t\"0\"\n}\n" +
                "\"76561190000000002\"\n{\n\"PersonaName\"\t\"Actuel\"\n\"MostRecent\"\t\"1\"\n}\n}");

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
                && StoreAccounts.ReadSteamUser(users) == "Actuel"
                && StoreAccounts.ReadSteamUser(users + ".absent") is null
                && StoreAccounts.Read().Count == 3;
        }
        finally
        {
            Directory.Delete(root, true);
        }
    }
}
