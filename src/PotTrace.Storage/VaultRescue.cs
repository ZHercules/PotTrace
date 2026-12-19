using System.Security.Cryptography;
using System.Text.Json;
using Microsoft.Data.Sqlite;
using PotTrace.Core;
using Sodium;
using static PotTrace.Storage.VaultFiles;

namespace PotTrace.Storage;

public sealed record VaultRescue(long PendingBatches,bool Quarantined);

public sealed partial class PrivacyVault
{
    // This is never an alternate way to open a bound installation. A failed
    // policy, database or queue check with an intact binding is a different fault.
    public static bool CanRescue(string directory)
    {
        var root=Path.Combine(directory,"vault");
        if(!Directory.Exists(root)) return false;
        Regular(directory);
        Regular(root);
        if(!Present(BindingPath(directory))) return true;
        Regular(BindingPath(directory));
        try { Load(directory); return false; }
        catch(Exception error) when(error is CryptographicException or JsonException or InvalidDataException)
        { return true; }
    }

    private static string Unique(IEnumerable<string> paths)
    {
        var found=paths.Take(2).ToArray();
        if(found.Length!=1) throw new InvalidDataException("Expected one encrypted history generation and database.");
        Regular(found[0]);
        return found[0];
    }

    private static VaultManifest RescueManifest(string folder)
    {
        // The self-signature alone provides no trust. Credential authentication
        // below binds the identity and its three public keys to the key package.
        var bytes=Read(Path.Combine(folder,"manifest"),16384);
        if(bytes.Length<=64) throw new InvalidDataException();
        var candidate=JsonSerializer.Deserialize<VaultManifest>(bytes.AsSpan(64));
        if(candidate?.Identity is not { Format:1, Signer.Length:32, Writer.Length:32, Recipient.Length:32 } id ||
            id.Library==Guid.Empty || id.Generation==Guid.Empty ||
            id.Generation!=Guid.ParseExact(Path.GetFileName(folder),"N"))
            throw new InvalidDataException("Invalid vault identity.");
        return Verify<VaultManifest>(bytes,id.Signer);
    }

    private static void RequireChanged(VaultBackupAccess access,string value,bool recovery,byte[] keys)
    {
        byte[] prior;
        try { prior=VaultKeys.BackupKey(access,value,recovery); }
        catch(CryptographicException) { return; }
        try
        {
            if(CryptographicOperations.FixedTimeEquals(prior,keys.AsSpan(96,32)))
                throw new ArgumentException("Choose new credentials.");
        }
        finally { CryptographicOperations.ZeroMemory(prior); }
    }

    public static VaultRescue Rescue(string directory,string credential,bool recovery,string newPassword,string newRecovery)
    {
        directory=Path.GetFullPath(directory);
        if(!CanRescue(directory)) throw new InvalidOperationException("Offline rescue requires a lost binding.");
        var root=Path.Combine(directory,"vault");
        var folder=Unique(Directory.EnumerateDirectories(root)
            .Where(path=>Guid.TryParseExact(Path.GetFileName(path),"N",out _)));
        var header=RescueManifest(folder);
        var id=header.Identity;
        var path=Unique(Directory.EnumerateFiles(folder,"*.db").Where(p=>
            Path.GetFileName(p)=="private.db" || p.EndsWith(".private.db",StringComparison.Ordinal)));
        var dbId=id.Generation;
        if(Path.GetFileName(path)!="private.db" &&
            !Guid.TryParseExact(Path.GetFileName(path)[..^".private.db".Length],"N",out dbId))
            throw new InvalidDataException("Invalid database identifier.");
        var envelope=Read(Path.Combine(folder,recovery ? "recovery.wrap" : "password.wrap"),4096);
        var keys=VaultKeys.Unlock(header,envelope,credential,recovery);
        try
        {
            if(keys.Length!=128) throw new CryptographicException();
            using var signer=PublicKeyAuth.GenerateKeyPair(keys[64..96]);
            using var recipient=PublicKeyBox.GenerateKeyPair(keys[32..64]);
            if(!signer.PublicKey.AsSpan().SequenceEqual(id.Signer) ||
                !recipient.PublicKey.AsSpan().SequenceEqual(id.Recipient)) throw new CryptographicException();
            RequireChanged(header.Backup,newPassword,false,keys);
            RequireChanged(header.Backup,newRecovery,true,keys);
            var dataRoot=keys[..32];
            var key=VaultKeys.DatabaseKey(dataRoot,dbId);
            CryptographicOperations.ZeroMemory(dataRoot);
            try { return Rebind(directory,folder,id,recipient,path,dbId,key,newPassword,newRecovery); }
            finally { CryptographicOperations.ZeroMemory(key); }
        }
        finally { CryptographicOperations.ZeroMemory(keys); }
    }

    private static VaultRescue Rebind(string directory,string folder,VaultIdentity identity,KeyPair recipient,
        string path,Guid dbId,byte[] key,string password,string recovery)
    {
        // Opening SQLite may checkpoint or recover a WAL. Only ever do so on a
        // private encrypted copy, leaving the originals untouched on failure.
        var copy=Path.Combine(directory,"vault",$"{Guid.NewGuid():N}.rescue.db");
        var source=new Database(copy,key,create:false);
        PrivacyVault? next=null;
        VaultRescue status;
        bool preserveOriginal;
        try
        {
            using(var file=File.OpenRead(path))
            {
                using(var staging=new FileStream(copy,FileMode.CreateNew,FileAccess.Write,FileShare.None))
                    file.CopyTo(staging);
                if(Present(path+"-wal"))
                {
                    Regular(path+"-wal");
                    File.Copy(path+"-wal",copy+"-wal");
                }
                if(Present(path+"-journal")) throw new InvalidDataException("Unresolved rollback journal.");
            }
            VaultMigration.Verify(source,dbId);
            var policy=PrivacyPolicy.Default(true);
            VaultPosition cursor;
            using(var c=source.Open())
            {
                using(var check=Database.Command(c,null,"PRAGMA cipher_integrity_check"))
                    if(check.ExecuteScalar() is not (null or "ok")) throw new CryptographicException();
                cursor=VaultInbox.ArchiveHead(c);
                next=Prepare(directory,password,recovery,c,policy.Encode(),null,null,identity.Library);
            }
            next.state=next.state with { UserPaused=true };
            using(var owner=next.Decrypt(password,false))
            {
                var archive=new PrivacyArchive(owner.Database,policy.Revision);
                archive.Initialize();
                archive.Cleanup();
                archive.Stage(new(policy.Options,[]),[]);
                var inbox=new VaultInbox(Path.Combine(folder,"inbox"),identity);
                status=StageRescue(owner.Database,inbox,recipient,cursor,out preserveOriginal);
            }
            var initial=!Present(BindingPath(directory));
            if(!CanRescue(directory)) throw new InvalidOperationException("Installation binding changed.");
            Commit(directory,next.state,initial);
        }
        catch
        {
            if(next!=null) Retire(()=>RemoveGeneration(next.Folder));
            throw;
        }
        finally
        {
            source.Revoke();
            Retire(()=>DeleteDatabase(copy));
        }
        if(preserveOriginal)
            Retire(()=>Directory.Move(folder,Path.Combine(directory,"vault",$"quarantine-{identity.Generation:N}")));
        else Retire(()=>RemoveGeneration(folder));
        return status;
    }

    private static VaultRescue StageRescue(Database database,VaultInbox inbox,KeyPair recipient,VaultPosition cursor,
        out bool preserveOriginal)
    {
        preserveOriginal=false;
        using var c=database.Open();
        using var tx=c.BeginTransaction();
        using(var setup=Database.Command(c,tx,"""
            CREATE TABLE IF NOT EXISTS RescueQueue(Sequence INTEGER PRIMARY KEY,Batch TEXT UNIQUE NOT NULL,Payload BLOB NOT NULL);
            """)) setup.ExecuteNonQuery();
        tx.Save("candidate");
        try
        {
            inbox.Recover(cursor,recipient,bytes =>
            {
                var batch=RecoveryBatch(bytes);
                var id=batch.Id.ToString();
                using var prior=Database.Command(c,tx,"SELECT Digest FROM Imported WHERE Batch=$id",("$id",id));
                if(prior.ExecuteScalar() is {} previous)
                {
                    if(previous is byte[] digest && SHA256.HashData(bytes).AsSpan().SequenceEqual(digest)) return;
                    throw new InvalidDataException("Conflicting archived batch.");
                }
                using var stage=Database.Command(c,tx,"""
                    INSERT INTO RescueQueue(Batch,Payload)
                    SELECT $id,$payload WHERE NOT EXISTS(SELECT 1 FROM RescueQueue WHERE Batch=$id AND Payload=$payload)
                    """,("$id",id),("$payload",bytes));
                stage.ExecuteNonQuery();
            },()=>
            {
                tx.Release("candidate");
                tx.Save("candidate");
            });
        }
        catch(Exception error) when(error is InvalidDataException or IOException or CryptographicException
            or JsonException or SqliteException { SqliteErrorCode:19 })
        {
            tx.Rollback("candidate");
            preserveOriginal=true;
            using var flag=Database.Command(c,tx,"INSERT OR REPLACE INTO Metadata VALUES('vault-quarantine','1')");
            flag.ExecuteNonQuery();
        }
        tx.Commit();
        return ReadRescue(c);
    }

    private static SealedUpdate RecoveryBatch(byte[] bytes)
    {
        var batch=JsonSerializer.Deserialize<SealedUpdate>(bytes);
        if(batch?.Update is not {Sessions.Count:>0,Days:not null,Segments:not null,Timeline:not null} update ||
            batch.Id==Guid.Empty || batch.Revision==Guid.Empty ||
            update.Sessions.Any(s=>s==null || s.SessionId==Guid.Empty || s.InstanceId==Guid.Empty ||
                s.MediaEpoch==Guid.Empty || s.SourceId==Guid.Empty || s.StayMs<0 || s.PlayedMs<0))
            throw new InvalidDataException("Invalid sealed update.");
        return batch;
    }

    private static VaultRescue ReadRescue(SqliteConnection c)
    {
        using var exists=Database.Command(c,null,"SELECT 1 FROM sqlite_schema WHERE type='table' AND name='RescueQueue'");
        if(exists.ExecuteScalar()==null) return new(0,false);
        using var count=Database.Command(c,null,"SELECT COUNT(*) FROM RescueQueue");
        using var flag=Database.Command(c,null,"SELECT 1 FROM Metadata WHERE Key='vault-quarantine'");
        return new((long)count.ExecuteScalar()!,flag.ExecuteScalar()!=null);
    }

    public VaultRescue PendingRescue(VaultOwner owner)
    {
        RequireOwner(owner);
        using var c=owner.Database.Open();
        return ReadRescue(c);
    }

    // Deliberate refusal keeps the encrypted evidence separate from both the
    // automatic inbox and the candidates that a future confirmation may import.
    public void QuarantineRescue(VaultOwner owner)
    {
        RequireOwner(owner);
        using var c=owner.Database.Open();
        if(ReadRescue(c).PendingBatches==0) return;
        using var tx=c.BeginTransaction();
        using var isolate=Database.Command(c,tx,"""
            CREATE TABLE IF NOT EXISTS RescueIsolation(Batch TEXT PRIMARY KEY,Payload BLOB NOT NULL);
            INSERT INTO RescueIsolation SELECT Batch,Payload FROM RescueQueue;
            DELETE FROM RescueQueue;
            INSERT OR REPLACE INTO Metadata VALUES('vault-quarantine','1');
            """);
        isolate.ExecuteNonQuery();
        tx.Commit();
    }

    public void ConfirmRescue(VaultOwner owner)
    {
        RequireOwner(owner);
        using var c=owner.Database.Open();
        if(ReadRescue(c).PendingBatches==0) return;
        var revision=PrivacyPolicy.Decode(policy).Revision;
        using var tx=c.BeginTransaction();
        var incomplete=new Dictionary<Guid,SessionRecord>();
        using(var query=Database.Command(c,tx,"SELECT Payload FROM RescueQueue ORDER BY Sequence"))
        using(var rows=query.ExecuteReader())
            while(rows.Read())
            {
                var bytes=(byte[])rows.GetValue(0);
                var digest=SHA256.HashData(bytes);
                SealedUpdate batch;
                try { batch=RecoveryBatch(bytes); }
                finally { CryptographicOperations.ZeroMemory(bytes); }
                using var check=Database.Command(c,tx,"INSERT OR IGNORE INTO Imported VALUES($id,$digest)",
                    ("$id",batch.Id.ToString()),("$digest",digest));
                if(check.ExecuteNonQuery()==0) continue;
                var sessions=new List<SessionRecord>();
                foreach(var s in batch.Update.Sessions)
                {
                    using var deleted=Database.Command(c,tx,
                        "SELECT 1 FROM DeletionTombstone WHERE InstanceId=$instance AND MediaEpoch=$epoch",
                        ("$instance",s.InstanceId.ToString()),("$epoch",s.MediaEpoch.ToString()));
                    if(deleted.ExecuteScalar()!=null) continue;
                    var marked=s.Interrupted("Rescue");
                    sessions.Add(marked);
                    if(s.EndedUtc==null) incomplete[s.SessionId]=marked with {
                        EndedUtc=batch.LastObservation??s.StartedUtc,EndReason="Interrupted" };
                    else incomplete.Remove(s.SessionId);
                    using var hide=Database.Command(c,tx,
                        "DELETE FROM PendingSession WHERE Id=$id; INSERT OR REPLACE INTO Authorization VALUES($r,$id,$value)",
                        ("$r",revision.ToString()),("$id",s.SessionId.ToString()),
                        ("$value",JsonSerializer.Serialize(new Authorization(null,true,false))));
                    hide.ExecuteNonQuery();
                }
                var ids=sessions.Select(s=>s.SessionId).ToHashSet();
                IngestionWriter.Persist(c,tx,new EngineUpdate(sessions,batch.Update.Days.Where(d=>ids.Contains(d.SessionId)).ToArray(),
                    batch.Update.Segments.Where(s=>ids.Contains(s.SessionId)).ToArray(),
                    batch.Update.Timeline.Where(t=>ids.Contains(t.SessionId)).ToArray()));
            }
        if(incomplete.Count>0) IngestionWriter.Persist(c,tx,new(incomplete.Values.ToArray(),[],[],[]));
        using var clear=Database.Command(c,tx,"DELETE FROM RescueQueue");
        clear.ExecuteNonQuery();
        tx.Commit();
    }
}
