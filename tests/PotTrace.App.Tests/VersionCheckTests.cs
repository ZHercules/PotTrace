using System.Net;
using PotTrace.App.Services;
using PotTrace.Versioning;

namespace PotTrace.App.Tests;

public sealed class VersionCheckTests
{
    [Fact]
    public async Task PortableCheckFindsLatestMatchingEditionWhenAnotherPlayerShipsFirst()
    {
        using var client = Client("""
            [{"tag_name":"v0.5.0","draft":false,"assets":[
                {"name":"v0.5.0-win11-x64-potplayer-dev-studio-full.zip","state":"uploaded"}]},
             {"tag_name":"v0.4.0","draft":false,"assets":[
                {"name":"v0.4.0-win11-x64-mpv-dev-studio-full.zip","state":"uploaded"}]}]
            """);
        var result=await new ReleaseChecker(client,true).CheckAsync("0.3.2","Studio","Full",default);
        Assert.Equal("0.4.0",result.Version);
        Assert.Equal("v0.4.0-win11-x64-mpv-dev-studio-full.zip",result.Package);
    }
    [Theory]
    [InlineData(true, "v0.4.0-win11-x64-mpv-dev-standard-lite.zip")]
    [InlineData(false, null)]
    public async Task PortableUpdatesNeverOfferPotPlayer(bool includeMpv, string? expected)
    {
        var extra = includeMpv ? """,{"name":"v0.4.0-win11-x64-mpv-dev-standard-lite.zip","state":"uploaded"}""" : "";
        using var client = Client($$"""
            [{"tag_name":"v0.4.0","draft":false,"prerelease":true,"assets":[
             {"name":"v0.4.0-win11-x64-potplayer-dev-standard-lite.zip","state":"uploaded"}{{extra}}]}]
            """);
        var result = await new ReleaseChecker(client, isMpv: true).CheckAsync("0.3.2", "Standard", "Lite", default);
        Assert.Equal(UpdateStatus.NewerAvailable, result.Status);
        Assert.Equal(expected, result.Package);
    }

    [Theory]
    [InlineData("0.3.10", "0.3.9", 1)]
    [InlineData("1.0.0", "0.99.99", 1)]
    [InlineData("0.3.2-compat.10", "0.3.2-compat.2", 1)]
    [InlineData("0.3.2-rc.1", "0.3.2", -1)]
    [InlineData("1.0.0-alpha", "1.0.0-alpha.2", -1)]
    [InlineData("1.0.0-beta.1", "1.0.0-beta.x", -1)]
    [InlineData("0.3.1", "0.3.1", 0)]
    public void ComparesNumericAndPrereleaseSegments(string a, string b, int order)
    {
        Assert.Equal(order, Math.Sign(ReleaseVersion.Compare(a, b)));
        Assert.Equal(-order, Math.Sign(ReleaseVersion.Compare(b, a)));
    }

    [Theory]
    [InlineData("v0.3.1")]
    [InlineData("0.3")]
    [InlineData("0.3.1-")]
    [InlineData("0.3.1\n")]
    [InlineData("0.3.1-dev..1")]
    [InlineData("0.3.1-beta.02")]
    [InlineData("0.3.1/../../")]
    [InlineData("01.2.3")]
    public void RejectsMalformedVersions(string value) => Assert.False(ReleaseVersion.IsValid(value));

    private sealed class Handler(Func<HttpRequestMessage, CancellationToken, Task<HttpResponseMessage>> send)
        : HttpMessageHandler
    {
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken token)
            => send(request, token);
    }

    private static HttpClient Client(string json, HttpStatusCode status = HttpStatusCode.OK) =>
        new(new Handler((request, _) =>
        {
            Assert.Equal(HttpMethod.Get, request.Method);
            Assert.Equal("https://api.github.com/repos/ZHercules/PotTrace/releases?per_page=100", request.RequestUri!.AbsoluteUri);
            Assert.Null(request.Headers.Authorization);
            Assert.Null(request.Content);
            Assert.NotEmpty(request.Headers.UserAgent);
            return Task.FromResult(new HttpResponseMessage(status) { Content = new StringContent(json) });
        }));

    [Fact]
    public async Task ComparesPublishedReleasesIncludingDevAndOnlySuggestsMatchingZip()
    {
        using var client = Client("""
            [
              {"tag_name":"v0.3.9","draft":false,"prerelease":false},
              {"tag_name":"v5.0.0","draft":true},
              {"tag_name":"latest","draft":false},
              {"tag_name":"v0.3.10","draft":false,"prerelease":true,"html_url":"file:///untrusted",
               "assets":[
                 {"name":"v0.3.10-win11-x64-potplayer-dev-standard-lite.zip","state":"uploaded"},
                 {"name":"v0.3.10-win11-x64-potplayer-dev-studio-full.zip","state":"uploaded","browser_download_url":"https://untrusted.invalid/"}
               ]},
              {"tag_name":"v0.3.10-rc.2","draft":false}
            ]
            """);
        var result = await new ReleaseChecker(client).CheckAsync("0.3.9", "Studio", "Full", default);
        Assert.Equal(UpdateStatus.NewerAvailable, result.Status);
        Assert.Equal("0.3.10", result.Version);
        Assert.True(result.Prerelease);
        Assert.Equal("v0.3.10-win11-x64-potplayer-dev-studio-full.zip", result.Package);
        Assert.Equal("https://github.com/ZHercules/PotTrace/releases/tag/v0.3.10", result.Page.AbsoluteUri);
    }

    [Theory]
    [InlineData("0.3.1", UpdateStatus.Current)]
    [InlineData("0.3.2-compat.1", UpdateStatus.LocalNewer)]
    [InlineData(null, UpdateStatus.UnknownLocal)]
    public async Task DoesNotRecommendDowngradesOrAnUnrelatedEdition(string? local, UpdateStatus status)
    {
        using var client = Client("""
            [{"tag_name":"v0.3.1","draft":false,"assets":[{"name":"v0.3.1-win11-x64-potplayer-dev-standard-lite.zip","state":"uploaded"}]}]
            """);
        var result = await new ReleaseChecker(client).CheckAsync(local, "Studio", "Full", default);
        Assert.Equal(status, result.Status);
        Assert.Null(result.Package);
    }

    [Theory]
    [InlineData(403, "{}", UpdateStatus.Limited)]
    [InlineData(429, "{}", UpdateStatus.Limited)]
    [InlineData(503, "{}", UpdateStatus.Unavailable)]
    [InlineData(200, "bad json", UpdateStatus.Unavailable)]
    [InlineData(200, "[]", UpdateStatus.Unavailable)]
    [InlineData(200, """[{"tag_name":"v9.0.0/anything","draft":false}]""", UpdateStatus.Unavailable)]
    public async Task NeverClaimsCurrentWhenReleaseCannotBeVerified(int code, string body, UpdateStatus status)
    {
        using var client = Client(body, (HttpStatusCode)code);
        var result = await new ReleaseChecker(client).CheckAsync("0.3.1", null, null, default);
        Assert.Equal(status, result.Status);
        Assert.Equal("https://github.com/ZHercules/PotTrace/releases", result.Page.AbsoluteUri);
    }

    [Fact]
    public async Task SeparatesOfflineTimeoutAndUserCancellation()
    {
        using var offline = new HttpClient(new Handler((_, _) => throw new HttpRequestException()));
        using var timeout = new HttpClient(new Handler((_, _) => throw new TaskCanceledException()));
        Assert.Equal(UpdateStatus.Unavailable, (await new ReleaseChecker(offline).CheckAsync("0.3.1", null, null, default)).Status);
        Assert.Equal(UpdateStatus.Timeout, (await new ReleaseChecker(timeout).CheckAsync("0.3.1", null, null, default)).Status);
        using var canceled = new CancellationTokenSource();
        canceled.Cancel();
        await Assert.ThrowsAnyAsync<OperationCanceledException>(() =>
            new ReleaseChecker(timeout).CheckAsync("0.3.1", null, null, canceled.Token));
    }
}
