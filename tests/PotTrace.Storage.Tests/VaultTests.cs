using System.Security.Cryptography;
using System.Text;
using Microsoft.Data.Sqlite;
using PotTrace.Contracts;
using PotTrace.Core;

namespace PotTrace.Storage.Tests;

public sealed class VaultTests : IDisposable
{
    private const string Password = "synthetic Montréal 😀";
    private const string Replacement = "synthetic replacement password";
    private const string Marker = "private_source_32eca173";
    private readonly string recovery = PrivacyVault.NewRecoveryCode();
    private readonly string root = Directory.CreateTempSubdirectory("PotTrace-Vault-").FullName;
    private string DirectoryPath => Path.Combine(root, "history");
    private string LegacyPath => Path.Combine(DirectoryPath, "pottrace.db");

    public VaultTests() => PrivacyVault.BindingDirectory.Value = Path.Combine(root, "local");

    [Fact]
    public async Task CompactInboxRetainsEveryPayloadAcrossReopenAndMixedSizes()
    {
        var vault=await Create();
        byte[][] data=[[7], new byte[256*1024],RandomNumberGenerator.GetBytes(4096),[8,9]];
        foreach(var item in data) vault.Append(item);
        Assert.Throws<InvalidDataException>(()=>vault.Append(new byte[256*1024+1]));
        var file=Assert.Single(Directory.GetFiles(DirectoryPath,"*.sealed",SearchOption.AllDirectories));
        Assert.InRange(new FileInfo(file).Length,4096,8192);
        var reopened=PrivacyVault.Open(DirectoryPath);
        using var owner=reopened.Unlock(Password);
        int count=0;
        reopened.Drain(owner,bytes=>Assert.Equal(data[count++],bytes));
        Assert.Equal(data.Length,count);
    }

    private async Task<PrivacyVault> Create()
    {
        var db = await Database.CreateAsync(LegacyPath);
        using (var connection = db.Open())
        using (var insert = Database.Command(connection, null, "INSERT INTO Movie VALUES('test',$name)", ("$name", Marker)))
            insert.ExecuteNonQuery();
        return PrivacyVault.Create(DirectoryPath, Password, recovery, db, [1, 2, 3]);
    }

    [Fact]
    public async Task ColdStartRequiresPasswordAndRetainsWalDataWithoutPlaintext()
    {
        await Create();
        Assert.True(PrivacyVault.Exists(DirectoryPath));
        Assert.False(File.Exists(LegacyPath));
        await Assert.ThrowsAnyAsync<Exception>(() => Database.CreateAsync(LegacyPath));
        var cold = PrivacyVault.Open(DirectoryPath);
        cold.Append(Encoding.UTF8.GetBytes(Marker));
        Assert.Throws<CryptographicException>(() => cold.Unlock("invalid test password"));
        Assert.Throws<CryptographicException>(() => cold.Unlock(recovery));
        using var owner = cold.Unlock(Password.Normalize(NormalizationForm.FormD));
        var db = owner.Database;
        using (var c = db.Open())
        using (var select = Database.Command(c, null, "SELECT Name FROM Movie"))
            Assert.Equal(Marker, select.ExecuteScalar());
        Assert.Equal("ok", await db.IntegrityCheckAsync());
        foreach (var file in Directory.EnumerateFiles(root, "*", SearchOption.AllDirectories))
        {
            var bytes = File.ReadAllBytes(file);
            foreach (var text in new[] { Marker, Password, recovery, "SQLite format 3" })
                Assert.Equal(-1,bytes.AsSpan().IndexOf(Encoding.UTF8.GetBytes(text)));
        }
        owner.Dispose();
        Assert.Throws<ObjectDisposedException>(() => db.Open());
    }

    [Fact]
    public async Task LiveWalStaysEncryptedAndDisposingOwnerClosesOutstandingConnections()
    {
        var vault=await Create();
        using var owner=vault.Unlock(Password);
        using var c=owner.Database.Open();
        using var command=Database.Command(c,null,"INSERT INTO Movie VALUES('wal',$name)",("$name",Marker));
        command.ExecuteNonQuery();
        using(var wal=new FileStream(owner.Database.Path+"-wal",FileMode.Open,FileAccess.Read,FileShare.ReadWrite))
        {
            Assert.True(wal.Length>32);
            var bytes=new byte[wal.Length];
            wal.ReadExactly(bytes);
            Assert.Equal(-1,bytes.AsSpan().IndexOf(Encoding.UTF8.GetBytes(Marker)));
        }
        var path=Path.Combine(root,"legacy-export.db");
        Assert.Throws<InvalidOperationException>(()=>Database.BackupTo(c,path));
        Assert.False(File.Exists(path));
        owner.Dispose();
        Assert.Equal(System.Data.ConnectionState.Closed,c.State);
    }

    [Fact]
    public void VersionOneCanMigrateDirectlyWithoutCreatingAnotherPlaintextCopy()
    {
        Directory.CreateDirectory(DirectoryPath);
        var legacy=new Database(LegacyPath);
        using(var c=legacy.Open())
        using(var stream=typeof(Database).Assembly.GetManifestResourceStream("PotTrace.Storage.Migrations.001_initial.sql")!)
        using(var reader=new StreamReader(stream))
        using(var create=Database.Command(c,null,reader.ReadToEnd()))
            create.ExecuteNonQuery();
        var vault=PrivacyVault.Create(DirectoryPath,Password,recovery,legacy,[1]);
        Assert.Empty(Directory.GetFiles(DirectoryPath,"pottrace.db*"));
        using var owner=vault.Unlock(Password);
        using var db=owner.Database.Open();
        Assert.Equal(2,Database.Version(db));
    }

    [Fact]
    public async Task FailedInitialCommitPreservesReadableLegacyHistoryAndPermitsRetry()
    {
        var legacy=await Database.CreateAsync(LegacyPath);
        var local=PrivacyVault.BindingDirectory.Value!;
        var key=VaultFiles.BindingPath(DirectoryPath);
        // A file at the binding directory makes the final commit fail.
        File.WriteAllText(local,"synthetic blocker");
        Assert.ThrowsAny<IOException>(()=>PrivacyVault.Create(DirectoryPath,Password,recovery,legacy,[]));
        File.Delete(local);
        Assert.False(File.Exists(key));
        Assert.False(PrivacyVault.Exists(DirectoryPath));
        Assert.Equal("ok",await legacy.IntegrityCheckAsync());
        var vault=PrivacyVault.Create(DirectoryPath,Password,recovery,legacy,[1]);
        using var owner=vault.Unlock(Password);
        Assert.Equal("ok",await owner.Database.IntegrityCheckAsync());
    }

    [Fact]
    public async Task CancellationDuringFinalVaultBackupSpaceCheckDiscardsStage()
    {
        var vault = await Create();
        using var owner = vault.Unlock(Password);
        using var cancel = new CancellationTokenSource();
        DiskSpace.Probe.Value = path =>
        {
            if (path == root && Directory.EnumerateFiles(root, "*.part").SingleOrDefault() is { } stage)
            {
                // The writer holds the staging file exclusively until it has finished.
                try { using var file = File.OpenRead(stage); cancel.Cancel(); }
                catch (IOException) { }
            }
            return long.MaxValue;
        };
        try
        {
            Assert.Throws<OperationCanceledException>(() =>
                vault.Backup(owner, Path.Combine(root, "backup"), cancel.Token));
        }
        finally { DiskSpace.Probe.Value = null; }
        Assert.Empty(Directory.GetFiles(root));
    }

    [Fact]
    public async Task BackupOfActiveHistoryRestoresOnlyHistoricalRows()
    {
        var legacy=await Database.CreateAsync(LegacyPath);
        var service=PrivacyService.Create(DirectoryPath,Password,recovery,legacy,[]);
        string media=Path.Combine(DirectoryPath,Marker+".mp4");
        File.WriteAllBytes(media,[]);
        var opened=new PlaybackEvent {
            InstanceId=Guid.NewGuid(),MediaEpoch=Guid.NewGuid(),Sequence=1,
            Kind=PlaybackEventKind.MediaOpened,State=PlaybackState.Playing,
            SourcePath=media,PositionMs=0,Rate=1,ObservedAtUtc=DateTimeOffset.UnixEpoch
        };
        service.Apply(opened,CaptureMode.Detailed);
        service.Apply(opened with { Sequence=2,Kind=PlaybackEventKind.Snapshot,MonotonicMs=13000,
            ObservedAtUtc=DateTimeOffset.UnixEpoch.AddSeconds(13),PositionMs=13000 },CaptureMode.Detailed);
        var path=Path.Combine(root,"playing.ptbackup");
        using var owner=service.Unlock(Password);
        owner.Backup(path);
        owner.Restore(Password,path,recovery,true);
        Assert.Empty(service.Guest());
        Assert.True(service.Paused);
        using var restored=service.Unlock(Password);
        var row=Assert.Single(restored.History());
        Assert.NotNull(row.Session.EndedUtc);
        Assert.Equal(13000L,row.Session.PlayedMs);
        Assert.Null(row.Grant);
        Assert.Empty(restored.Current());
    }

    [Fact]
    public async Task RecoveryRekeysTheDatabaseAndUnarchivedQueueAndInvalidatesOldCredentials()
    {
        var vault = await Create();
        var key = vault.MatchingKey;
        var publicKey = vault.PublicKeyMaterial;
        using var prior = vault.Unlock(Password);
        vault.SetPolicy(prior, [9]);
        vault.Append([7]);
        vault.Append([8]);
        var nextCode = PrivacyVault.NewRecoveryCode();
        vault.Reset(recovery, true, Replacement, nextCode);
        Assert.Throws<ObjectDisposedException>(() => prior.Database.Open());
        Assert.Equal(key, vault.MatchingKey);
        Assert.Equal(publicKey, vault.PublicKeyMaterial);
        Assert.Equal(new byte[] { 9 }, vault.Policy);
        Assert.Throws<CryptographicException>(() => vault.Unlock(Password));
        Assert.Throws<CryptographicException>(() => vault.Reset(recovery,true,Password,PrivacyVault.NewRecoveryCode()));
        var restarted = PrivacyVault.Open(DirectoryPath);
        using var owner = restarted.Unlock(Replacement);
        Assert.Throws<IOException>(() => restarted.Drain(owner, _ => throw new IOException("synthetic commit failure")));
        var values = new List<byte>();
        restarted.Drain(owner, data => values.Add(data.Single()));
        restarted.Drain(owner, _ => Assert.Fail("Replayed a committed record."));
        Assert.Equal(new byte[] { 7, 8 }, values);
    }

    [Fact]
    public async Task MissingBindingAndReplayedPolicyCannotReinitializeHistory()
    {
        var vault = await Create();
        using var owner = vault.Unlock(Password);
        var previousFile = Directory.EnumerateFiles(DirectoryPath, "*.policy", SearchOption.AllDirectories).Single();
        var prior = File.ReadAllBytes(previousFile);
        vault.SetPolicy(owner, [4]);
        var policyFile = Directory.EnumerateFiles(DirectoryPath, "*.policy", SearchOption.AllDirectories).Single();
        File.WriteAllBytes(policyFile, prior);
        Assert.ThrowsAny<Exception>(() => PrivacyVault.Open(DirectoryPath));
        Assert.ThrowsAny<Exception>(() => vault.Append([9]));
        File.Delete(Directory.GetFiles(PrivacyVault.BindingDirectory.Value!).Single());
        Assert.True(PrivacyVault.Exists(DirectoryPath));
        Assert.ThrowsAny<Exception>(() => PrivacyVault.Open(DirectoryPath));
        await Assert.ThrowsAnyAsync<Exception>(() => Database.CreateAsync(LegacyPath));
    }

    [Fact]
    public async Task TruncatedConfirmedTailCannotBeSilentlyReplaced()
    {
        var vault = await Create();
        vault.Append([1]);
        var volume = Directory.EnumerateFiles(DirectoryPath, "*.sealed", SearchOption.AllDirectories).Single();
        using (var file = File.OpenWrite(volume)) file.SetLength(file.Length - 1);
        Assert.ThrowsAny<Exception>(() => vault.Append([2]));
        Assert.ThrowsAny<Exception>(() => PrivacyVault.Open(DirectoryPath));
    }

    [Theory]
    [InlineData(true)]
    [InlineData(false)]
    public async Task OldBackupsRestoreIntoAnIndependentInstallationWithOnlyItsCurrentCredentials(bool useRecovery)
    {
        var source=await Create();
        var backup=Path.Combine(root,"synthetic.ptbackup");
        using(var owner=source.Unlock(Password))
        {
            using(var c=owner.Database.Open())
            using(var cmd=Database.Command(c,null,"CREATE TABLE Authorization(Id TEXT); INSERT INTO Authorization VALUES('private');"))
                cmd.ExecuteNonQuery();
            source.Backup(owner,backup);
            Assert.Throws<IOException>(()=>source.Backup(owner,owner.Database.Path));
            Assert.Throws<IOException>(()=>source.Backup(owner,backup));
        }
        var bytes=File.ReadAllBytes(backup);
        foreach(var marker in new[]{Marker,Password,recovery,"SQLite format 3","WriterSeed","Recipient"})
            Assert.Equal(-1,bytes.AsSpan().IndexOf(Encoding.UTF8.GetBytes(marker)));
        source.Reset(Password,false,Replacement,PrivacyVault.NewRecoveryCode());

        var targetDir=Path.Combine(root,"other");
        var legacy=await Database.CreateAsync(Path.Combine(targetDir,"pottrace.db"));
        var targetRecovery=PrivacyVault.NewRecoveryCode();
        var target=PrivacyVault.Create(targetDir,Replacement,targetRecovery,legacy,[1]);
        target.Pause();
        using var prior=target.Unlock(Replacement);
        var credential=useRecovery ? recovery : Password;
        Assert.ThrowsAny<CryptographicException>(()=>target.Restore(Password,backup,credential,useRecovery,[2]));
        Assert.ThrowsAny<CryptographicException>(()=>target.Restore(Replacement,backup,Replacement,false,[2]));
        bytes[^1]^=1;
        var tampered=Path.Combine(root,"tampered.ptbackup");
        File.WriteAllBytes(tampered,bytes);
        Assert.ThrowsAny<CryptographicException>(()=>target.Restore(Replacement,tampered,credential,useRecovery,[2]));
        Assert.Equal("ok",await prior.Database.IntegrityCheckAsync());
        target.Restore(Replacement,backup,credential,useRecovery,[2]);
        Assert.Throws<ObjectDisposedException>(()=>prior.Database.Open());
        Assert.Single(Directory.EnumerateFiles(Path.Combine(targetDir,"backups"),"*.ptbackup"));
        target=PrivacyVault.Open(targetDir);
        Assert.True(target.UserPaused);
        Assert.Equal(new byte[]{2},target.Policy);
        Assert.Throws<CryptographicException>(()=>target.Unlock(Password));
        using(var owner=target.Unlock(Replacement))
        using(var c=owner.Database.Open())
        {
            using var movie=Database.Command(c,null,"SELECT Name FROM Movie");
            Assert.Equal(Marker,movie.ExecuteScalar());
            using var permissions=Database.Command(c,null,"SELECT COUNT(*) FROM sqlite_schema WHERE name='Authorization'");
            Assert.Equal(0L,permissions.ExecuteScalar());
        }
        target.Reset(targetRecovery,true,Password,PrivacyVault.NewRecoveryCode());
        Assert.True(PrivacyVault.Open(targetDir).UserPaused);
        using var finalOwner=target.Unlock(Password);
        Assert.Equal("ok",await finalOwner.Database.IntegrityCheckAsync());
    }

    [Fact]
    public async Task GuestPauseSurvivesRestartAndOnlyALiveOwnerCanResume()
    {
        var vault=await Create();
        Assert.False(vault.UserPaused);
        using var stale=vault.Unlock(Password);
        stale.Dispose();
        vault.Pause();
        vault.Pause();
        Assert.Throws<ObjectDisposedException>(()=>vault.Resume(stale));
        File.WriteAllText(Path.Combine(DirectoryPath,"settings.json"),"""{"UserPaused":false}""");
        var restarted=PrivacyVault.Open(DirectoryPath);
        Assert.True(restarted.UserPaused);
        using var another=vault.Unlock(Password);
        Assert.Throws<ObjectDisposedException>(()=>restarted.Resume(another));
        using var owner=restarted.Unlock(Password);
        restarted.Resume(owner);
        Assert.False(PrivacyVault.Open(DirectoryPath).UserPaused);
    }

    [Fact]
    public async Task ThrottleSurvivesRestartAndCoversBothCredentials()
    {
        var vault=await Create();
        for(int i=0;i<5;i++)
            Assert.Throws<CryptographicException>(()=>vault.Unlock("wrong synthetic password"));
        vault=PrivacyVault.Open(DirectoryPath);
        Assert.True(vault.RetryAfter>TimeSpan.Zero);
        Assert.Throws<CryptographicException>(()=>vault.Unlock(Password));
        Assert.Throws<CryptographicException>(()=>vault.Reset(recovery,true,Replacement,PrivacyVault.NewRecoveryCode()));
    }

    [Fact]
    public async Task SingleEnvelopeLossStillAllowsRecoveryAndCiphertextEditsPreventReplay()
    {
        var vault=await Create();
        File.Delete(Directory.EnumerateFiles(DirectoryPath,"password.wrap",SearchOption.AllDirectories).Single());
        vault=PrivacyVault.Open(DirectoryPath);
        Assert.Throws<CryptographicException>(()=>vault.Unlock(Password));
        vault.Reset(recovery,true,Replacement,PrivacyVault.NewRecoveryCode());
        vault.Append([9]);
        var volume=Directory.EnumerateFiles(DirectoryPath,"*.sealed",SearchOption.AllDirectories).Single();
        var bytes=File.ReadAllBytes(volume);
        bytes[^1]^=1;
        File.WriteAllBytes(volume,bytes);
        Assert.Throws<CryptographicException>(()=>vault.Append([2]));
        using var owner=vault.Unlock(Replacement);
        Assert.Throws<CryptographicException>(()=>vault.Drain(owner,_=>Assert.Fail("Untrusted record was imported.")));
        Assert.Throws<CryptographicException>(()=>PrivacyVault.Open(DirectoryPath));
    }

    public void Dispose()
    {
        SqliteConnection.ClearAllPools();
        PrivacyVault.BindingDirectory.Value = null;
        Directory.Delete(root, true);
    }
}
