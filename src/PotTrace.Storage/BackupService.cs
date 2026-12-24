using Microsoft.Data.Sqlite;
using PotTrace.Core;
using System.Text.Json;
namespace PotTrace.Storage;

public sealed class BackupService(Database database,IngestionWriter writer)
{
    private void CheckDifferent(string other)
    {
        if(Path.GetFullPath(other).Equals(Path.GetFullPath(database.Path),StringComparison.OrdinalIgnoreCase))
            throw new ArgumentException("Backup must use a different file");
    }
    public async Task CreateAsync(string destination,CancellationToken ct)
    {
        CheckDifferent(destination);await database.WriteGate.WaitAsync(ct);
        try{using var source=database.Open();Database.BackupTo(source,destination,ct);}
        finally{database.WriteGate.Release();}
    }
    public async Task RestoreAsync(string backup,CancellationToken ct)
    {
        CheckDifferent(backup);
        // Work on a private SQLite snapshot so a failed migration cannot change either the
        // user's backup or the live history. SQLite's temporary database is deleted on close.
        using var staged=new SqliteConnection("Data Source=;Pooling=False;Foreign Keys=True");
        await staged.OpenAsync(ct);
        using(var source=new SqliteConnection(new SqliteConnectionStringBuilder{DataSource=backup,Mode=SqliteOpenMode.ReadOnly,Pooling=false}.ToString()))
        {
            await source.OpenAsync(ct);source.BackupDatabase(staged);
        }
        using(var check=Database.Command(staged,null,"PRAGMA integrity_check"))
            if((string?)await check.ExecuteScalarAsync(ct)!="ok")throw new InvalidDataException("Backup integrity check failed");
        int version=Database.Version(staged);
        if(version is not (1 or 2))throw new InvalidDataException("Unsupported backup schema");
        await ValidateSchemaAsync(staged,version,ct);
        if(version==1)await Database.MigrateAsync(staged,version,ct);
        else RecordLibrary.Install(staged,restoring:true);
        using(var checkpoint=Database.Command(staged,null,"SELECT Value FROM Metadata WHERE Key='tracker'"))
            if(await checkpoint.ExecuteScalarAsync(ct) is string json)new SessionTracker().ImportCheckpoint(json);
        await ValidateFactsAsync(staged,ct);
        await database.WriteGate.WaitAsync(ct);
        try
        {
            using var target=database.Open();
            string recovery=database.Path+".before-restore-"+Guid.NewGuid().ToString("N");
            DiskSpace.Require(database.Path,checked(DiskSpace.Size(target)+DiskSpace.Size(staged)));
            Database.BackupTo(target,recovery,ct);
            ct.ThrowIfCancellationRequested();
            staged.BackupDatabase(target);
            RecordLibrary.ForgetUndo(database);
            try{writer.ReloadCheckpoint(target);writer.PublishActivity();}
            catch
            {
                using var original=new SqliteConnection(new SqliteConnectionStringBuilder{DataSource=recovery,Mode=SqliteOpenMode.ReadOnly,Pooling=false}.ToString());
                original.Open();original.BackupDatabase(target);writer.ReloadCheckpoint(target);writer.PublishActivity();throw;
            }
        }
        finally{database.WriteGate.Release();}
    }

    private static async Task ValidateFactsAsync(SqliteConnection staged,CancellationToken ct)
    {
        await CheckRows<SessionRecord>("SELECT Payload,Id,SourceId,MovieKey,PlayedMs,Valid FROM Session",
            (session,row)=>MatchesId(session.SessionId,row,1) && MatchesId(session.SourceId,row,2)
                && session.MovieKey==row.GetString(3) && session.PlayedMs==row.GetInt64(4)
                && session.IsValid==row.GetBoolean(5) && session.PlayedMs>=0 && session.StayMs>=0);

        await CheckRows<SegmentRecord>("""
            SELECT g.Payload,g.Id,g.SessionId,g.SourceId,s.SourceId FROM Segment g JOIN Session s ON s.Id=g.SessionId
            """, (segment,row)=>MatchesId(segment.SegmentId,row,1) && MatchesId(segment.SessionId,row,2)
                && MatchesId(segment.SourceId,row,3) && MatchesId(segment.SourceId,row,4));

        await CheckRows<TimelineEventRecord>("SELECT Payload,SessionId,Sequence FROM TimelineEvent",
            (observation,row)=>MatchesId(observation.SessionId,row,1) && observation.Sequence==row.GetInt64(2)
                && !string.IsNullOrEmpty(observation.Kind));

        async Task CheckRows<T>(string sql,Func<T,SqliteDataReader,bool> valid) where T : class
        {
            using var command=Database.Command(staged,null,sql);
            using var rows=await command.ExecuteReaderAsync(ct);
            while(await rows.ReadAsync(ct))
            {
                ct.ThrowIfCancellationRequested();
                T? payload;
                try { payload=JsonSerializer.Deserialize<T>(rows.GetString(0)); }
                catch(JsonException error)
                {
                    throw new InvalidDataException($"Malformed {typeof(T).Name} in backup",error);
                }
                if(payload is null || !valid(payload,rows))
                    throw new InvalidDataException($"Invalid {typeof(T).Name} in backup");
            }
        }

        static bool MatchesId(Guid id,SqliteDataReader row,int column) =>
            id!=Guid.Empty && Guid.TryParse(row.GetString(column),out Guid stored) && stored==id;
    }

    internal static async Task ValidateSchemaAsync(SqliteConnection c,int version,CancellationToken ct)
    {
        string[] original=[
            "MovieKey,Name FROM Movie","Id,MovieKey,Path FROM MediaSource",
            "Id,SourceId,MovieKey,OpenedDate,StartedUtc,Valid,PlayedMs,Payload FROM Session",
            "SessionId,Date,StayMs,PlayedMs,ShortPlayedMs FROM SessionDay",
            "Id,SessionId,SourceId,StartMs,EndMs,Payload FROM Segment",
            "SessionId,Sequence,Payload FROM TimelineEvent","InstanceId,Sequence FROM IngestionCheckpoint",
            "Key,Value FROM Metadata","InstanceId,MediaEpoch FROM DeletionTombstone","SourceId,GroupId FROM SourceGroup"];
        string[] v2=["GroupId,DisplayName,PrimaryId,Kind FROM LibraryGroup","OriginalName,Fingerprint FROM SourceGroup",
            "PathKey,GroupId FROM SourcePathRule","Step,SourceId,PreviousGroup FROM SourceHistory","GroupId,DisplayName,PrimaryId FROM LibraryMovie"];
        foreach(string fields in version==2?original.Concat(v2):original)
        {
            using var schema=Database.Command(c,null,"SELECT "+fields+" LIMIT 0");
            using var rows=await schema.ExecuteReaderAsync(ct);
        }
        foreach(string sql in new[]{
            "PRAGMA foreign_key_check",
            "SELECT 1 FROM Session s LEFT JOIN MediaSource m ON m.Id=s.SourceId WHERE m.Id IS NULL OR m.MovieKey<>s.MovieKey LIMIT 1",
            "SELECT 1 FROM MediaSource m LEFT JOIN Movie original ON original.MovieKey=m.MovieKey WHERE original.MovieKey IS NULL LIMIT 1",
            "SELECT 1 FROM SourceGroup sg LEFT JOIN MediaSource m ON m.Id=sg.SourceId WHERE m.Id IS NULL LIMIT 1"})
            await RejectRows(sql);
        if(version==2)
        {
            await RejectRows("SELECT 1 FROM MediaSource m LEFT JOIN SourceGroup sg ON sg.SourceId=m.Id LEFT JOIN LibraryGroup g ON g.GroupId=sg.GroupId WHERE g.GroupId IS NULL LIMIT 1");
            await RejectRows("SELECT 1 FROM SourceGroup WHERE Fingerprint IS NOT NULL AND (length(Fingerprint)<>64 OR Fingerprint GLOB '*[^0-9A-Fa-f]*') LIMIT 1");
            if(RecordLibrary.HasTables(c))
            {
                await RejectRows("""
                    SELECT 1 FROM RecordMember m LEFT JOIN Session s ON m.SessionId=s.Id
                    LEFT JOIN RecordFolder f ON f.Id=m.FolderId
                    WHERE f.Id IS NULL OR s.Valid IS NOT 1 OR json_extract(s.Payload,'$.EndedUtc') IS NULL
                       OR typeof(m.Position)<>'integer' OR m.Position<=0 LIMIT 1
                    """);
                await RejectRows("""
                    SELECT 1 FROM RecordReview r LEFT JOIN Session a ON a.Id=r.A LEFT JOIN Session b ON b.Id=r.B
                    WHERE a.Valid IS NOT 1 OR b.Valid IS NOT 1 OR r.Reason NOT BETWEEN 1 AND 4
                       OR json_extract(a.Payload,'$.EndedUtc') IS NULL OR json_extract(b.Payload,'$.EndedUtc') IS NULL
                       OR (r.Reason=4 AND r.A>=r.B) OR (r.Reason<>4 AND r.A<>r.B)
                       OR length(r.Evidence)<>64 OR r.Evidence GLOB '*[^0-9A-F]*' LIMIT 1
                    """);
                await RejectRows("""
                    SELECT 1 FROM RecordFavorite f LEFT JOIN LibraryGroup g ON g.GroupId=f.GroupId
                    WHERE g.GroupId IS NULL LIMIT 1
                    """);
                using var folders=Database.Command(c,null,"SELECT Id,Name,NameKey,IsCollection,Revision FROM RecordFolder");
                using var rows=await folders.ExecuteReaderAsync(ct);
                while(await rows.ReadAsync(ct))
                {
                    var name=rows.GetString(1);
                    if(!Guid.TryParseExact(rows.GetString(0),"D",out _) || !Guid.TryParse(rows.GetString(4),out _)
                        || rows.GetInt32(3) is not (0 or 1) || !RecordLibrary.ValidName(name)
                        || rows.GetString(2)!=name.ToUpperInvariant())
                        throw new InvalidDataException("Invalid record folder");
                }
            }
        }

        async Task RejectRows(string sql)
        {
            using var check=Database.Command(c,null,sql);
            if(await check.ExecuteScalarAsync(ct) is not null)throw new InvalidDataException("Invalid history relationships or source metadata");
        }
    }
}
