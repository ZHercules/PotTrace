using Microsoft.Data.Sqlite;
using PotTrace.Core;
using System.Security.Cryptography;
using System.Text.Json;

namespace PotTrace.Storage;

internal static class VaultMigration
{
    // sqlcipher_export copies the consistent SQLite view, including WAL pages,
    // directly into a separately keyed database. Never attach the public projection.
    internal static void Copy(SqliteConnection source,string destination,byte[] key,Guid generation,
        CancellationToken stop = default, bool forBackup = false)
    {
        stop.ThrowIfCancellationRequested();
        DiskSpace.Require(destination,DiskSpace.Size(source));
        using var guard=new CopyGuard(source,destination,stop);
        try { CopyChecked(source,destination,key,generation,stop,forBackup); }
        catch (SqliteException) when (guard.Low) { throw new InsufficientSpaceException(); }
    }

    private sealed class CopyGuard : IDisposable
    {
        private readonly SqliteConnection source;
        internal bool Low { get; private set; }

        internal CopyGuard(SqliteConnection source,string destination,CancellationToken stop)
        {
            this.source=source;
            int polls=0;
            SQLitePCL.raw.sqlite3_progress_handler(source.Handle,4096,_ =>
            {
                if (stop.IsCancellationRequested) return 1;
                if (++polls%16!=0) return 0;
                try { DiskSpace.Require(destination); return 0; }
                catch (InsufficientSpaceException) { Low=true; return 1; }
            },null);
        }

        public void Dispose() => SQLitePCL.raw.sqlite3_progress_handler(source.Handle,0,null,null);
    }

    private static void CopyChecked(SqliteConnection source,string destination,byte[] key,Guid generation,
        CancellationToken stop,bool forBackup)
    {
        int version=Database.Version(source);
        if(version is not (1 or 2)) throw new InvalidDataException("Unsupported history schema.");
        BackupService.ValidateSchemaAsync(source,version,default).GetAwaiter().GetResult();
        using(var memory=Database.Command(source,null,"PRAGMA temp_store=MEMORY")) memory.ExecuteNonQuery();
        using(var integrity=Database.Command(source,null,"PRAGMA integrity_check"))
            if(integrity.ExecuteScalar() is not "ok") throw new InvalidDataException("Invalid source database.");
        using(var provider=Database.Command(source,null,"PRAGMA cipher_version"))
            if(provider.ExecuteScalar() is not string { Length: >0 }) throw new CryptographicException();

        // A read/write source opened without SQLITE_OPEN_CREATE propagates
        // that restriction to attached databases during credential rotation.
        using(File.Open(destination,FileMode.CreateNew,FileAccess.Write,FileShare.None)) { }

        // A bound blob avoids interpolating the raw key into SQL or retaining a
        // managed hex string. The source connection is discarded after detaching.
        var raw=new byte[67];
        try
        {
            raw[0]=(byte)'x';
            raw[1]=raw[^1]=(byte)'\'';
            if(!Convert.TryToHexString(key,raw.AsSpan(2,64),out int written) || written!=64)
                throw new CryptographicException();
            using var attach=Database.Command(source,null,"ATTACH DATABASE $file AS vault_copy KEY $key",
                ("$file",destination),("$key",raw));
            attach.ExecuteNonQuery();
        }
        finally { CryptographicOperations.ZeroMemory(raw); }

        try
        {
            using var export=Database.Command(source,null,"SELECT sqlcipher_export('vault_copy')");
            export.ExecuteScalar();
            // Restore treats every backup schema as untrusted. This SQLite
            // build rejects JSON expression indexes in that mode. Only the
            // active owner needs the acceleration index and can rebuild it.
            if (forBackup)
            {
                using var drop = Database.Command(source, null, """
                    DROP INDEX IF EXISTS vault_copy.IX_OwnerEditor;
                    DROP INDEX IF EXISTS vault_copy.IX_RecordActive;
                    """);
                drop.ExecuteNonQuery();
            }
            using var tables=Database.Command(source,null,
                "SELECT name FROM main.sqlite_schema WHERE type='table' AND name NOT LIKE 'sqlite_%'");
            using var reader=tables.ExecuteReader();
            while(reader.Read())
            {
                var name=reader.GetString(0).Replace("\"","\"\"");
                using var count=Database.Command(source,null,
                    $"SELECT (SELECT count(*) FROM main.\"{name}\") = (SELECT count(*) FROM vault_copy.\"{name}\")");
                if(count.ExecuteScalar() is not 1L) throw new InvalidDataException("Incomplete history migration.");
            }
        }
        finally
        {
            using var detach=Database.Command(source,null,"DETACH DATABASE vault_copy");
            detach.ExecuteNonQuery();
        }

        stop.ThrowIfCancellationRequested();
        DiskSpace.Require(destination);
        var target=new Database(destination,key,create:false);
        try
        {
            using var c=target.Open();
            if (stop.CanBeCanceled)
                SQLitePCL.raw.sqlite3_progress_handler(c.Handle, 4096, _ => stop.IsCancellationRequested ? 1 : 0, null);
            if (forBackup)
            {
                using var restrict = Database.Command(c, null, "PRAGMA trusted_schema=OFF");
                restrict.ExecuteNonQuery();
            }
            if(version==1) Database.MigrateAsync(c,version,default).GetAwaiter().GetResult();
            using var identify=Database.Command(c,null,
                "DELETE FROM Metadata WHERE Key='vault-archive'; INSERT OR REPLACE INTO Metadata VALUES('vault-generation',$id)",
                ("$id",generation.ToString("N")));
            identify.ExecuteNonQuery();
            using var wal=Database.Command(c,null,"PRAGMA journal_mode=WAL");
            if(wal.ExecuteScalar() is not "wal") throw new InvalidDataException("Could not enable encrypted WAL.");
            BackupService.ValidateSchemaAsync(c,2,default).GetAwaiter().GetResult();
            using var check=Database.Command(c,null,"PRAGMA cipher_integrity_check");
            if(check.ExecuteScalar() is not (null or "ok")) throw new CryptographicException();
            using var integrity=Database.Command(c,null,"PRAGMA integrity_check");
            if(integrity.ExecuteScalar() is not "ok") throw new InvalidDataException("Invalid migrated database.");
        }
        finally { target.Revoke(); }
    }

    internal static void Verify(Database database,Guid generation)
    {
        using var c=database.Open();
        using var identity=Database.Command(c,null,"SELECT Value FROM Metadata WHERE Key='vault-generation'");
        if(identity.ExecuteScalar() as string != generation.ToString("N") || Database.Version(c)!=2)
            throw new CryptographicException();
    }

    // Never copy backup-supplied SQL, triggers, policy, authorizations, live
    // tracker metadata or writer watermarks into the active installation.
    internal static void Restore(Database backup,string path,byte[] key,Guid id,VaultPosition position)
        => CopyHistory(backup,path,new Database(path,key,create:false),(connection,transaction) =>
        {
            using var identify=Database.Command(connection,transaction,
                "INSERT INTO Metadata VALUES('vault-generation',$id)",("$id",id.ToString("N")));
            identify.ExecuteNonQuery();
            VaultInbox.MarkArchive(connection,transaction,position);
        },()=>{});

    internal static void RestoreOrdinary(Database backup,string path,Action check)
        => CopyHistory(backup,path,new Database(path),null,check);

    private static void CopyHistory(Database backup,string path,Database db,
        Action<SqliteConnection,SqliteTransaction>? mark,Action checkAccess)
    {
        using var source=backup.Open();
        using(var restrict=Database.Command(source,null,"PRAGMA trusted_schema=OFF; PRAGMA query_only=ON"))
            restrict.ExecuteNonQuery();
        using(var check=Database.Command(source,null,"PRAGMA integrity_check"))
            if(check.ExecuteScalar() is not "ok") throw new InvalidDataException();
        BackupService.ValidateSchemaAsync(source,2,default).GetAwaiter().GetResult();
        using(File.Open(path,FileMode.CreateNew,FileAccess.Write,FileShare.None)) { }
        try
        {
            using var target=db.Open();
            if (mark==null) SqliteConnection.ClearPool(target);
            Database.MigrateAsync(target,0,default).GetAwaiter().GetResult();
            using var tx=target.BeginTransaction();
            string[] history=["Movie","MediaSource","Session","SessionDay","Segment","TimelineEvent",
                "DeletionTombstone","LibraryGroup","SourceGroup","SourcePathRule","SourceHistory"];
            var tables=RecordLibrary.HasTables(source) ? history.Concat(RecordLibrary.Tables) : history;
            foreach(string table in tables)
            {
                using var query=Database.Command(source,null,$"SELECT * FROM {table} ORDER BY rowid");
                using var rows=query.ExecuteReader();
                if(rows.FieldCount is <1 or >32) throw new InvalidDataException();
                var columns=Enumerable.Range(0,rows.FieldCount).Select(i=>"$v"+i).ToArray();
                using var insert=Database.Command(target,tx,$"INSERT INTO {table} VALUES({string.Join(',',columns)})");
                foreach(var name in columns) insert.Parameters.AddWithValue(name,DBNull.Value);
                int count=0;
                while(rows.Read())
                {
                    if (++count%256==0) { checkAccess(); DiskSpace.Require(path); }
                    for(int i=0;i<columns.Length;i++) insert.Parameters[i].Value=rows.GetValue(i);
                    if(table=="Session")
                    {
                        var session=JsonSerializer.Deserialize<SessionRecord>(rows.GetString(7)) ?? throw new InvalidDataException();
                        if(session.SessionId.ToString()!=rows.GetString(0) || session.SourceId.ToString()!=rows.GetString(1)
                            || session.MovieKey!=rows.GetString(2) || session.IsValid!=rows.GetBoolean(5)
                            || session.PlayedMs!=rows.GetInt64(6) || session.StayMs<0 || session.PlayedMs<0)
                            throw new InvalidDataException();
                        if(session.EndedUtc==null)
                            insert.Parameters[7].Value=JsonSerializer.Serialize(session.Interrupted("restore") with {
                                EndedUtc=session.StartedUtc.AddMilliseconds(session.StayMs),
                                EndReason="interrupted"
                            });
                    }
                    insert.ExecuteNonQuery();
                }
                using var copied=Database.Command(target,tx,$"SELECT count(*) FROM {table}");
                if ((long)copied.ExecuteScalar()! != count) throw new InvalidDataException("Incomplete history copy.");
            }
            checkAccess();
            mark?.Invoke(target,tx);
            tx.Commit();
            var journal=mark==null ? "delete" : "wal";
            using var wal=Database.Command(target,null,$"PRAGMA journal_mode={journal}");
            if(wal.ExecuteScalar() as string != journal) throw new InvalidDataException();
            BackupService.ValidateSchemaAsync(target,2,default).GetAwaiter().GetResult();
            using var integrity=Database.Command(target,null,"PRAGMA integrity_check");
            if(integrity.ExecuteScalar() is not "ok") throw new InvalidDataException();
            using var references=Database.Command(target,null,"PRAGMA foreign_key_check");
            if(references.ExecuteScalar()!=null) throw new InvalidDataException("Invalid history references.");
        }
        finally { db.Revoke(); }
    }
}
