using System.Windows;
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
        var window = new MainWindow(SelfTest.SampleGames());
        window.ContentRendered += (_, _) => Dispatcher.BeginInvoke(DispatcherPriority.ApplicationIdle,
            () => Shutdown(window.VisibleGameCount == SelfTest.SampleGames().Count ? 0 : 4));
        window.Show();
    }
}
