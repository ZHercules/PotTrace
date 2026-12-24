using System.Security.Cryptography;
using static PotTrace.Storage.VaultFiles;

namespace PotTrace.Storage;

public sealed partial class PrivacyAccess
{
    public string UninstallPrivacy(string password,Action? beforeSwitch=null) =>
        service.UninstallPrivacy(this,password,beforeSwitch);
    internal string PrepareRemoval(string password) => service.PrepareRemoval(this,password);
}

public sealed partial class PrivacyService
{
    internal string PrepareRemoval(PrivacyAccess lease,string password) => Use(lease,archive =>
    {
        using var confirmed = vault.Unlock(password);
        vault.Drain(confirmed,archive);
        archive.FinishInterrupted(new HashSet<Guid>());
        return vault.StageOrdinary(confirmed,password,()=>ObjectDisposedException.ThrowIf(lease.Revoked,lease));
    });

    internal string UninstallPrivacy(PrivacyAccess lease,string password,Action? beforeSwitch)
    {
        lock(gate)
        {
            ObjectDisposedException.ThrowIf(lease.Revoked || !access.Contains(lease),lease);
            if (Concealed || NeedsRescue || unavailable) throw new InvalidOperationException();
            PrivacyVault.CheckRemovalTarget(root);
            if (current.Count>0)
            {
                // Never end a live recording on a wrong password.
                using var verified = Unlock(password);
                StopAll();
            }
            try
            {
                var backup = lease.Worker is {} worker
                    ? worker.Call<string>(Operation.PrepareRemoval,password)
                    : PrepareRemoval(lease,password);
                ObjectDisposedException.ThrowIf(lease.Revoked,lease);
                beforeSwitch?.Invoke();
                ObjectDisposedException.ThrowIf(lease.Revoked,lease);
                long expected=LockVersion+1;
                Lock();
                void CheckAccess()
                {
                    if (LockVersion!=expected || ConcealPending) throw new OperationCanceledException();
                }
                vault.ActivateOrdinary(CheckAccess);
                unavailable=true;
                capture=null;
                return backup;
            }
            catch
            {
                PrivacyVault.RecoverRemoval(root);
                throw;
            }
        }
    }
}

public sealed partial class PrivacyVault
{
    private const string RemovalStage = ".pottrace-uninstall";
    private static readonly string[] ProtectedEntries = ["vault","public","privacy.capture","privacy.enabled"];

    internal static void CheckRemovalTarget(string root)
    {
        Regular(root);
        if (Present(Path.Combine(root,RemovalStage))) throw new IOException("Unfinished migration");
        foreach (string suffix in new[]{"","-wal","-shm","-journal"})
            if (Present(Path.Combine(root,"pottrace.db"+suffix))) throw new IOException("Existing ordinary history");
    }

    internal string StageOrdinary(VaultOwner owner,string password,Action check)
    {
        RequireOwner(owner);
        RequireArchived(owner);
        CheckRemovalTarget(directory);
        var backups=Path.Combine(directory,"backups");
        Directory.CreateDirectory(backups);
        Regular(backups);
        var id=Guid.NewGuid().ToString("N");
        var backup=Path.Combine(backups,$"before-uninstall-{id}.ptbackup");
        var copy=Path.Combine(Folder,id+".verify.db");
        check();
        Backup(owner,backup);
        check();
        try
        {
            // Reopen the completed backup with the freshly supplied password.
            // Only the normal library tables go into the new database.
            var verified=OpenBackup(backup,copy,password,false);
            try
            {
                check();
                var stage=Path.Combine(directory,RemovalStage);
                Directory.CreateDirectory(stage);
                Regular(stage);
                using (var identity=new FileStream(Path.Combine(stage,"install"),FileMode.CreateNew,FileAccess.Write))
                {
                    identity.Write(state.Generation.ToByteArray());
                    identity.Flush(true);
                }
                var file=Path.Combine(stage,"history.new");
                VaultMigration.RestoreOrdinary(verified,file,check);
                check();
                using var data=File.OpenRead(file);
                using var receipt=new FileStream(Path.Combine(stage,"ready"),FileMode.CreateNew,FileAccess.Write);
                receipt.Write(SHA256.HashData(data));
                receipt.Flush(true);
            }
            finally { verified.Revoke(); }
        }
        finally { DeleteDatabase(copy); }
        return backup;
    }

    private static void MoveEntry(string from,string to,string name)
    {
        var path=Path.Combine(from,name);
        if (!Present(path)) return;
        Regular(path);
        if (name is "vault" or "public") Directory.Move(path,Path.Combine(to,name));
        else File.Move(path,Path.Combine(to,name));
    }

    private static void VerifyCopy(string stage,string file)
    {
        Regular(file);
        using var data=File.OpenRead(file);
        if (!SHA256.HashData(data).AsSpan().SequenceEqual(Read(Path.Combine(stage,"ready"),32)))
            throw new InvalidDataException("Unverified ordinary history");
    }

    internal void ActivateOrdinary(Action check)
    {
        Check();
        var stage=Path.Combine(directory,RemovalStage);
        Regular(stage);
        var staged=Path.Combine(stage,"history.new");
        var db=Path.Combine(directory,"pottrace.db");
        VerifyCopy(stage,staged);
        check();
        foreach(var name in ProtectedEntries) MoveEntry(directory,stage,name);
        File.Move(staged,db);
        VerifyCopy(stage,db);
        check();
        // The per-installation binding is the last protection marker.
        // Before this point startup can always restore the encrypted state.
        File.Delete(BindingPath(directory));
        // Do not open the ordinary writer until recovery metadata has moved
        // away. Otherwise its first write would invalidate the migration receipt.
        ArchiveRemoval(directory,stage);
    }

    private static void ArchiveRemoval(string root,string stage)
    {
        var backups=Path.Combine(root,"backups");
        Regular(backups);
        Directory.Move(stage,Path.Combine(backups,$"retired-{Guid.NewGuid():N}"));
    }

    // Called with the directory writer lease held, before choosing a backend.
    public static void RecoverRemoval(string root)
    {
        var stage=Path.Combine(root,RemovalStage);
        if(!Present(stage)) return;
        Regular(stage);
        var db=Path.Combine(root,"pottrace.db");
        var staged=Path.Combine(stage,"history.new");
        if (!Present(BindingPath(root)))
        {
            VerifyCopy(stage,db);
            ArchiveRemoval(root,stage);
            return;
        }
        if (new Guid(Read(Path.Combine(stage,"install"),16)) != Load(root).Generation)
            throw new InvalidDataException("Unknown removal stage");
        foreach (var name in ProtectedEntries) MoveEntry(stage,root,name);
        if (Present(db) && !Present(staged))
        {
            VerifyCopy(stage,db);
            File.Move(db,staged);
        }
        DeleteDatabase(staged);
        File.Delete(Path.Combine(stage,"ready"));
        File.Delete(Path.Combine(stage,"install"));
        Directory.Delete(stage);
    }
}
