using System.IO;
using System.Net.Http;
using System.Security.Cryptography;
using System.Text.Json;
using System.Windows;
using SteamKit2;
using SteamKit2.Internal;

namespace ZNative;

public sealed class SteamSession : IDisposable
{
    private readonly TaskCompletionSource connected = new(TaskCreationOptions.RunContinuationsAsynchronously);
    private readonly TaskCompletionSource<EResult> loggedOn = new(TaskCreationOptions.RunContinuationsAsynchronously);
    private volatile bool disposed;

    public SteamSession()
    {
        var manager = new CallbackManager(Client);
        manager.Subscribe<SteamClient.ConnectedCallback>(_ => connected.TrySetResult());
        manager.Subscribe<SteamClient.DisconnectedCallback>(_ =>
        {
            connected.TrySetException(new IOException("Steam est injoignable."));
            loggedOn.TrySetException(new IOException("Steam a fermé la connexion."));
        });
        manager.Subscribe<SteamUser.LoggedOnCallback>(callback => loggedOn.TrySetResult(callback.Result));
        _ = loggedOn.Task.ContinueWith(task => task.Exception, TaskContinuationOptions.OnlyOnFaulted);
        _ = connected.Task.ContinueWith(task => task.Exception, TaskContinuationOptions.OnlyOnFaulted);
        _ = Task.Run(() =>
        {
            while (!disposed) manager.RunWaitCallbacks(TimeSpan.FromMilliseconds(500));
        });
    }

    public SteamClient Client { get; } = new();

    public static async Task<SteamSession> OpenAsync(CancellationToken cancellation = default)
    {
        for (var attempt = 1; ; attempt++)
        {
            var session = new SteamSession();
            try
            {
                session.Client.Connect();
                await session.connected.Task.WaitAsync(TimeSpan.FromSeconds(20), cancellation);
                return session;
            }
            catch (Exception e) when (attempt < 4 && e is IOException or TimeoutException)
            {
                session.Dispose();
            }
            catch
            {
                session.Dispose();
                throw;
            }
        }
    }

    public Task LogOnAsync(SavedAccount account)
    {
        Client.GetHandler<SteamUser>()!.LogOn(new SteamUser.LogOnDetails
        {
            Username = account.Name,
            AccessToken = account.RefreshToken,
            ShouldRememberPassword = true,
            LoginID = BitConverter.ToUInt32(RandomNumberGenerator.GetBytes(4))
        });
        return WaitLogOnAsync();
    }

    public Task LogOnAnonymousAsync()
    {
        Client.GetHandler<SteamUser>()!.LogOnAnonymous();
        return WaitLogOnAsync();
    }

    private async Task WaitLogOnAsync()
    {
        var result = await loggedOn.Task.WaitAsync(TimeSpan.FromSeconds(30));
        if (result is EResult.InvalidPassword or EResult.AccessDenied or EResult.Expired or EResult.Revoked
            or EResult.InvalidSignature)
            throw new SessionExpiredException();
        if (result != EResult.OK) throw new IOException("connexion " + result);
    }

    public async Task<List<Game>> ReadGamesAsync(ulong steamId)
    {
        var player = Client.GetHandler<SteamUnifiedMessages>()!.CreateService<Player>();
        var job = player.GetOwnedGames(new CPlayer_GetOwnedGames_Request
        {
            steamid = steamId,
            include_appinfo = true,
            include_played_free_games = true,
            include_free_sub = true,
            skip_unvetted_apps = false
        });
        job.Timeout = TimeSpan.FromSeconds(30);
        var response = await job;
        if (response.Result != EResult.OK) throw new IOException("liste " + response.Result);
        return [.. response.Body.games.Where(game => !string.IsNullOrEmpty(game.name))
            .Select(game => SteamStoreClient.Create(game.appid.ToString(), game.name))];
    }

    public void Dispose()
    {
        if (disposed) return;
        Client.Disconnect();
        disposed = true;
    }
}

public sealed class SteamStoreClient(string folder) : StoreClient(Sources.Steam, "steam", folder)
{
    protected override Task<SavedAccount?> RequestLoginAsync(Window owner)
    {
        var window = new SteamLoginWindow { Owner = owner };
        return Task.FromResult(window.ShowDialog() == true ? window.Account : null);
    }

    protected override async Task<List<Game>> FetchGamesAsync(SavedAccount account, Action<SavedAccount> renew)
    {
        Exception? failure = null;
        for (var attempt = 0; attempt < 3; attempt++)
        {
            if (attempt > 0) await Task.Delay(TimeSpan.FromSeconds(2 * attempt));
            try
            {
                using var session = await SteamSession.OpenAsync();
                await session.LogOnAsync(account);
                var steamId = session.Client.SteamID!;
                try
                {
                    return await session.ReadGamesAsync(steamId.ConvertToUInt64());
                }
                catch (Exception e) when (IsTransient(e))
                {
                    AppLog.Write("Steam, liste directe", e);
                    var token = await session.Client.Authentication.GenerateAccessTokenForAppAsync(steamId, account.RefreshToken);
                    return await ReadWebAsync(steamId.ConvertToUInt64().ToString(), token.AccessToken);
                }
            }
            catch (Exception e) when (IsTransient(e))
            {
                AppLog.Write("Steam, essai " + (attempt + 1), e);
                failure = e;
            }
        }
        if (ReadSteamId(account.AccessToken) is { } id) return await ReadWebAsync(id, account.AccessToken);
        throw new IOException(Describe(failure!), failure);
    }

    private static bool IsTransient(Exception e) => e is IOException or TimeoutException or OperationCanceledException
        or AsyncJobFailedException or HttpRequestException or JsonException or InvalidOperationException
        or SteamKit2.Authentication.AuthenticationException;

    private static string Describe(Exception e) => e switch
    {
        TimeoutException or OperationCanceledException => "Steam ne répond pas",
        SteamKit2.Authentication.AuthenticationException failure => "accès " + failure.Result,
        _ => e.Message
    };

    public static string? ReadSteamId(string token)
    {
        var parts = token.Split('.');
        if (parts.Length != 3) return null;
        try
        {
            var text = parts[1].Replace('-', '+').Replace('_', '/');
            using var document = JsonDocument.Parse(Convert.FromBase64String(text.PadRight((text.Length + 3) / 4 * 4, '=')));
            var id = Text(document.RootElement, "sub");
            return id.Length > 0 && id.All(char.IsAsciiDigit) ? id : null;
        }
        catch (Exception e) when (e is FormatException or JsonException)
        {
            return null;
        }
    }

    private static async Task<List<Game>> ReadWebAsync(string steamId, string token)
    {
        using var document = await SendAsync(new HttpRequestMessage(HttpMethod.Get,
            $"https://api.steampowered.com/IPlayerService/GetOwnedGames/v1/?access_token={Uri.EscapeDataString(token)}" +
            $"&steamid={steamId}&include_appinfo=1&include_played_free_games=1"));
        return ReadWeb(document.RootElement);
    }

    public static List<Game> ReadWeb(JsonElement root) =>
        root.TryGetProperty("response", out var response) && response.TryGetProperty("games", out var games)
            ? [.. games.EnumerateArray().Where(game => Text(game, "name").Length > 0)
                .Select(game => Create(Text(game, "appid"), Text(game, "name")))]
            : [];

    public static Game Create(string id, string name) => new()
    {
        Id = "steam:" + id,
        Name = name,
        Source = Sources.Steam,
        Target = "steam://install/" + id,
        Cover = $"https://cdn.cloudflare.steamstatic.com/steam/apps/{id}/header.jpg",
        Installed = false
    };

    public static bool Check()
    {
        using var web = JsonDocument.Parse("""{"response":{"game_count":1,"games":[{"appid":10,"name":"Jeu"}]}}""");
        var body = Convert.ToBase64String("""{"sub":"76561190000000001"}"""u8).TrimEnd('=');
        return ReadWeb(web.RootElement) is [{ Id: "steam:10", Installed: false }]
            && ReadSteamId($"a.{body}.c") == "76561190000000001"
            && ReadSteamId("") is null;
    }
}
