using System.Security.Cryptography;
using System.Text.Json;
using Microsoft.Data.Sqlite;
using Sodium;
using static PotTrace.Storage.VaultFiles;

namespace PotTrace.Storage;

// The host serializes all operations while it holds the installation lock.
// A generation is made live only by replacing the current user's binding.
public sealed partial class PrivacyVault
{
    internal static AsyncLocal<string?> BindingDirectory { get; } = new();
    private readonly string directory;
    private readonly HashSet<VaultOwner> owners=[];
    private VaultBinding state;
    private VaultManifest manifest;
    private byte[] policy;
    private string Folder => Path.Combine(directory,"vault",state.Generation.ToString("N"));
    private string DatabasePath => DatabaseFile(state.DatabaseId);
    private string DatabaseFile(Guid id) => Path.Combine(Folder,id==state.Generation ? "private.db" : $"{id:N}.private.db");
    private string PolicyFile(long revision) => Path.Combine(Folder,$"{revision:x16}.policy");
    private string Envelope(bool recovery) => Path.Combine(Folder,recovery ? "recovery.wrap" : "password.wrap");
    internal string InboxFolder => Path.Combine(Folder,"inbox");
    private VaultInbox Inbox => new(InboxFolder,manifest.Identity);
    public byte[] Policy => policy.ToArray();
    public byte[] MatchingKey => state.Matching.ToArray();
    public byte[] PublicKeyMaterial => state.Public.ToArray();
    public bool UserPaused => state.UserPaused;
    internal bool Concealed => state.Concealed;
    public TimeSpan RetryAfter => TimeSpan.FromTicks(Math.Max(0,state.RetryUtc-DateTime.UtcNow.Ticks));
    public static string NewRecoveryCode() => VaultKeys.NewRecoveryCode();

    public static bool Exists(string directory) => Present(Path.Combine(directory,"privacy.enabled"))
        || Present(Path.Combine(directory,"privacy.capture"))
        || Present(Path.Combine(directory,"vault")) || Present(Path.Combine(directory,"public"))
        || Present(BindingPath(directory));

    private PrivacyVault(string directory,VaultBinding state)
    {
        this.directory=directory;
        this.state=state;
        var header=ReadPinned(Path.Combine(Folder,"manifest"),state.ManifestHash,16384);
        manifest=Verify<VaultManifest>(header,state.Signer);
        var id=manifest.Identity;
        if(id.Format!=1 || id.Generation!=state.Generation || !id.Signer.AsSpan().SequenceEqual(state.Signer))
            throw new CryptographicException();
        using var writer=PublicKeyAuth.GenerateKeyPair(state.WriterSeed);
        if(!writer.PublicKey.AsSpan().SequenceEqual(id.Writer)) throw new CryptographicException();
        var signed=ReadPinned(PolicyFile(state.Revision),state.PolicyHash);
        var package=Verify<VaultPolicy>(signed,id.Signer);
        if(package.Generation!=id.Generation || package.Revision!=state.Revision)
            throw new CryptographicException();
        policy=package.Content;
        ValidateFiles();
        Inbox.Read(state);
    }

    public static PrivacyVault Open(string directory)
    {
        directory=Path.GetFullPath(directory);
        return new PrivacyVault(directory,Load(directory));
    }

    private void ValidateFiles()
    {
        Regular(Path.Combine(directory,"vault"));
        Regular(Folder);
        if(!DatabaseSalt(DatabasePath).AsSpan().SequenceEqual(state.DatabaseSalt) ||
            !(ValidEnvelope(Envelope(false),manifest.PasswordHash) || ValidEnvelope(Envelope(true),manifest.RecoveryHash)))
            throw new CryptographicException();
    }

    private void Check()
    {
        var current=Load(directory);
        if(current.Generation!=state.Generation || current.Revision!=state.Revision || current.DatabaseId!=state.DatabaseId
            || !current.ManifestHash.AsSpan().SequenceEqual(state.ManifestHash)
            || !current.PolicyHash.AsSpan().SequenceEqual(state.PolicyHash))
            throw new CryptographicException();
        state=current;
        ValidateFiles();
        ReadPinned(Path.Combine(Folder,"manifest"),state.ManifestHash,16384);
        ReadPinned(PolicyFile(state.Revision),state.PolicyHash);
    }

    private void Save(VaultBinding next)
    {
        Commit(directory,next);
        state=next;
    }

    private VaultOwner Decrypt(string credential,bool recovery)
    {
        var keys=VaultKeys.Unlock(manifest,Read(Envelope(recovery),4096),credential,recovery);
        try
        {
            var owner=new VaultOwner(this,manifest.Identity,state.DatabaseId,DatabasePath,keys);
            try { VaultMigration.Verify(owner.Database,state.DatabaseId); }
            catch { owner.Dispose(); throw; }
            owners.Add(owner);
            return owner;
        }
        finally { CryptographicOperations.ZeroMemory(keys); }
    }

    public VaultOwner Unlock(string password) => Authenticate(password,false);

    private VaultOwner Authenticate(string credential,bool recovery)
    {
        Check();
        if(RetryAfter>TimeSpan.Zero) throw new CryptographicException();
        VaultOwner owner;
        try { owner=Decrypt(credential,recovery); }
        catch(Exception error) when(error is ArgumentException or CryptographicException or IOException or FormatException)
        {
            int failures=Math.Min(10,state.Failures+1);
            long retry=failures<5 ? 0 : DateTime.UtcNow.AddSeconds(Math.Min(900,30 << (failures-5))).Ticks;
            Save(state with { Failures=failures,RetryUtc=retry });
            throw new CryptographicException();
        }
        if(state.Failures>0)
        {
            try { Save(state with { Failures=0,RetryUtc=0 }); }
            catch { owner.Dispose(); throw; }
        }
        return owner;
    }

    internal void Release(VaultOwner owner) => owners.Remove(owner);

    private void RequireOwner(VaultOwner owner)
    {
        if(owner.Closed || owner.Vault!=this || owner.Generation!=state.Generation || !owners.Contains(owner))
            throw new ObjectDisposedException(nameof(VaultOwner));
        Check();
    }

    public void SetPolicy(VaultOwner owner,byte[] policy)
    {
        RequireOwner(owner);
        SwitchPolicy(owner,policy,state);
    }

    public void Pause(bool conceal=false)
    {
        Check();
        if(!state.UserPaused || conceal && !state.Concealed)
            Save(state with { UserPaused=true,Concealed=state.Concealed || conceal });
    }

    internal void ReserveCapture(long revision)
    {
        Check();
        Save(state with { NextCapture=revision });
    }

    internal long TakeCapture()
    {
        Check();
        var ready=state.NextCapture;
        if (ready!=0) Save(state with { NextCapture=0 });
        return ready;
    }

    public void Resume(VaultOwner owner)
    {
        RequireOwner(owner);
        if(state.UserPaused || state.Concealed) Save(state with { UserPaused=false,Concealed=false });
    }

    private void SwitchPolicy(VaultOwner owner,byte[] policy,VaultBinding next)
    {
        var revision=checked(state.Revision+1);
        var signed=Signed(new VaultPolicy(state.Generation,revision,policy),owner.Signing);
        if(signed.Length>8*1024*1024) throw new InvalidDataException("Policy too large.");
        var previous=PolicyFile(state.Revision);
        Write(PolicyFile(revision),signed,replace:true);
        Save(next with { Revision=revision,PolicyHash=SHA256.HashData(signed),NextCapture=0,PendingPublicId=null });
        this.policy=policy.ToArray();
        Retire(()=>File.Delete(previous));
    }

    public void Append(byte[] plaintext) => Append(plaintext,null);

    internal void Append(byte[] plaintext,Guid? publication)
    {
        Check();
        var next=Inbox.Append(state.Tail,state.WriterSeed,plaintext);
        // Commit the obligation together with the sealed grant. An existing
        // obligation must not be replaced by a later, unrelated publication.
        // Multiple outstanding grants require an owner rebuild.
        var pending=publication==null ? state.PendingPublicId :
            state.PendingPublicId==null ? publication : Guid.Empty;
        Save(state with { Tail=next,PendingPublicId=pending });
    }

    public void Drain(VaultOwner owner,Action<byte[]> import) =>
        DrainCore(owner,(bytes,_,_)=>{ import(bytes); return true; });

    // Owner-only verification of the pending observations, including those
    // too short to become history. Never advance the archive cursor.
    public (int Count, DateTimeOffset? Latest) PendingObservations(VaultOwner owner)
    {
        RequireOwner(owner);
        int count=0;
        DateTimeOffset? latest=null;
        Inbox.Read(state,owner,(bytes,_)=>
        {
            using var batch=JsonDocument.Parse(bytes);
            var observation=batch.RootElement.GetProperty(nameof(SealedUpdate.LastObservation));
            if(observation.ValueKind==JsonValueKind.Null)return;
            var at=observation.GetDateTimeOffset();
            if(latest==null || at>latest)latest=at;
            count++;
        });
        return (count,latest);
    }

    internal void Drain(VaultOwner owner,PrivacyArchive archive)
    {
        // Stream verified observations into bounded transactions. The database
        // cursor commits alongside its rows, then the binding can advance.
        SqliteConnection? connection=null;
        SqliteTransaction? transaction=null;
        int count=0, size=0;
        try
        {
            DrainCore(owner,(bytes,cursor,last)=>
            {
                if (transaction==null && (!DiskSpace.CanRecord(DatabasePath,false) ||
                    !DiskSpace.CanRecord(BindingPath(directory),false))) throw new InsufficientSpaceException();
                connection ??= owner.Database.Open();
                transaction ??= connection.BeginTransaction();
                archive.Import(connection,transaction,bytes);
                size+=bytes.Length;
                count++;
                if(!last && count<128 && size<1024*1024 && cursor.Offset!=0) return false;
                VaultInbox.MarkArchive(connection,transaction,cursor);
                transaction.Commit();
                transaction.Dispose();
                transaction=null;
                count=size=0;
                return true;
            });
        }
        finally
        {
            transaction?.Dispose();
            connection?.Dispose();
        }
    }

    private void DrainCore(VaultOwner owner,Func<byte[],VaultPosition,bool,bool> import)
    {
        RequireOwner(owner);
        var initial=state;
        if(initial.Head.Sequence==initial.Tail.Sequence) return;
        var inbox=Inbox;
        VaultPosition ArchivePosition(VaultPosition cursor) =>
            cursor.Sequence==initial.Tail.Sequence && cursor.Offset>0 ? cursor.NextVolume() : cursor;
        inbox.Read(initial,owner,(bytes,position)=>
        {
            if(owner.Closed) throw new ObjectDisposedException(nameof(VaultOwner));
            var cursor=ArchivePosition(position);
            if(!import(bytes,cursor,position.Sequence==initial.Tail.Sequence)) return;
            if(owner.Closed) throw new ObjectDisposedException(nameof(VaultOwner));
            // Retire a partially filled volume once the snapshot is fully archived.
            if(position.Sequence==initial.Tail.Sequence && position.Offset>0)
            {
                Save(state with { Head=cursor,Tail=cursor });
            }
            else Save(state with { Head=position });
        });
        for(long volume=initial.Head.Volume;volume<state.Head.Volume;volume++) inbox.Remove(volume);
    }

    public static PrivacyVault Create(string directory,string password,string recoveryCode,Database legacy,byte[] policy)
    {
        directory=Path.GetFullPath(directory);
        string path=Path.Combine(directory,"pottrace.db");
        if(!path.Equals(Path.GetFullPath(legacy.Path),StringComparison.OrdinalIgnoreCase)
            || Exists(directory) || !Present(path)) throw new InvalidDataException("Expected an existing legacy history.");
        Regular(path);
        legacy.WriteGate.Wait();
        try
        {
            PrivacyVault vault;
            using(var source=legacy.Open())
            {
                SqliteConnection.ClearPool(source);
                vault=Prepare(directory,password,recoveryCode,source,policy,null,null);
            }
            try { Commit(directory,vault.state,initial:true); }
            catch
            {
                RemoveGeneration(vault.Folder);
                Directory.Delete(Path.Combine(directory,"vault"));
                throw;
            }
            legacy.Revoke();
            DeleteDatabase(path);
            return vault;
        }
        finally { legacy.WriteGate.Release(); }
    }

    public void Reset(string credential,bool recovery,string newPassword,string newRecovery)
    {
        using var owner=Authenticate(credential,recovery);
        var prior=Folder;
        PrivacyVault next;
        using(var source=owner.Database.Open())
            next=Prepare(directory,newPassword,newRecovery,source,policy,this,owner);
        try { Check(); Commit(directory,next.state); }
        catch { RemoveGeneration(next.Folder); throw; }
        foreach(var active in owners.ToArray()) active.Dispose();
        state=next.state;
        manifest=next.manifest;
        policy=next.policy;
        Retire(()=>RemoveGeneration(prior));
    }

    private static PrivacyVault Prepare(string directory,string password,string recovery,SqliteConnection source,
        byte[] policy,PrivacyVault? previous,VaultOwner? owner,Guid? rescuedLibrary=null)
    {
        var generation=Guid.NewGuid();
        var folder=Path.Combine(directory,"vault",generation.ToString("N"));
        var root=VaultKeys.RandomKey();
        var keys=RandomNumberGenerator.GetBytes(128);
        var writerSeed=VaultKeys.RandomKey();
        try
        {
            using var signer=PublicKeyAuth.GenerateKeyPair(keys[64..96]);
            using var recipient=PublicKeyBox.GenerateKeyPair(keys[32..64]);
            using var writer=PublicKeyAuth.GenerateKeyPair(writerSeed);
            var id=new VaultIdentity(1,previous?.manifest.Identity.Library ?? rescuedLibrary ?? Guid.NewGuid(),generation,
                recipient.PublicKey,signer.PublicKey,writer.PublicKey);
            var passwordEnvelope=VaultKeys.Wrap(id,root,password,false);
            var recoveryEnvelope=VaultKeys.Wrap(id,root,recovery,true);
            var wrapping=keys[96..128];
            VaultBackupAccess backup;
            try { backup=VaultKeys.BackupEnvelopes(wrapping,password,recovery); }
            finally { CryptographicOperations.ZeroMemory(wrapping); }
            var sealedKeys=VaultKeys.Seal(keys,root,JsonSerializer.SerializeToUtf8Bytes(id));
            var header=Signed(new VaultManifest(id,sealedKeys,SHA256.HashData(passwordEnvelope),
                SHA256.HashData(recoveryEnvelope),backup),signer);
            var signedPolicy=Signed(new VaultPolicy(generation,1,policy),signer);
            Directory.CreateDirectory(Path.Combine(folder,"inbox"));
            Write(Path.Combine(folder,"manifest"),header);
            Write(Path.Combine(folder,"password.wrap"),passwordEnvelope);
            Write(Path.Combine(folder,"recovery.wrap"),recoveryEnvelope);
            Write(Path.Combine(folder,"0000000000000001.policy"),signedPolicy);
            var dataRoot=keys[..32];
            var dbKey=VaultKeys.DatabaseKey(dataRoot,generation);
            CryptographicOperations.ZeroMemory(dataRoot);
            try { VaultMigration.Copy(source,Path.Combine(folder,"private.db"),dbKey,generation); }
            finally { CryptographicOperations.ZeroMemory(dbKey); }
            var binding=new VaultBinding(generation,generation,DatabaseSalt(Path.Combine(folder,"private.db")),
                id.Signer.ToArray(),SHA256.HashData(header),1,SHA256.HashData(signedPolicy),writerSeed,
                previous?.MatchingKey ?? VaultKeys.RandomKey(),previous?.PublicKeyMaterial ?? VaultKeys.RandomKey(),
                VaultPosition.First(),VaultPosition.First(),UserPaused:previous?.UserPaused ?? false,
                Restrictions:previous?.state.Restrictions, Published:previous?.state.Published,
                Concealed:previous?.Concealed ?? false,PendingPublicId:previous?.state.PendingPublicId);
            var result=new PrivacyVault(directory,binding);
            using var verifyPassword=result.Decrypt(password,false);
            using var verifyRecovery=result.Decrypt(recovery,true);
            if(previous!=null)
            {
                // Recovery does not expose a general-purpose reader. Re-seal the
                // authenticated, unarchived tail under the new recipient key.
                previous.Inbox.Read(previous.state,owner,(plaintext,_) =>
                {
                    var tail=result.Inbox.Append(result.state.Tail,writerSeed,plaintext);
                    result.state=result.state with { Tail=tail };
                });
                result.Inbox.Read(result.state);
            }
            return result;
        }
        catch
        {
            if(Directory.Exists(folder)) RemoveGeneration(folder);
            if(previous==null && rescuedLibrary==null && Directory.Exists(Path.Combine(directory,"vault")))
                Directory.Delete(Path.Combine(directory,"vault"));
            throw;
        }
        finally
        {
            CryptographicOperations.ZeroMemory(root);
            CryptographicOperations.ZeroMemory(keys);
        }
    }

    private static void DeleteDatabase(string path)
    {
        foreach(string suffix in new[]{"-shm","-wal","-journal",""}) File.Delete(path+suffix);
    }

    // Once a new pointer is durable a locked old encrypted file cannot roll
    // that decision back. Legacy plaintext cleanup must always report failure.
    private static void Retire(Action remove)
    {
        try { remove(); }
        catch(Exception e) when(e is IOException or UnauthorizedAccessException) { }
    }

    private static void RemoveGeneration(string folder)
    {
        Regular(folder);
        var inbox=Path.Combine(folder,"inbox");
        if(Directory.Exists(inbox))
        {
            Regular(inbox);
            foreach(var volume in Directory.EnumerateFiles(inbox,"*.sealed")) File.Delete(volume);
            foreach(var receipt in Directory.EnumerateFiles(inbox,"*.receipt")) File.Delete(receipt);
            Directory.Delete(inbox);
        }
        DeleteDatabase(Path.Combine(folder,"private.db"));
        foreach(var file in Directory.EnumerateFiles(folder,"*.private.db")) DeleteDatabase(file);
        foreach(var policy in Directory.EnumerateFiles(folder,"*.policy")) File.Delete(policy);
        foreach(var name in new[]{"manifest","password.wrap","recovery.wrap"}) File.Delete(Path.Combine(folder,name));
        Directory.Delete(folder);
    }
}
