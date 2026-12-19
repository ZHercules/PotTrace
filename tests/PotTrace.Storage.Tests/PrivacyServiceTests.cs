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
    private async Task<PrivacyService> Create()
    {
        var db = await Database.CreateAsync(Path.Combine(root,"pottrace.db"));
        File.WriteAllBytes(Media, []);
        return PrivacyService.Create(root, Password, PrivacyVault.NewRecoveryCode(), db, []);
    }

    private void Observe(PrivacyService service, Guid epoch, int ms, bool close = false, string? path = null,long revision=0)
    {
        service.Apply(new PlaybackEvent {
            InstanceId = instance, Sequence = ++seq, MediaEpoch = epoch, MonotonicMs = ms,
            ObservedAtUtc = DateTimeOffset.UnixEpoch.AddMilliseconds(ms),
            Kind = close ? PlaybackEventKind.Stopped : ms == 0 ? PlaybackEventKind.MediaOpened : PlaybackEventKind.Snapshot,
            SourcePath = path ?? Media, PositionMs = ms, Rate = 1, State = PlaybackState.Playing, CaptureRevision=revision
        }, CaptureMode.Detailed);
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
        Assert.Single(rows,x=>x.Automatic);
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
    public async Task CaptureRevisionPreventsReplayAndGuestPauseNeedsOwnerResume()
    {
        var svc=await Create();
        long revision=0;
        bool denied=false;
        svc.BindCapture((stop,_,encode)=>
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

    public void Dispose()
    {
        Microsoft.Data.Sqlite.SqliteConnection.ClearAllPools();
        if(Directory.Exists(root)) Directory.Delete(root, true);
    }
}
