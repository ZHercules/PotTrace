using PotTrace.Contracts;
using PotTrace.Core;

namespace PotTrace.Storage.Tests;

public sealed class PrivacyServiceTests : IDisposable
{
    private const string Password = "correct horse battery staple";
    private readonly string root = Path.Combine(Path.GetTempPath(), "PotTrace-" + Guid.NewGuid().ToString("N"));
    private readonly Guid instance = Guid.NewGuid();
    private long seq;
    public PrivacyServiceTests() => PrivacyVault.BindingDirectory.Value = Path.Combine(root,"test-binding");
    private string Media => Path.Combine(root, "unique_private_test_name.mp4");

    [Fact]
    public async Task PasswordSetupAndPrivacyChangesLeaveStudioSettingsAlone()
    {
        Directory.CreateDirectory(root);
        var setting = Path.Combine(root, "studio-prerender-v1.txt");
        File.WriteAllText(setting, "1");
        File.WriteAllText(Path.Combine(root, "studio-read-ahead.txt"), "12345");
        var service = await Create();
        service.Pause();
        service.Conceal();
        using (var owner = service.Unlock(Password))
            owner.Save(owner.Settings with { Active=true, Directories=[new(root)] });
        service.Lock();
        Assert.Equal("1", File.ReadAllText(setting));
        var policy = PrivacyVault.Open(root).Policy;
        Assert.DoesNotContain("Studio", System.Text.Encoding.UTF8.GetString(policy));
    }

    [Fact]
    public async Task LockedSnapshotsStaySmallWithoutCoalescingOrDroppingConfirmedObservations()
    {
        var svc=await Create();
        var epoch=Guid.NewGuid();
        for(int i=0;i<=60;i++)
            Assert.Equal(i+1,Observe(svc,epoch,i*250));
        var vault=PrivacyVault.Open(root);
        using(var owner=vault.Unlock(Password))
        {
            var observations=vault.PendingObservations(owner);
            Assert.Equal(61,observations.Count);
            Assert.Equal(DateTimeOffset.UnixEpoch.AddSeconds(15),observations.Latest);
        }
        var sealedBytes=Directory.GetFiles(root,"*.sealed",SearchOption.AllDirectories).Sum(f=>new FileInfo(f).Length);
        Assert.InRange(sealedBytes,1,61*940);
        // Simulate the next process starting without a close event.
        using var recovered=PrivacyService.Open(root).Unlock(Password);
        var session=Assert.Single(recovered.History()).Session;
        Assert.Equal(15000,session.PlayedMs);
        Assert.Equal("Interrupted",session.EndReason);
        Assert.Equal(Media,session.SourcePath);
    }
    private async Task<PrivacyService> Create()
    {
        var db = await Database.CreateAsync(Path.Combine(root,"pottrace.db"));
        File.WriteAllBytes(Media, []);
        return PrivacyService.Create(root, Password, PrivacyVault.NewRecoveryCode(), db, []);
    }

    private long Observe(PrivacyService service, Guid epoch, int ms, bool close = false, string? path = null,long revision=0)
    {
        return service.Apply(new PlaybackEvent {
            InstanceId = instance, Sequence = ++seq, MediaEpoch = epoch, MonotonicMs = ms,
            ObservedAtUtc = DateTimeOffset.UnixEpoch.AddMilliseconds(ms),
            Kind = close ? PlaybackEventKind.Stopped : ms == 0 ? PlaybackEventKind.MediaOpened : PlaybackEventKind.Snapshot,
            SourcePath = path ?? Media, PositionMs = ms, Rate = 1, State = PlaybackState.Playing, CaptureRevision=revision
        }, CaptureMode.Detailed);
    }

    [Fact]
    public async Task DiskPressureDoesNotPublishAnInterruptedFilmOrResumeManualPause()
    {
        var svc=await Create();
        using var owner=svc.Unlock(Password);
        owner.Save(owner.Settings with { Hidden=false,Rules=[new(root,"Shared")] });
        var epoch=Guid.NewGuid();
        Observe(svc,epoch,0);
        Observe(svc,epoch,12000);
        long free=15L<<20;
        DiskSpace.Probe.Value=path=>path.EndsWith("inbox") ? free : long.MaxValue;
        var seqBefore=seq;
        Assert.Equal(0,Observe(svc,epoch,16000));
        free=256L<<20;
        seq=seqBefore;
        Assert.Equal(0,Observe(svc,epoch,16000));
        Observe(svc,epoch,22000);
        Observe(svc,epoch,35000,true);
        Assert.Empty(svc.Guest());
        epoch=Guid.NewGuid();
        Observe(svc,epoch,36000);
        Observe(svc,epoch,48000,true);
        Assert.Equal(1,Assert.Single(svc.Guest()).Count);
        free=0;
        Observe(svc,Guid.NewGuid(),49000);
        svc.Pause();
        free=256L<<20;
        Observe(svc,Guid.NewGuid(),51000);
        Assert.True(svc.Paused);
        Assert.Empty(svc.RecordingInstances()!);
    }

    [Fact]
    public async Task LowSpaceRebuildDoesNotChangeTheSignedRevisionOrLeaveAPublicCopy()
    {
        var svc=await Create();
        var epoch=Guid.NewGuid();
        Observe(svc,epoch,0);
        Observe(svc,epoch,12000,true);
        using var owner=svc.Unlock(Password);
        var row=Assert.Single(owner.History());
        var before=Directory.GetDirectories(Path.Combine(root,"public"));
        DiskSpace.Probe.Value=path=>path.Contains(Path.DirectorySeparatorChar+"public"+Path.DirectorySeparatorChar) ? 1 : long.MaxValue;
        Assert.Throws<InsufficientSpaceException>(()=>owner.Share(false,[new(row.Session.SessionId,"Shared")]));
        Assert.Equal(before,Directory.GetDirectories(Path.Combine(root,"public")));
        Assert.Empty(svc.Guest());
        Assert.Equal(0,owner.SelectedCount());
    }

    [Fact]
    public async Task SmallerInboxRemainsReadableWithLegacyJsonAndNullClosingObservation()
    {
        var svc=await Create();
        var epoch=Guid.NewGuid();
        var path=Path.Combine(root,"私密测试视频.mp4");
        File.WriteAllBytes(path,[]);
        Observe(svc,epoch,0,path:path);
        Observe(svc,epoch,12000,path:path);
        svc.Disconnect(instance);
        var vault=PrivacyVault.Open(root);
        using var owner=vault.Unlock(Password);
        Assert.Equal(2,vault.PendingObservations(owner).Count);
        int batches=0;
        vault.Drain(owner,bytes=>
        {
            var batch=System.Text.Json.JsonSerializer.Deserialize<SealedUpdate>(bytes)!;
            var item=Assert.Single(batch.Update.Sessions);
            Assert.Equal(path,item.SourcePath);
            Assert.Equal(++batches==3,batch.LastObservation==null);
            using var json=System.Text.Json.JsonDocument.Parse(bytes);
            Assert.True(json.RootElement.TryGetProperty("LastObservation",out _));
            Assert.True(bytes.Length<System.Text.Json.JsonSerializer.SerializeToUtf8Bytes(batch).Length);
        });
        Assert.Equal(3,batches);
    }

    [Fact]
    public async Task LowSpaceArchiveKeepsConfirmedBatchesForANormalRetry()
    {
        var svc=await Create();
        var epoch=Guid.NewGuid();
        Observe(svc,epoch,0);
        Observe(svc,epoch,12000,true);
        DiskSpace.Probe.Value=_=>0;
        Assert.Throws<InsufficientSpaceException>(()=>svc.Unlock(Password));
        DiskSpace.Probe.Value=null;
        var vault=PrivacyVault.Open(root);
        using(var access=vault.Unlock(Password))
            Assert.Equal(2,vault.PendingObservations(access).Count);
        using var owner=svc.Unlock(Password);
        Assert.Equal(12000,Assert.Single(owner.History()).Session.PlayedMs);
        Assert.Single(owner.History());
    }

    [Fact]
    public async Task DiskPressureEndsOnlyConfirmedTimeAndDoesNotOverrideConcealment()
    {
        var svc=await Create();
        var epoch=Guid.NewGuid();
        Observe(svc,epoch,0);
        Observe(svc,epoch,12000);
        long free=24L<<20;
        DiskSpace.Probe.Value=path=>path.Contains("test-binding") ? free : long.MaxValue;
        Assert.Equal(0,Observe(svc,epoch,14000));
        Assert.True(svc.SpacePaused);
        Assert.Empty(svc.RecordingInstances()!);
        free=48L<<20;
        Observe(svc,epoch,18000);
        Assert.True(svc.SpacePaused);
        free=256L<<20;
        Observe(svc,epoch,23000);
        Assert.False(svc.SpacePaused);
        Observe(svc,epoch,35000,true);
        using(var owner=svc.Unlock(Password))
        {
            var history=owner.History();
            Assert.Equal(2,history.Count);
            Assert.All(history,row=>Assert.Equal(12000,row.Session.PlayedMs));
        }
        free=1;
        Observe(svc,Guid.NewGuid(),36000);
        svc.Conceal();
        free=256L<<20;
        Observe(svc,Guid.NewGuid(),38000);
        Assert.True(svc.Concealed);
        Assert.Empty(svc.RecordingInstances()!);
    }

    [Fact]
    public async Task DiskPressureCancelsExportAndBackupBeforeConsumingRecordingReserve()
    {
        var svc=await Create();
        var epoch=Guid.NewGuid();
        Observe(svc,epoch,0);
        Observe(svc,epoch,12000,true);
        using var owner=svc.Unlock(Password);
        var dest=root+"-export";
        Directory.CreateDirectory(dest);
        var file=Path.Combine(dest,"data.json");
        File.WriteAllText(file,"original");
        var request=new PrivacyExport(file,false,false,[owner.History().Single().Session.SessionId]);
        long free=100L<<20;
        DiskSpace.Probe.Value=_=>free;
        Assert.Throws<InsufficientSpaceException>(()=>owner.ExportHistory(request));
        Assert.Throws<InsufficientSpaceException>(()=>owner.Backup(file+".backup"));
        Assert.Equal("original",File.ReadAllText(file));
        Assert.Single(Directory.GetFiles(dest));
        Observe(svc,Guid.NewGuid(),13000);
        Assert.False(svc.SpacePaused);
        free=256L<<20;
        Assert.Throws<InsufficientSpaceException>(()=>owner.ExportHistory(request,progress:new DropSpace(()=>free=64L<<20)));
        Assert.Equal("original",File.ReadAllText(file));
        Assert.Single(Directory.GetFiles(dest));
        free=256L<<20;
        owner.ExportHistory(request);
        Assert.Contains("Sessions",File.ReadAllText(file));
        Assert.Single(Directory.GetFiles(dest));
    }

    private sealed class DropSpace(Action drop):IProgress<int>
    {
        public void Report(int value)=>drop();
    }

    [Fact]
    public async Task ShortcutsSurviveRestartAndRejectUnusableCombinations()
    {
        var svc=await Create();
        var shortcuts=new PrivacyShortcuts { Entry=new(3,0x51), Lock=new(6,0x36), Conceal=new(5,0x75) };
        using (var owner=svc.Unlock(Password))
        {
            var input=owner.Settings with { Shortcuts=shortcuts, MouseEntry=false };
            owner.Save(input);
            Assert.Throws<ArgumentException>(()=>owner.Save(input with { Shortcuts=shortcuts with { Entry=shortcuts.Lock } }));
            Assert.Throws<ArgumentException>(()=>owner.Save(input with { Shortcuts=shortcuts with { Lock=new(0,0x41) } }));
        }
        var reopened=PrivacyService.Open(root);
        Assert.Equal(shortcuts,reopened.Shortcuts);
        Assert.Equal(new PrivacyShortcuts(),System.Text.Json.JsonSerializer.Deserialize<PrivacySettings>("{}")!.Shortcuts);
    }

    [Fact]
    public async Task PendingVerificationPreservesShortObservationsForNormalImport()
    {
        var svc=await Create();
        var epoch=Guid.NewGuid();
        Observe(svc,epoch,0);
        Observe(svc,epoch,2500);
        svc.Conceal();
        Observe(svc,epoch,11000);
        var vault=PrivacyVault.Open(root);
        using var owner=vault.Unlock(Password);
        var pending=vault.PendingObservations(owner);
        Assert.Equal(2,pending.Count);
        Assert.Equal(DateTimeOffset.UnixEpoch.AddMilliseconds(2500),pending.Latest);
        Assert.Equal(pending,vault.PendingObservations(owner));
        owner.Dispose();
        Assert.Throws<ObjectDisposedException>(()=>vault.PendingObservations(owner));
        using var check=svc.Unlock(Password);
        Assert.Empty(check.History());
    }

    [Fact]
    public void EarlierDirectoryRulesRemainEnabledAfterUpgrade()
    {
        var legacy=System.Text.Json.JsonSerializer.Deserialize<PublishRule>(
            """{"Directory":"D:\\Sample","Alias":"Prior","Fields":1,"Recursive":true,"IncludePrivacy":false,"Mode":null,"Day":null}""")!;
        Assert.True(legacy.Enabled);
        Assert.False(legacy.FileSource);
        Assert.True(legacy.Matches(CaptureMode.Detailed,DateTime.Today));
    }

    [Fact]
    public async Task FileRulesUseInclusiveLocalDatesAndWeekdayRangesAndPreviewWithdrawal()
    {
        var svc=await Create();
        using var owner=svc.Unlock(Password);
        var date=DateOnly.FromDateTime(DateTimeOffset.UnixEpoch.LocalDateTime);
        var rule=new PublishRule(Media,"Exact",FileSource:true,From:date,To:date,Day:DayOfWeek.Tuesday,
            ThroughDay:DayOfWeek.Friday);
        var policy=PrivacyPolicy.Compile(new(){Rules=[rule]},false,[],new byte[32]);
        Assert.DoesNotContain(Path.GetFileName(Media),System.Text.Encoding.UTF8.GetString(policy.Encode()));
        Assert.True((rule with {From=null,To=null,Day=DayOfWeek.Friday,ThroughDay=DayOfWeek.Monday})
            .Matches(CaptureMode.Simple,new DateTime(2026,12,20)));
        Assert.False(rule.Matches(CaptureMode.Simple,date.AddDays(1).ToDateTime(default)));
        Assert.Throws<ArgumentException>(()=>owner.Save(owner.Settings with { Rules=[rule with { From=date.AddDays(1) }] }));
        owner.Save(owner.Settings with { Hidden=false,Rules=[rule] });
        var other=Path.Combine(root,"other.mp4");
        File.WriteAllBytes(other,[]);
        foreach (var path in new[]{Media,other})
        {
            var epoch=Guid.NewGuid();
            Observe(svc,epoch,0,path:path);
            Observe(svc,epoch,11000,path:path);
            Observe(svc,epoch,12000,true,path);
        }
        Assert.Equal(1,Assert.Single(svc.Guest()).Count);
        var reduced=owner.ReviewRules([rule with {Fields=VisibleFields.Count}]);
        Assert.Equal(1,reduced.Narrowed);
        Assert.Equal(VisibleFields.Count,Assert.Single(reduced.Groups).Fields);
        PublishRule[] disabled=[rule with {Enabled=false}];
        var impact=owner.ReviewRules(disabled);
        Assert.Equal(1,impact.Withdrawn);
        Assert.Single(svc.Guest());
        owner.Save(owner.Settings with {Rules=disabled},impact.Expected);
        Assert.Empty(svc.Guest());
        owner.Save(owner.Settings with {Rules=[rule]});
        Assert.Empty(svc.Guest());
    }

    [Fact]
    public async Task ConcealmentIsOneWayAcrossWindowsAndRestartUntilOwnerResumes()
    {
        var svc=await Create();
        using var owner=svc.Unlock(Password);
        owner.Save(owner.Settings with { Hidden=false,Rules=[new(root,"Public")] });
        var epoch=Guid.NewGuid();
        Observe(svc,epoch,0);
        Observe(svc,epoch,11000);
        Observe(svc,epoch,12000,true);
        using var other=svc.Unlock(Password);
        Assert.Single(svc.Guest());
        Observe(svc,Guid.NewGuid(),0);
        svc.Conceal();
        svc.Conceal();
        Assert.True(owner.Revoked && other.Revoked);
        Assert.Empty(svc.Guest());
        Assert.Equal(0,svc.RecordingCount);
        var reopened=PrivacyService.Open(root);
        Assert.True(reopened.CaptureStopped && reopened.Concealed);
        using var access=reopened.Unlock(Password);
        Assert.Empty(reopened.Guest());
        Assert.Throws<ObjectDisposedException>(() => other.PreviewAfterResume());
        Assert.Equal("Public", Assert.Single(access.PreviewAfterResume()).Name);
        var row = Assert.Single(access.History(), item => item.Grant != null);
        access.ApplyGrants(access.PreviewGrants(new([row.Session.SessionId],GrantAction.Transfer)).Token);
        var grant = new PrivacyGrant(row.Session.SessionId, "Approved", VisibleFields.Count);
        var preview = Assert.Single(access.Preview(false, [grant]));
        Assert.Equal("Approved", preview.Name);
        Assert.Null(preview.PlayedMs);
        Assert.Empty(access.Preview(true, [grant]));
        access.Share(false, [grant]);
        Assert.True(reopened.CaptureStopped && reopened.Concealed);
        Assert.Equal(preview, Assert.Single(access.PreviewAfterResume()));
        access.Save(access.Settings with { IdleMinutes=15 });
        Assert.Empty(reopened.Guest());
        access.Resume();
        Assert.False(reopened.CaptureStopped || reopened.Concealed);
        Assert.Equal(preview,Assert.Single(reopened.Guest()));
        Assert.Throws<InvalidOperationException>(() => access.PreviewAfterResume());
    }

    [Fact]
    public async Task AutomaticPublicationThatNarrowsTheSameAliasInvalidatesGuestExport()
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        void Finish()
        {
            var epoch = Guid.NewGuid();
            Observe(service, epoch, 0);
            Observe(service, epoch, 11000);
            Observe(service, epoch, 12000, true);
        }
        Finish();
        var session = Assert.Single(owner.History()).Session;
        owner.Share(false, [new(session.SessionId, "Group", VisibleFields.Summary)]);
        owner.Save(owner.Settings with { Rules = [new(root, "Group", VisibleFields.Count)] });
        Assert.NotNull(Assert.Single(service.Guest()).PlayedMs);
        var path = root + ".json";
        try
        {
            File.WriteAllText(path, "original");
            Assert.Throws<InvalidOperationException>(() => owner.ExportHistory(new(path, false, true),
                progress: new OnProgress(Finish)));
            var view = Assert.Single(service.Guest());
            Assert.Equal(2, view.Count);
            Assert.Null(view.PlayedMs);
            Assert.Equal("original", File.ReadAllText(path));
        }
        finally { File.Delete(path); }
    }

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public async Task UnpublishedRestrictionNeverRevivesOldGuestFields(bool restart)
    {
        var service=await Create();
        var first=Directory.CreateDirectory(Path.Combine(root,"first")).FullName;
        var other=Directory.CreateDirectory(Path.Combine(root,"other")).FullName;
        void Finish(int start,string folder)
        {
            var epoch=Guid.NewGuid();
            var path=Path.Combine(folder,"film.mp4");
            File.WriteAllBytes(path,[]);
            Observe(service,epoch,start,path:path);
            Observe(service,epoch,start+12000,true,path);
        }
        using (var owner=service.Unlock(Password))
        {
            Finish(0,first);
            var session=Assert.Single(owner.History()).Session;
            owner.Share(false,[new(session.SessionId,"Group",VisibleFields.Summary)]);
            owner.Save(owner.Settings with { Rules=[new(first,"Group",VisibleFields.Count),
                new(other,"Other",VisibleFields.Count)] });
        }
        Assert.NotNull(Assert.Single(service.Guest()).PlayedMs);
        var revision=PrivacyPolicy.Decode(PrivacyVault.Open(root).Policy).Revision;
        // The sealed grant succeeds while the independent public ledger is busy.
        using (File.Open(PublicationLedger.PathFor(root,revision),FileMode.Open,FileAccess.Read,FileShare.None))
            Finish(13000,first);
        Assert.Empty(service.Guest());
        if (restart) service=PrivacyService.Open(root);
        else Finish(26000,other); // A different alias cannot settle the missing grant.
        Assert.Empty(service.Guest());
        service=PrivacyService.Open(root);
        Assert.Empty(service.Guest());
        using var recovered=service.Unlock(Password);
        int expected=restart ? 2 : 3;
        Assert.Equal(expected,recovered.History().Count);
        var visible=service.Guest();
        Assert.Equal(expected-1,visible.Count);
        Assert.Equal(2,Assert.Single(visible,row=>row.Name=="Group").Count);
        if (!restart) Assert.Equal(1,Assert.Single(visible,row=>row.Name=="Other").Count);
        Assert.All(visible,row=>Assert.Null(row.PlayedMs));
    }

    private sealed class OnProgress(Action callback) : IProgress<int>
    {
        public void Report(int value) => callback();
    }

    [Fact]
    public async Task ConcealWhileResolvingAFileDiscardsTheUnconfirmedSample()
    {
        var service = await Create();
        using var access = service.Unlock(Password);
        var epoch = Guid.NewGuid();
        Observe(service, epoch, 0);
        using var resolving = new ManualResetEventSlim();
        using var proceed = new ManualResetEventSlim();
        var ingest = Task.Run(() => service.Apply(new PlaybackEvent {
            InstanceId=instance, Sequence=++seq, MediaEpoch=epoch, MonotonicMs=12000,
            ObservedAtUtc=DateTimeOffset.UnixEpoch.AddSeconds(12), Kind=PlaybackEventKind.Snapshot,
            SourcePath=Media, PositionMs=12000, Rate=1, State=PlaybackState.Playing
        }, CaptureMode.Detailed, item =>
        {
            resolving.Set();
            if (!proceed.Wait(TimeSpan.FromSeconds(10))) throw new TimeoutException();
            return item;
        }));
        Assert.True(resolving.Wait(TimeSpan.FromSeconds(5)));
        var stop = service.ConcealAsync();
        try { Assert.True(service.Concealed && access.Revoked); }
        finally { proceed.Set(); }
        await Task.WhenAll(ingest, stop);
        using var again = service.Unlock(Password);
        Assert.Empty(again.History());
        Assert.Empty(again.Current());
    }

    [Fact]
    public async Task ConcealRejectsLateReadsEvenWhileTheWorkerGateIsBusy()
    {
        var service = await Create();
        service.BindCapture((stop, _, _, _) => stop ? 43 : 42);
        var signals = new List<long>();
        service.ConcealRequested += signals.Add;
        using var owner = service.Unlock(Password);
        using var started = new ManualResetEventSlim();
        using var proceed = new ManualResetEventSlim();
        var read = Task.Run(() => service.Live(owner, () =>
        {
            started.Set();
            if (!proceed.Wait(TimeSpan.FromSeconds(10))) throw new TimeoutException();
            return "late owner response";
        }));
        Assert.True(started.Wait(TimeSpan.FromSeconds(5)));
        var stop = service.ConcealAsync();
        try
        {
            Assert.True(owner.Revoked && service.Concealed && service.Paused && service.CaptureStopped);
            Assert.Same(stop, service.ConcealAsync());
            Assert.Equal([42L], signals);
            Assert.Empty(service.Guest());
            Assert.Throws<InvalidOperationException>(() => service.Unlock(Password));
        }
        finally { proceed.Set(); }
        await stop;
        await Assert.ThrowsAsync<ObjectDisposedException>(() => read);
    }

    [Fact]
    public async Task CaptureFailureStillClosesActivePlaybackAndKeepsConcealment()
    {
        var service = await Create();
        using var access = service.Unlock(Password);
        service.BindCapture((stop, _, _, _) => stop ? throw new IOException() : 1);
        Observe(service, Guid.NewGuid(), 0, revision: 1);
        Assert.Equal(1, service.RecordingCount);
        Assert.Throws<IOException>(service.Conceal);
        Assert.True(access.Revoked && service.CaptureStopped && service.Concealed);
        Assert.Equal(0, service.RecordingCount);
        Assert.True(PrivacyService.Open(root).Concealed);
    }

    [Fact]
    public async Task RevocationUsesLatestGrantsAndRejectsStaleDraft()
    {
        var svc = await Create();
        using var owner = svc.Unlock(Password);
        owner.Save(owner.Settings with { Hidden=false, Rules=[new(root,"Same")] });
        void Finish() {
            var epoch=Guid.NewGuid();
            Observe(svc,epoch,0);
            Observe(svc,epoch,11000);
            Observe(svc,epoch,12000,true);
        }
        Finish();
        var first=Assert.Single(owner.History()).Grant!;
        Finish();
        Assert.Throws<InvalidOperationException>(()=>owner.Share(false,[],new(false,[first])));
        Assert.Equal(2,Assert.Single(svc.Guest()).Count);
        owner.Revoke(first.SessionId);
        Assert.Equal(1,Assert.Single(svc.Guest()).Count);
        Assert.Single(owner.History(),r=>r.Automatic&&r.Grant!=null&&r.Session.SessionId!=first.SessionId);
        Assert.Single(owner.History(),r=>r.ExplicitPrivate&&r.Session.SessionId==first.SessionId);
    }

    [Fact]
    public async Task ChangingEntryAndTimeoutPreservesOnlyAnExistingPermit()
    {
        var svc=await Create();
        using var owner=svc.Unlock(Password);
        owner.Save(owner.Settings with { Hidden=false, Rules=[new(root,"Same")] });
        var epoch=Guid.NewGuid();
        Observe(svc,epoch,0);
        owner.Save(owner.Settings with { IdleMinutes=15 });
        owner.Save(owner.Settings with { MouseEntry=false });
        owner.Save(owner.Settings with { Shortcuts=new() { Lock=new(6,0x4b) } });
        Assert.True(Assert.Single(owner.Current()).MayPublish);
        Observe(svc,epoch,11000);
        Observe(svc,epoch,12000,true);
        Assert.Equal(1,Assert.Single(svc.Guest()).Count);
        Observe(svc,Guid.NewGuid(),0);
        owner.Save(owner.Settings with { Hidden=true,IdleMinutes=5 });
        owner.Save(owner.Settings with { MouseEntry=true });
        Assert.False(Assert.Single(owner.Current()).MayPublish);
    }

    [Fact]
    public async Task LockedPublicationUsesOnlyNormalApprovedEndsAndRevokesPerSession()
    {
        var svc = await Create();
        using(var setup = svc.Unlock(Password))
            setup.Save(setup.Settings with { Hidden = false, Rules = [new(root, "Weekend", VisibleFields.Count)] });
        svc = PrivacyService.Open(root);
        var first = Guid.NewGuid();
        Observe(svc, first, 0);
        Observe(svc, first, 10001);
        Assert.Empty(svc.Guest());
        Observe(svc, first, 11000, true);
        var publicRow = Assert.Single(svc.Guest());
        Assert.Equal("Weekend", publicRow.Name);
        Assert.Equal(1, publicRow.Count);
        Assert.Null(publicRow.PlayedMs);
        Assert.Null(publicRow.Last);
        var next = Guid.NewGuid();
        Observe(svc, next, 0);
        Observe(svc, next, 12000);
        svc.Disconnect(instance);
        Assert.Equal(publicRow, Assert.Single(svc.Guest()));
        using var owner = svc.Unlock(Password);
        var rows = owner.History();
        Assert.Equal(2, rows.Count);
        var automatic = Assert.Single(rows,x=>x.Automatic);
        owner.ApplyGrants(owner.PreviewGrants(new([automatic.Session.SessionId],GrantAction.Transfer)).Token);
        var grants = rows.Select(x=>new PrivacyGrant(x.Session.SessionId, "Example")).ToArray();
        var preview = Assert.Single(owner.Preview(false, grants));
        Assert.Equal(2, preview.Count);
        Assert.Equal(23000L, preview.PlayedMs);
        Assert.Equal(publicRow, Assert.Single(svc.Guest()));
        owner.Share(false, grants);
        Assert.Equal(preview, Assert.Single(svc.Guest()));
        owner.Share(false, [grants[0]]);
        Assert.Equal(1, Assert.Single(svc.Guest()).Count);
        Assert.Single(owner.History(),x=>x.ExplicitPrivate);
        owner.Share(true, [grants[0]]);
        Assert.Empty(PrivacyService.Open(root).Guest());
        svc.Lock();
        Assert.ThrowsAny<Exception>(()=>owner.History());
    }

    [Fact]
    public async Task DenyBeforeResolvingAndDoNotUseExpiredAccess()
    {
        var svc = await Create();
        using var owner = svc.Unlock(Password);
        owner.Save(owner.Settings with { Active = true });
        Assert.ThrowsAny<Exception>(() => owner.Current());
        svc = PrivacyService.Open(root);
        var epoch = Guid.NewGuid();
        Observe(svc, epoch, 0);
        Observe(svc, epoch, 15000, true);
        using var again = svc.Unlock(Password);
        Assert.Empty(again.History());
        Assert.True(again.Settings.Active);
        again.Save(again.Settings with { Active = false, Directories = [new(root)] });
        Observe(svc, Guid.NewGuid(), 0);
        using var final = svc.Unlock(Password);
        Assert.Empty(final.Current());
        Assert.Empty(final.History());
    }

    [Fact]
    public async Task ConfirmedPreviewUsesStrictValidityBoundariesAndDoesNotPublishPrivateOpen()
    {
        var svc = await Create();
        using var owner = svc.Unlock(Password);
        owner.Save(owner.Settings with { Hidden=false, Rules=[new(root,"A")] });
        var id = Guid.NewGuid();
        Observe(svc, id, 0);
        Observe(svc, id, 10000);
        Assert.False(Assert.Single(owner.Current()).Session.IsValid);
        Observe(svc, id, 10001);
        var active = Assert.Single(owner.Current());
        Assert.True(active.Session.IsValid);
        Assert.Equal(10001, active.Session.PlayedMs);
        Assert.Single(active.Segments);
        Assert.Throws<InvalidOperationException>(()=>owner.StopRecording(instance,Guid.NewGuid()));
        owner.KeepPrivate(instance,active.Session.SessionId);
        Observe(svc, id, 13000, true);
        Assert.Empty(svc.Guest());
        Assert.True(Assert.Single(owner.History()).ExplicitPrivate);
    }

    [Fact]
    public async Task PartialGrantsRemoveDatesDetailsAndPathsFromPublicDatabase()
    {
        var svc=await Create();
        using var owner=svc.Unlock(Password);
        foreach(int elapsed in new[]{11111,12222})
        {
            var id=Guid.NewGuid();
            Observe(svc,id,0);
            Observe(svc,id,elapsed,true);
        }
        var history=owner.History();
        var a=new PrivacyGrant(history[0].Session.SessionId,"Shared",VisibleFields.Summary|VisibleFields.Details);
        var b=new PrivacyGrant(history[1].Session.SessionId,"Shared",VisibleFields.Count|VisibleFields.Played|VisibleFields.Details);
        owner.Share(false,[a,b]);
        var shown=Assert.Single(svc.Guest());
        Assert.Null(shown.Last);
        Assert.Equal(2,shown.Details!.Length);
        Assert.All(shown.Details,d=>{Assert.Null(d.Day);Assert.Single(d.Heat);});
        owner.Share(false,[a,b with { Fields=VisibleFields.Count }]);
        var restricted=Assert.Single(svc.Guest());
        Assert.Null(restricted.PlayedMs);
        Assert.Null(restricted.Details);
        Assert.Null(restricted.Last);
        Assert.Equal(2,restricted.Count);
        var vault=PrivacyVault.Open(root);
        var revision=PrivacyPolicy.Decode(vault.Policy).Revision;
        var key=System.Security.Cryptography.HKDF.DeriveKey(System.Security.Cryptography.HashAlgorithmName.SHA256,
            vault.PublicKeyMaterial,32,revision.ToByteArray(),"PotTrace.public.v1"u8.ToArray());
        var db=new Database(Path.Combine(root,"public",revision.ToString("N"),"public.db"),key,false);
        using(var c=db.Open())
        {
            using var query=Database.Command(c,null,"SELECT Name,Total,Played,LastDay,Details FROM Visible");
            using var r=query.ExecuteReader();
            Assert.True(r.Read());
            Assert.Equal("Shared",r.GetString(0));
            Assert.Equal(2,r.GetInt32(1));
            Assert.True(r.IsDBNull(2) && r.IsDBNull(3) && r.IsDBNull(4));
            Assert.False(r.Read());
        }
        owner.Delete(a.SessionId);
        Assert.Single(owner.History());
        Assert.Equal(1,Assert.Single(svc.Guest()).Count);
        Assert.ThrowsAny<Exception>(()=>owner.Share(false,[a]));
    }

    [Fact]
    public async Task CleanExitReservesOneUnusedGrantForTheFirstLockedPlayback()
    {
        var svc=await Create();
        using(var owner=svc.Unlock(Password))
            owner.Save(owner.Settings with { Active=true,Record=true,Hidden=false,
                Rules=[new(root,"Count",VisibleFields.Count,IncludePrivacy:true)] });
        long revision=0;
        long Install(bool stop,bool pause,Func<long,byte[]> encode,long prepared)
            => prepared>0 ? prepared : ++revision;
        svc.BindCapture(Install);
        var old=revision;
        svc.PrepareNextCapture();
        Assert.True(revision>old);
        long ready=revision;
        svc=PrivacyService.Open(root);
        svc.BindCapture(Install);
        Assert.Equal(ready,revision);
        var epoch=Guid.NewGuid();
        Observe(svc,epoch,0,revision:old);
        Assert.Equal(0,svc.RecordingCount);
        Observe(svc,epoch,0,revision:ready);
        Observe(svc,epoch,11000,true,revision:ready);
        Assert.Equal(1,Assert.Single(svc.Guest()).Count);
        // A crash after consuming the grant must not make it reusable.
        svc=PrivacyService.Open(root);
        svc.BindCapture(Install);
        Assert.True(revision>ready);
        Observe(svc,Guid.NewGuid(),0,revision:ready);
        Assert.Equal(0,svc.RecordingCount);
    }

    [Fact]
    public async Task CaptureRevisionPreventsReplayAndGuestPauseNeedsOwnerResume()
    {
        var svc=await Create();
        long revision=0;
        bool denied=false;
        svc.BindCapture((stop,_,encode,_)=>
        {
            denied=stop;
            var body=encode(++revision);
            Assert.Equal(revision,BitConverter.ToInt64(body,4));
            if(stop)Assert.Equal(128,body[48] & 128);
            return revision;
        });
        using var owner=svc.Unlock(Password);
        var epoch=Guid.NewGuid();
        Observe(svc,epoch,0,revision:revision);
        Observe(svc,epoch,13000,revision:revision);
        owner.KeepPrivate(instance,Assert.Single(owner.Current()).Session.SessionId);
        long prior=revision;
        svc.Pause();
        Assert.True(denied);
        owner.Resume();
        Assert.False(denied);
        Observe(svc,epoch,14000,revision:prior);
        Assert.Empty(owner.Current());
        Observe(svc,epoch,16000,revision:revision);
        Observe(svc,epoch,30000,true,revision:revision);
        var rows=owner.History();
        Assert.Equal(2,rows.Count);
        Assert.All(rows,x=>Assert.True(x.ExplicitPrivate));
        Assert.Equal(27000,rows.Sum(x=>x.Session.PlayedMs));
    }

    [Fact]
    public async Task HiddenAutoGrantsStayPrivateUntilReviewedAndOriginalPolicyCannotBeReplayed()
    {
        var svc=await Create();
        using var first=svc.Unlock(Password);
        using var second=svc.Unlock(Password);
        first.Save(first.Settings with { Active=true,Record=true,Rules=[new(root,"Allowed",IncludePrivacy:true)] });
        Assert.True(first.Revoked && second.Revoked);
        var epoch=Guid.NewGuid();
        Observe(svc,epoch,0);
        Observe(svc,epoch,12780,true);
        Assert.Empty(svc.Guest());
        using var owner=svc.Unlock(Password);
        var grant=Assert.Single(owner.History()).Grant;
        Assert.NotNull(grant);
        owner.Share(false,[grant]);
        Assert.Equal("Allowed",Assert.Single(svc.Guest()).Name);
        owner.Save(owner.Settings with { Directories=[new(root,Record:true)] });
        Assert.Empty(svc.Guest());
        owner.Save(owner.Settings with { Directories=[] });
        Assert.True(Assert.Single(owner.History()).ExplicitPrivate);
        Assert.Empty(svc.Guest());
    }

    [Fact]
    public async Task RestoredBackupRequiresSeparateCredentialsAndRemainsLockedHiddenPaused()
    {
        var svc=await Create();
        var backup=root+".ptbackup";
        try
        {
            using var owner=svc.Unlock(Password);
            var epoch=Guid.NewGuid();
            Observe(svc,epoch,0);
            Observe(svc,epoch,15000,true);
            var session=Assert.Single(owner.History()).Session;
            owner.Share(false,[new(session.SessionId,"Shared")]);
            owner.Backup(backup);
            owner.Delete(session.SessionId);
            Assert.Empty(owner.History());
            owner.Restore(Password,backup,Password,false);
            Assert.True(owner.Revoked);
            svc=PrivacyService.Open(root);
            Assert.True(svc.CaptureStopped);
            Assert.Empty(svc.Guest());
            using var recovered=svc.Unlock(Password);
            Assert.Null(Assert.Single(recovered.History()).Grant);
            Assert.Empty(recovered.Settings.Rules);
        }
        finally { File.Delete(backup); }
    }

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public async Task DiscardingAShortSessionAlsoDiscardsItsPrivateChoice(bool crash)
    {
        var svc=await Create();
        var epoch=Guid.NewGuid();
        Observe(svc,epoch,0);
        Observe(svc,epoch,1000);
        using (var owner=svc.Unlock(Password))
        {
            var id=Assert.Single(owner.Current()).Session.SessionId;
            owner.KeepPrivate(instance,id);
        }
        if (!crash) Observe(svc,epoch,1500,true);
        using var result=PrivacyService.Open(root).Unlock(Password);
        Assert.Empty(result.History());
        using var c=result.Owner.Database.Open();
        using var cmd=Database.Command(c,null,"SELECT COUNT(*) FROM Authorization");
        Assert.Equal(0L,cmd.ExecuteScalar());
    }

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public async Task KeepPrivateSurvivesInterruptedPlaybackBeforeOwnerReturns(bool anotherMovie)
    {
        var svc=await Create();
        var epoch=Guid.NewGuid();
        Observe(svc,epoch,0);
        Observe(svc,epoch,12500);
        Guid id;
        using (var owner=svc.Unlock(Password))
        {
            id=Assert.Single(owner.Current()).Session.SessionId;
            owner.KeepPrivate(instance,id);
        }
        svc=PrivacyService.Open(root);
        if (anotherMovie) Observe(svc,Guid.NewGuid(),14000);
        using var result=svc.Unlock(Password);
        var recovered=Assert.Single(result.History(),x=>x.Session.SessionId==id);
        Assert.Equal("Interrupted",recovered.Session.EndReason);
        Assert.True(recovered.ExplicitPrivate);
        Assert.Null(recovered.Grant);
        Assert.Empty(svc.Guest());
    }

    [Fact]
    public async Task RestartClosesOnlyUnfinishedConfirmedHistoryWithoutPublication()
    {
        var svc=await Create();
        using(var owner=svc.Unlock(Password))
            owner.Save(owner.Settings with {Hidden=false,Rules=[new(root,"Approved")]});
        var epoch=Guid.NewGuid();
        Observe(svc,epoch,0);
        Observe(svc,epoch,12500);
        using(var live=svc.Unlock(Password))
            Assert.Null(Assert.Single(live.History()).Session.EndedUtc);
        svc=PrivacyService.Open(root);
        using var result=svc.Unlock(Password);
        var interrupted=Assert.Single(result.History());
        Assert.Equal(DateTimeOffset.UnixEpoch.AddMilliseconds(12500),interrupted.Session.EndedUtc);
        Assert.Equal(12500,interrupted.Session.PlayedMs);
        Assert.Null(interrupted.Grant);
        Assert.Empty(svc.Guest());
    }

    [Theory]
    [InlineData("prepared")]
    [InlineData("applied")]
    public async Task InterruptedPublicationReplaysOnlyItsOriginalCommit(string checkpoint)
    {
        var svc=await Create();
        using (var setup=svc.Unlock(Password))
            setup.Save(setup.Settings with { Hidden=false, Rules=[new(root,"Visible")] });
        int calls=0;
        PublicationLedger.Checkpoint.Value=point=>
        {
            if (point==checkpoint) { calls++; throw new IOException("Simulated power loss"); }
        };
        try
        {
            var first=Guid.NewGuid();
            Observe(svc,first,0);
            Observe(svc,first,11000,true);
        }
        finally { PublicationLedger.Checkpoint.Value=null; }
        Assert.Equal(1,calls);
        svc=PrivacyService.Open(root);
        Assert.Equal(1,Assert.Single(svc.Guest()).Count);
        svc=PrivacyService.Open(root);
        Assert.Equal(11000,Assert.Single(svc.Guest()).PlayedMs);
        var second=Guid.NewGuid();
        Observe(svc,second,12000);
        Observe(svc,second,27000,true);
        Assert.Equal(2,Assert.Single(svc.Guest()).Count);
        using var owner=svc.Unlock(Password);
        Assert.Equal(2,owner.History().Count);
        Assert.Equal(26000,Assert.Single(svc.Guest()).PlayedMs);
        owner.Share(false,[]);
        Assert.Empty(PrivacyService.Open(root).Guest());
    }

    [Fact]
    public async Task DamagedPublicProjectionStaysEmptyUntilRebuiltByOwner()
    {
        var svc=await Create();
        using (var setup=svc.Unlock(Password))
            setup.Save(setup.Settings with { Hidden=false, FieldLimit=VisibleFields.Count, Rules=[new(root,"Visible")] });
        var epoch=Guid.NewGuid();
        Observe(svc,epoch,0);
        Observe(svc,epoch,12000,true);
        var row=Assert.Single(svc.Guest());
        Assert.Null(row.PlayedMs);
        Assert.Null(row.Last);
        var rev=PrivacyPolicy.Decode(PrivacyVault.Open(root).Policy).Revision;
        var receipt=PublicationLedger.PathFor(root,rev);
        File.WriteAllBytes(receipt,[1,2,3]);
        svc=PrivacyService.Open(root);
        Assert.Empty(svc.Guest());
        using var owner=svc.Unlock(Password);
        var item=Assert.Single(owner.History());
        Assert.Equal(row,Assert.Single(svc.Guest()));
        owner.ApplyGrants(owner.PreviewGrants(new([item.Session.SessionId],GrantAction.Transfer)).Token);
        var grant=new PrivacyGrant(item.Session.SessionId,"Edited");
        Assert.Null(Assert.Single(owner.Preview(false,[grant])).PlayedMs);
        owner.Share(false,[grant]);
        Assert.Null(Assert.Single(svc.Guest()).PlayedMs);
        Assert.Equal(VisibleFields.Count,Assert.Single(owner.History()).Grant!.Fields);
    }

    [Fact]
    public async Task HostRevocationDuringRecordEditRollsBackTheStagedChange()
    {
        var service=await Create();
        using var owner=service.Unlock(Password);
        int checks=0;
        var folder=Path.GetDirectoryName(owner.Owner.Database.Path);
        DiskSpace.Probe.Value=path=>
        {
            if(path==folder && ++checks==2) owner.HostRevoked=()=>true;
            return long.MaxValue;
        };
        Assert.Throws<ObjectDisposedException>(()=>owner.Edit(new(RecordAction.CreateTag,Name:"Expired")));
        Assert.True(owner.Revoked);
        DiskSpace.Probe.Value=null;
        using var next=service.Unlock(Password);
        Assert.Empty(next.Read(new()).Folders);
    }

    [Fact]
    public async Task StaleLiveReviewCannotStopRecordingOrDeleteAnEndedSession()
    {
        var service=await Create();
        var epoch=Guid.NewGuid();
        Observe(service,epoch,0);
        Observe(service,epoch,12000);
        using var owner=service.Unlock(Password);
        var row=Assert.Single(owner.Read(new()).Rows);
        var id=row.Session.SessionId;
        var review=owner.ReviewPlaying(instance,epoch,id);
        owner.Rename(row.MovieKey,"Renamed");
        Assert.Throws<InvalidOperationException>(()=>owner.DeletePlaying(instance,epoch,review));
        Assert.False(service.AnyTimingBlock(instance));
        Assert.Equal(id,Assert.Single(owner.Current()).Session.SessionId);
        review=owner.ReviewPlaying(instance,epoch,id);
        owner.KeepPrivate(instance,id);
        Assert.Throws<InvalidOperationException>(()=>owner.DeletePlaying(instance,epoch,review));
        Assert.False(service.AnyTimingBlock(instance));
        review=owner.ReviewPlaying(instance,epoch,id);
        Observe(service,epoch,14000,true);
        Observe(service,Guid.NewGuid(),15000);
        Assert.Throws<InvalidOperationException>(()=>owner.DeletePlaying(instance,epoch,review));
        Assert.NotEqual(id,Assert.Single(owner.Current()).Session.SessionId);
        Assert.Equal(id,Assert.Single(owner.History()).Session.SessionId);
    }

    [Fact]
    public async Task FailedLiveDeletionReportsTheDurableStopAndKeepsTheHistory()
    {
        var service=await Create();
        var epoch=Guid.NewGuid();
        Observe(service,epoch,0);
        Observe(service,epoch,12000);
        using var owner=service.Unlock(Password);
        var id=Assert.Single(owner.Current()).Session.SessionId;
        var review=owner.ReviewPlaying(instance,epoch,id);
        Observe(service,epoch,14000);
        using(var c=owner.Owner.Database.Open())
        using(var fail=Database.Command(c,null,"CREATE TRIGGER fail BEFORE DELETE ON Session BEGIN SELECT RAISE(ABORT,'failed'); END"))
            fail.ExecuteNonQuery();
        Assert.Equal(RemovalResult.StoppedOnly,owner.DeletePlaying(instance,epoch,review));
        Assert.True(service.AnyTimingBlock(instance));
        Observe(service,epoch,16000);
        Assert.Empty(owner.Current());
        var stopped=Assert.Single(owner.History());
        Assert.Equal(id,stopped.Session.SessionId);
        Assert.NotNull(stopped.Session.EndedUtc);
        Assert.Equal(14000,stopped.Session.PlayedMs);
        Assert.True(stopped.ExplicitPrivate);
    }

    [Fact]
    public async Task DeleteWhilePlayingPreventsRecreationAcrossHostRestart()
    {
        var svc=await Create();
        var epoch=Guid.NewGuid();
        Observe(svc,epoch,0);
        Observe(svc,epoch,12000);
        using (var owner=svc.Unlock(Password))
        {
            owner.Delete(Assert.Single(owner.Current()).Session.SessionId);
            Assert.True(svc.AnyTimingBlock(instance));
            Assert.Empty(owner.Current());
            Assert.Empty(owner.History());
        }
        svc=PrivacyService.Open(root);
        Observe(svc,epoch,13000);
        Observe(svc,epoch,29000,true);
        using var again=svc.Unlock(Password);
        Assert.Empty(again.History());
        var next=Guid.NewGuid();
        Observe(svc,next,30000);
        Observe(svc,next,47000,true);
        Assert.Single(again.History());
    }

    [Fact]
    public async Task SettledPublisherReceiptsCanSurviveOwnerCredentialRotation()
    {
        var svc=await Create();
        using (var setup=svc.Unlock(Password))
            setup.Save(setup.Settings with { Hidden=false,Rules=[new(root,"Limited",VisibleFields.Count)] });
        var epoch=Guid.NewGuid();
        Observe(svc,epoch,0);
        Observe(svc,epoch,12000,true);
        using (var owner=svc.Unlock(Password)) Assert.Single(owner.History());
        const string next="new owner password secure";
        svc.Reset(Password,false,next,PrivacyVault.NewRecoveryCode());
        using var active=svc.Unlock(next);
        Assert.Single(active.History());
        Assert.Equal(1,Assert.Single(svc.Guest()).Count);
        Assert.Null(Assert.Single(svc.Guest()).PlayedMs);
    }

    [Fact]
    public async Task ReplayingWholeOldPublicVersionCannotOverrideIndependentWatermark()
    {
        var svc=await Create();
        using (var setup=svc.Unlock(Password))
            setup.Save(setup.Settings with { Hidden=false, Rules=[new(root,"Same")] });
        var epoch=Guid.NewGuid();
        Observe(svc,epoch,0);
        Observe(svc,epoch,11000,true);
        var revision=PrivacyPolicy.Decode(PrivacyVault.Open(root).Policy).Revision;
        var db=Path.Combine(root,"public",revision.ToString("N"),"public.db");
        var ledger=PublicationLedger.PathFor(root,revision);
        var oldDatabase=File.ReadAllBytes(db);
        var oldReceipts=File.ReadAllBytes(ledger);
        epoch=Guid.NewGuid();
        Observe(svc,epoch,12000);
        Observe(svc,epoch,25000,true);
        Assert.Equal(2,Assert.Single(svc.Guest()).Count);
        File.WriteAllBytes(db,oldDatabase);
        File.WriteAllBytes(ledger,oldReceipts);
        svc=PrivacyService.Open(root);
        Assert.Empty(svc.Guest());
        using var owner=svc.Unlock(Password);
        Assert.Equal(2,owner.History().Count);
        Assert.Equal(2,Assert.Single(svc.Guest()).Count);
        Assert.Equal(24000,Assert.Single(svc.Guest()).PlayedMs);
    }

    public void Dispose()
    {
        Microsoft.Data.Sqlite.SqliteConnection.ClearAllPools();
        if(Directory.Exists(root)) Directory.Delete(root, true);
        if(Directory.Exists(root+"-export")) Directory.Delete(root+"-export",true);
    }
}
