using System.Net;
using System.Net.Http;
using System.Text.Json;
using System.Text.Json.Serialization;
using PotTrace.Versioning;

namespace PotTrace.App.Services;

public enum UpdateStatus { NewerAvailable, Current, LocalNewer, UnknownLocal, Unavailable, Limited, Timeout, Incomplete }

public sealed record UpdateResult(UpdateStatus Status, string? Version = null, bool Prerelease = false,
    string? Package = null, string? ProjectVersion = null,
    MaintenanceAsset? Download = null, MaintenanceAsset? Upgrade = null)
{
    // Never launch a URL received from the API.
    public Uri Page => new("https://github.com/ZHercules/PotTrace/releases" +
        (Version != null && ReleaseVersion.IsValid(Version) ? "/tag/v" + Version : ""));
}

public sealed class ReleaseChecker(HttpClient client, bool isMpv = false)
{
    // A development release can have an ordinary vX.Y.Z tag and the GitHub prerelease flag.
    private const string Feed = "https://api.github.com/repos/ZHercules/PotTrace/releases?per_page=100";
    private static readonly HttpClient PublicClient = new(new HttpClientHandler
    {
        AllowAutoRedirect = false, UseCookies = false, AutomaticDecompression = DecompressionMethods.GZip
    })
    {
        Timeout = TimeSpan.FromSeconds(12), MaxResponseContentBufferSize = 4 * 1024 * 1024
    };
    public static ReleaseChecker Public { get; } = new(PublicClient);
    public static ReleaseChecker Portable { get; } = new(PublicClient, isMpv: true);

    private sealed record Release(
        [property: JsonPropertyName("tag_name")] string? Tag,
        [property: JsonPropertyName("draft")] bool? Draft,
        [property: JsonPropertyName("prerelease")] bool Prerelease,
        [property: JsonPropertyName("assets")] Asset?[]? Assets);
    private sealed record Asset(
        [property: JsonPropertyName("name")] string? Name,
        [property: JsonPropertyName("state")] string? State,
        [property: JsonPropertyName("digest")] string? Digest,
        [property: JsonPropertyName("size")] long Size);

    private sealed record PackageInfo(string Name, string Sha256, long Size, string[] Targets);
    private sealed record Index(int Format, string Player, string Variant, string Channel, string Architecture,
        string Version, string Minimum, int History, PackageInfo? Update, PackageInfo? Upgrade);

    private async Task<MaintenanceAsset?> GetOfferAsync(Asset?[]? assets, string stem, string version, string current,
        string variant, string channel, string sku, string kind, CancellationToken token)
    {
        if (assets is null) return null;
        var name = stem + kind + ".zip";
        var zip = assets.FirstOrDefault(a => a is { State: "uploaded" } && a.Name == name);
        var index = assets.FirstOrDefault(a => a is { State: "uploaded" } && a.Name == stem + "index.json");
        if (zip is not { Size: > 0 and <= 33554432, Digest: { } digest } ||
            index is not { Digest: { } indexDigest } || !indexDigest.StartsWith("sha256:", StringComparison.Ordinal) ||
            !assets.Any(a => a is { State: "uploaded" } && a.Name == name + ".sha256")) return null;
        var json = await MaintenanceAsset.ReadAsync(client, version, index.Name!, 524288, token).ConfigureAwait(false);
        if (!MaintenanceAsset.Matches(json, indexDigest[7..])) return null;
        var info = JsonSerializer.Deserialize<Index>(json);
        if (info is not { Format: 1, Architecture: "x64", History: 2 } || info.Channel != channel ||
            info.Version != version || info.Variant != variant || info.Player != (isMpv ? "mpv" : "potplayer") ||
            !ReleaseVersion.IsValid(info.Minimum) || ReleaseVersion.Compare(current, info.Minimum) < 0) return null;
        var pkg = kind == "update" ? info.Update : info.Upgrade;
        if (pkg is not { Targets: not null, Sha256.Length: 64 } || pkg.Name != name || pkg.Size != zip.Size ||
            "sha256:" + pkg.Sha256 != digest || !pkg.Targets.Contains(sku, StringComparer.Ordinal)) return null;
        return new(version, name, pkg.Size, pkg.Sha256);
    }

    public Task<string> DownloadAsync(MaintenanceAsset offer, string directory, CancellationToken token)
        => offer.DownloadAsync(client, directory, token);

    public Task<string> ImportAsync(string path, string current, string product, string edition,
        string variant, string channel, CancellationToken token, string? directory = null)
        => Task.Run(() => MaintenanceAsset.Import(path, current, product, edition, variant, channel,
            isMpv ? "mpv" : "potplayer", directory, token), token);

    public async Task<UpdateResult> CheckAsync(string? current, string? product, string? edition,
        CancellationToken cancellationToken, string variant = "win11", string channel = "dev")
    {
        using var request = new HttpRequestMessage(HttpMethod.Get, Feed);
        request.Headers.UserAgent.ParseAdd("PotTrace-UpdateCheck");
        request.Headers.Accept.ParseAdd("application/vnd.github+json");
        try
        {
            using var response = await client.SendAsync(request, cancellationToken).ConfigureAwait(false);
            if (response.StatusCode is HttpStatusCode.TooManyRequests or HttpStatusCode.Forbidden)
                return new(UpdateStatus.Limited);
            if (response.StatusCode != HttpStatusCode.OK) return new(UpdateStatus.Unavailable);
            var bytes = await response.Content.ReadAsByteArrayAsync(cancellationToken).ConfigureAwait(false);
            var releases = JsonSerializer.Deserialize<Release?[]>(bytes);
            Release? latest = null;
            string version = "";
            string? package = null, project = null;
            MaintenanceAsset? download = null, upgrade = null;
            foreach (var release in releases ?? [])
            {
                if (release is not { Draft: false, Tag: { } tag } || !tag.StartsWith('v')) continue;
                var candidate = tag[1..];
                if (!ReleaseVersion.IsValid(candidate)) continue;
                if (channel == "stable" && (release.Prerelease || candidate.Contains('-'))) continue;
                if (project == null || ReleaseVersion.Compare(candidate, project) > 0) project = candidate;
                string? match = null;
                if (product is "Standard" or "Studio" && edition is "Full" or "Lite" &&
                    variant is "win10" or "win11" && channel is "dev" or "stable")
                {
                    var stem = $"v{candidate}-{variant}-x64-{(isMpv ? "mpv" : "potplayer")}-";
                    var suffix = $"-{product.ToLowerInvariant()}-{edition.ToLowerInvariant()}.zip";
                    if (ReleaseVersion.IsValid(current!))
                    {
                        int order = ReleaseVersion.Compare(candidate, current!);
                        if (order > 0 && (download is null || ReleaseVersion.Compare(candidate, download.Version) > 0))
                        {
                            var offer = await GetOfferAsync(release.Assets, stem + channel + "-", candidate, current!,
                                variant, channel, product + "-" + edition, "update", cancellationToken).ConfigureAwait(false);
                            if (offer != null) download = offer;
                        }
                        if (order == 0 && product == "Standard")
                            upgrade = await GetOfferAsync(release.Assets, stem + channel + "-", candidate, current!,
                                variant, channel, "Studio-" + edition, "upgrade", cancellationToken).ConfigureAwait(false);
                    }
                    match = release.Assets?.FirstOrDefault(a => a is { State: "uploaded" } &&
                        a.Name == stem + channel + suffix)?.Name;
                }
                if (download?.Version == candidate) match = download.Name;
                // Players and compatible variants can ship independently.
                if (latest != null && ((package is null) != (match is null)
                        ? match is null : ReleaseVersion.Compare(candidate, version) <= 0)) continue;
                latest = release;
                version = candidate;
                package = match;
            }
            if (latest == null) return new(UpdateStatus.Unavailable);
            var status = current == null || !ReleaseVersion.IsValid(current)
                ? UpdateStatus.UnknownLocal
                : ReleaseVersion.Compare(version, current) switch
                {
                    > 0 => UpdateStatus.NewerAvailable,
                    < 0 => UpdateStatus.LocalNewer,
                    _ => UpdateStatus.Current
                };
            if (status is UpdateStatus.LocalNewer or UpdateStatus.Current &&
                response.Headers.TryGetValues("Link", out var links) &&
                links.Any(link => link.Contains("rel=\"next\"", StringComparison.OrdinalIgnoreCase)))
                status = UpdateStatus.Incomplete;
            return new(status, version, latest.Prerelease || version.Contains('-'), package, project, download, upgrade);
        }
        catch (OperationCanceledException) when (!cancellationToken.IsCancellationRequested)
        {
            return new(UpdateStatus.Timeout);
        }
        catch (Exception ex) when (ex is HttpRequestException or JsonException or System.IO.IOException or System.IO.InvalidDataException)
        {
            return new(UpdateStatus.Unavailable);
        }
    }
}
