using System.IO;
using System.IO.Compression;
using System.Net.Http;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using PotTrace.Versioning;

namespace PotTrace.App.Services;

// No release-supplied links. The feed digest, verified index, sidecar and ZIP must agree.
public sealed record MaintenanceAsset(string Version, string Name, long Size, string Sha256)
{
    internal static bool Matches(byte[] data, string hash) =>
        Convert.ToHexStringLower(SHA256.HashData(data)) == hash;

    internal static async Task<byte[]> ReadAsync(HttpClient client, string version, string name, int limit,
        CancellationToken token)
    {
        if (!ReleaseVersion.IsValid(version) || !Regex.IsMatch(name, @"\A[a-zA-Z0-9.-]+\z") ||
            !name.StartsWith($"v{version}-", StringComparison.Ordinal)) throw new InvalidDataException();
        var uri = new Uri($"https://github.com/ZHercules/PotTrace/releases/download/v{version}/{name}");
        for (int hop = 0; hop < 4; hop++)
        {
            using var request = new HttpRequestMessage(HttpMethod.Get, uri);
            request.Headers.UserAgent.ParseAdd("PotTrace-UpdateCheck");
            using var response = await client.SendAsync(request, HttpCompletionOption.ResponseHeadersRead, token)
                .ConfigureAwait(false);
            if ((int)response.StatusCode is 301 or 302 or 303 or 307 or 308)
            {
                if (response.Headers.Location is not { IsAbsoluteUri: true, Scheme: "https", IsDefaultPort: true,
                    UserInfo: "", Host: "release-assets.githubusercontent.com" or "objects.githubusercontent.com" } next)
                    throw new InvalidDataException("Invalid download location");
                uri = next;
                continue;
            }
            if (response.StatusCode != System.Net.HttpStatusCode.OK || response.Content.Headers.ContentLength > limit)
                throw new InvalidDataException("Invalid release response");
            await using var stream = await response.Content.ReadAsStreamAsync(token).ConfigureAwait(false);
            using var result = new MemoryStream();
            var buffer = new byte[65536];
            int n;
            while ((n = await stream.ReadAsync(buffer, token).ConfigureAwait(false)) != 0)
            {
                if (result.Length + n > limit) throw new InvalidDataException("Release response too large");
                result.Write(buffer, 0, n);
            }
            return result.ToArray();
        }
        throw new InvalidDataException("Too many redirects");
    }

    internal async Task<string> DownloadAsync(HttpClient client, string directory, CancellationToken token)
    {
        if (Size is <= 0 or > 33554432) throw new InvalidDataException();
        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(token);
        timeout.CancelAfter(TimeSpan.FromMinutes(2));
        var check = Encoding.ASCII.GetString(await ReadAsync(client, Version, Name+".sha256", 512, timeout.Token)
            .ConfigureAwait(false)).TrimEnd('\r','\n');
        if (check != $"{Sha256}  {Name}") throw new InvalidDataException("Wrong checksum or file name");
        var data = await ReadAsync(client, Version, Name, (int)Size, timeout.Token).ConfigureAwait(false);
        if (data.LongLength != Size || !Matches(data, Sha256)) throw new InvalidDataException("Invalid archive");
        return await Task.Run(() => Extract(data, Name, directory, timeout.Token), timeout.Token).ConfigureAwait(false);
    }

    private sealed record OfflineTarget(string Product, string Edition);
    private sealed record OfflineManifest(int Format, string Player, string Channel, string Variant,
        string Architecture, string PackageKind, string Version, string Minimum, int History, OfflineTarget?[]? Targets);

    // A local sidecar detects corruption. It does not authenticate an untrusted publisher.
    internal static string Import(string path, string current, string product, string edition, string variant,
        string channel, string player, string? directory, CancellationToken token)
    {
        var file = new FileInfo(path);
        var sidecar = new FileInfo(path + ".sha256");
        if (!file.Exists || file.Length is <= 0 or > 33554432 || !sidecar.Exists || sidecar.Length > 512 ||
            !ReleaseVersion.IsValid(current) || product is not ("Standard" or "Studio") ||
            edition is not ("Full" or "Lite") || variant is not ("win10" or "win11") ||
            channel is not ("stable" or "dev")) throw new InvalidDataException();
        token.ThrowIfCancellationRequested();
        var bytes = File.ReadAllBytes(path);
        var check = File.ReadAllText(sidecar.FullName).TrimEnd('\r','\n');
        if (check != $"{Convert.ToHexStringLower(SHA256.HashData(bytes))}  {file.Name}")
            throw new InvalidDataException();
        using var zip = new ZipArchive(new MemoryStream(bytes), ZipArchiveMode.Read);
        string prefix = Path.GetFileNameWithoutExtension(file.Name) + "/";
        var entry = zip.GetEntry(prefix + "maintenance.json");
        if (entry is not {Length: > 0 and <= 4194304}) throw new InvalidDataException();
        using var stream = entry.Open();
        var info = JsonSerializer.Deserialize<OfflineManifest>(stream);
        if (info is not {Format: 1, History: 2, Architecture: "x64", PackageKind: "Upgrade" or "Update", Targets: not null}
            || info.Player != player || info.Channel != channel || info.Variant != variant
            || !ReleaseVersion.IsValid(info.Version) || !ReleaseVersion.IsValid(info.Minimum)
            || ReleaseVersion.Compare(current, info.Minimum) < 0 || (channel == "stable" && info.Version.Contains('-'))
            || file.Name != $"v{info.Version}-{variant}-x64-{player}-{channel}-{info.PackageKind.ToLowerInvariant()}.zip"
            || zip.GetEntry(prefix + info.PackageKind + ".cmd") == null) throw new InvalidDataException();
        var upgrade = info.PackageKind == "Upgrade";
        if (upgrade ? current != info.Version || product != "Standard" : ReleaseVersion.Compare(current, info.Version) >= 0)
            throw new InvalidDataException();
        if (info.Targets.Count(t => t?.Product == (upgrade ? "Studio" : product) && t.Edition == edition) != 1)
            throw new InvalidDataException();
        return Extract(bytes, file.Name, directory ?? file.DirectoryName!, token);
    }

    internal static string Extract(byte[] data, string name, string directory, CancellationToken ct)
    {
        if (!Regex.IsMatch(name, @"\Av[A-Za-z0-9.-]+-win1[01]-x64-(potplayer|mpv)-(dev|stable)-(update|upgrade)\.zip\z"))
            throw new InvalidDataException();
        var prefix = Path.GetFileNameWithoutExtension(name) + "/";
        var root = Path.Combine(directory, "PotTrace-" + Guid.NewGuid().ToString("N"));
        using var zip = new ZipArchive(new MemoryStream(data), ZipArchiveMode.Read);
        var paths = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        long remaining = 128 * 1024 * 1024;
        foreach (var entry in zip.Entries)
        {
            if (!entry.FullName.StartsWith(prefix, StringComparison.Ordinal) ||
                !Regex.IsMatch(entry.FullName[prefix.Length..], @"\A(?:files/[a-f0-9]{64}|[\w-]+\.(?:ps1|json|cmd|cs|xaml)|Setup\.en-US\.json)\z") ||
                !paths.Add(entry.FullName) || (remaining -= entry.Length) < 0 || paths.Count > 2048)
                throw new InvalidDataException("Invalid package entry");
        }
        if (!paths.Contains(prefix+"MaintenanceEntry.ps1") || !paths.Contains(prefix+"maintenance.json"))
            throw new InvalidDataException("Missing installer");
        Directory.CreateDirectory(root);
        try
        {
            foreach (var entry in zip.Entries)
            {
                ct.ThrowIfCancellationRequested();
                var path = Path.Combine(root, entry.FullName);
                Directory.CreateDirectory(Path.GetDirectoryName(path)!);
                entry.ExtractToFile(path, false);
            }
            return Path.Combine(root, prefix.TrimEnd('/'));
        }
        catch
        {
            Directory.Delete(root, recursive: true);
            throw;
        }
    }
}
