using System.Security.Cryptography;
using System.Text.Json;
using static PotTrace.Storage.VaultFiles;

namespace PotTrace.Storage;

internal sealed record BackupDescriptor(int Format,Guid Snapshot,VaultBackupAccess Access,long Size,byte[] Digest);
internal sealed record BackupHeader(BackupDescriptor Descriptor,byte[] EncryptedKey);

public sealed partial class PrivacyVault
{
    private void RequireArchived(VaultOwner owner)
    {
        if(PendingRescue(owner).PendingBatches!=0)
            throw new InvalidOperationException("Confirm or isolate pending recovery candidates first.");
        if(state.Head.Sequence!=state.Tail.Sequence)
            throw new InvalidOperationException("Archive pending history first.");
    }

    // A backup is a length-prefixed authenticated header and one independently
    // keyed SQLCipher file. There are no unpacked paths or live key envelopes.
    public void Backup(VaultOwner owner,string destination,CancellationToken stop = default)
    {
        stop.ThrowIfCancellationRequested();
        RequireArchived(owner);
        destination=Path.GetFullPath(destination);
        var parent=Path.GetDirectoryName(destination) ?? throw new ArgumentException(nameof(destination));
        if(Present(destination) || destination.StartsWith(Path.Combine(directory,"vault")+Path.DirectorySeparatorChar,StringComparison.OrdinalIgnoreCase)
            || destination.StartsWith(Path.Combine(directory,"public")+Path.DirectorySeparatorChar,StringComparison.OrdinalIgnoreCase)
            || destination.Equals(Path.Combine(directory,"pottrace.db"),StringComparison.OrdinalIgnoreCase))
            throw new IOException("Select an unused backup destination.");
        var id=Guid.NewGuid();
        var copy=Path.Combine(Folder,$"{id:N}.backup.db");
        var staging=Path.Combine(parent,$"{id:N}.part");
        var dataKey=VaultKeys.RandomKey();
        try
        {
            using(var source=owner.Database.Open())
            {
                DiskSpace.Require(staging,DiskSpace.Size(source));
                VaultMigration.Copy(source,copy,dataKey,id,stop,forBackup:true);
            }
            stop.ThrowIfCancellationRequested();
            using(var data=File.OpenRead(copy))
            {
                DiskSpace.Require(staging,data.Length+16384);
                var description=new BackupDescriptor(1,id,manifest.Backup,data.Length,
                    SHA256.HashDataAsync(data,stop).AsTask().GetAwaiter().GetResult());
                var sealedKey=VaultKeys.Seal(dataKey,owner.BackupWrapping,JsonSerializer.SerializeToUtf8Bytes(description));
                var header=JsonSerializer.SerializeToUtf8Bytes(new BackupHeader(description,sealedKey));
                using var output=new FileStream(staging,FileMode.CreateNew,FileAccess.Write,FileShare.None);
                using var writer=new BinaryWriter(output);
                writer.Write("PTBACK01"u8);
                writer.Write(header.Length);
                writer.Write(header);
                data.Position=0;
                var block=new byte[256*1024];
                int count;
                while((count=data.Read(block))!=0)
                {
                    stop.ThrowIfCancellationRequested();
                    DiskSpace.Require(copy);
                    DiskSpace.Require(staging,count);
                    output.Write(block,0,count);
                }
                output.Flush(true);
            }
            using(var stream=File.OpenRead(staging))
            {
                var header=ReadHeader(stream);
                var testKey=OpenKey(header,owner.BackupWrapping);
                try
                {
                    if(!CryptographicOperations.FixedTimeEquals(dataKey,testKey)
                        || !SHA256.HashDataAsync(stream,stop).AsTask().GetAwaiter().GetResult()
                            .AsSpan().SequenceEqual(header.Descriptor.Digest))
                        throw new CryptographicException();
                }
                finally { CryptographicOperations.ZeroMemory(testKey); }
            }
            stop.ThrowIfCancellationRequested();
            DiskSpace.Require(staging);
            stop.ThrowIfCancellationRequested();
            File.Move(staging,destination);
        }
        finally
        {
            CryptographicOperations.ZeroMemory(dataKey);
            File.Delete(staging);
            DeleteDatabase(copy);
        }
    }

    private static BackupHeader ReadHeader(FileStream file)
    {
        using var reader=new BinaryReader(file,System.Text.Encoding.UTF8,leaveOpen:true);
        if(!reader.ReadBytes(8).AsSpan().SequenceEqual("PTBACK01"u8)) throw new InvalidDataException();
        int size=reader.ReadInt32();
        if(size is < 1 or > 16384) throw new InvalidDataException();
        var header=JsonSerializer.Deserialize<BackupHeader>(reader.ReadBytes(size)) ?? throw new InvalidDataException();
        if(header.Descriptor is not { Format:1,Size:>0,Digest.Length:32,Access:not null }
            || header.EncryptedKey.Length!=72 || header.Descriptor.Size!=file.Length-file.Position)
            throw new InvalidDataException("Invalid backup.");
        return header;
    }

    private static byte[] OpenKey(BackupHeader header,byte[] key) =>
        VaultKeys.Unseal(header.EncryptedKey,key,JsonSerializer.SerializeToUtf8Bytes(header.Descriptor));

    private static Database OpenBackup(string path,string copy,string credential,bool recovery)
    {
        using var file=File.OpenRead(path);
        var header=ReadHeader(file);
        var wrapping=VaultKeys.BackupKey(header.Descriptor.Access,credential,recovery);
        byte[] key;
        try { key=OpenKey(header,wrapping); }
        finally { CryptographicOperations.ZeroMemory(wrapping); }
        try
        {
            DiskSpace.Require(copy,checked(header.Descriptor.Size*2));
            using(var local=new FileStream(copy,FileMode.CreateNew,FileAccess.ReadWrite,FileShare.None))
            {
                file.CopyTo(local);
                local.Position=0;
                if(!SHA256.HashData(local).AsSpan().SequenceEqual(header.Descriptor.Digest))
                    throw new CryptographicException();
            }
            var db=new Database(copy,key,create:false);
            try { VaultMigration.Verify(db,header.Descriptor.Snapshot); return db; }
            catch { db.Revoke(); throw; }
        }
        finally { CryptographicOperations.ZeroMemory(key); }
    }

    public void Restore(string targetPassword,string path,string backupCredential,bool recovery,byte[] newPolicy)
    {
        using var owner=Authenticate(targetPassword,false);
        RequireArchived(owner);
        var old=DatabasePath;
        var id=Guid.NewGuid();
        var copy=Path.Combine(Folder,$"{id:N}.backup.db");
        var replacement=DatabaseFile(id);
        var newKey=owner.KeyFor(id);
        try
        {
            var backup=OpenBackup(path,copy,backupCredential,recovery);
            try { VaultMigration.Restore(backup,replacement,newKey,id,state.Head); }
            finally { backup.Revoke(); }
            var backups=Path.Combine(directory,"backups");
            Directory.CreateDirectory(backups);
            Regular(backups);
            Backup(owner,Path.Combine(backups,$"before-restore-{id:N}.ptbackup"));
            RequireArchived(owner);
            // Select the new policy and database in the same protected commit.
            // Owner credentials and writer/recipient materials belong to the target.
            SwitchPolicy(owner,newPolicy,state with { DatabaseId=id,DatabaseSalt=DatabaseSalt(replacement) });
            foreach(var active in owners.ToArray()) active.Dispose();
            Retire(()=>DeleteDatabase(old));
        }
        finally
        {
            CryptographicOperations.ZeroMemory(newKey);
            Retire(()=>DeleteDatabase(copy));
            if(state.DatabaseId!=id) DeleteDatabase(replacement);
        }
    }
}
