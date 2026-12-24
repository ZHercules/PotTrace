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
    public async Task ReviewedClockAndHeatSurviveBatchBoundariesAndReopening()
    {
        var host=await Create(260);
        using(var owner=host.Unlock(Password))
        {
            var reviewed=owner.PreviewSync(new(SyncScope.AllExisting,VisibleFields.All));
            Assert.Equal(261,reviewed.Changed);
            var movie=Assert.Single(reviewed.After,x=>x.Count==260);
            Assert.Equal(260,movie.Details?.Length);
            Assert.All(movie.Details!,p=>Assert.Single(p.Clock!));
            Assert.Empty(host.Guest());
            owner.ApplyGrants(reviewed.Token);
        }
        host.Lock();
        var reopened=PrivacyService.Open(Path.Combine(folder.FullName,"protected"));
        using var unlocked=reopened.Unlock(Password);
        var visible=Assert.Single(reopened.Guest(),x=>x.Count==260);
        Assert.All(visible.Details!,p=>
        {
            Assert.Equal(15000,Assert.Single(p.Heat).EndMs);
            Assert.Single(p.Clock!);
        });
        Assert.Equal(261,unlocked.SelectedCount());
    }

    [Fact]
    public async Task ClockTimesRequireAnExplicitSyncAndAreRemovedWhenRestricted()
    {
        var host=await Create();
        using var owner=host.Unlock(Password);
        var all=VisibleFields.Summary | VisibleFields.Details;
        var legacy=owner.PreviewSync(new(SyncScope.AllExisting,all));
        owner.ApplyGrants(legacy.Token);
        Assert.All(host.Guest(),m=>Assert.Null(Assert.Single(m.Details!).Clock));
        var review=owner.PreviewSync(new(SyncScope.Selected,all | VisibleFields.Clock));
        Assert.All(host.Guest(),m=>Assert.Null(Assert.Single(m.Details!).Clock));
        Assert.All(review.After,m=>Assert.Single(Assert.Single(m.Details!).Clock!));
        owner.ApplyGrants(review.Token);
        var first=host.Guest().First();
        var span=Assert.Single(Assert.Single(first.Details!).Clock!);
        Assert.Equal(15000,span.EndMs-span.StartMs);
        var safe=PublicHistory.Restrict(first,new Dictionary<string,VisibleFields>{{first.Name,all}});
        Assert.Null(Assert.Single(safe.Details!).Clock);
        Assert.DoesNotContain("Clock",System.Text.Json.JsonSerializer.Serialize(safe));
        Assert.All(PublicHistory.Combine(first,safe).Details!,d=>Assert.Null(d.Clock));
        Assert.All(PublicHistory.Combine(safe,first).Details!,d=>Assert.Null(d.Clock));
        owner.Save(owner.Settings with {FieldLimit=all});
        Assert.All(host.Guest(),m=>Assert.Null(Assert.Single(m.Details!).Clock));
        Assert.Throws<ArgumentException>(()=>owner.PreviewSync(new(SyncScope.Selected,VisibleFields.Clock)));
    }

    [Fact]
    public async Task LockAtRemovalCommitDiscardsTheStagedPlaintextAndKeepsProtection()
    {
        var host=await Create();
        var root=Path.Combine(folder.FullName,"protected");
        using var owner=host.Unlock(Password);
        Assert.Throws<ObjectDisposedException>(()=>owner.UninstallPrivacy(Password,host.Lock));
        Assert.True(PrivacyVault.Exists(root));
        Assert.False(Directory.Exists(Path.Combine(root,".pottrace-uninstall")));
        Assert.False(File.Exists(Path.Combine(root,"pottrace.db")));
        using var after=PrivacyService.Open(root).Unlock(Password);
        Assert.Equal(2,after.History().Count);
    }

    [Fact]
    public async Task InterruptedRemovalRestoresTheProtectedStore()
    {
        var host=await Create();
        var root=Path.Combine(folder.FullName,"protected");
        using(var owner=host.Unlock(Password)) owner.PrepareRemoval(Password);
        host.Lock();
        string stage=Path.Combine(root,".pottrace-uninstall");
        Directory.Move(Path.Combine(root,"vault"),Path.Combine(stage,"vault"));
        File.Move(Path.Combine(stage,"history.new"),Path.Combine(root,"pottrace.db"));
        PrivacyVault.RecoverRemoval(root);
        Assert.False(Directory.Exists(stage));
        Assert.False(File.Exists(Path.Combine(root,"pottrace.db")));
        using var after=PrivacyService.Open(root).Unlock(Password);
        Assert.Equal(2,after.History().Count);
    }

    [Fact]
    public async Task RemovalPreservesTheOldRecoveryCode()
    {
        var root=Path.Combine(folder.FullName,"protected");
        var legacy=await Database.CreateAsync(Path.Combine(root,"pottrace.db"));
        var recovery=PrivacyVault.NewRecoveryCode();
        var host=PrivacyService.Create(root,Password,recovery,legacy,[],false);
        File.WriteAllText(Path.Combine(root,"privacy.enabled"),"PTC1");
        File.WriteAllText(Path.Combine(root,"privacy.capture"),"sample");
        using var owner=host.Unlock(Password);
        Assert.Throws<System.Security.Cryptography.CryptographicException>(()=>owner.UninstallPrivacy("wrong"));
        var file=owner.UninstallPrivacy(Password);
        Assert.True(owner.Revoked);
        Assert.False(PrivacyVault.Exists(root));
        var normal=await Database.CreateAsync(Path.Combine(root,"pottrace.db"));
        var second=PrivacyService.Create(root,Password,PrivacyVault.NewRecoveryCode(),normal,[],false);
        using var after=second.Unlock(Password);
        after.Restore(Password,file,recovery,true);
        using var restored=second.Unlock(Password);
        Assert.Empty(restored.History());
    }

    [Fact]
    public async Task UninstallNeedsFreshPasswordAndRetainsVerifiedBackupAndLibrary()
    {
        var service=await Create(3);
        var root=Path.Combine(folder.FullName,"protected");
        var path=Path.Combine(root,"pottrace.db");
        using var owner=service.Unlock(Password);
        var source=owner.Sources().First();
        owner.Rename(source.MovieKey,"Named");
        owner.Edit(new(RecordAction.Favorite,MovieKey:source.MovieKey));
        var ids=owner.History().Select(r=>r.Session.SessionId).Order().ToArray();
        owner.Share(false,[new(ids[0],"Public only")]);
        Assert.Throws<System.Security.Cryptography.CryptographicException>(()=>owner.UninstallPrivacy("wrong password"));
        Assert.True(PrivacyVault.Exists(root));
        Assert.False(File.Exists(path));
        File.WriteAllText(path,"do not replace");
        Assert.Throws<IOException>(()=>owner.UninstallPrivacy(Password));
        Assert.Equal("do not replace",File.ReadAllText(path));
        File.Delete(path);
        var backup=owner.UninstallPrivacy(Password);
        Assert.True(File.Exists(backup));
        Assert.True(owner.Revoked);
        Assert.False(PrivacyVault.Exists(root));
        var db=await Database.CreateAsync(path);
        var snap=await new HistoryRepository(db).GetSnapshotAsync(new(),default);
        Assert.Equal(ids,snap.Sessions.Select(x=>x.SessionId).Order());
        Assert.Equal(ids.Length,snap.Segments.Count);
        Assert.Equal(ids.Length,snap.Timeline.Count);
        Assert.Contains(snap.Sources,x=>x.DisplayName=="Named");
        Assert.Contains(source.MovieKey,new RecordLibrary(db).Favorites());
        using (var c=db.Open())
        using (var cmd=Database.Command(c,null,"SELECT count(*) FROM sqlite_schema WHERE name='Authorization'"))
            Assert.Equal(0L,cmd.ExecuteScalar());
        var again=PrivacyService.Create(root,Password,PrivacyVault.NewRecoveryCode(),db,[]);
        using var second=again.Unlock(Password);
        second.Restore(Password,backup,Password,false);
        using var restored=again.Unlock(Password);
        Assert.Equal(ids,restored.History().Select(x=>x.Session.SessionId).Order());
    }

    [Fact]
    public async Task DeletingPrivateRecordsRequiresCurrentOrganizationAndGrantsAndKeepsSiblings()
    {
        var service=await Create(2);
        using var owner=service.Unlock(Password);
        var ids=owner.History().Where(x=>x.Session.SourcePath.Contains("owner-only"))
            .Select(x=>x.Session.SessionId).ToArray();
        owner.Share(false,ids.Select(id=>new PrivacyGrant(id,"Public",VisibleFields.Count)).ToArray());
        var removal=owner.ReviewDelete([ids[0]]);
        var tag=owner.Edit(new(RecordAction.CreateTag,Name:"Never publish")).Folder;
        owner.Edit(new(RecordAction.Add,ids,tag));
        Assert.Throws<InvalidOperationException>(()=>owner.DeleteReviewed(removal));
        removal=owner.ReviewDelete([ids[0]]);
        owner.Revoke(ids[1]);
        Assert.Throws<InvalidOperationException>(()=>owner.DeleteReviewed(removal));
        Assert.Equal(1,Assert.Single(service.Guest()).Count);
        var current=owner.ReviewDelete([ids[0]]);
        Assert.Equal(1,current.Tagged);
        Assert.Equal(1,current.Grants);
        Assert.Equal(RemovalResult.Deleted,owner.DeleteReviewed(current));
        Assert.Empty(service.Guest());
        Assert.Equal(ids[1],Assert.Single(owner.Select(new(Tags:[tag!.Value])).Ids));
        Assert.Equal(2,owner.History().Count);
        service.Lock();
        Assert.Throws<ObjectDisposedException>(()=>owner.Read(new()));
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
        var summary = Assert.Single(owner.Movies(new(Search: "owner-ONLY.mp4")));
        Assert.Equal((key, "Combined", 2, 30000L), (summary.Key, summary.Name, summary.Count, summary.PlayedMs));
        Assert.Empty(owner.Movies(new(OpenedFrom: new(1971, 1, 1))));
        var older = Assert.Single(owner.MovieSessions(new(MovieKey: key, Offset: 1, Limit: 1)));
        var all = owner.MovieSnapshot(new(MovieKey: key, Limit: 1));
        Assert.Equal(2, all.Sessions.Count);
        Assert.Equal(2, all.Sources.Count);
        var one = owner.MovieSnapshot(new(MovieKey: key, SourceId: a.SourceId));
        Assert.Equal(original, Assert.Single(one.Sessions));
        Assert.Equal(original.SessionId, Assert.Single(one.Segments).SessionId);
        Assert.Equal(original.SessionId, Assert.Single(one.Timeline).SessionId);
        Assert.Empty(owner.MovieSnapshot(new(OpenedFrom: new(1971,1,1), MovieKey: key)).Sessions);
        Assert.Throws<ArgumentNullException>(() => owner.MovieSnapshot(new()));
        Assert.Equal(original, older.Session);
        Assert.Equal("Guest label", older.Grant?.Alias);
        var selection = owner.SelectExport(new(Search: "OTHER", MovieKey: key));
        Assert.Equal(2, selection.SessionIds.Length);
        Assert.Equal(2, selection.Paths.Length);
        Assert.Equal(1, selection.PrivateCount);
        Assert.Empty(owner.SelectExport(new(Search: "missing")).SessionIds);
        Assert.All(owner.Sources(), s => Assert.Equal((key, "Combined"), (s.MovieKey, s.DisplayName)));
        var merged = owner.EditorSnapshot();
        Assert.All(merged.Sources.Values, s => Assert.Equal((key, "Combined"), (s.MovieKey, s.DisplayName)));
        Assert.Equal("Guest label", Assert.Single(merged.Rows, x => x.Grant != null).Grant!.Alias);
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
        Assert.Throws<ObjectDisposedException>(() => owner.Movies(new()));
        Assert.Throws<ObjectDisposedException>(() => owner.MovieSessions(new(MovieKey: key)));
        Assert.Throws<ObjectDisposedException>(() => owner.MovieSnapshot(new(MovieKey: key)));
        Assert.Throws<ObjectDisposedException>(() => owner.SelectExport(new()));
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
    public async Task SimultaneousSessionsKeepGlobalSegmentOrdering()
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        var ids = owner.History().Select(x => x.Session.SessionId).OrderBy(x => x.ToString()).ToArray();
        using (var c = owner.Owner.Database.Open())
        using (var cmd = Database.Command(c, null, """
            UPDATE Session SET StartedUtc=(SELECT min(StartedUtc) FROM Session);
            UPDATE Segment SET StartMs=4000 WHERE SessionId=$first;
            """, ("$first", ids[0].ToString())))
            cmd.ExecuteNonQuery();
        owner.ExportHistory(new(Output, false, true, ids));
        using var doc = JsonDocument.Parse(File.ReadAllBytes(Output));
        Assert.Equal(ids.Reverse(), doc.RootElement.GetProperty("Segments").EnumerateArray()
            .Select(x => x.GetProperty("SessionId").GetGuid()));
    }

    [Fact]
    public async Task PreparingAnExportYieldsAndReleasesItsSnapshotBeforeWriting()
    {
        var service=await Create(1100);
        using var owner=service.Unlock(Password);
        var ids=owner.History().Select(x=>x.Session.SessionId).ToArray();
        var first=owner.ReadExport(new(ids));
        Assert.True(first.Preparing);
        owner.ReadExport(new(Close:true));
        using var connection=owner.Owner.Database.Open();
        using var checkpoint=Database.Command(connection,null,"PRAGMA wal_checkpoint(TRUNCATE)");
        Assert.Equal(0L,checkpoint.ExecuteScalar());
        Assert.Throws<InvalidOperationException>(()=>owner.ExportHistory(new(Output,false,true,[..ids,ids[0]])));
        Assert.False(File.Exists(Output));
    }

    [Fact]
    public async Task EditorPagesKeepSelectionFactsGrantsAndDenialsWithoutRepeatingPaths()
    {
        var service = await Create(2200);
        using var owner = service.Unlock(Password);
        var rows = owner.History();
        var grant = new PrivacyGrant(rows[0].Session.SessionId, "Public", VisibleFields.Count);
        owner.Share(false, [grant, new(rows[1].Session.SessionId, "Withdraw")]);
        owner.Share(false, [grant]);
        Assert.Equal(1,owner.SelectedCount());
        var editor = owner.EditorSnapshot();
        Assert.Equal(2, editor.Sources.Count);
        Assert.Equal(owner.Sources().OrderBy(x => x.SourceId), editor.Sources.Values.OrderBy(x => x.SourceId));
        Assert.Equal(grant, editor.Rows[0].Grant);
        Assert.True(editor.Rows[1].ExplicitPrivate);
        Assert.Equal(rows.Count, editor.Rows.Count);
        for (int i = 0; i < rows.Count; i++)
        {
            var expected = rows[i].Session;
            var actual = editor.Rows[i].Session;
            Assert.Equal((expected.SessionId, expected.SourceId, expected.SourcePath, expected.Mode),
                (actual.SessionId, actual.SourceId, actual.SourcePath, actual.Mode));
            Assert.Equal((expected.StartedUtc, expected.EndedUtc, expected.TimeZoneId, expected.PlayedMs),
                (actual.StartedUtc, actual.EndedUtc, actual.TimeZoneId, actual.PlayedMs));
            Assert.Same(editor.Sources[actual.SourceId].Path, actual.SourcePath);
        }
        service.Lock();
        Assert.Throws<ObjectDisposedException>(() => owner.EditorSnapshot());
    }

    [Fact]
    public async Task EditorReadsOneSnapshotAndReleasesItOnLock()
    {
        var service = await Create(512);
        using var owner = service.Unlock(Password);
        var expected = owner.History();
        var first = owner.ReadPage(HistoryRead.Start);
        Assert.Equal(256, first.Length);
        var remaining = owner.ReadPage(HistoryRead.Next).Concat(owner.ReadPage(HistoryRead.Next));
        var encoded = JsonSerializer.SerializeToUtf8Bytes(first.Concat(remaining));
        Assert.Equal(expected, JsonSerializer.Deserialize<PrivacyHistory[]>(encoded));
        Assert.Empty(owner.ReadPage(HistoryRead.Next));
        Assert.Equal(first, owner.ReadPage(HistoryRead.Start));
        Assert.Equal(2, owner.ReadEditor(HistoryRead.Start).Sources!.Length);
        service.Lock();
        Assert.Throws<ObjectDisposedException>(() => owner.ReadPage(HistoryRead.Next));
        Assert.Throws<ObjectDisposedException>(() => owner.ReadEditor(HistoryRead.Next));
        using var unlocked = service.Unlock(Password);
        using var connection = unlocked.Owner.Database.Open();
        using var checkpoint = Database.Command(connection,null,"PRAGMA wal_checkpoint(TRUNCATE)");
        Assert.Equal(0L,checkpoint.ExecuteScalar());
    }

    [Fact]
    public async Task WithdrawingGuestVisibilityDuringExportPreservesOriginalFile()
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        owner.Share(false, [new(owner.History()[0].Session.SessionId, "Public", VisibleFields.Count)]);
        File.WriteAllText(Output, "original");
        Assert.Throws<InvalidOperationException>(() => owner.ExportHistory(new(Output, false, true), default,
            new Callback(() => owner.Share(true, []))));
        Assert.Empty(service.Guest());
        Assert.Equal("original", File.ReadAllText(Output));
        Assert.Single(folder.GetFiles());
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

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public async Task CancelOrRevokeDuringFinalExportSpaceCheckPreservesTarget(bool revoke)
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        var request = new PrivacyExport(Output, false, true, [owner.History()[0].Session.SessionId]);
        File.WriteAllText(Output, "original");
        using var cancel = new CancellationTokenSource();
        DiskSpace.Probe.Value = path =>
        {
            // This small export fills the temporary file in one write. Only
            // the final placement check sees the flushed, nonempty file.
            if (path == folder.FullName && folder.EnumerateFiles("*.tmp").Any(f => f.Length > 0))
            {
                if (revoke) owner.RevokeWindow();
                else cancel.Cancel();
            }
            return long.MaxValue;
        };
        void Export() => owner.ExportHistory(request, cancel.Token);
        try
        {
            if (revoke) Assert.Throws<ObjectDisposedException>(Export);
            else Assert.Throws<OperationCanceledException>(Export);
        }
        finally { DiskSpace.Probe.Value = null; }
        Assert.Equal("original", File.ReadAllText(Output));
        Assert.Single(folder.GetFiles());
    }

    [Fact]
    public async Task LosingDestinationSpaceAfterSealingPreservesThePriorExport()
    {
        var service=await Create(150);
        using var owner=service.Unlock(Password);
        var ids=owner.History().Select(x=>x.Session.SessionId).ToArray();
        File.WriteAllText(Output,"keep me");
        DiskSpace.Probe.Value=path=>path==folder.FullName &&
            folder.EnumerateFiles("*.tmp").Any() ? 0 : long.MaxValue;
        Assert.Throws<InsufficientSpaceException>(()=>owner.ExportHistory(new(Output,false,true,ids)));
        Assert.Equal("keep me",File.ReadAllText(Output));
        Assert.Single(folder.GetFiles());
        Assert.Equal(ids.Length,owner.History().Count);
    }

    [Fact]
    public async Task LosingSpaceBeforeBackupPlacementCleansEncryptedStageAndReleasesGate()
    {
        var service=await Create();
        using var owner=service.Unlock(Password);
        Assert.Throws<InsufficientSpaceException>(()=>service.Backup(owner,Output,(request,stop)=>
        {
            service.PrepareBackup(owner, request.Stage, stop);
            Assert.True(File.Exists(request.Stage));
            DiskSpace.Probe.Value=path=>path==folder.FullName ? 0 : long.MaxValue;
        }));
        Assert.Empty(folder.GetFiles());
        DiskSpace.Probe.Value=null;
        owner.Backup(Output);
        Assert.Single(folder.GetFiles());
    }

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public async Task CancelOrRevokeDuringFinalBackupSpaceCheckDiscardsStage(bool revoke)
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        void Backup() => service.Backup(owner, Output, (request, stop) =>
        {
            service.PrepareBackup(owner, request.Stage, stop);
            DiskSpace.Probe.Value = path =>
            {
                if (path == folder.FullName)
                {
                    if (revoke) owner.RevokeWindow();
                    else service.CancelBackup(owner);
                }
                return long.MaxValue;
            };
        });
        try
        {
            if (revoke) Assert.Throws<ObjectDisposedException>(Backup);
            else Assert.Throws<OperationCanceledException>(Backup);
        }
        finally { DiskSpace.Probe.Value = null; }
        Assert.Empty(folder.GetFiles());
    }

    [Fact]
    public async Task WindowLockCancelsFinishedBackupBeforeFinalPlacement()
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        Assert.Throws<ObjectDisposedException>(() => service.Backup(owner, Output, (request, stop) =>
        {
            service.PrepareBackup(owner, request.Stage, stop);
            Assert.True(File.Exists(request.Stage));
            owner.RevokeWindow();
            Assert.True(stop.IsCancellationRequested);
        }));
        Assert.Empty(folder.GetFiles());
        using var fresh = service.Unlock(Password);
        fresh.Backup(Output);
        var saved = File.ReadAllBytes(Output);
        Assert.NotEmpty(saved);
        Assert.Throws<IOException>(() => fresh.Backup(Output));
        Assert.Equal(saved, File.ReadAllBytes(Output));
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
