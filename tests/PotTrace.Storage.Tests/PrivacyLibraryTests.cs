using PotTrace.Core;
using System.Text.Json;

namespace PotTrace.Storage.Tests;

public sealed class PrivacyLibraryTests : IDisposable
{
    private readonly DirectoryInfo folder = Directory.CreateTempSubdirectory("PotTrace-test-owner-");
    private const string Password = "disposable private library";
    private string Output => Path.Combine(folder.FullName, "export");
    public PrivacyLibraryTests() => PrivacyVault.BindingDirectory.Value = Path.Combine(folder.FullName, "binding");
    private static SessionRecord Session(string name, int day) => new()
    {
        SessionId = Guid.NewGuid(), SourceId = Guid.NewGuid(), InstanceId = Guid.NewGuid(), MediaEpoch = Guid.NewGuid(),
        StartedUtc = DateTimeOffset.UnixEpoch.AddDays(day), EndedUtc = DateTimeOffset.UnixEpoch.AddDays(day).AddSeconds(15),
        MovieKey = name, SourcePath = Path.Combine(@"D:\Synthetic", name), IsValid = true,
        StayMs = 15000, PlayedMs = 15000, Mode = CaptureMode.Detailed
    };

    private async Task<PrivacyService> Create(int repeats = 1)
    {
        var root = Path.Combine(folder.FullName, "protected");
        var db = await Database.CreateAsync(Path.Combine(root, "pottrace.db"));
        var first = Session("=owner-only.mp4", 1);
        var second = Session("other.mp4", 2);
        var sessions = Enumerable.Range(0, repeats).Select(i => first with
        {
            SessionId = Guid.NewGuid(), MediaEpoch = Guid.NewGuid(), StartedUtc = first.StartedUtc.AddMinutes(i),
            EndedUtc = first.EndedUtc!.Value.AddMinutes(i)
        }).Append(second).ToArray();
        using (var c = db.Open())
        using (var tx = c.BeginTransaction())
        {
            IngestionWriter.Persist(c, tx, new(sessions, [], sessions.Select(s => new SegmentRecord(
                Guid.NewGuid(), s.SessionId, s.SourceId, 1, s.StartedUtc, s.EndedUtc!.Value, 0, 15000, 15000, 1, "Stopped")).ToArray(),
                sessions.Select(s => new TimelineEventRecord(s.SessionId, 1, s.StartedUtc, "Playing", 0)).ToArray()));
            tx.Commit();
        }
        await new MovieLibrary(db).UpdateFingerprintsAsync(new Dictionary<Guid, string?>
            { [first.SourceId] = new('A', 64) }, default);
        return PrivacyService.Create(root, Password, PrivacyVault.NewRecoveryCode(), db, []);
    }

    [Fact]
    public async Task LibraryEditsKeepFactsAndGrantsIndependentAndRequireALiveOwner()
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        var a = owner.Sources().Single(x => x.Path.Contains("owner-only"));
        var b = owner.Sources().Single(x => x.Path.Contains("other"));
        var original = owner.History().Single(x => x.Session.SourceId == a.SourceId).Session;
        owner.Share(false, [new(original.SessionId, "Guest label", VisibleFields.Count)]);
        var projection = Assert.Single(service.Guest());
        owner.Rename(a.MovieKey, "Private title");
        var key = owner.Merge([a.SourceId, b.SourceId], b.SourceId, "Combined");
        Assert.All(owner.Sources(), s => Assert.Equal((key, "Combined"), (s.MovieKey, s.DisplayName)));
        owner.SetPrimary(key, a.SourceId);
        var primary = owner.Sources().Single(s => s.IsPrimary);
        Assert.Equal(a.SourceId, primary.SourceId);
        Assert.Equal(a.Fingerprint, primary.Fingerprint);
        Assert.Equal(a.MovieKey, owner.Detach(a.SourceId));
        Assert.Equal("Private title", owner.Sources().Single(x => x.SourceId == a.SourceId).DisplayName);
        Assert.Equal(original, Assert.Single(owner.History(), row => row.Grant != null).Session);
        Assert.Equal(projection, Assert.Single(service.Guest()));
        var details = owner.Details(original.SessionId);
        Assert.Equal(original.SessionId, Assert.Single(details.Segments).SessionId);
        Assert.Equal(original.SessionId, Assert.Single(details.Timeline).SessionId);
        service.Lock();
        Assert.Throws<ObjectDisposedException>(() => owner.Rename(key, "After lock"));
        Assert.Throws<ObjectDisposedException>(() => owner.Details(original.SessionId));
        Assert.Throws<ObjectDisposedException>(() => owner.Sources());
    }

    [Fact]
    public async Task PublicExportOmitsAllDisallowedColumnsAndPrivateExportMatchesExactSelectionAcrossChunks()
    {
        var service = await Create(650);
        using var owner = service.Unlock(Password);
        var ids = owner.History().Where(x => x.Session.SourcePath.Contains("owner-only"))
            .Take(600).Select(x => x.Session.SessionId).ToArray();
        owner.Share(false, [new(ids[0], "=Alias", VisibleFields.None)]);
        owner.ExportHistory(new(Output, false, true));
        using (var publicJson = JsonDocument.Parse(File.ReadAllBytes(Output)))
        {
            var item = Assert.Single(publicJson.RootElement.GetProperty("Movies").EnumerateArray());
            Assert.Equal("Name", Assert.Single(item.EnumerateObject()).Name);
            Assert.Equal("=Alias", item.GetProperty("Name").GetString());
        }
        owner.ExportHistory(new(Output, true, true));
        Assert.Equal(["Name", "\"'=Alias\""], File.ReadAllLines(Output));
        owner.ExportHistory(new(Output, false, true, ids));
        using (var document = JsonDocument.Parse(File.ReadAllBytes(Output)))
        {
            var root = document.RootElement;
            Assert.Equal(1, root.GetProperty("RuleVersion").GetInt32());
            Assert.Equal(600, Assert.Single(root.GetProperty("Sources").EnumerateArray()).GetProperty("OpenCount").GetInt32());
            foreach (string name in new[] { "Sessions", "Segments", "Timeline" })
                Assert.Equal(ids.Order(), root.GetProperty(name).EnumerateArray().Select(x => x.GetProperty("SessionId").GetGuid()).Order());
            Assert.DoesNotContain("=Alias", root.GetRawText());
            Assert.DoesNotContain("other.mp4", root.GetRawText());
        }
        owner.ExportHistory(new(Output, true, false, ids));
        var rows = File.ReadAllLines(Output);
        Assert.Equal(601, rows.Length);
        Assert.All(rows.Skip(1), row => Assert.StartsWith("\"'=owner-only.mp4\"", row));
        owner.ExportHistory(new(Output, false, true, []));
        using var empty = JsonDocument.Parse(File.ReadAllBytes(Output));
        Assert.Empty(empty.RootElement.GetProperty("Sessions").EnumerateArray());
        Assert.Throws<InvalidOperationException>(() => owner.ExportHistory(new(Output, false, true, [Guid.NewGuid()])));
    }

    [Fact]
    public async Task CancelAndLockDuringExportPreserveTargetAndCleanTemporaryFiles()
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        var request = new PrivacyExport(Output, false, true, owner.History().Select(x => x.Session.SessionId).ToArray());
        File.WriteAllText(Output, "original");
        using var cancel = new CancellationTokenSource();
        Assert.Throws<OperationCanceledException>(() => owner.ExportHistory(request, cancel.Token, new Callback(cancel.Cancel)));
        Assert.Throws<ObjectDisposedException>(() => owner.ExportHistory(request, default, new Callback(service.Lock)));
        Assert.Equal("original", File.ReadAllText(Output));
        Assert.Single(folder.GetFiles());
    }

    private sealed class Callback(Action callback) : IProgress<int>
    {
        public void Report(int value) => callback();
    }

    public void Dispose()
    {
        Microsoft.Data.Sqlite.SqliteConnection.ClearAllPools();
        folder.Delete(true);
    }
}
