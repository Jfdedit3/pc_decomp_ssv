using System.Net.Http;
using System.Net.Http.Headers;
using System.Security.Cryptography;
using System.Text.Json;
using System.Windows;

namespace ZNative;

public sealed class GogClient(string folder) : StoreClient(Sources.Gog, "gog", folder)
{
    private const string ClientId = "46899977096215655";
    private const string ClientSecret = "9d85c43b1482497dbbce61f6e4aa173a433796eeae2ca8c5f6129f2dc4de46d9";
    private const string Redirect = "https://embed.gog.com/on_login_success?origin=client";

    public static string LoginUrl(string state) =>
        $"https://auth.gog.com/auth?client_id={ClientId}&redirect_uri={Uri.EscapeDataString(Redirect)}" +
        $"&response_type=code&layout=galaxy&state={state}";

    protected override async Task<SavedAccount?> RequestLoginAsync(Window owner)
    {
        var state = RandomNumberGenerator.GetHexString(32, true);
        var window = new WebLoginWindow(Name, LoginUrl(state))
        {
            Owner = owner,
            AddressReader = address => ReadCode(address, state)
        };
        if (window.ShowDialog() != true || window.Code is null) return null;
        var (account, token) = await TokenAsync("", $"&grant_type=authorization_code&code={Uri.EscapeDataString(window.Code)}" +
                                                    $"&redirect_uri={Uri.EscapeDataString(Redirect)}");
        try
        {
            using var user = await SendAsync(Get("https://embed.gog.com/userData.json", token));
            var name = Text(user.RootElement, "username");
            return name.Length > 0 ? account with { Name = name } : account;
        }
        catch (Exception e) when (e is HttpRequestException or JsonException or SessionExpiredException or TaskCanceledException)
        {
            return account;
        }
    }

    public static string? ReadCode(Uri address, string state)
    {
        if (address.Scheme != "https" || address.Host != "embed.gog.com" || address.AbsolutePath != "/on_login_success")
            return null;
        var values = address.Query.TrimStart('?').Split('&').Select(part => part.Split('=', 2))
            .Where(part => part.Length == 2).ToLookup(part => part[0], part => Uri.UnescapeDataString(part[1]));
        return values["state"].FirstOrDefault() == state ? values["code"].FirstOrDefault() : null;
    }

    private static async Task<(SavedAccount, string)> TokenAsync(string name, string arguments)
    {
        var url = $"https://auth.gog.com/token?client_id={ClientId}&client_secret={ClientSecret}{arguments}";
        using var document = await SendAsync(new HttpRequestMessage(HttpMethod.Get, url), true);
        var root = document.RootElement;
        return (new SavedAccount(name.Length > 0 ? name : "GOG", Text(root, "refresh_token"), Text(root, "user_id")),
            Text(root, "access_token"));
    }

    private static HttpRequestMessage Get(string url, string token)
    {
        var request = new HttpRequestMessage(HttpMethod.Get, url);
        request.Headers.Authorization = new AuthenticationHeaderValue("Bearer", token);
        request.Headers.Add("X-Requested-With", "XMLHttpRequest");
        request.Headers.TryAddWithoutValidation("User-Agent", "z-native/1.2");
        return request;
    }

    protected override async Task<List<Game>> FetchGamesAsync(SavedAccount account, Action<SavedAccount> renew)
    {
        var (renewed, token) = await TokenAsync(account.Name,
            "&grant_type=refresh_token&refresh_token=" + Uri.EscapeDataString(account.RefreshToken));
        renew(renewed);
        var games = new List<Game>();
        for (int page = 1, total = 1; page <= total; page++)
        {
            using var document = await SendAsync(Get(
                $"https://embed.gog.com/account/getFilteredProducts?mediaType=1&page={page}", token));
            games.AddRange(ReadPage(document.RootElement));
            total = document.RootElement.TryGetProperty("totalPages", out var count) ? count.GetInt32() : 1;
        }
        return games;
    }

    private static IEnumerable<Game> ReadPage(JsonElement root)
    {
        foreach (var product in root.GetProperty("products").EnumerateArray())
        {
            var id = Text(product, "id");
            var title = Text(product, "title");
            if (id.Length == 0 || !id.All(char.IsAsciiDigit) || title.Length == 0) continue;
            var image = Text(product, "image");
            yield return new Game
            {
                Id = "gog:" + id,
                Name = title,
                Source = Sources.Gog,
                Target = "goggalaxy://openGameView/" + id,
                Cover = image.StartsWith("//", StringComparison.Ordinal) ? $"https:{image}_392.jpg" : null,
                Installed = false
            };
        }
    }

    public static bool Check()
    {
        using var page = JsonDocument.Parse("""{"totalPages":1,"products":[{"id":12,"title":"Jeu","image":"//i.test/a"}]}""");
        return ReadPage(page.RootElement).ToList() is [{ Id: "gog:12", Cover: "https://i.test/a_392.jpg" }]
            && ReadCode(new Uri("https://embed.gog.com/on_login_success?origin=client&code=abc&state=s"), "s") == "abc"
            && ReadCode(new Uri("https://embed.gog.com/on_login_success?origin=client&code=abc&state=x"), "s") is null;
    }
}
