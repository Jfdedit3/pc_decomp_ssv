using System.IO;
using System.Text.Json;
using System.Windows;
using Microsoft.Web.WebView2.Core;
using Microsoft.Web.WebView2.Wpf;

namespace ZNative;

public partial class WebLoginWindow : Window
{
    private readonly string start;

    public string? Code { get; private set; }
    public Func<Uri, string?>? AddressReader { get; init; }
    public Func<Uri, string, string?>? PageReader { get; init; }
    public event Action<bool, string>? PageLoaded;

    public WebLoginWindow(string store, string start)
    {
        InitializeComponent();
        this.start = start;
        Title = "Connexion à " + store;
        Browser.CreationProperties = new CoreWebView2CreationProperties
        {
            UserDataFolder = Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "z-native", "browser"),
            IsInPrivateModeEnabled = true
        };
        Loaded += async (_, _) => await OpenAsync();
        Closed += (_, _) => Browser.Dispose();
    }

    private async Task OpenAsync()
    {
        try
        {
            await Browser.EnsureCoreWebView2Async();
        }
        catch (WebView2RuntimeNotFoundException)
        {
            MessageBox.Show(this, "Il manque Microsoft Edge WebView2 sur ce PC. Installe-le depuis le site de Microsoft, puis recommence.",
                "z-native", MessageBoxButton.OK, MessageBoxImage.Warning);
            Close();
            return;
        }
        Browser.NavigationStarting += (_, args) =>
        {
            if (!Uri.TryCreate(args.Uri, UriKind.Absolute, out var address)) return;
            if (AddressReader?.Invoke(address) is not { Length: > 0 } code) return;
            args.Cancel = true;
            Complete(code);
        };
        Browser.SourceChanged += (_, _) => Address.Text = Browser.Source.Host;
        Browser.NavigationCompleted += async (_, args) =>
        {
            PageLoaded?.Invoke(args.IsSuccess, $"{Browser.Source.Host} {args.HttpStatusCode} {args.WebErrorStatus}");
            if (PageReader is null || Code is not null) return;
            var address = Browser.Source;
            var script = await Browser.ExecuteScriptAsync("document.body ? document.body.innerText : ''");
            if (PageReader(address, JsonSerializer.Deserialize<string>(script) ?? "") is { Length: > 0 } code) Complete(code);
        };
        Browser.CoreWebView2.Navigate(start);
    }

    private void Complete(string code)
    {
        if (Code is not null) return;
        Code = code;
        Dispatcher.BeginInvoke(() => DialogResult = true);
    }
}
