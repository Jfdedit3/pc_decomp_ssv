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
            var install = new InstallWindow(SelfTest.SampleGames()[0], null);
            install.ShowSample();
            install.Show();
            await Task.Delay(1500);
            if (Environment.GetEnvironmentVariable("ZNATIVE_SHOTS") is { Length: > 0 } output)
            {
                Capture(window, Path.Combine(output, "main.jpg"));
                Capture(install, Path.Combine(output, "install.jpg"));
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
        steam += Environment.NewLine + await CheckInstallAsync();
        var epic = await CheckPageAsync("EPIC", EpicClient.LoginUrl);
        var gog = await CheckPageAsync("GOG", GogClient.LoginUrl("test"));
        return string.Join(Environment.NewLine, steam, epic, gog);
    }

    private static async Task<string> CheckInstallAsync()
    {
        var library = Path.Combine(Path.GetTempPath(), "z-native-library-" + Guid.NewGuid().ToString("N"));
        var step = "open";
        try
        {
            using var session = await SteamSession.OpenAsync();
            await session.LogOnAnonymousAsync();
            var installer = new SteamInstaller(session, library);
            step = "prepare";
            var plan = await Task.Run(() => installer.PrepareAsync(1007, CancellationToken.None));
            step = "download";
            var first = new InstallProgress();
            await Task.Run(() => installer.InstallAsync(plan, first, CancellationToken.None));
            var games = GameScanner.ScanSteam(library);
            var root = Path.Combine(library, "steamapps", "common", plan.Folder);
            var files = Directory.GetFiles(root, "*", SearchOption.AllDirectories);
            step = "resume";
            var second = new InstallProgress();
            await Task.Run(() => installer.InstallAsync(plan, second, CancellationToken.None));
            step = "repair";
            var largest = files.MaxBy(file => new FileInfo(file).Length)!;
            var before = Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(File.ReadAllBytes(largest)));
            using (var stream = File.OpenWrite(largest)) stream.Write(new byte[64]);
            var third = new InstallProgress();
            await Task.Run(() => installer.InstallAsync(plan, third, CancellationToken.None));
            var repaired = before == Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(File.ReadAllBytes(largest)));
            var keptMarker = installer.CanDelete(plan);
            step = "uninstall";
            SteamUninstaller.Remove(SteamUninstaller.Find(library, "1007")!);
            var removed = !Directory.Exists(root) && GameScanner.ScanSteam(library).Count == 0;
            var passed = removed && first.Done == first.Total && first.Downloaded > 0 && second.Downloaded == 0 && second.Done == second.Total
                && third.Downloaded > 0 && repaired && games.Count == 1 && !keptMarker;
            return $"INSTALL_{(passed ? "OK" : "FAIL")} {plan.Name} files={files.Length} size={plan.Size} first={first.Downloaded} " +
                   $"second={second.Downloaded} third={third.Downloaded} repaired={repaired} scanned={games.Count} removed={removed}";
        }
        catch (Exception e)
        {
            return $"INSTALL_FAIL {step} {e}".ReplaceLineEndings(" ");
        }
        finally
        {
            if (Directory.Exists(library)) Directory.Delete(library, true);
        }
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
