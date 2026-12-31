using System.IO;
using System.Security.Cryptography;
using System.Text.Json;

namespace ZNative;

public sealed record SavedAccount(string Name, string RefreshToken, string UserId = "", string AccessToken = "");

public sealed class SecretStore(string file)
{
    public SavedAccount? Load()
    {
        if (!File.Exists(file)) return null;
        try
        {
            var data = ProtectedData.Unprotect(File.ReadAllBytes(file), null, DataProtectionScope.CurrentUser);
            return JsonSerializer.Deserialize<SavedAccount>(data);
        }
        catch (Exception e) when (e is CryptographicException or JsonException or IOException)
        {
            return null;
        }
    }

    public void Save(SavedAccount account)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(file)!);
        var data = JsonSerializer.SerializeToUtf8Bytes(account);
        File.WriteAllBytes(file + ".tmp", ProtectedData.Protect(data, null, DataProtectionScope.CurrentUser));
        File.Move(file + ".tmp", file, true);
    }

    public void Clear() => File.Delete(file);
}
