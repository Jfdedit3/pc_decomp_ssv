using System.IO;
using System.Net;
using System.Net.Http;
using System.Text.Json;
using System.Windows;

namespace ZNative;

public sealed class SessionExpiredException : Exception;

public abstract class StoreClient
{
    protected static readonly HttpClient Http = new() { Timeout = TimeSpan.FromSeconds(30) };

    private readonly SecretStore secrets;
    private readonly string cacheFile;
    private int generation;

    protected StoreClient(string name, string key, string folder)
    {
        Name = name;
        secrets = new SecretStore(Path.Combine(folder, key + ".bin"));
        cacheFile = Path.Combine(folder, key + "-games.json");
        Account = secrets.Load();
        Games = Account is null ? [] : LoadCache();
    }

    public static string DefaultFolder => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "z-native", "accounts");

    public string Name { get; }
    public SavedAccount? Account { get; private set; }
    public List<Game> Games { get; private set; }
    public string? Problem { get; private set; }

    protected abstract Task<SavedAccount?> RequestLoginAsync(Window owner);

    protected abstract Task<List<Game>> FetchGamesAsync(SavedAccount account, Action<SavedAccount> renew);

    public async Task<bool> LoginAsync(Window owner)
    {
        var account = await RequestLoginAsync(owner);
        if (account is null) return false;
        generation++;
        Problem = null;
        Keep(account);
        return true;
    }

    public void Logout()
    {
        generation++;
        Account = null;
        Games = [];
        Problem = null;
        secrets.Clear();
        File.Delete(cacheFile);
    }

    public async Task RefreshAsync()
    {
        if (Account is not { } account) return;
        var started = generation;
        try
        {
            var games = await FetchGamesAsync(account, renewed =>
            {
                if (started == generation) Keep(renewed);
            });
            if (started != generation) return;
            Games = games;
            Problem = null;
            File.WriteAllText(cacheFile, JsonSerializer.Serialize(games));
        }
        catch (SessionExpiredException) when (started == generation)
        {
            Problem = "Session expirée, reconnecte-toi";
            secrets.Clear();
            Account = null;
        }
        catch (Exception e) when (e is HttpRequestException or IOException or JsonException or TaskCanceledException
                                      or TimeoutException or InvalidOperationException or KeyNotFoundException)
        {
            AppLog.Write(Name, e);
            if (started == generation) Problem = "Jeux indisponibles : " + e.Message;
        }
    }

    private void Keep(SavedAccount account)
    {
        Account = account;
        secrets.Save(account);
    }

    private List<Game> LoadCache()
    {
        try
        {
            return File.Exists(cacheFile)
                ? JsonSerializer.Deserialize<List<Game>>(File.ReadAllText(cacheFile)) ?? []
                : [];
        }
        catch (Exception e) when (e is JsonException or IOException)
        {
            return [];
        }
    }

    protected static async Task<JsonDocument> SendAsync(HttpRequestMessage request, bool login = false)
    {
        using (request)
        {
            using var response = await Http.SendAsync(request);
            if (response.StatusCode == HttpStatusCode.Unauthorized ||
                (login && response.StatusCode is HttpStatusCode.BadRequest or HttpStatusCode.Forbidden))
                throw new SessionExpiredException();
            response.EnsureSuccessStatusCode();
            return JsonDocument.Parse(await response.Content.ReadAsStringAsync());
        }
    }

    protected static string Text(JsonElement element, string name) =>
        element.ValueKind == JsonValueKind.Object && element.TryGetProperty(name, out var value)
            ? value.ValueKind switch
            {
                JsonValueKind.String => value.GetString() ?? "",
                JsonValueKind.Number => value.GetRawText(),
                _ => ""
            }
            : "";
}
