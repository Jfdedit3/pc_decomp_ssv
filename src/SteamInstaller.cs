using System.Collections.Concurrent;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Net;
using System.Net.Http;
using System.Text;
using Microsoft.Win32.SafeHandles;
using SteamKit2;
using Cdn = SteamKit2.CDN;

namespace ZNative;

public sealed record SteamDepot(uint Id, uint AppId, uint DlcAppId, byte[] Key, DepotManifest Manifest);

public sealed record SteamInstallPlan(
    uint AppId, string Name, string Folder, uint BuildId, string Language, ulong Owner,
    List<SteamDepot> Depots, Dictionary<uint, uint> SharedDepots)
{
    public long Size => Depots.Sum(depot => (long)depot.Manifest.TotalUncompressedSize);
}

public sealed class InstallProgress
{
    private long done;
    private long downloaded;

    public long Total { get; set; }
    public long Done => Interlocked.Read(ref done);
    public long Downloaded => Interlocked.Read(ref downloaded);

    public void AddKept(long bytes) => Interlocked.Add(ref done, bytes);

    public void AddDownloaded(long bytes)
    {
        Interlocked.Add(ref done, bytes);
        Interlocked.Add(ref downloaded, bytes);
    }
}

public sealed class SteamInstaller(SteamSession session, string library)
{
    private static readonly Dictionary<string, string> Languages = new()
    {
        ["fr"] = "french", ["de"] = "german", ["es"] = "spanish", ["it"] = "italian", ["pt"] = "portuguese",
        ["nl"] = "dutch", ["pl"] = "polish", ["ru"] = "russian", ["tr"] = "turkish", ["ja"] = "japanese"
    };

    private readonly SteamApps apps = session.Client.GetHandler<SteamApps>()!;
    private readonly SteamContent content = session.Client.GetHandler<SteamContent>()!;
    private readonly ConcurrentDictionary<(uint, string), Task<string>> tokens = new();
    private int serverIndex;

    private string AppsFolder => Path.Combine(library, "steamapps");

    public static string ReadyMarker(string library, string appId) =>
        Path.Combine(library, "steamapps", $"z-native-{appId}.ready");

    private string PartialMarker(uint appId) => Path.Combine(AppsFolder, $"z-native-{appId}.partial");

    public async Task<SteamInstallPlan> PrepareAsync(uint appId, CancellationToken cancellation)
    {
        var info = await ReadAppAsync(appId, cancellation);
        var folder = CheckFolder(info["config"]["installdir"].AsString() ?? "");
        var name = info["common"]["name"].AsString() ?? folder;
        var depots = info["depots"];
        var candidates = depots.Children.Where(depot => uint.TryParse(depot.Name, out _) && IsForThisPc(depot)).ToList();
        var language = PickLanguage(candidates);
        using var cdn = new Cdn.Client(session.Client);
        var servers = await ReadServersAsync(appId, cancellation);
        var plan = new List<SteamDepot>();
        var shared = new Dictionary<uint, uint>();
        foreach (var depot in candidates)
        {
            var wanted = depot["config"]["language"].AsString();
            if (!string.IsNullOrEmpty(wanted) && wanted != language) continue;
            var id = uint.Parse(depot.Name!, CultureInfo.InvariantCulture);
            var source = depot["depotfromapp"].AsUnsignedInteger(appId);
            if (depot["sharedinstall"].AsBoolean() || source == 228980)
            {
                shared[id] = source;
                continue;
            }
            var section = depot;
            if (source != appId) section = (await ReadAppAsync(source, cancellation))["depots"][depot.Name!];
            var current = section["manifests"]["public"];
            var manifestId = current["gid"].AsUnsignedLong(current.AsUnsignedLong());
            if (manifestId == 0) continue;
            var key = await ReadKeyAsync(id, source, cancellation);
            if (key is null) continue;
            var manifest = await RetryAsync(async attempt =>
            {
                var code = await content.GetManifestRequestCode(id, source, manifestId, "public").WaitAsync(cancellation);
                if (code == 0) throw new IOException("Steam n'a pas donné accès aux fichiers du jeu.");
                var server = servers[attempt % servers.Count];
                return await UseServerAsync(id, server,
                    token => cdn.DownloadManifestAsync(id, manifestId, code, server, key, null, token), source);
            }, cancellation);
            plan.Add(new SteamDepot(id, source, depot["dlcappid"].AsUnsignedInteger(), key, manifest));
        }
        if (plan.Count == 0) throw new IOException("Ce jeu n'est pas téléchargeable sur Windows avec ton compte.");
        return new SteamInstallPlan(appId, name, folder, depots["branches"]["public"]["buildid"].AsUnsignedInteger(),
            language, session.Client.SteamID!.ConvertToUInt64(), plan, shared);
    }

    public async Task InstallAsync(SteamInstallPlan plan, InstallProgress progress, CancellationToken cancellation)
    {
        var root = Path.Combine(AppsFolder, "common", plan.Folder);
        if (!Directory.Exists(root))
        {
            Directory.CreateDirectory(AppsFolder);
            File.WriteAllText(PartialMarker(plan.AppId), plan.Folder);
        }
        Directory.CreateDirectory(root);
        var files = new Dictionary<string, (SteamDepot Depot, DepotManifest.FileData File)>(StringComparer.OrdinalIgnoreCase);
        foreach (var depot in plan.Depots)
        {
            foreach (var file in depot.Manifest.Files ?? [])
            {
                var path = Resolve(root, file.FileName);
                if (file.Flags.HasFlag(EDepotFileFlag.Directory)) Directory.CreateDirectory(path);
                else if (!file.Flags.HasFlag(EDepotFileFlag.Symlink)) files[path] = (depot, file);
            }
        }
        progress.Total = files.Values.Sum(item => (long)item.File.TotalSize);
        var present = files.Keys.Where(File.Exists).Sum(path => new FileInfo(path).Length);
        var free = new DriveInfo(Path.GetPathRoot(Path.GetFullPath(library))!).AvailableFreeSpace;
        if (free < progress.Total - present)
            throw new IOException($"Pas assez de place : il faut {Sizes.Format(progress.Total - present)}, il reste {Sizes.Format(free)}.");
        var servers = await ReadServersAsync(plan.AppId, cancellation);
        using var cdn = new Cdn.Client(session.Client);
        var open = new ConcurrentDictionary<TargetFile, byte>();
        try
        {
            await Parallel.ForEachAsync(ListChunks(files, open, progress, cancellation),
                new ParallelOptions { MaxDegreeOfParallelism = 12, CancellationToken = cancellation },
                async (job, stop) =>
                {
                    var data = await RetryAsync(async _ =>
                    {
                        var server = servers[(int)((uint)Interlocked.Increment(ref serverIndex) % servers.Count)];
                        var buffer = new byte[job.Chunk.UncompressedLength];
                        await UseServerAsync(job.Depot.Id, server, token => cdn.DownloadDepotChunkAsync(
                            job.Depot.Id, job.Chunk, server, buffer, job.Depot.Key, null, token), job.Depot.AppId);
                        return buffer;
                    }, stop);
                    await RandomAccess.WriteAsync(job.Target.Handle, data, (long)job.Chunk.Offset, stop);
                    progress.AddDownloaded(data.Length);
                    if (job.Target.Release()) open.TryRemove(job.Target, out var _);
                });
        }
        finally
        {
            foreach (var target in open.Keys) target.Handle.Dispose();
        }
        cancellation.ThrowIfCancellationRequested();
        WriteManifest(plan);
        File.WriteAllText(ReadyMarker(library, plan.AppId.ToString(CultureInfo.InvariantCulture)), "");
        File.Delete(PartialMarker(plan.AppId));
    }

    public bool CanDelete(SteamInstallPlan plan) => File.Exists(PartialMarker(plan.AppId));

    public void DeletePartial(SteamInstallPlan plan)
    {
        if (!CanDelete(plan)) return;
        var root = Path.Combine(AppsFolder, "common", CheckFolder(plan.Folder));
        if (Directory.Exists(root)) Directory.Delete(root, true);
        File.Delete(PartialMarker(plan.AppId));
    }

    private sealed class TargetFile(SafeFileHandle handle, int remaining)
    {
        public SafeFileHandle Handle { get; } = handle;

        public bool Release()
        {
            if (Interlocked.Decrement(ref remaining) > 0) return false;
            Handle.Dispose();
            return true;
        }
    }

    private sealed record ChunkJob(SteamDepot Depot, DepotManifest.ChunkData Chunk, TargetFile Target);

    private static IEnumerable<ChunkJob> ListChunks(
        Dictionary<string, (SteamDepot Depot, DepotManifest.FileData File)> files,
        ConcurrentDictionary<TargetFile, byte> open, InstallProgress progress, CancellationToken cancellation)
    {
        foreach (var (path, (depot, file)) in files)
        {
            cancellation.ThrowIfCancellationRequested();
            Directory.CreateDirectory(Path.GetDirectoryName(path)!);
            var existed = File.Exists(path);
            if (existed) File.SetAttributes(path, FileAttributes.Normal);
            var handle = File.OpenHandle(path, FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.Read, FileOptions.Asynchronous);
            List<DepotManifest.ChunkData> missing;
            try
            {
                missing = existed ? FindMissing(handle, file, progress, cancellation) : file.Chunks;
                if (RandomAccess.GetLength(handle) != (long)file.TotalSize) RandomAccess.SetLength(handle, (long)file.TotalSize);
            }
            catch
            {
                handle.Dispose();
                throw;
            }
            if (missing.Count == 0)
            {
                handle.Dispose();
                continue;
            }
            var target = new TargetFile(handle, missing.Count);
            open[target] = 0;
            foreach (var chunk in missing) yield return new ChunkJob(depot, chunk, target);
        }
    }

    private static List<DepotManifest.ChunkData> FindMissing(
        SafeFileHandle handle, DepotManifest.FileData file, InstallProgress progress, CancellationToken cancellation)
    {
        var missing = new List<DepotManifest.ChunkData>();
        var length = RandomAccess.GetLength(handle);
        foreach (var chunk in file.Chunks)
        {
            cancellation.ThrowIfCancellationRequested();
            var intact = false;
            if ((long)chunk.Offset + chunk.UncompressedLength <= length)
            {
                var buffer = new byte[chunk.UncompressedLength];
                var read = 0;
                while (read < buffer.Length)
                {
                    var count = RandomAccess.Read(handle, buffer.AsSpan(read), (long)chunk.Offset + read);
                    if (count == 0) break;
                    read += count;
                }
                intact = read == buffer.Length && Cdn.DepotChunk.AdlerHash(buffer) == chunk.Checksum;
            }
            if (intact) progress.AddKept(chunk.UncompressedLength);
            else missing.Add(chunk);
        }
        return missing;
    }

    private async Task<KeyValue> ReadAppAsync(uint appId, CancellationToken cancellation)
    {
        return await RetryAsync(async _ =>
        {
            var access = await apps.PICSGetAccessTokens(appId, null).ToTask().WaitAsync(cancellation);
            access.AppTokens.TryGetValue(appId, out var token);
            var result = await apps.PICSGetProductInfo(new SteamApps.PICSRequest(appId, token), null).ToTask().WaitAsync(cancellation);
            return result.Results?.Where(page => page.Apps.ContainsKey(appId)).Select(page => page.Apps[appId].KeyValues).FirstOrDefault()
                   ?? throw new IOException("Steam n'a pas donné les informations du jeu.");
        }, cancellation);
    }

    private Task<byte[]?> ReadKeyAsync(uint depot, uint app, CancellationToken cancellation) => RetryAsync(async _ =>
    {
        var result = await apps.GetDepotDecryptionKey(depot, app).ToTask().WaitAsync(cancellation);
        if (result.Result == EResult.OK) return result.DepotKey;
        if (result.Result is EResult.AccessDenied or EResult.Blocked or EResult.Fail) return null;
        throw new IOException("Accès au contenu refusé : " + result.Result);
    }, cancellation);

    private async Task<List<Cdn.Server>> ReadServersAsync(uint appId, CancellationToken cancellation)
    {
        var servers = await RetryAsync(async _ => await content.GetServersForSteamPipe().WaitAsync(cancellation), cancellation);
        var usable = servers.Where(server => server.Type is "SteamCache" or "CDN" && !server.SteamChinaOnly && !server.UseAsProxy)
            .Where(server => server.AllowedAppIds.Length == 0 || server.AllowedAppIds.Contains(appId))
            .OrderBy(server => server.WeightedLoad).Take(8).ToList();
        return usable.Count > 0 ? usable : throw new IOException("Aucun serveur de téléchargement Steam disponible.");
    }

    private async Task<T> UseServerAsync<T>(uint depot, Cdn.Server server, Func<string?, Task<T>> request, uint app)
    {
        var known = tokens.TryGetValue((depot, server.Host!), out var saved) && saved.IsCompletedSuccessfully ? saved.Result : null;
        try
        {
            return await request(known);
        }
        catch (HttpRequestException e) when (known is null && e is SteamKitWebRequestException { StatusCode: HttpStatusCode.Forbidden })
        {
            var token = await tokens.GetOrAdd((depot, server.Host!), async _ =>
            {
                var answer = await content.GetCDNAuthToken(app, depot, server.Host!);
                return answer.Result == EResult.OK ? answer.Token : throw new IOException("Serveur Steam : " + answer.Result);
            });
            return await request(token);
        }
    }

    private static async Task<T> RetryAsync<T>(Func<int, Task<T>> action, CancellationToken cancellation)
    {
        for (var attempt = 0; ; attempt++)
        {
            cancellation.ThrowIfCancellationRequested();
            try
            {
                return await action(attempt);
            }
            catch (Exception e) when (attempt < 6 && !cancellation.IsCancellationRequested &&
                                      e is HttpRequestException or IOException or InvalidDataException or OperationCanceledException
                                          or TimeoutException or AsyncJobFailedException)
            {
                if (attempt >= 6 || cancellation.IsCancellationRequested) throw;
                await Task.Delay(TimeSpan.FromMilliseconds(400 * (1 << Math.Min(attempt, 4))), cancellation);
            }
        }
    }

    private static bool IsForThisPc(KeyValue depot)
    {
        var config = depot["config"];
        var system = config["oslist"].AsString();
        var architecture = config["osarch"].AsString();
        return (string.IsNullOrEmpty(system) || system.Split(',').Contains("windows"))
            && (string.IsNullOrEmpty(architecture) || architecture == "64")
            && !config["lowviolence"].AsBoolean()
            && !config["steamdeck"].AsBoolean()
            && config["realm"].AsString() != "steamchina";
    }

    private static string PickLanguage(List<KeyValue> depots)
    {
        var wanted = Languages.GetValueOrDefault(CultureInfo.CurrentUICulture.TwoLetterISOLanguageName, "english");
        var offered = depots.Select(depot => depot["config"]["language"].AsString())
            .Where(language => !string.IsNullOrEmpty(language)).ToHashSet();
        return offered.Count == 0 || offered.Contains(wanted) ? wanted : "english";
    }

    public static string CheckFolder(string folder)
    {
        if (folder.Length == 0 || folder is "." or ".." || folder.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0)
            throw new IOException("Le dossier d'installation donné par Steam est invalide.");
        return folder;
    }

    private static string Resolve(string root, string name)
    {
        var parent = Path.GetFullPath(root) + Path.DirectorySeparatorChar;
        var path = Path.GetFullPath(Path.Combine(parent, name.Replace('/', '\\').TrimEnd('\0')));
        return path.StartsWith(parent, StringComparison.OrdinalIgnoreCase)
            ? path
            : throw new IOException("Le jeu contient un chemin de fichier invalide.");
    }

    private void WriteManifest(SteamInstallPlan plan)
    {
        var text = new StringBuilder();
        var depth = 0;
        void Pair(string key, object value) => text.Append('\t', depth).Append('"').Append(key).Append("\"\t\t\"")
            .Append(Convert.ToString(value, CultureInfo.InvariantCulture)!.Replace("\\", "\\\\").Replace("\"", "\\\"")).Append("\"\n");
        void Open(string key)
        {
            text.Append('\t', depth).Append('"').Append(key).Append("\"\n").Append('\t', depth).Append("{\n");
            depth++;
        }
        void Close() => text.Append('\t', --depth).Append("}\n");

        Open("AppState");
        Pair("appid", plan.AppId);
        Pair("universe", 1);
        Pair("name", plan.Name);
        Pair("StateFlags", 4);
        Pair("installdir", plan.Folder);
        Pair("LastUpdated", DateTimeOffset.UtcNow.ToUnixTimeSeconds());
        Pair("SizeOnDisk", plan.Size);
        Pair("StagingSize", 0);
        Pair("buildid", plan.BuildId);
        Pair("LastOwner", plan.Owner);
        Pair("AutoUpdateBehavior", 0);
        Pair("AllowOtherDownloadsWhileRunning", 0);
        Pair("ScheduledAutoUpdate", 0);
        Open("InstalledDepots");
        foreach (var depot in plan.Depots)
        {
            Open(depot.Id.ToString(CultureInfo.InvariantCulture));
            Pair("manifest", depot.Manifest.ManifestGID);
            Pair("size", depot.Manifest.TotalUncompressedSize);
            if (depot.DlcAppId != 0) Pair("dlcappid", depot.DlcAppId);
            Close();
        }
        Close();
        var scripts = plan.Depots.SelectMany(depot => (depot.Manifest.Files ?? [])
            .Where(file => file.Flags.HasFlag(EDepotFileFlag.InstallScript)).Take(1)
            .Select(file => (depot.Id, file.FileName))).ToList();
        if (scripts.Count > 0)
        {
            Open("InstallScripts");
            foreach (var (id, file) in scripts) Pair(id.ToString(CultureInfo.InvariantCulture), file.TrimEnd('\0'));
            Close();
        }
        if (plan.SharedDepots.Count > 0)
        {
            Open("SharedDepots");
            foreach (var (id, app) in plan.SharedDepots) Pair(id.ToString(CultureInfo.InvariantCulture), app);
            Close();
        }
        foreach (var section in new[] { "UserConfig", "MountedConfig" })
        {
            Open(section);
            Pair("language", plan.Language);
            Close();
        }
        Close();
        var file2 = Path.Combine(AppsFolder, $"appmanifest_{plan.AppId}.acf");
        File.WriteAllText(file2 + ".tmp", text.ToString());
        File.Move(file2 + ".tmp", file2, true);
    }
}

public static class SteamRestart
{
    public static bool IsNeeded(string appId)
    {
        foreach (var library in GameScanner.FindSteamLibraries(GameScanner.FindSteamPath()))
        {
            var marker = SteamInstaller.ReadyMarker(library, appId);
            if (!File.Exists(marker)) continue;
            if (Running().Any(process => StartedBefore(process, File.GetLastWriteTime(marker)))) return true;
            File.Delete(marker);
        }
        return false;
    }

    public static async Task<bool> CloseSteamAsync()
    {
        var exe = Path.Combine(GameScanner.FindSteamPath() ?? "", "steam.exe");
        if (!File.Exists(exe)) return false;
        using var command = Process.Start(new ProcessStartInfo(exe, "-shutdown") { UseShellExecute = true });
        for (var wait = 0; wait < 60; wait++)
        {
            await Task.Delay(1000);
            if (Running().Length == 0) return true;
        }
        return false;
    }

    public static bool IsRunning => Running().Length > 0;

    private static Process[] Running() => Process.GetProcessesByName("steam");

    private static bool StartedBefore(Process process, DateTime time)
    {
        try
        {
            return process.StartTime < time;
        }
        catch (Exception e) when (e is System.ComponentModel.Win32Exception or InvalidOperationException)
        {
            return true;
        }
    }
}

public static class Sizes
{
    public static string Format(long bytes) => bytes switch
    {
        >= 1_000_000_000 => (bytes / 1e9).ToString("0.0", CultureInfo.CurrentCulture) + " Go",
        >= 1_000_000 => (bytes / 1e6).ToString("0", CultureInfo.CurrentCulture) + " Mo",
        _ => (Math.Max(0, bytes) / 1e3).ToString("0", CultureInfo.CurrentCulture) + " Ko"
    };
}
