using System.IO;
using System.Text.Json;

namespace ZNative;

public sealed class CustomLibrary(string file)
{
    public static string DefaultFile => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "z-native", "library.json");

    public List<Game> Load()
    {
        if (!File.Exists(file)) return [];
        try
        {
            return JsonSerializer.Deserialize<List<Game>>(File.ReadAllText(file)) ?? [];
        }
        catch (JsonException)
        {
            File.Copy(file, file + ".bak", true);
            return [];
        }
    }

    public void Add(string executable, string name)
    {
        var games = Load();
        games.RemoveAll(game => string.Equals(game.Target, executable, StringComparison.OrdinalIgnoreCase));
        games.Add(new Game
        {
            Id = "custom:" + executable.ToUpperInvariant(),
            Name = name,
            Source = Sources.Custom,
            Target = executable,
            WorkingDirectory = Path.GetDirectoryName(executable) ?? ""
        });
        Save(games);
    }

    public void Remove(string id)
    {
        var games = Load();
        games.RemoveAll(game => game.Id == id);
        Save(games);
    }

    private void Save(List<Game> games)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(file)!);
        var temporary = file + ".tmp";
        File.WriteAllText(temporary, JsonSerializer.Serialize(games));
        File.Move(temporary, file, true);
    }
}
