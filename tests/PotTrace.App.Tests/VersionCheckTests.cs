using System.Net;
using PotTrace.App.Services;
using PotTrace.Versioning;

namespace PotTrace.App.Tests;

public sealed class VersionCheckTests
{
    [Fact]
    public async Task SelectsHighestCompatiblePotPlayerBuildInsteadOfLatestUnrelatedRelease()
    {
        using var client = Client("""
            [{"tag_name":"v1.0.0","draft":false,"assets":[{"name":"v1.0.0-win11-x64-mpv-dev-studio-full.zip","state":"uploaded"}]},
             {"tag_name":"v0.9.1","draft":false,"assets":[{"name":"v0.9.1-win11-x64-potplayer-dev-studio-full.zip","state":"uploaded"}]},
             {"tag_name":"v0.8.0","draft":false,"assets":[{"name":"v0.8.0-win10-x64-potplayer-dev-studio-full.zip","state":"uploaded"}]}]
            """);
        var result=await new ReleaseChecker(client).CheckAsync("0.3.3","Studio","Full",default);
        Assert.Equal("0.9.1", result.Version);
        Assert.Equal("v0.9.1-win11-x64-potplayer-dev-studio-full.zip",result.Package);
    }

    [Fact]
    public async Task CompatibilityBuildDoesNotSwitchToWin11OrAnotherChannel()
    {
        using var client = Client("""
            [{"tag_name":"v0.7.0","draft":false,"assets":[
            {"name":"v0.7.0-win11-x64-potplayer-dev-studio-full.zip","state":"uploaded"},
            {"name":"v0.7.0-win10-x64-potplayer-stable-studio-full.zip","state":"uploaded"}]},
            {"tag_name":"v0.6.0","draft":false,"assets":[
            {"name":"v0.6.0-win10-x64-potplayer-dev-studio-full.zip","state":"uploaded"}]}]
            """);
        var r=await new ReleaseChecker(client).CheckAsync("0.3.3","Studio","Full",default,"win10","dev");
        Assert.Equal("v0.6.0-win10-x64-potplayer-dev-studio-full.zip",r.Package);
        Assert.Equal("0.7.0",r.ProjectVersion);
    }

    [Fact]
    public async Task UpdateOfferRequiresEligibleIndexAndExactDigestEvenWhenFullPackageExists()
    {
        const string zip = "v0.9.1-win11-x64-potplayer-dev-update.zip";
        string sha = new('a', 64);
        string index = $$"""
            {"Format":1,"Version":"0.9.1","Minimum":"0.3.2","History":2,"Player":"potplayer","Channel":"dev",
             "Variant":"win11","Architecture":"x64","Update":{"Targets":["Studio-Full"],"Size":120,
             "Name":"{{zip}}","Sha256":"{{sha}}"} }
            """;
        string hash=Convert.ToHexStringLower(System.Security.Cryptography.SHA256.HashData(System.Text.Encoding.UTF8.GetBytes(index)));
        string feed = $$"""
            [{"tag_name":"v0.9.1","draft":false,"assets":[
              {"name":"v0.9.1-win11-x64-potplayer-dev-index.json","state":"uploaded","digest":"sha256:{{hash}}"},
              {"name":"{{zip}}","size":120,"state":"uploaded","digest":"sha256:{{sha}}"},
              {"name":"{{zip}}.sha256","state":"uploaded"},
              {"name":"v0.9.1-win11-x64-potplayer-dev-studio-full.zip","state":"uploaded"}]}]
            """;
        bool tampered = false;
        using var client=new HttpClient(new Handler((r,_)=>Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK) {
            Content = new StringContent(r.RequestUri!.Host=="api.github.com" ? feed : tampered ? index+" " : index)
        })));
        var checker = new ReleaseChecker(client);
        Assert.Equal(zip,(await checker.CheckAsync("0.3.3","Studio","Full",default)).Download?.Name);
        Assert.Null((await checker.CheckAsync("0.3.1","Studio","Full",default)).Download);
        Assert.Null((await checker.CheckAsync("0.3.3","Studio","Lite",default)).Download);
        tampered = true;
        Assert.Null((await checker.CheckAsync("0.3.3","Studio","Full",default)).Download);
    }

    [Theory]
    [InlineData("ok", true)]
    [InlineData("tamper", false)]
    [InlineData("wrong-name", false)]
    [InlineData("escape", false)]
    public async Task OnlyExtractsVerifiedMaintenancePackages(string input, bool accepted)
    {
        const string prefix="v0.9.1-win11-x64-potplayer-dev-update";
        using var bytes=new System.IO.MemoryStream();
        using(var archive=new System.IO.Compression.ZipArchive(bytes,System.IO.Compression.ZipArchiveMode.Create,true))
        {
            archive.CreateEntry(prefix+"/maintenance.json");
            archive.CreateEntry(prefix+"/MaintenanceEntry.ps1");
            if(input=="escape") archive.CreateEntry(prefix+"/../bypass.ps1");
        }
        var data=bytes.ToArray();
        var digest=Convert.ToHexStringLower(System.Security.Cryptography.SHA256.HashData(data));
        var offer=new MaintenanceAsset("0.9.1",prefix+".zip",data.Length,digest);
        string sidecar=digest+"  "+(input=="wrong-name" ? "other.zip" : offer.Name);
        if(input=="tamper")data[3]^=1;
        using var client=new HttpClient(new Handler((request,_)=>Task.FromResult(new HttpResponseMessage(HttpStatusCode.OK)
        {
            Content=request.RequestUri!.AbsolutePath.EndsWith(".sha256") ? new StringContent(sidecar) : new ByteArrayContent(data)
        })));
        var folder=System.IO.Directory.CreateTempSubdirectory("PotTrace-verify-");
        try
        {
            var download=new ReleaseChecker(client).DownloadAsync(offer,folder.FullName,default);
            if(accepted)
            {
                var root=await download;
                Assert.True(System.IO.File.Exists(System.IO.Path.Combine(root,"maintenance.json")));
            }
            else
            {
                await Assert.ThrowsAsync<System.IO.InvalidDataException>(()=>download);
                Assert.Empty(folder.EnumerateFileSystemInfos());
            }
        }
        finally { folder.Delete(true); }
    }

    [Theory]
    [InlineData("Update","0.3.2","Standard",true)]
    [InlineData("Upgrade","0.9.1","Standard",true)]
    [InlineData("Upgrade","0.3.2","Standard",false)]
    [InlineData("Upgrade","0.9.1","Studio",false)]
    [InlineData("Update","0.9.1","Standard",false)]
    [InlineData("Update","0.3.1","Standard",false)]
    [InlineData("Update","0.3.2","Studio",false)]
    public async Task OfflinePackageRequiresMatchingBuildAndSidecar(string kind,string current,string product,bool allowed)
    {
        using var client=new HttpClient(new Handler((_,_)=>throw new InvalidOperationException("Offline")));
        var checker=new ReleaseChecker(client);
        string prefix="v0.9.1-win11-x64-potplayer-dev-"+kind.ToLowerInvariant();
        var folder=System.IO.Directory.CreateTempSubdirectory("PotTrace-import-");
        try
        {
            var path=System.IO.Path.Combine(folder.FullName,prefix+".zip");
            using(var zip=System.IO.Compression.ZipFile.Open(path,System.IO.Compression.ZipArchiveMode.Create))
            {
                zip.CreateEntry(prefix+"/MaintenanceEntry.ps1");
                zip.CreateEntry(prefix+"/"+kind+".cmd");
                using var json=zip.CreateEntry(prefix+"/maintenance.json").Open();
                System.Text.Json.JsonSerializer.Serialize(json,new { Format=1,Version="0.9.1",Minimum="0.3.2",History=2,
                    Player="potplayer",Variant="win11",Channel="dev",Architecture="x64",PackageKind=kind,
                    Targets=new[]{new {Product=kind=="Update"?"Standard":"Studio",Edition="Full"}}});
            }
            Task<string> Import(ReleaseChecker instance) => instance.ImportAsync(path,current,product,"Full","win11","dev",default);
            var sha=Convert.ToHexStringLower(System.Security.Cryptography.SHA256.HashData(System.IO.File.ReadAllBytes(path)));
            System.IO.File.WriteAllText(path+".sha256",new string('0',64)+"  "+prefix+".zip");
            await Assert.ThrowsAsync<System.IO.InvalidDataException>(()=>Import(checker));
            System.IO.File.WriteAllText(path+".sha256",sha+"  "+prefix+".zip\n");
            await Assert.ThrowsAsync<System.IO.InvalidDataException>(()=>Import(new ReleaseChecker(client,true)));
            Assert.Empty(folder.EnumerateDirectories());
            if(allowed) Assert.True(System.IO.File.Exists(System.IO.Path.Combine(await Import(checker),kind+".cmd")));
            else await Assert.ThrowsAsync<System.IO.InvalidDataException>(()=>Import(checker));
        }
        finally {folder.Delete(true);}
    }

    [Fact]
    public async Task IncompleteFeedDoesNotClaimCurrent()
    {
        using var client = new HttpClient(new Handler((_,_)=>{
            var response=new HttpResponseMessage(HttpStatusCode.OK) {
                Content=new StringContent("""[{"tag_name":"v0.3.3","draft":false,"assets":[]}]""") };
            response.Headers.Add("Link","<https://api.github.com/repos/ZHercules/PotTrace/releases?page=2>; rel=\"next\"");
            return Task.FromResult(response);
        }));
        Assert.Equal(UpdateStatus.Incomplete, (await new ReleaseChecker(client).CheckAsync("0.3.3","Standard","Lite",default)).Status);
    }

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
