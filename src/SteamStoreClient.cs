using System.IO;
using System.Security.Cryptography;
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

    public async Task<List<Game>> ReadGamesAsync(SavedAccount account)
    {
        Client.GetHandler<SteamUser>()!.LogOn(new SteamUser.LogOnDetails
        {
            Username = account.Name,
            AccessToken = account.RefreshToken,
            ShouldRememberPassword = true,
            LoginID = BitConverter.ToUInt32(RandomNumberGenerator.GetBytes(4))
        });
        var result = await loggedOn.Task.WaitAsync(TimeSpan.FromSeconds(30));
        if (result is EResult.InvalidPassword or EResult.AccessDenied or EResult.Expired or EResult.Revoked
            or EResult.InvalidSignature)
            throw new SessionExpiredException();
        if (result != EResult.OK) throw new IOException("Steam : " + result);
        var player = Client.GetHandler<SteamUnifiedMessages>()!.CreateService<Player>();
        var response = await player.GetOwnedGames(new CPlayer_GetOwnedGames_Request
        {
            steamid = Client.SteamID!.ConvertToUInt64(),
            include_appinfo = true,
            include_played_free_games = true
        });
        if (response.Result != EResult.OK) throw new IOException("Steam : " + response.Result);
        return [.. response.Body.games.Where(game => !string.IsNullOrEmpty(game.name)).Select(game => new Game
        {
            Id = "steam:" + game.appid,
            Name = game.name,
            Source = Sources.Steam,
            Target = "steam://install/" + game.appid,
            Cover = $"https://cdn.cloudflare.steamstatic.com/steam/apps/{game.appid}/header.jpg",
            Installed = false
        })];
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
        try
        {
            using var session = await SteamSession.OpenAsync();
            return await session.ReadGamesAsync(account);
        }
        catch (AsyncJobFailedException e)
        {
            throw new IOException(e.Message, e);
        }
    }
}
