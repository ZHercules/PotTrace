using Microsoft.Data.Sqlite;
using PotTrace.Core;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace PotTrace.Storage;

internal sealed record ProtectedPreferences(PrivacySettings Settings, string[] Excluded)
{
    // Kept in the same encrypted revision as the individual grants. Older
    // preferences had no group limits.
    public Dictionary<string, VisibleFields> GroupLimits { get; init; } = [];
}
internal sealed record Authorization(PrivacyGrant? Grant, bool ExplicitPrivate, bool Automatic);
// Session is already JSON in the archive. Forward it as a validated JSON
// value in the normal PrivacyHistory wire format. Only the receiver needs
// to construct the full SessionRecord for each row in a large editor draft.
internal sealed record ArchiveRow(
    [property: JsonConverter(typeof(SessionPayloadWriter))] string Session,
    PrivacyGrant? Grant, bool ExplicitPrivate, bool Automatic)
{
    public PrivacyHistory Decode() => new(JsonSerializer.Deserialize<SessionRecord>(Session)
        ?? throw new InvalidDataException(), Grant, ExplicitPrivate, Automatic);
}

internal sealed class SessionPayloadWriter : JsonConverter<string>
{
    public override string Read(ref Utf8JsonReader reader, Type type, JsonSerializerOptions options)
        => throw new NotSupportedException();
    public override void Write(Utf8JsonWriter writer, string value, JsonSerializerOptions options)
        => writer.WriteRawValue(value, skipInputValidation: false);
}
internal sealed record SealedUpdate(Guid Id, Guid Revision, EngineUpdate Update, Dictionary<Guid,Authorization> Endings,
    [property: JsonIgnore(Condition=JsonIgnoreCondition.Never)] DateTimeOffset? LastObservation);

// All of these tables are created only in the authenticated owner's database.
// A signed revision selects a complete settings + authorization snapshot.
internal sealed partial class PrivacyArchive(Database db, Guid revision)
{
    private static T Parse<T>(string json) => JsonSerializer.Deserialize<T>(json) ?? throw new InvalidDataException();

    internal void Initialize()
    {
        using var c = db.Open();
        RecordLibrary.Install(c);
        using var cmd = Database.Command(c,null,"""
            CREATE TABLE IF NOT EXISTS OwnerPreferences(Revision TEXT PRIMARY KEY,Payload TEXT NOT NULL);
            CREATE TABLE IF NOT EXISTS Authorization(Revision TEXT,Id TEXT,Payload TEXT NOT NULL,
                PRIMARY KEY(Revision,Id));
            CREATE TABLE IF NOT EXISTS Imported(Batch TEXT PRIMARY KEY,Digest BLOB);
            CREATE TABLE IF NOT EXISTS PendingSession(Id TEXT PRIMARY KEY REFERENCES Session(Id) ON DELETE CASCADE,
                Observed TEXT NOT NULL);
            CREATE INDEX IF NOT EXISTS IX_OwnerEditor ON Session(StartedUtc DESC,Id,SourceId,PlayedMs,
                json_extract(Payload,'$.EndedUtc'),json_extract(Payload,'$.Mode'),
                json_extract(Payload,'$.TimeZoneId')) WHERE Valid=1;
            DROP INDEX IF EXISTS IX_OwnerHistory;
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
        int total=0;
        foreach (var pair in authorizations)
        {
            if (++total%256==0) DiskSpace.Require(db.Path);
            Store(c,tx,pair.Key,pair.Value);
        }
        tx.Commit();
    }

    private void Store(SqliteConnection c, SqliteTransaction tx, Guid id, Authorization entry)
    {
        using var cmd = Database.Command(c,tx,"INSERT OR REPLACE INTO Authorization VALUES($r,$id,$p)",
            ("$r",revision.ToString()),("$id",id.ToString()),("$p",JsonSerializer.Serialize(entry)));
        cmd.ExecuteNonQuery();
    }

    internal void Import(SqliteConnection c, SqliteTransaction tx, byte[] plaintext)
    {
        var batch = JsonSerializer.Deserialize<SealedUpdate>(plaintext) ?? throw new InvalidDataException();
        using var check = Database.Command(c,tx,"INSERT OR IGNORE INTO Imported VALUES($id,$digest)",
            ("$id",batch.Id.ToString()),("$digest",SHA256.HashData(plaintext)));
        int added=check.ExecuteNonQuery();
        if (added == 0) return;
        IngestionWriter.Persist(c,tx,batch.Update);
        foreach(var row in batch.Update.Sessions)
        {
            using var observed=Database.Command(c,tx,row.EndedUtc!=null ?
                "DELETE FROM PendingSession WHERE Id=$id" :
                "INSERT OR REPLACE INTO PendingSession VALUES($id,$at)",
                ("$id",row.SessionId.ToString()),("$at",(batch.LastObservation??row.StartedUtc).ToString("O")));
            observed.ExecuteNonQuery();
            if (row.EndedUtc!=null && !row.IsValid) ForgetShortSession(c,tx,row.SessionId);
        }
        foreach (var pair in batch.Endings)
        {
            // A stale authorization cannot be made effective by replay.
            var entry = batch.Revision == revision ? pair.Value : new Authorization(null,true,false);
            Store(c,tx,pair.Key,entry);
        }
    }

    // A live "keep private" choice can arrive before the session qualifies.
    // Discard it in the transaction that discards the corresponding session.
    private void ForgetShortSession(SqliteConnection c, SqliteTransaction tx, Guid id)
    {
        using var cmd=Database.Command(c,tx,"DELETE FROM Authorization WHERE Revision=$r AND Id=$id",
            ("$r",revision.ToString()),("$id",id.ToString()));
        cmd.ExecuteNonQuery();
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
            if (!s.IsValid) ForgetShortSession(c,tx,s.SessionId);
        }
        tx.Commit();
    }

    internal PrivacyMovie[] Movies(HistoryFilter filter)
    {
        using var c = db.Open();
        using var cmd = Database.Command(c, null, HistoryRepository.MovieTotals(filter));
        HistoryRepository.Filter(cmd, filter);
        using var reader = cmd.ExecuteReader();
        var movies = new List<PrivacyMovie>();
        while (reader.Read())
            movies.Add(new(reader.GetString(0), reader.GetString(1), reader.GetInt32(2),
                reader.GetInt64(3), reader.GetDateTime(5)));
        return movies.ToArray();
    }

    internal ExportSelection SelectExport(HistoryFilter filter)
    {
        using var c = db.Open();
        using var cmd = Database.Command(c, null, $"""
            SELECT src.Path,json_group_array(s.Id),count(json_extract(a.Payload,'$.Grant'))
            FROM Session s {HistoryRepository.Membership} JOIN MediaSource src ON src.Id=s.SourceId
            LEFT JOIN Authorization a ON a.Revision=$r AND a.Id=s.Id
            WHERE {HistoryRepository.Where(filter)} GROUP BY sg.SourceId
            """, ("$r",revision.ToString()));
        HistoryRepository.Filter(cmd, filter);
        using var reader = cmd.ExecuteReader();
        var ids = new List<Guid>();
        var paths = new HashSet<string>();
        int granted = 0;
        while (reader.Read())
        {
            paths.Add(reader.GetString(0));
            ids.AddRange(Parse<Guid[]>(reader.GetString(1)));
            granted += reader.GetInt32(2);
        }
        return new(ids.ToArray(), paths.Order().ToArray(), ids.Count - granted);
    }

    // Keep existing explicit denials as well as grants. Only a directory
    // change can affect a session outside this set and the caller's selection.
    internal PrivacyHistory[] AuthorizationHistory(IEnumerable<Guid>? selected = null)
    {
        using var c = db.Open();
        using var cmd = Database.Command(c, null, """
            WITH affected(Id) AS (
                SELECT Id FROM Authorization WHERE Revision=$r
                UNION SELECT value FROM json_each($ids)
            )
            SELECT s.Payload,a.Payload FROM affected x CROSS JOIN Session s ON s.Id=x.Id
            LEFT JOIN Authorization a ON a.Revision=$r AND a.Id=s.Id
            WHERE s.Valid=1
            """, ("$r", revision.ToString()), ("$ids", JsonSerializer.Serialize(selected ?? [])));
        return ReadRows(cmd).Select(row => row.Decode()).ToArray();
    }

    internal PrivacyHistory[] History(HistoryFilter? movie = null) => ReadHistory(movie).Select(row => row.Decode()).ToArray();

    internal IEnumerable<ArchiveRow> ReadHistory(HistoryFilter? movie = null)
    {
        using var c = db.Open();
        var membership = movie == null ? "" : HistoryRepository.Membership;
        var where = movie == null ? "s.Valid=1" : HistoryRepository.Where(movie);
        var page = movie == null ? "" : "LIMIT $limit OFFSET $offset";
        using var cmd = Database.Command(c,null,$"""
            SELECT s.Payload, a.Payload FROM Session s
            {membership}
            LEFT JOIN Authorization a ON a.Revision=$r AND a.Id=s.Id
            WHERE {where} ORDER BY s.StartedUtc DESC,s.Id {page}
            """,("$r",revision.ToString()));
        if (movie != null) HistoryRepository.Filter(cmd, movie);
        foreach (var item in ReadRows(cmd)) yield return item;
    }

    private static IEnumerable<ArchiveRow> ReadRows(SqliteCommand cmd)
    {
        using var reader = cmd.ExecuteReader();
        while(reader.Read())
        {
            var record = reader.GetString(0);
            var state = reader.IsDBNull(1) ? null : Parse<Authorization>(reader.GetString(1));
            yield return new(record,state?.Grant,state?.ExplicitPrivate ?? false,state?.Automatic ?? false);
        }
    }

    // Share one connection per projection and read only the approved details.
    // A session with many segments need not keep the rest of the library in memory.
    internal PrivacyMovie[] Project(IEnumerable<(SessionRecord Session,PrivacyGrant Grant)> input)
    {
        var result=new List<PrivacyMovie>();
        using var connection=db.Open();
        foreach (var batch in input.Chunk(256))
        {
            var ids=batch.Where(x=>x.Grant.Fields.HasFlag(VisibleFields.Details)).Select(x=>x.Grant.SessionId).ToArray();
            var parts=new Dictionary<Guid,List<SegmentRecord>>();
            if (ids.Length!=0)
            {
                using var cmd=Database.Command(connection,null,"""
                    SELECT g.Payload FROM json_each($ids) j CROSS JOIN Segment g ON g.SessionId=j.value
                    ORDER BY j.key,g.StartMs
                    """,("$ids",JsonSerializer.Serialize(ids)));
                using var reader=cmd.ExecuteReader();
                while (reader.Read())
                {
                    var part=Parse<SegmentRecord>(reader.GetString(0));
                    if (!parts.TryGetValue(part.SessionId,out var list)) parts[part.SessionId]=list=[];
                    list.Add(part);
                }
            }
            foreach (var (session,grant) in batch)
                result.Add(PublicHistory.Project(session,grant,parts.TryGetValue(grant.SessionId,out var list)
                    ? list.OrderBy(x=>x.Order) : []));
        }
        return result.ToArray();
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
