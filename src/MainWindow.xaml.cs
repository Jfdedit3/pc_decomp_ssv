using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using Microsoft.Win32;

namespace ZNative;

public partial class MainWindow : Window
{
    private readonly CustomLibrary library = new(CustomLibrary.DefaultFile);
    private List<Game> games = [];
    private bool refreshOnReturn;

    public int VisibleGameCount => GameList.Items.Count;

    public MainWindow() : this(null)
    {
    }

    public MainWindow(List<Game>? fixedGames)
    {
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
                await RefreshAsync();
            };
            return;
        }
        AccountList.ItemsSource = StoreAccounts.Read();
        games = fixedGames;
        ApplyFilter();
    }

    private async Task RefreshAsync()
    {
        RefreshButton.IsEnabled = false;
        try
        {
            AccountList.ItemsSource = await Task.Run(StoreAccounts.Read);
            games = await Task.Run(() => GameScanner.ScanAll().Concat(library.Load())
                .OrderBy(game => game.Name, StringComparer.CurrentCultureIgnoreCase).ToList());
            ApplyFilter();
        }
        finally
        {
            RefreshButton.IsEnabled = true;
        }
    }

    private void ApplyFilter()
    {
        var source = SourceFilter.SelectedItem as string ?? Sources.All;
        var text = Search.Text.Trim();
        var visible = games
            .Where(game => source == Sources.All || game.Source == source)
            .Where(game => game.Name.Contains(text, StringComparison.CurrentCultureIgnoreCase))
            .ToList();
        GameList.ItemsSource = visible;
        EmptyMessage.Visibility = visible.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
        EmptyMessage.Text = games.Count == 0
            ? "Aucun jeu trouvé. Installe un jeu avec Steam, Epic ou GOG, ou choisis un fichier .exe avec « Ajouter un jeu »."
            : "Aucun jeu ne correspond à ta recherche.";
    }

    private async void OnRefresh(object sender, RoutedEventArgs e) => await RefreshAsync();

    private void OnSearchChanged(object sender, TextChangedEventArgs e) => ApplyFilter();

    private void OnFilterChanged(object sender, SelectionChangedEventArgs e) => ApplyFilter();

    private async void OnAdd(object sender, RoutedEventArgs e)
    {
        var dialog = new OpenFileDialog { Title = "Choisir un jeu", Filter = "Jeux (*.exe)|*.exe" };
        if (dialog.ShowDialog(this) != true) return;
        var info = FileVersionInfo.GetVersionInfo(dialog.FileName);
        var name = string.IsNullOrWhiteSpace(info.ProductName)
            ? Path.GetFileNameWithoutExtension(dialog.FileName)
            : info.ProductName.Trim();
        library.Add(dialog.FileName, name);
        await RefreshAsync();
    }

    private async void OnRemove(object sender, RoutedEventArgs e)
    {
        if ((sender as FrameworkElement)?.DataContext is not Game game) return;
        library.Remove(game.Id);
        await RefreshAsync();
    }

    private void OnPlay(object sender, RoutedEventArgs e)
    {
        if ((sender as FrameworkElement)?.DataContext is Game game)
            Open(game.Name, game.Target, game.WorkingDirectory);
    }

    private void OnAccount(object sender, RoutedEventArgs e)
    {
        if ((sender as FrameworkElement)?.DataContext is not StoreAccount account) return;
        refreshOnReturn = true;
        Open(account.Name, account.Target, "");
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
