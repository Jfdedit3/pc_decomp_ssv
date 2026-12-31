using System.IO;
using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;

namespace ZNative;

public partial class App : Application
{
    protected override void OnStartup(StartupEventArgs e)
    {
        base.OnStartup(e);
        if (e.Args.Contains("--selftest"))
        {
            RunSelfTest();
            return;
        }
        DispatcherUnhandledException += (_, args) =>
        {
            MessageBox.Show(args.Exception.Message, "z-native", MessageBoxButton.OK, MessageBoxImage.Error);
            args.Handled = true;
        };
        new MainWindow().Show();
    }

    private void RunSelfTest()
    {
        ShutdownMode = ShutdownMode.OnExplicitShutdown;
        DispatcherUnhandledException += (_, args) =>
        {
            args.Handled = true;
            Shutdown(3);
        };
        if (!SelfTest.Run())
        {
            Shutdown(2);
            return;
        }
        var folder = Path.Combine(Path.GetTempPath(), "z-native-test-" + Guid.NewGuid().ToString("N"));
        var window = new MainWindow(SelfTest.SampleGames(), folder);
        window.ContentRendered += (_, _) => Dispatcher.BeginInvoke(DispatcherPriority.ApplicationIdle, async () =>
        {
            var complete = window.VisibleGameCount == SelfTest.SampleGames().Count;
            var login = new SteamLoginWindow(false);
            login.DrawQr("https://example.com/exemple-de-code");
            login.Show();
            await Task.Delay(1500);
            if (Environment.GetEnvironmentVariable("ZNATIVE_SHOTS") is { Length: > 0 } output)
            {
                Capture(window, Path.Combine(output, "main.jpg"));
                Capture(login, Path.Combine(output, "steam.jpg"));
                await File.WriteAllTextAsync(Path.Combine(output, "online.txt"), await CheckOnlineAsync());
            }
            Shutdown(complete ? 0 : 4);
        });
        window.Show();
    }

    private static void Capture(Window window, string file)
    {
        var view = (FrameworkElement)window.Content;
        var width = (int)(view.ActualWidth + view.Margin.Left + view.Margin.Right);
        var height = (int)(view.ActualHeight + view.Margin.Top + view.Margin.Bottom);
        var visual = new DrawingVisual();
        using (var context = visual.RenderOpen())
        {
            context.DrawRectangle(window.Background, null, new Rect(0, 0, width, height));
            context.DrawRectangle(new VisualBrush(view) { Stretch = Stretch.None }, null,
                new Rect(view.Margin.Left, view.Margin.Top, view.ActualWidth, view.ActualHeight));
        }
        var bitmap = new RenderTargetBitmap(width, height, 96, 96, PixelFormats.Pbgra32);
        bitmap.Render(visual);
        var encoder = new JpegBitmapEncoder { QualityLevel = 75 };
        encoder.Frames.Add(BitmapFrame.Create(bitmap));
        using var stream = File.Create(file);
        encoder.Save(stream);
    }

    private static async Task<string> CheckOnlineAsync()
    {
        var steam = "STEAM_FAIL";
        try
        {
            using var session = await SteamSession.OpenAsync();
            var auth = await session.Client.Authentication.BeginAuthSessionViaQRAsync(new SteamKit2.Authentication.AuthSessionDetails());
            if (auth.ChallengeURL.StartsWith("https://s.team/", StringComparison.Ordinal)) steam = "STEAM_OK";
        }
        catch (Exception e)
        {
            steam += " " + e.GetType().Name + " " + e.Message;
        }
        try
        {
            using var session = await SteamSession.OpenAsync();
            await session.LogOnAnonymousAsync();
            steam += " LOGON_OK";
            var games = await session.ReadGamesAsync(76561197960435530);
            steam += " LIST_OK " + games.Count;
        }
        catch (Exception e)
        {
            steam += " LIST_FAIL " + e.ToString().ReplaceLineEndings(" ");
        }
        var epic = await CheckPageAsync("EPIC", EpicClient.LoginUrl);
        var gog = await CheckPageAsync("GOG", GogClient.LoginUrl("test"));
        return string.Join(Environment.NewLine, steam, epic, gog);
    }

    private static async Task<string> CheckPageAsync(string name, string url)
    {
        var loaded = new TaskCompletionSource<string>();
        var window = new WebLoginWindow(name, url);
        window.PageLoaded += (success, detail) => loaded.TrySetResult($"{name}_{(success ? "OK" : "FAIL")} {detail}");
        window.Show();
        try
        {
            return await loaded.Task.WaitAsync(TimeSpan.FromSeconds(40));
        }
        catch (TimeoutException)
        {
            return name + "_TIMEOUT";
        }
        finally
        {
            window.Close();
        }
    }
}
