using System.IO;
using System.Windows;
using System.Windows.Media.Imaging;
using QRCoder;
using SteamKit2;
using SteamKit2.Authentication;

namespace ZNative;

public partial class SteamLoginWindow : Window, IAuthenticator
{
    private readonly CancellationTokenSource closing = new();
    private TaskCompletionSource<string>? pendingCode;

    public SavedAccount? Account { get; private set; }

    public SteamLoginWindow() : this(true)
    {
    }

    public SteamLoginWindow(bool connect)
    {
        InitializeComponent();
        if (connect) Loaded += async (_, _) => await ShowQrAsync();
        Closed += (_, _) =>
        {
            closing.Cancel();
            pendingCode?.TrySetCanceled();
        };
    }

    private async Task ShowQrAsync()
    {
        while (!closing.IsCancellationRequested)
        {
            try
            {
                using var session = await SteamSession.OpenAsync(closing.Token);
                var auth = await session.Client.Authentication.BeginAuthSessionViaQRAsync(new AuthSessionDetails
                {
                    DeviceFriendlyName = Environment.MachineName + " (z-native)",
                    IsPersistentSession = true
                });
                auth.ChallengeURLChanged = () => Dispatcher.BeginInvoke(() => DrawQr(auth.ChallengeURL));
                DrawQr(auth.ChallengeURL);
                Finish(await auth.PollingWaitForResultAsync(closing.Token));
                return;
            }
            catch (OperationCanceledException) when (closing.IsCancellationRequested)
            {
                return;
            }
            catch (Exception)
            {
                QrImage.Source = null;
                QrStatus.Text = "QR code indisponible, nouvel essai…";
            }
            try
            {
                await Task.Delay(3000, closing.Token);
            }
            catch (OperationCanceledException)
            {
                return;
            }
        }
    }

    public void DrawQr(string content)
    {
        using var generator = new QRCodeGenerator();
        using var data = generator.CreateQrCode(content, QRCodeGenerator.ECCLevel.L);
        using var code = new PngByteQRCode(data);
        using var stream = new MemoryStream(code.GetGraphic(8));
        var image = new BitmapImage();
        image.BeginInit();
        image.CacheOption = BitmapCacheOption.OnLoad;
        image.StreamSource = stream;
        image.EndInit();
        image.Freeze();
        QrStatus.Text = "";
        QrImage.Source = image;
    }

    private void Finish(AuthPollResult result)
    {
        if (closing.IsCancellationRequested || Account is not null) return;
        Account = new SavedAccount(result.AccountName, result.RefreshToken, "", result.AccessToken);
        DialogResult = true;
    }

    private async void OnLogin(object sender, RoutedEventArgs e)
    {
        var user = UserBox.Text.Trim();
        var password = PasswordBox.Password;
        if (user.Length == 0 || password.Length == 0)
        {
            Message.Text = "Entre ton nom de compte et ton mot de passe.";
            return;
        }
        LoginButton.IsEnabled = false;
        Message.Text = "Connexion…";
        try
        {
            using var session = await SteamSession.OpenAsync(closing.Token);
            var auth = await session.Client.Authentication.BeginAuthSessionViaCredentialsAsync(new AuthSessionDetails
            {
                Username = user,
                Password = password,
                DeviceFriendlyName = Environment.MachineName + " (z-native)",
                IsPersistentSession = true,
                Authenticator = this
            });
            Finish(await auth.PollingWaitForResultAsync(closing.Token));
        }
        catch (OperationCanceledException) when (closing.IsCancellationRequested)
        {
        }
        catch (Exception error)
        {
            PasswordBox.Clear();
            PasswordPanel.Visibility = Visibility.Visible;
            CodePanel.Visibility = Visibility.Collapsed;
            LoginButton.IsDefault = true;
            Message.Text = Explain(error);
        }
        finally
        {
            LoginButton.IsEnabled = true;
        }
    }

    private static string Explain(Exception error) => error switch
    {
        AuthenticationException { Result: EResult.InvalidPassword } => "Nom de compte ou mot de passe incorrect.",
        AuthenticationException { Result: EResult.RateLimitExceeded or EResult.AccountLoginDeniedThrottle }
            => "Trop d'essais. Attends un peu avant de recommencer.",
        AuthenticationException { Result: EResult.Expired or EResult.FileNotFound } => "La demande a expiré, recommence.",
        AuthenticationException failure => "Steam a refusé la connexion (" + failure.Result + ").",
        _ => "Steam est injoignable. Vérifie ta connexion et recommence."
    };

    private void OnCode(object sender, RoutedEventArgs e)
    {
        var code = CodeBox.Text.Trim();
        if (code.Length == 0) return;
        CodeButton.IsEnabled = false;
        Message.Text = "Vérification…";
        pendingCode?.TrySetResult(code);
    }

    private Task<string> AskCode(string hint, bool wrong) => Dispatcher.Invoke(() =>
    {
        pendingCode = new TaskCompletionSource<string>(TaskCreationOptions.RunContinuationsAsynchronously);
        if (closing.IsCancellationRequested) pendingCode.TrySetCanceled();
        PasswordPanel.Visibility = Visibility.Collapsed;
        CodePanel.Visibility = Visibility.Visible;
        CodeHint.Text = hint;
        CodeBox.Clear();
        CodeBox.Focus();
        CodeButton.IsEnabled = true;
        CodeButton.IsDefault = true;
        Message.Text = wrong ? "Code incorrect, recommence." : "";
        return pendingCode.Task;
    });

    public Task<string> GetDeviceCodeAsync(bool previousCodeWasIncorrect) =>
        AskCode("Entre le code affiché dans l'appli Steam.", previousCodeWasIncorrect);

    public Task<string> GetEmailCodeAsync(string email, bool previousCodeWasIncorrect) =>
        AskCode($"Entre le code envoyé à ton adresse e-mail ({email}).", previousCodeWasIncorrect);

    public Task<bool> AcceptDeviceConfirmationAsync() => Dispatcher.Invoke(() =>
    {
        Message.Text = "Ouvre l'appli Steam sur ton téléphone et accepte la connexion.";
        return Task.FromResult(true);
    });
}
