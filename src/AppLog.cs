using System.IO;

namespace ZNative;

public static class AppLog
{
    public static string DefaultFile => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "z-native", "journal.txt");

    public static void Write(string step, Exception error)
    {
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(DefaultFile)!);
            if (File.Exists(DefaultFile) && new FileInfo(DefaultFile).Length > 200_000) File.Delete(DefaultFile);
            var detail = "";
            for (var current = error; current is not null; current = current.InnerException)
                detail += $" | {current.GetType().Name}: {current.Message}";
            File.AppendAllText(DefaultFile, $"{DateTime.Now:yyyy-MM-dd HH:mm:ss} {step}{detail}{Environment.NewLine}");
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
        }
    }
}
