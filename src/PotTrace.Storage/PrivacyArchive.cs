using Microsoft.Data.Sqlite;
using PotTrace.Core;
using System.Security.Cryptography;
using System.Text.Json;

namespace PotTrace.Storage;

internal sealed record ProtectedPreferences(PrivacySettings Settings, string[] Excluded);
internal sealed record Authorization(PrivacyGrant? Grant, bool ExplicitPrivate, bool Automatic);
internal sealed record SealedUpdate(Guid Id, Guid Revision, EngineUpdate Update, Dictionary<Guid,Authorization> Endings,
    DateTimeOffset? LastObservation);

// All of these tables are created only in the authenticated owner's database.
// A signed revision selects a complete settings + authorization snapshot.
internal sealed class PrivacyArchive(Database db, Guid revision)
{
    private static T Parse<T>(string json) => JsonSerializer.Deserialize<T>(json) ?? throw new InvalidDataException();

    internal void Initialize()
    {
        using var c = db.Open();
        using var cmd = Database.Command(c,null,"""
            CREATE TABLE IF NOT EXISTS OwnerPreferences(Revision TEXT PRIMARY KEY,Payload TEXT NOT NULL);
            CREATE TABLE IF NOT EXISTS Authorization(Revision TEXT,Id TEXT,Payload TEXT NOT NULL,
                PRIMARY KEY(Revision,Id));
            CREATE TABLE IF NOT EXISTS Imported(Batch TEXT PRIMARY KEY,Digest BLOB);
            CREATE TABLE IF NOT EXISTS PendingSession(Id TEXT PRIMARY KEY REFERENCES Session(Id) ON DELETE CASCADE,
                Observed TEXT NOT NULL);
            DELETE FROM Metadata WHERE Key='tracker';
            """);
        cmd.ExecuteNonQuery();
        using var digest=Database.Command(c,null,"SELECT 1 FROM pragma_table_info('Imported') WHERE name='Digest'");
        if(digest.ExecuteScalar()==null)
        {
            using var upgrade=Database.Command(c,null,"ALTER TABLE Imported ADD COLUMN Digest BLOB");
            upgrade.ExecuteNonQuery();
        }
    }

    internal ProtectedPreferences Preferences()
    {
        using var c = db.Open();
        using var cmd = Database.Command(c,null,"SELECT Payload FROM OwnerPreferences WHERE Revision=$r",("$r",revision.ToString()));
        return cmd.ExecuteScalar() is string json ? Parse<ProtectedPreferences>(json) : new(new(),[]);
    }

    internal void Stage(ProtectedPreferences preferences, Dictionary<Guid,Authorization> authorizations)
    {
        using var c = db.Open();
        using var tx = c.BeginTransaction();
        using var cmd = Database.Command(c, tx, "INSERT INTO OwnerPreferences VALUES($r,$p)",
            ("$r",revision.ToString()),("$p",JsonSerializer.Serialize(preferences)));
        cmd.ExecuteNonQuery();
        foreach (var pair in authorizations) Store(c,tx,pair.Key,pair.Value);
        tx.Commit();
    }

    private void Store(SqliteConnection c, SqliteTransaction tx, Guid id, Authorization entry)
    {
        using var cmd = Database.Command(c,tx,"INSERT OR REPLACE INTO Authorization VALUES($r,$id,$p)",
            ("$r",revision.ToString()),("$id",id.ToString()),("$p",JsonSerializer.Serialize(entry)));
        cmd.ExecuteNonQuery();
    }

    internal void Import(byte[] plaintext,VaultPosition position)
    {
        var batch = JsonSerializer.Deserialize<SealedUpdate>(plaintext) ?? throw new InvalidDataException();
        using var c = db.Open();
        using var tx = c.BeginTransaction();
        using var check = Database.Command(c,tx,"INSERT OR IGNORE INTO Imported VALUES($id,$digest)",
            ("$id",batch.Id.ToString()),("$digest",SHA256.HashData(plaintext)));
        int added=check.ExecuteNonQuery();
        VaultInbox.MarkArchive(c,tx,position);
        if (added == 0) { tx.Commit(); return; }
        IngestionWriter.Persist(c,tx,batch.Update);
        foreach(var row in batch.Update.Sessions)
        {
            using var observed=Database.Command(c,tx,row.EndedUtc!=null ?
                "DELETE FROM PendingSession WHERE Id=$id" :
                "INSERT OR REPLACE INTO PendingSession VALUES($id,$at)",
                ("$id",row.SessionId.ToString()),("$at",(batch.LastObservation??row.StartedUtc).ToString("O")));
            observed.ExecuteNonQuery();
        }
        foreach (var pair in batch.Endings)
        {
            // A stale authorization cannot be made effective by replay.
            var entry = batch.Revision == revision ? pair.Value : new Authorization(null,true,false);
            Store(c,tx,pair.Key,entry);
        }
        tx.Commit();
    }

    // After a crash, only the last acknowledged observation survives.
    // Closing these rows may restore owner history, never an auto-publication.
    internal void FinishInterrupted(IReadOnlySet<Guid> live)
    {
        using var c=db.Open();
        using var tx=c.BeginTransaction();
        var pending=new List<SessionRecord>();
        using(var cmd=Database.Command(c,tx,"SELECT s.Payload,p.Observed FROM PendingSession p JOIN Session s ON p.Id=s.Id"))
        using(var rows=cmd.ExecuteReader())
            while(rows.Read())
            {
                var s=Parse<SessionRecord>(rows.GetString(0));
                if(!live.Contains(s.SessionId)) pending.Add(s.Interrupted("Interrupted",rows.GetDateTimeOffset(1)) with {
                    EndedUtc=rows.GetDateTimeOffset(1),EndReason="Interrupted"
                });
            }
        foreach(var s in pending)
        {
            using var update=Database.Command(c,tx,"""
                UPDATE Session SET Payload=$p WHERE Id=$id;
                DELETE FROM PendingSession WHERE Id=$id;
                DELETE FROM Session WHERE Id=$id AND Valid=0;
                """,("$p",JsonSerializer.Serialize(s)),("$id",s.SessionId.ToString()));
            update.ExecuteNonQuery();
        }
        tx.Commit();
    }

    internal PrivacyHistory[] History()
    {
        using var c = db.Open();
        using var cmd = Database.Command(c,null,"""
            SELECT s.Payload, a.Payload FROM Session s
            LEFT JOIN Authorization a ON a.Revision=$r AND a.Id=s.Id
            WHERE s.Valid=1 ORDER BY s.StartedUtc DESC,s.Id
            """,("$r",revision.ToString()));
        using var reader = cmd.ExecuteReader();
        var rows = new List<PrivacyHistory>();
        while(reader.Read())
        {
            var record = Parse<SessionRecord>(reader.GetString(0));
            var state = reader.IsDBNull(1) ? null : Parse<Authorization>(reader.GetString(1));
            rows.Add(new(record,state?.Grant,state?.ExplicitPrivate ?? false,state?.Automatic ?? false));
        }
        return rows.ToArray();
    }

    internal IReadOnlyList<SegmentRecord> Segments(Guid sessionId)
        => new HistoryRepository(db).GetSegmentsAsync(sessionId,default).GetAwaiter().GetResult();

    internal void Delete(SessionRecord session)
    {
        using var c=db.Open();
        using var tx=c.BeginTransaction();
        using var cmd=Database.Command(c,tx,"""
            INSERT OR IGNORE INTO DeletionTombstone VALUES($instance,$epoch);
            DELETE FROM Authorization WHERE Id=$id;
            DELETE FROM Session WHERE Id=$id;
            """,("$instance",session.InstanceId.ToString()),("$epoch",session.MediaEpoch.ToString()),("$id",session.SessionId.ToString()));
        cmd.ExecuteNonQuery();
        tx.Commit();
    }

    internal void Cleanup()
    {
        using var c = db.Open();
        using var cmd = Database.Command(c,null,"""
            DELETE FROM OwnerPreferences WHERE Revision<>$r;
            DELETE FROM Authorization WHERE Revision<>$r;
            """,("$r",revision.ToString()));
        cmd.ExecuteNonQuery();
    }
}
