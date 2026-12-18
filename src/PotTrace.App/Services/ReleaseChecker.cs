using System.Net;
using System.Net.Http;
using System.Text.Json;
using System.Text.Json.Serialization;
using PotTrace.Versioning;

namespace PotTrace.App.Services;

public enum UpdateStatus { NewerAvailable, Current, LocalNewer, UnknownLocal, Unavailable, Limited, Timeout }

public sealed record UpdateResult(UpdateStatus Status, string? Version = null, bool Prerelease = false,
    string? Package = null)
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
        [property: JsonPropertyName("state")] string? State);

    public async Task<UpdateResult> CheckAsync(string? current, string? product, string? edition,
        CancellationToken cancellationToken)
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
            string? package = null;
            foreach (var release in releases ?? [])
            {
                if (release is not { Draft: false, Tag: { } tag } || !tag.StartsWith('v')) continue;
                var candidate = tag[1..];
                if (!ReleaseVersion.IsValid(candidate)) continue;
                string? match = null;
                if (product is "Standard" or "Studio" && edition is "Full" or "Lite")
                {
                    var stem = $"v{candidate}-win11-x64-{(isMpv ? "mpv" : "potplayer")}-";
                    var suffix = $"-{product.ToLowerInvariant()}-{edition.ToLowerInvariant()}.zip";
                    match = release.Assets?.FirstOrDefault(a => a is { State: "uploaded" } &&
                        (a.Name == stem + "dev" + suffix || a.Name == stem + "stable" + suffix))?.Name;
                }
                // Players can ship independently. Prefer a usable portable release.
                if (latest != null && (isMpv && (package is null) != (match is null)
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
            return new(status, version, latest.Prerelease || version.Contains('-'), package);
        }
        catch (OperationCanceledException) when (!cancellationToken.IsCancellationRequested)
        {
            return new(UpdateStatus.Timeout);
        }
        catch (Exception ex) when (ex is HttpRequestException or JsonException or System.IO.IOException)
        {
            return new(UpdateStatus.Unavailable);
        }
    }
}
