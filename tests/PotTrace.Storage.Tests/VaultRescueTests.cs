using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using Microsoft.Data.Sqlite;
using PotTrace.Core;

namespace PotTrace.Storage.Tests;

public sealed class VaultRescueTests : IDisposable
{
    private readonly string root=Directory.CreateTempSubdirectory("PotTrace-Rescue-").FullName;
    private readonly string recovery=PrivacyVault.NewRecoveryCode();
    private readonly string next=PrivacyVault.NewRecoveryCode();
    private readonly PrivacyPolicy policy=PrivacyPolicy.Default(false);
    private const string Password="synthetic rescue password";
    private const string Replacement="synthetic replacement password";
    private const string Marker="synthetic-private-file-394e9";
    private string Data=>Path.Combine(root,"data");
    private string Binding=>VaultFiles.BindingPath(Data);
    private string FileNamed(string pattern)=>Directory.EnumerateFiles(Data,pattern,SearchOption.AllDirectories).Single();

    public VaultRescueTests() => PrivacyVault.BindingDirectory.Value=Path.Combine(root,"local");

    private async Task<PrivacyVault> Create()
    {
        var legacy=await Database.CreateAsync(Path.Combine(Data,"pottrace.db"));
        var vault=PrivacyVault.Create(Data,Password,recovery,legacy,policy.Encode());
        using var owner=vault.Unlock(Password);
        var archive=new PrivacyArchive(owner.Database,policy.Revision);
        archive.Initialize();
        archive.Stage(new(new() { Hidden=false,Rules=[new(Data,"Synthetic")] },[Data]),[]);
        return vault;
    }

    private SessionRecord Session() => new() {
        SessionId=Guid.NewGuid(),SourceId=Guid.NewGuid(),InstanceId=Guid.NewGuid(),MediaEpoch=Guid.NewGuid(),
        SourcePath=Path.Combine(Data,Marker),MovieKey=Marker,IsValid=true,StartedUtc=DateTimeOffset.UnixEpoch,
        StayMs=12000,PlayedMs=12000,EndedUtc=DateTimeOffset.UnixEpoch.AddSeconds(12),EndReason="Stopped"
    };

    private byte[] Batch(SessionRecord s) => JsonSerializer.SerializeToUtf8Bytes(new SealedUpdate(
        Guid.NewGuid(),policy.Revision,new([s],[],[],[]),new() {
            [s.SessionId]=new(new(s.SessionId,"Synthetic"),false,true)
        },s.StartedUtc.AddMilliseconds(s.StayMs)));

    private void Archive(PrivacyVault vault)
    {
        using var owner=vault.Unlock(Password);
        var archive=new PrivacyArchive(owner.Database,policy.Revision);
        vault.Drain(owner,archive);
    }

    [Theory]
    [InlineData(0)]
    [InlineData(128)]
    public async Task InvalidUpdateRollsBackItsWholeImportGroupAndBothCursors(int committed)
    {
        var vault=await Create();
        for(int i=0;i<=committed;i++) vault.Append(Batch(Session()));
        vault.Append("{"u8.ToArray());
        Assert.Throws<JsonException>(()=>Archive(vault));
        Assert.Equal(committed,VaultFiles.Load(Data).Head.Sequence);
        using var owner=vault.Unlock(Password);
        using var connection=owner.Database.Open();
        Assert.Equal(committed,VaultInbox.ArchiveHead(connection).Sequence);
        using var query=Database.Command(connection,null,"SELECT COUNT(*) FROM Imported");
        Assert.Equal((long)committed,query.ExecuteScalar());
        using var sessions=Database.Command(connection,null,"SELECT COUNT(*) FROM Session");
        Assert.Equal((long)committed,sessions.ExecuteScalar());
    }

    [Fact]
    public async Task MultipleImportGroupsCommitEachSessionOnceAcrossRestart()
    {
        var vault=await Create();
        for(int i=0;i<135;i++) vault.Append(Batch(Session()));
        Archive(vault);
        vault=PrivacyVault.Open(Data);
        Archive(vault);
        using var owner=vault.Unlock(Password);
        using var connection=owner.Database.Open();
        var state=VaultFiles.Load(Data);
        Assert.Equal(135,state.Head.Sequence);
        Assert.Equal(state.Head.Sequence,VaultInbox.ArchiveHead(connection).Sequence);
        using var query=Database.Command(connection,null,"SELECT COUNT(*) FROM Session");
        Assert.Equal(135L,query.ExecuteScalar());
        Assert.Empty(Directory.GetFiles(Data,"*.sealed",SearchOption.AllDirectories));
    }

    [Theory]
    [InlineData(true)]
    [InlineData(false)]
    public async Task LostBindingAuthenticatesRekeysAndRequiresSeparatePrivateConfirmation(bool byCode)
    {
        var vault=await Create();
        var archived=Session();
        vault.Append(Batch(archived));
        Archive(vault);
        var pending=Session();
        vault.Append(Batch(pending with { EndedUtc=null,EndReason=null }));
        vault.Append(Batch(pending));
        var prior=VaultFiles.Load(Data);
        Assert.False(PrivacyVault.CanRescue(Data));
        Assert.Throws<InvalidOperationException>(()=>PrivacyVault.Rescue(Data,Password,false,Replacement,next));
        if(byCode) File.Delete(Binding);
        else File.WriteAllBytes(Binding,[0,1,2]);
        File.Delete(FileNamed(byCode?"password.wrap":"recovery.wrap"));
        Assert.True(PrivacyVault.CanRescue(Data));
        var original=File.ReadAllBytes(FileNamed("private.db"));
        Assert.ThrowsAny<CryptographicException>(()=>PrivacyVault.Rescue(Data,
            byCode?PrivacyVault.NewRecoveryCode():"wrong synthetic password",byCode,Replacement,next));
        Assert.True(PrivacyVault.CanRescue(Data));
        Assert.Equal(original,File.ReadAllBytes(FileNamed("private.db")));
        var status=PrivacyVault.Rescue(Data,byCode?recovery:Password,byCode,Replacement,next);
        Assert.Equal(new VaultRescue(2,false),status);
        Assert.False(PrivacyVault.CanRescue(Data));
        var current=VaultFiles.Load(Data);
        Assert.NotEqual(prior.Generation,current.Generation);
        Assert.NotEqual(prior.WriterSeed,current.WriterSeed);
        Assert.NotEqual(prior.Matching,current.Matching);
        Assert.NotEqual(prior.Public,current.Public);
        Assert.True(current.UserPaused);
        var restored=PrivacyVault.Open(Data);
        Assert.Throws<CryptographicException>(()=>restored.Unlock(Password));
        Assert.Throws<CryptographicException>(()=>restored.Reset(recovery,true,Password,PrivacyVault.NewRecoveryCode()));
        var fresh=PrivacyPolicy.Decode(restored.Policy);
        Assert.True(fresh.Paused && fresh.Options.Hidden);
        using(var owner=restored.Unlock(Replacement))
        {
            var archive=new PrivacyArchive(owner.Database,fresh.Revision);
            Assert.Empty(archive.Preferences().Settings.Rules);
            Assert.Empty(archive.Preferences().Excluded);
            restored.Drain(owner,_=>Assert.Fail("Confirmation was bypassed."));
            var history=Assert.Single(archive.History());
            Assert.Equal(archived.SessionId,history.Session.SessionId);
            Assert.Null(history.Grant);
            Assert.Equal(status,restored.PendingRescue(owner));
        }
        restored=PrivacyVault.Open(Data);
        using(var owner=restored.Unlock(Replacement))
        {
            restored.ConfirmRescue(owner);
            restored.ConfirmRescue(owner);
            Assert.Equal(new VaultRescue(0,false),restored.PendingRescue(owner));
            var rows=new PrivacyArchive(owner.Database,fresh.Revision).History();
            Assert.Equal(2,rows.Length);
            var rescued=Assert.Single(rows,row=>row.Session.SessionId==pending.SessionId);
            Assert.True(rescued.ExplicitPrivate);
            Assert.False(rescued.Automatic);
            Assert.Null(rescued.Grant);
            Assert.Equal("Rescue",rescued.Session.LastInterruption);
            Assert.Equal(12000L,rescued.Session.PlayedMs);
        }
        foreach(var file in Directory.EnumerateFiles(root,"*",SearchOption.AllDirectories))
        {
            var bytes=File.ReadAllBytes(file);
            foreach(var secret in new[]{Password,recovery,Replacement,next,Marker,"SQLite format 3"})
                Assert.Equal(-1,bytes.AsSpan().IndexOf(Encoding.UTF8.GetBytes(secret)));
        }
    }

    [Theory]
    [InlineData("*.sealed",false)]
    [InlineData("*.receipt",false)]
    [InlineData("*.receipt",true)]
    public async Task DamagedQueueIsIsolatedWithoutLosingTheArchive(string pattern,bool truncate)
    {
        var vault=await Create();
        var first=Session();
        vault.Append(Batch(first));
        Archive(vault);
        vault.Append(Batch(Session()));
        var path=FileNamed(pattern);
        var bytes=File.ReadAllBytes(path);
        bytes[^1]^=1;
        if(truncate) bytes=bytes[..1];
        File.WriteAllBytes(path,bytes);
        File.Delete(Binding);
        Assert.Equal(new VaultRescue(0,true),PrivacyVault.Rescue(Data,Password,false,Replacement,next));
        var restored=PrivacyVault.Open(Data);
        using var owner=restored.Unlock(Replacement);
        restored.ConfirmRescue(owner);
        var archive=new PrivacyArchive(owner.Database,PrivacyPolicy.Decode(restored.Policy).Revision);
        Assert.Equal(first.SessionId,Assert.Single(archive.History()).Session.SessionId);
        Assert.Equal(bytes,File.ReadAllBytes(FileNamed(pattern)));
        Assert.Contains("quarantine-",FileNamed(pattern));
    }

    [Fact]
    public async Task ADeletedSessionCannotBeReintroducedByACumulativeUpdate()
    {
        var vault=await Create();
        var session=Session();
        vault.Append(Batch(session));
        Archive(vault);
        vault.Append(Batch(session));
        File.Delete(Binding);
        Assert.Equal(1,PrivacyVault.Rescue(Data,Password,false,Replacement,next).PendingBatches);
        var restored=PrivacyVault.Open(Data);
        using var owner=restored.Unlock(Replacement);
        var archive=new PrivacyArchive(owner.Database,PrivacyPolicy.Decode(restored.Policy).Revision);
        archive.Delete(session);
        restored.ConfirmRescue(owner);
        Assert.Empty(archive.History());
    }

    [Fact]
    public async Task ExplicitQuarantineCannotBeImportedByLaterConfirmation()
    {
        var vault=await Create();
        vault.Append(Batch(Session()));
        File.Delete(Binding);
        Assert.Equal(1,PrivacyVault.Rescue(Data,Password,false,Replacement,next).PendingBatches);
        var first=PrivacyVault.Open(Data);
        using(var owner=first.Unlock(Replacement))
        {
            var destination=Path.Combine(root,"synthetic.ptbackup");
            Assert.Throws<InvalidOperationException>(()=>first.Backup(owner,destination));
            Assert.False(File.Exists(destination));
            first.QuarantineRescue(owner);
        }
        var reopened=PrivacyVault.Open(Data);
        using var lease=reopened.Unlock(Replacement);
        Assert.Equal(new VaultRescue(0,true),reopened.PendingRescue(lease));
        reopened.ConfirmRescue(lease);
        var archive=new PrivacyArchive(lease.Database,PrivacyPolicy.Decode(reopened.Policy).Revision);
        Assert.Empty(archive.History());
        using var c=lease.Database.Open();
        using var count=Database.Command(c,null,"SELECT count(*) FROM RescueIsolation");
        Assert.Equal(1L,count.ExecuteScalar());
    }

    [Theory]
    [InlineData(true)]
    [InlineData(false)]
    public async Task DuplicateBatchRequiresAnExactPayloadAndAValidReceipt(bool conflict)
    {
        var vault=await Create();
        var payload=Batch(Session());
        vault.Append(payload);
        Archive(vault);
        var old=JsonSerializer.Deserialize<SealedUpdate>(payload)!;
        vault.Append(conflict?JsonSerializer.SerializeToUtf8Bytes(old with { Revision=Guid.NewGuid() }):payload);
        File.Delete(Binding);
        Assert.Equal(new VaultRescue(0,conflict),PrivacyVault.Rescue(Data,Password,false,Replacement,next));
        var service=PrivacyService.Open(Data);
        Assert.True(service.Paused);
        Assert.Empty(service.Guest());
        using var lease=service.Unlock(Replacement);
        Assert.Equal(new VaultRescue(0,conflict),lease.PendingRescue());
        lease.ConfirmRescue();
        Assert.Single(lease.History());
    }

    [Fact]
    public async Task HostRemainsStoppedAndNoCandidateLeaksUntilConfirmation()
    {
        var vault=await Create();
        vault.Append(Batch(Session()));
        File.Delete(Binding);
        var service=PrivacyService.OpenHost(Data);
        Assert.True(service.NeedsRescue);
        Assert.True(service.CaptureStopped);
        Assert.Empty(service.Guest());
        PrivacyVault.Rescue(Data,Password,false,Replacement,next);
        service=PrivacyService.Open(Data);
        using var lease=service.Unlock(Replacement);
        Assert.Empty(lease.History());
        Assert.Equal(1,lease.PendingRescue().PendingBatches);
        lease.ConfirmRescue();
        Assert.True(Assert.Single(lease.History()).ExplicitPrivate);
        Assert.Empty(service.Guest());
        service.Lock();
        Assert.Throws<ObjectDisposedException>(()=>lease.ConfirmRescue());
    }

    [Fact]
    public async Task MissingSignedTailCannotAuthorizeTheRemainingFrames()
    {
        var vault=await Create();
        vault.Append(Batch(Session()));
        long firstLength=new FileInfo(FileNamed("*.sealed")).Length;
        vault.Append(Batch(Session()));
        using(var stream=File.OpenWrite(FileNamed("*.sealed"))) stream.SetLength(firstLength);
        File.Delete(Binding);
        Assert.Equal(new VaultRescue(0,true),PrivacyVault.Rescue(Data,Password,false,Replacement,next));
        using var lease=PrivacyService.Open(Data).Unlock(Replacement);
        Assert.Empty(lease.History());
    }

    [Fact]
    public async Task AmbiguousArchiveAndDamagedManifestFailWithoutChangingTheOriginals()
    {
        await Create();
        var source=FileNamed("private.db");
        var second=Path.Combine(Path.GetDirectoryName(source)!,$"{Guid.NewGuid():N}.private.db");
        File.Copy(source,second);
        File.Delete(Binding);
        Assert.Throws<InvalidDataException>(()=>PrivacyVault.Rescue(Data,recovery,true,Replacement,next));
        Assert.True(File.Exists(second));
        File.Delete(second);
        var manifest=FileNamed("manifest");
        var bytes=File.ReadAllBytes(manifest);
        bytes[0]^=1;
        File.WriteAllBytes(manifest,bytes);
        Assert.ThrowsAny<CryptographicException>(()=>PrivacyVault.Rescue(Data,recovery,true,Replacement,next));
        Assert.True(File.Exists(source));
        Assert.Equal(bytes,File.ReadAllBytes(manifest));
        Assert.False(File.Exists(Binding));
    }

    [Theory]
    [InlineData(true)]
    [InlineData(false)]
    public async Task OfflineRecoveryUsesCurrentDatabaseAndCursorAfterRotationOrRestore(bool rotate)
    {
        var vault=await Create();
        vault.Append(Batch(Session()));
        Archive(vault);
        var pending=Batch(Session() with { EndedUtc=null,EndReason=null });
        if(rotate)
        {
            vault.Append(pending);
            vault.Reset(Password,false,Replacement,next);
        }
        else
        {
            var backup=Path.Combine(root,"restore.ptbackup");
            using(var owner=vault.Unlock(Password)) vault.Backup(owner,backup);
            vault.Restore(Password,backup,recovery,true,policy.Encode());
            vault.Append(pending);
        }
        File.Delete(Binding);
        var password=rotate?Password:Replacement;
        var status=PrivacyVault.Rescue(Data,rotate?Replacement:Password,false,password,PrivacyVault.NewRecoveryCode());
        Assert.Equal(new VaultRescue(1,false),status);
        var restored=PrivacyVault.Open(Data);
        using var lease=restored.Unlock(password);
        restored.ConfirmRescue(lease);
        var rows=new PrivacyArchive(lease.Database,PrivacyPolicy.Decode(restored.Policy).Revision).History();
        Assert.Equal(2,rows.Length);
        var interrupted=Assert.Single(rows,row=>row.Session.LastInterruption=="Rescue");
        Assert.Equal("Interrupted",interrupted.Session.EndReason);
        Assert.NotNull(interrupted.Session.EndedUtc);
    }

    [Fact]
    public async Task AuthenticationAndArchiveDamageCannotCauseAnEmptyReplacement()
    {
        await Create();
        File.Delete(Binding);
        Assert.Throws<ArgumentException>(()=>PrivacyVault.Rescue(Data,recovery,true,Password,next));
        Assert.Throws<ArgumentException>(()=>PrivacyVault.Rescue(Data,Password,false,Replacement,recovery));
        var path=FileNamed("private.db");
        var bytes=File.ReadAllBytes(path);
        bytes[32]^=1;
        File.WriteAllBytes(path,bytes);
        Assert.ThrowsAny<Exception>(()=>PrivacyVault.Rescue(Data,recovery,true,Replacement,next));
        Assert.True(PrivacyVault.CanRescue(Data));
        Assert.False(File.Exists(Binding));
        Assert.Equal(bytes,File.ReadAllBytes(FileNamed("private.db")));
        Assert.False(File.Exists(Path.Combine(Data,"pottrace.db")));
    }

    public void Dispose()
    {
        SqliteConnection.ClearAllPools();
        PrivacyVault.BindingDirectory.Value=null;
        Directory.Delete(root,true);
    }
}
