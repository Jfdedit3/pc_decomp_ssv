using System.ComponentModel;
using System.IO;
using System.Net.Http;
using System.Windows;
using System.Windows.Threading;
using SteamKit2;

namespace ZNative;

public partial class InstallWindow : Window
{
    private sealed record LibraryChoice(string Path, string Label)
    {
        public override string ToString() => Label;
    }

    private readonly Game game;
    private readonly SavedAccount? account;
    private readonly CancellationTokenSource stop = new();
    private readonly DispatcherTimer timer = new() { Interval = TimeSpan.FromSeconds(1) };
    private InstallProgress progress = new();
    private SteamSession? session;
    private SteamInstallPlan? plan;
    private SteamInstaller? installer;
    private bool deleteFiles;
    private long lastDownloaded;
    private double speed;

    public bool IsRunning { get; private set; }
    public event Action? Installed;

    public InstallWindow(Game game, SavedAccount? account)
    {
        InitializeComponent();
        this.game = game;
        this.account = account;
        Title = "Installer " + game.Name;
        GameName.Text = game.Name;
        timer.Tick += (_, _) => ShowProgress();
        LibraryBox.ItemsSource = GameScanner.FindSteamLibraries(GameScanner.FindSteamPath()).Select(path =>
            new LibraryChoice(path, $"{path}  ({Sizes.Format(ReadFree(path))} libres)")).ToList();
        LibraryBox.SelectedIndex = 0;
        if (account is not null) Loaded += async (_, _) => await PrepareAsync();
        Closed += (_, _) =>
        {
            timer.Stop();
            stop.Cancel();
            if (!IsRunning) session?.Dispose();
        };
    }

    public void ShowSample()
    {
        SizeText.Text = "12,4 Go";
        progress = new InstallProgress { Total = 12_400_000_000 };
        progress.AddDownloaded(4_100_000_000);
        lastDownloaded = 4_050_000_000;
        Choice.Visibility = Visibility.Collapsed;
        Bar.Visibility = Visibility.Visible;
        StartButton.Visibility = Visibility.Collapsed;
        ShowProgress();
    }

    private static long ReadFree(string path)
    {
        try
        {
            return new DriveInfo(Path.GetPathRoot(path)!).AvailableFreeSpace;
        }
        catch (Exception e) when (e is IOException or ArgumentException or UnauthorizedAccessException)
        {
            return 0;
        }
    }

    private async Task PrepareAsync()
    {
        StartButton.IsEnabled = false;
        StartButton.Content = "Installer";
        Status.Text = "Récupération des informations du jeu…";
        try
        {
            session?.Dispose();
            session = await SteamSession.OpenAsync(stop.Token);
            await session.LogOnAsync(account!);
            var library = (LibraryBox.SelectedItem as LibraryChoice)?.Path ?? throw new IOException("Aucun dossier Steam trouvé.");
            var reader = new SteamInstaller(session, library);
            plan = await Task.Run(() => reader.PrepareAsync(uint.Parse(game.Id["steam:".Length..]), stop.Token));
            SizeText.Text = Sizes.Format(plan.Size);
            Status.Text = "";
        }
        catch (Exception e)
        {
            Fail(e);
        }
        StartButton.IsEnabled = true;
        if (stop.IsCancellationRequested) session?.Dispose();
    }

    private async void OnStart(object sender, RoutedEventArgs e)
    {
        if (plan is null)
        {
            await PrepareAsync();
            return;
        }
        if (LibraryBox.SelectedItem is not LibraryChoice choice) return;
        IsRunning = true;
        StartButton.Visibility = Visibility.Collapsed;
        Choice.Visibility = Visibility.Collapsed;
        Bar.Visibility = Visibility.Visible;
        CloseButton.Content = "Arrêter";
        progress = new InstallProgress();
        lastDownloaded = 0;
        speed = 0;
        timer.Start();
        installer = new SteamInstaller(session!, choice.Path);
        try
        {
            var current = progress;
            await Task.Run(() => installer.InstallAsync(plan, current, stop.Token));
            timer.Stop();
            Bar.Value = Bar.Maximum;
            Status.Text = "Installation terminée. Lance le jeu avec « Jouer » dans ta bibliothèque.";
            CloseButton.Content = "Fermer";
            IsRunning = false;
            session!.Dispose();
            Installed?.Invoke();
        }
        catch (Exception error)
        {
            timer.Stop();
            IsRunning = false;
            if (stop.IsCancellationRequested)
            {
                session!.Dispose();
                if (deleteFiles) await DeleteAsync();
                return;
            }
            plan = null;
            Choice.Visibility = Visibility.Visible;
            StartButton.Visibility = Visibility.Visible;
            StartButton.IsEnabled = true;
            CloseButton.Content = "Fermer";
            Fail(error);
        }
    }

    private async Task DeleteAsync()
    {
        try
        {
            await Task.Run(() => installer!.DeletePartial(plan!));
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            AppLog.Write("Suppression", e);
            MessageBox.Show("Certains fichiers n'ont pas pu être supprimés.", "z-native", MessageBoxButton.OK, MessageBoxImage.Warning);
        }
    }

    private void Fail(Exception error)
    {
        if (stop.IsCancellationRequested) return;
        AppLog.Write("Installation de " + game.Name, error);
        StartButton.Content = "Réessayer";
        Status.Text = error switch
        {
            SessionExpiredException => "Ta connexion Steam a expiré. Déconnecte-toi de Steam dans z-native, puis reconnecte-toi.",
            UnauthorizedAccessException => "Windows refuse l'écriture dans ce dossier. Choisis-en un autre ou ferme le programme qui l'utilise.",
            HttpRequestException or TimeoutException or OperationCanceledException or AsyncJobFailedException
                => "Le téléchargement a été interrompu. Vérifie ta connexion, puis réessaie : il reprendra où il en était.",
            _ => error.Message
        };
    }

    private void ShowProgress()
    {
        var downloaded = progress.Downloaded;
        speed = speed == 0 ? downloaded - lastDownloaded : speed * 0.7 + (downloaded - lastDownloaded) * 0.3;
        lastDownloaded = downloaded;
        if (progress.Total <= 0) return;
        Bar.Value = 1000.0 * progress.Done / progress.Total;
        var text = $"{100.0 * progress.Done / progress.Total:0} %  ·  {Sizes.Format(progress.Done)} sur {Sizes.Format(progress.Total)}";
        if (speed > 1000)
        {
            var left = TimeSpan.FromSeconds((progress.Total - progress.Done) / speed);
            text += $"  ·  {Sizes.Format((long)speed)}/s  ·  " +
                    (left.TotalHours >= 1 ? $"{(int)left.TotalHours} h {left.Minutes:00}" : $"{Math.Max(1, (int)left.TotalMinutes)} min");
        }
        Status.Text = text;
    }

    private void OnClose(object sender, RoutedEventArgs e) => Close();

    protected override void OnClosing(CancelEventArgs e)
    {
        base.OnClosing(e);
        if (e.Cancel || !IsRunning) return;
        if (!installer!.CanDelete(plan!))
        {
            e.Cancel = MessageBox.Show(this, "Arrêter le téléchargement ? Tu pourras le reprendre plus tard.", "z-native",
                MessageBoxButton.YesNo, MessageBoxImage.Question) != MessageBoxResult.Yes && IsRunning;
            return;
        }
        var answer = MessageBox.Show(this,
            "Le téléchargement va s'arrêter. Garder les fichiers déjà téléchargés pour reprendre plus tard ?",
            "z-native", MessageBoxButton.YesNoCancel, MessageBoxImage.Question);
        if (!IsRunning) return;
        e.Cancel = answer == MessageBoxResult.Cancel;
        deleteFiles = answer == MessageBoxResult.No;
    }
}
