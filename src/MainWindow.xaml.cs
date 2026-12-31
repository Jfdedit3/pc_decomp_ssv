using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Net.Http;
using System.Windows;
using System.Windows.Controls;
using Microsoft.Win32;

namespace ZNative;

public partial class MainWindow : Window
{
    private readonly CustomLibrary library = new(CustomLibrary.DefaultFile);
    private readonly StoreClient[] stores;
    private List<Game> installed = [];
    private List<Game> games = [];
    private readonly Dictionary<string, InstallWindow> installs = [];
    private bool refreshOnReturn;

    public int VisibleGameCount => GameList.Items.Count;

    public MainWindow() : this(null, StoreClient.DefaultFolder)
    {
    }

    public MainWindow(List<Game>? fixedGames, string accountFolder)
    {
        stores = [new SteamStoreClient(accountFolder), new EpicClient(accountFolder), new GogClient(accountFolder)];
        InitializeComponent();
        SourceFilter.ItemsSource = Sources.Filters;
        SourceFilter.SelectedIndex = 0;
        if (fixedGames is null)
        {
            Loaded += async (_, _) => await RefreshAsync();
            Activated += async (_, _) =>
            {
                if (!refreshOnReturn) return;
                refreshOnReturn = false;
                await ScanAsync();
            };
            return;
        }
        ShowAccounts();
        games = fixedGames;
        ApplyFilter();
    }

    private async Task RefreshAsync()
    {
        RefreshButton.IsEnabled = false;
        try
        {
            await ScanAsync();
            await Task.WhenAll(stores.Select(RefreshStoreAsync));
        }
        finally
        {
            RefreshButton.IsEnabled = true;
        }
    }

    private async Task ScanAsync()
    {
        installed = await Task.Run(() => GameScanner.ScanAll().Concat(library.Load()).ToList());
        ShowLibrary();
    }

    private async Task RefreshStoreAsync(StoreClient store)
    {
        await store.RefreshAsync();
        ShowLibrary();
    }

    private void ShowLibrary()
    {
        games = Merge(installed, stores.SelectMany(store => store.Games));
        ShowAccounts();
        ApplyFilter();
    }

    public static List<Game> Merge(List<Game> installed, IEnumerable<Game> owned)
    {
        var known = owned.DistinctBy(game => game.Id).ToDictionary(game => game.Id);
        var local = installed.Select(game => game.Cover is null && known.TryGetValue(game.Id, out var match)
            ? game with { Cover = match.Cover }
            : game).ToList();
        var ids = local.Select(game => game.Id).ToHashSet();
        return [.. local.Concat(known.Values.Where(game => !ids.Contains(game.Id)))
            .OrderByDescending(game => game.Installed)
            .ThenBy(game => game.Name, StringComparer.CurrentCultureIgnoreCase)];
    }

    private void ShowAccounts() => AccountList.ItemsSource = stores.Select(store => new StoreAccount(
        store.Name,
        store.Problem ?? (store.Account is { } account ? "Connecté : " + account.Name : "Non connecté"),
        store.Account is null ? "Se connecter" : "Déconnexion")).ToList();

    private void ApplyFilter()
    {
        var source = SourceFilter.SelectedItem as string ?? Sources.All;
        var text = Search.Text.Trim();
        var visible = games
            .Where(game => source == Sources.All || game.Source == source)
            .Where(game => game.Installed || InstalledOnly.IsChecked != true)
            .Where(game => game.Name.Contains(text, StringComparison.CurrentCultureIgnoreCase))
            .ToList();
        GameList.ItemsSource = visible;
        EmptyMessage.Visibility = visible.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
        EmptyMessage.Text = games.Count == 0
            ? "Aucun jeu pour l'instant. Connecte-toi à Steam, Epic ou GOG, ou choisis un fichier .exe avec « Ajouter un jeu »."
            : "Aucun jeu ne correspond à ta recherche.";
    }

    private async void OnRefresh(object sender, RoutedEventArgs e) => await RefreshAsync();

    private void OnSearchChanged(object sender, TextChangedEventArgs e) => ApplyFilter();

    private void OnFilterChanged(object sender, SelectionChangedEventArgs e) => ApplyFilter();

    private void OnInstalledOnly(object sender, RoutedEventArgs e) => ApplyFilter();

    private async void OnAdd(object sender, RoutedEventArgs e)
    {
        var dialog = new OpenFileDialog { Title = "Choisir un jeu", Filter = "Jeux (*.exe)|*.exe" };
        if (dialog.ShowDialog(this) != true) return;
        var info = FileVersionInfo.GetVersionInfo(dialog.FileName);
        var name = string.IsNullOrWhiteSpace(info.ProductName)
            ? Path.GetFileNameWithoutExtension(dialog.FileName)
            : info.ProductName.Trim();
        library.Add(dialog.FileName, name);
        await ScanAsync();
    }

    private async void OnRemove(object sender, RoutedEventArgs e)
    {
        if ((sender as FrameworkElement)?.DataContext is not Game game) return;
        library.Remove(game.Id);
        await ScanAsync();
    }

    private async void OnPlay(object sender, RoutedEventArgs e)
    {
        if ((sender as FrameworkElement)?.DataContext is not Game game) return;
        if (!game.Installed && !Launchers.IsInstalled(game.Source))
        {
            var need = game.Source == Sources.Steam ? "lancer" : "installer";
            var answer = MessageBox.Show(this,
                $"Pour {need} {game.Name}, il faut l'application {game.Source} sur ce PC. Ouvrir sa page de téléchargement ?",
                "z-native", MessageBoxButton.YesNo, MessageBoxImage.Question);
            if (answer == MessageBoxResult.Yes) Open(game.Source, Launchers.DownloadPage(game.Source), "");
            return;
        }
        if (!game.Installed && game.Source == Sources.Steam)
        {
            StartInstall(game);
            return;
        }
        if (game.Installed && game.Source == Sources.Steam && SteamRestart.IsNeeded(game.Id["steam:".Length..]))
        {
            var answer = MessageBox.Show(this,
                $"Steam doit redémarrer pour reconnaître {game.Name}. Le redémarrer maintenant ? Ferme d'abord les jeux Steam ouverts.",
                "z-native", MessageBoxButton.YesNo, MessageBoxImage.Question);
            if (answer != MessageBoxResult.Yes) return;
            if (!await SteamRestart.CloseSteamAsync())
            {
                MessageBox.Show(this, "Steam ne s'est pas fermé. Ferme-le toi-même, puis clique de nouveau sur « Jouer ».",
                    "z-native", MessageBoxButton.OK, MessageBoxImage.Warning);
                return;
            }
        }
        refreshOnReturn |= !game.Installed;
        Open(game.Name, game.Target, game.WorkingDirectory);
    }

    private void StartInstall(Game game)
    {
        if (installs.TryGetValue(game.Id, out var existing))
        {
            existing.Activate();
            return;
        }
        if (stores[0].Account is not { } account)
        {
            MessageBox.Show(this, "Connecte-toi d'abord à Steam dans z-native.", "z-native", MessageBoxButton.OK, MessageBoxImage.Information);
            return;
        }
        var window = new InstallWindow(game, account) { Owner = this };
        installs[game.Id] = window;
        window.Installed += async () => await ScanAsync();
        window.Closed += (_, _) => installs.Remove(game.Id);
        window.Show();
    }

    protected override void OnClosing(CancelEventArgs e)
    {
        base.OnClosing(e);
        if (installs.Values.All(window => !window.IsRunning)) return;
        e.Cancel = MessageBox.Show(this, "Un jeu est en cours de téléchargement. Quitter quand même ? Tu pourras le reprendre plus tard.",
            "z-native", MessageBoxButton.YesNo, MessageBoxImage.Question) != MessageBoxResult.Yes;
        if (!e.Cancel) Application.Current.Shutdown();
    }

    private async void OnAccount(object sender, RoutedEventArgs e)
    {
        if ((sender as FrameworkElement)?.DataContext is not StoreAccount account) return;
        var store = stores.First(item => item.Name == account.Name);
        if (store.Account is not null)
        {
            var answer = MessageBox.Show(this, $"Déconnecter ton compte {store.Name} de z-native ?", "z-native",
                MessageBoxButton.YesNo, MessageBoxImage.Question);
            if (answer != MessageBoxResult.Yes) return;
            store.Logout();
            ShowLibrary();
            return;
        }
        try
        {
            if (!await store.LoginAsync(this)) return;
        }
        catch (Exception error) when (error is HttpRequestException or SessionExpiredException or TaskCanceledException
                                          or IOException or System.Text.Json.JsonException)
        {
            MessageBox.Show(this, $"La connexion à {store.Name} a échoué. Recommence dans un instant.", "z-native",
                MessageBoxButton.OK, MessageBoxImage.Warning);
            return;
        }
        ShowLibrary();
        await RefreshStoreAsync(store);
    }

    private void Open(string name, string target, string workingDirectory)
    {
        try
        {
            using var process = Process.Start(new ProcessStartInfo(target)
            {
                UseShellExecute = true,
                WorkingDirectory = workingDirectory
            });
        }
        catch (Win32Exception error) when (error.NativeErrorCode == 1223)
        {
        }
        catch (Win32Exception error)
        {
            MessageBox.Show(this, $"Impossible de lancer {name}.\n\n{error.Message}", "z-native",
                MessageBoxButton.OK, MessageBoxImage.Warning);
        }
    }
}
