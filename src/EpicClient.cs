using System.Net.Http;
using System.Net.Http.Headers;
using System.Text;
using System.Text.Json;
using System.Windows;

namespace ZNative;

public sealed class EpicClient(string folder) : StoreClient(Sources.Epic, "epic", folder)
{
    private const string ClientId = "34a02cf8f4414e29b15921876da36f9a";
    private const string ClientSecret = "daafbccc737745039dffe53d94fc76cf";
    private const string UserAgent = "UELauncher/11.0.1-14907503+++Portal+Release-Live Windows/10.0.19041.1.256.64bit";
    private const string TokenUrl = "https://account-public-service-prod03.ol.epicgames.com/account/api/oauth/token";
    private const string LibraryUrl = "https://library-service.live.use1a.on.epicgames.com/library/api/public/items?includeMetadata=true";
    private const string CatalogUrl = "https://catalog-public-service-prod06.ol.epicgames.com/catalog/api/shared/namespace/";

    public const string LoginUrl = "https://www.epicgames.com/id/login?redirectUrl=https%3A%2F%2Fwww.epicgames.com" +
                                   "%2Fid%2Fapi%2Fredirect%3FclientId%3D" + ClientId + "%26responseType%3Dcode";

    private sealed record LibraryItem(string App, string Namespace, string Catalog);

    protected override async Task<SavedAccount?> RequestLoginAsync(Window owner)
    {
        var window = new WebLoginWindow(Name, LoginUrl) { Owner = owner, PageReader = ReadCode };
        if (window.ShowDialog() != true || window.Code is null) return null;
        var (account, _) = await TokenAsync(new() { ["grant_type"] = "authorization_code", ["code"] = window.Code });
        return account;
    }

    public static string? ReadCode(Uri page, string text)
    {
        if (page.Scheme != "https" || page.Host != "www.epicgames.com" || page.AbsolutePath != "/id/api/redirect")
            return null;
        var start = text.IndexOf('{');
        var end = text.LastIndexOf('}');
        if (start < 0 || end <= start) return null;
        try
        {
            using var document = JsonDocument.Parse(text[start..(end + 1)]);
            var code = Text(document.RootElement, "authorizationCode");
            return code.Length > 0 ? code : null;
        }
        catch (JsonException)
        {
            return null;
        }
    }

    private static async Task<(SavedAccount, string)> TokenAsync(Dictionary<string, string> form)
    {
        form["token_type"] = "eg1";
        var request = new HttpRequestMessage(HttpMethod.Post, TokenUrl) { Content = new FormUrlEncodedContent(form) };
        request.Headers.Authorization = new AuthenticationHeaderValue("Basic",
            Convert.ToBase64String(Encoding.ASCII.GetBytes(ClientId + ":" + ClientSecret)));
        request.Headers.TryAddWithoutValidation("User-Agent", UserAgent);
        using var document = await SendAsync(request, true);
        var root = document.RootElement;
        var name = Text(root, "displayName");
        return (new SavedAccount(name.Length > 0 ? name : "Epic", Text(root, "refresh_token"), Text(root, "account_id")),
            Text(root, "access_token"));
    }

    private static HttpRequestMessage Get(string url, string token)
    {
        var request = new HttpRequestMessage(HttpMethod.Get, url);
        request.Headers.Authorization = new AuthenticationHeaderValue("Bearer", token);
        request.Headers.TryAddWithoutValidation("User-Agent", UserAgent);
        return request;
    }

    protected override async Task<List<Game>> FetchGamesAsync(SavedAccount account, Action<SavedAccount> renew)
    {
        var (renewed, token) = await TokenAsync(new()
        {
            ["grant_type"] = "refresh_token",
            ["refresh_token"] = account.RefreshToken
        });
        renew(renewed);
        var items = new List<LibraryItem>();
        var cursor = "";
        while (true)
        {
            var url = cursor.Length == 0 ? LibraryUrl : LibraryUrl + "&cursor=" + Uri.EscapeDataString(cursor);
            using var page = await SendAsync(Get(url, token));
            items.AddRange(ReadLibrary(page.RootElement));
            var next = page.RootElement.TryGetProperty("responseMetadata", out var metadata) ? Text(metadata, "nextCursor") : "";
            if (next.Length == 0 || next == cursor) break;
            cursor = next;
        }
        using var slots = new SemaphoreSlim(8);
        var games = await Task.WhenAll(items.DistinctBy(item => item.App).Select(async item =>
        {
            await slots.WaitAsync();
            try
            {
                var url = $"{CatalogUrl}{Uri.EscapeDataString(item.Namespace)}/bulk/items?id={Uri.EscapeDataString(item.Catalog)}" +
                          "&includeMainGameDetails=true&country=FR&locale=fr";
                using var catalog = await SendAsync(Get(url, token));
                return catalog.RootElement.TryGetProperty(item.Catalog, out var data) ? ReadGame(item, data) : null;
            }
            catch (HttpRequestException)
            {
                return Games.FirstOrDefault(game => game.Id == "epic:" + item.App);
            }
            finally
            {
                slots.Release();
            }
        }));
        return [.. games.OfType<Game>()];
    }

    private static IEnumerable<LibraryItem> ReadLibrary(JsonElement root)
    {
        if (!root.TryGetProperty("records", out var records)) yield break;
        foreach (var record in records.EnumerateArray())
        {
            var item = new LibraryItem(Text(record, "appName"), Text(record, "namespace"), Text(record, "catalogItemId"));
            if (item.App is "" or "1" || item.Namespace is "" or "ue" || item.Catalog.Length == 0) continue;
            if (Text(record, "sandboxType") == "PRIVATE") continue;
            yield return item;
        }
    }

    private static Game? ReadGame(LibraryItem item, JsonElement data)
    {
        var title = Text(data, "title");
        if (title.Length == 0 || data.TryGetProperty("mainGameItem", out _)) return null;
        if (data.TryGetProperty("categories", out var categories) &&
            !categories.EnumerateArray().Any(category => Text(category, "path") is "games" or "applications"))
            return null;
        string? cover = null;
        if (data.TryGetProperty("keyImages", out var images))
        {
            var found = images.EnumerateArray().ToLookup(image => Text(image, "type"), image => Text(image, "url"));
            cover = new[] { "DieselGameBox", "DieselStoreFrontWide", "Thumbnail", "DieselGameBoxTall" }
                .SelectMany(type => found[type]).FirstOrDefault(url => url.StartsWith("https://", StringComparison.Ordinal));
        }
        var id = Uri.EscapeDataString($"{item.Namespace}:{item.Catalog}:{item.App}");
        return new Game
        {
            Id = "epic:" + item.App,
            Name = title,
            Source = Sources.Epic,
            Target = $"com.epicgames.launcher://apps/{id}?action=install",
            Cover = cover is null ? null : cover + "?w=480&resize=1",
            Installed = false
        };
    }

    public static bool Check()
    {
        using var library = JsonDocument.Parse("""{"records":[{"appName":"a","namespace":"n","catalogItemId":"c"},{"appName":"u","namespace":"ue","catalogItemId":"x"}]}""");
        using var data = JsonDocument.Parse("""{"title":"Jeu","categories":[{"path":"games"}],"keyImages":[{"type":"DieselGameBox","url":"https://i/x.jpg"}]}""");
        var items = ReadLibrary(library.RootElement).ToList();
        return items.Count == 1
            && ReadGame(items[0], data.RootElement) is { Installed: false, Name: "Jeu", Id: "epic:a" }
            && ReadCode(new Uri("https://www.epicgames.com/id/api/redirect?x=1"), """{"authorizationCode":"abc"}""") == "abc"
            && ReadCode(new Uri("https://www.epicgames.com.evil.test/id/api/redirect"), """{"authorizationCode":"abc"}""") is null;
    }
}
