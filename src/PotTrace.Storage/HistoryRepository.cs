using PotTrace.Core;
using Microsoft.Data.Sqlite;
using System.Globalization;
using System.Text.Json;
namespace PotTrace.Storage;

public sealed partial class HistoryRepository(Database database)
{
    // Leave the user's prior file intact on cancellation or low disk.
    public async Task SaveExportAsync(string path,string text,bool bom,CancellationToken ct)
    {
        path=Path.GetFullPath(path);
        if (string.Equals(path,Path.GetFullPath(database.Path),StringComparison.OrdinalIgnoreCase))
            throw new ArgumentException("Export must use a different file");
        var encoding=new System.Text.UTF8Encoding(bom);
        DiskSpace.Require(database.Path);
        DiskSpace.Require(path,(long)encoding.GetByteCount(text)+encoding.Preamble.Length);
        string staged=path+"."+Guid.NewGuid().ToString("N")+".part";
        try
        {
            await using(var file=new FileStream(staged,FileMode.CreateNew,FileAccess.Write,FileShare.None,65536,true))
            await using(var writer=new StreamWriter(file,encoding))
            {
                for(int offset=0;offset<text.Length;offset+=65536)
                {
                    ct.ThrowIfCancellationRequested();
                    DiskSpace.Require(database.Path);
                    DiskSpace.Require(path);
                    await writer.WriteAsync(text.AsMemory(offset,Math.Min(65536,text.Length-offset)),ct);
                }
            }
            ct.ThrowIfCancellationRequested();
            DiskSpace.Require(path);
            ct.ThrowIfCancellationRequested();
            File.Move(staged,path,true);
        }
        finally { File.Delete(staged); }
    }

    // Membership is one-to-one with the original source, including after nested merges.
    internal const string Membership=" JOIN SourceGroup sg ON sg.SourceId=s.SourceId JOIN LibraryMovie m ON m.GroupId=sg.GroupId ";
    internal static string Where(HistoryFilter filter)
    {
        var predicates=new List<string>{"s.Valid=1"};
        if(filter.OpenedFrom is not null)predicates.Add("s.OpenedDate >= $from");
        if(filter.OpenedTo is not null)predicates.Add("s.OpenedDate <= $to");
        if(filter.MovieKey is not null)predicates.Add("sg.GroupId=$movie");
        if(filter.SourceId is not null)predicates.Add("s.SourceId=$source");
        if(!string.IsNullOrEmpty(filter.Search)) predicates.Add(NameMatch);
        return string.Join(" AND ",predicates);
    }
    private const string NameMatch = "(name_contains(m.DisplayName,$search) OR EXISTS(SELECT 1 FROM SourceGroup other WHERE other.GroupId=sg.GroupId AND name_contains(other.OriginalName,$search)))";

    // Apply the library join and alias search once per source. In SQLite the
    // unaggregated day follows the row supplying the single MAX in each group.
    private static string SourceTotals(HistoryFilter filter, bool includePath = false)
    {
        var facts = filter with { Search = null, MovieKey = null };
        var group = filter.MovieKey == null ? "1" : "sg.GroupId=$movie";
        var search = string.IsNullOrEmpty(filter.Search) ? "1" : NameMatch;
        var source = includePath ? "JOIN MediaSource src ON src.Id=sg.SourceId" : "";
        return $"""
            FROM (SELECT s.SourceId,count(*) AS Opens,sum(s.PlayedMs) AS PlayedMs,
                    max(s.StartedUtc) AS StartedUtc,s.OpenedDate
                  FROM Session s WHERE {Where(facts)} GROUP BY s.SourceId) s
            {Membership} {source} WHERE {group} AND {search}
            """;
    }
    internal static string MovieTotals(HistoryFilter filter, bool installed=true) => $"""
        SELECT m.GroupId,m.DisplayName,sum(s.Opens),sum(s.PlayedMs),max(s.StartedUtc),s.OpenedDate
        {(installed && filter is { OpenedFrom:null, OpenedTo:null, MovieKey:null, SourceId:null }
            && string.IsNullOrEmpty(filter.Search) ? "FROM MovieSourceTotal s "+Membership : SourceTotals(filter))}
        GROUP BY m.GroupId
        """;
    internal static void Filter(SqliteCommand command,HistoryFilter filter)
    {
        command.Parameters.AddWithValue("$from",(object?)filter.OpenedFrom?.ToString("yyyy-MM-dd",CultureInfo.InvariantCulture)??DBNull.Value);
        command.Parameters.AddWithValue("$to",(object?)filter.OpenedTo?.ToString("yyyy-MM-dd",CultureInfo.InvariantCulture)??DBNull.Value);
        command.Parameters.AddWithValue("$search",(object?)filter.Search??DBNull.Value);
        command.Parameters.AddWithValue("$source",(object?)filter.SourceId?.ToString()??DBNull.Value);
        command.Parameters.AddWithValue("$movie",(object?)filter.MovieKey??DBNull.Value);
        command.Parameters.AddWithValue("$limit",Math.Clamp(filter.Limit,1,100000));command.Parameters.AddWithValue("$offset",Math.Max(0,filter.Offset));
    }
    public Task<IReadOnlyList<MovieSummary>> GetMoviesAsync(HistoryFilter filter,CancellationToken ct)
        => MoviesAsync(filter,true,ct);

    // The manager needs the complete filtered order, including the position of
    // a selected film. Repeating the aggregate for each page also mixes snapshots.
    public Task<IReadOnlyList<MovieSummary>> GetAllMoviesAsync(HistoryFilter filter,CancellationToken ct)
        => MoviesAsync(filter,false,ct);

    private async Task<IReadOnlyList<MovieSummary>> MoviesAsync(HistoryFilter filter,bool paged,CancellationToken ct)
    {
        using var c=database.Open();
        var order=filter.Sort switch
        {
            "Name"=>"m.DisplayName COLLATE NOCASE",
            "Count"=>"sum(s.Opens)",
            "PlayedMs"=>"sum(s.PlayedMs)",
            _=>"max(s.StartedUtc)"
        };
        var direction=filter.Descending?"DESC":"ASC";
        using var cmd=Database.Command(c,null,$"""
            {MovieTotals(filter,RecordLibrary.HasMovieTotals(c))} ORDER BY {order} {direction},m.GroupId{(paged ? " LIMIT $limit OFFSET $offset" : "")}
            """);
        Filter(cmd,filter);
        using var r=await cmd.ExecuteReaderAsync(ct);var result=new List<MovieSummary>();
        while(await r.ReadAsync(ct))result.Add(new(r.GetString(0),r.GetString(1),r.GetInt64(2),r.GetInt64(3),DateTimeOffset.Parse(r.GetString(4),CultureInfo.InvariantCulture)));return result;
    }
    public async Task<IReadOnlyList<SessionRecord>> GetSessionsAsync(HistoryFilter filter,CancellationToken ct)
    {
        using var c=database.Open();
        return await Facts<SessionRecord>(c,null,filter,Sessions,"s.StartedUtc DESC,s.Id LIMIT $limit OFFSET $offset",ct);
    }
    public async Task<IReadOnlyList<SessionRecord>> GetAllSessionsAsync(HistoryFilter filter,CancellationToken ct)
    {
        using var c=database.Open();
        return await Facts<SessionRecord>(c,null,filter,Sessions,"s.StartedUtc DESC,s.Id",ct);
    }
    public async Task<IReadOnlyList<SegmentRecord>> GetSegmentsAsync(Guid sessionId,CancellationToken ct)
    {using var c=database.Open();using var cmd=Database.Command(c,null,"SELECT Payload FROM Segment WHERE SessionId=$id ORDER BY StartMs",("$id",sessionId.ToString()));return (await ReadJson<SegmentRecord>(cmd,ct)).OrderBy(x=>x.Order).ToArray();}
    public async Task<IReadOnlyList<SegmentRecord>> GetAllSegmentsAsync(HistoryFilter filter,CancellationToken ct)
    {
        using var c=database.Open();
        return await Facts<SegmentRecord>(c,null,filter,Segments,"s.StartedUtc,g.StartMs,g.Id",ct);
    }
    public async Task<IReadOnlyList<TimelineEventRecord>> GetTimelineAsync(Guid sessionId,CancellationToken ct)
    {using var c=database.Open();using var cmd=Database.Command(c,null,"SELECT Payload FROM TimelineEvent WHERE SessionId=$id ORDER BY Sequence",("$id",sessionId.ToString()));return await ReadJson<TimelineEventRecord>(cmd,ct);}
    public async Task<IReadOnlyList<TimelineEventRecord>> GetAllTimelineAsync(HistoryFilter filter,CancellationToken ct)
    {
        using var c=database.Open();
        return await Facts<TimelineEventRecord>(c,null,filter,Timeline,"s.StartedUtc,e.Sequence",ct);
    }
    public async Task<HistorySnapshot> GetSnapshotAsync(HistoryFilter filter,CancellationToken ct)
    {
        using var c=database.Open();
        // A deferred read transaction pins one WAL snapshot without blocking ingestion.
        using var tx=c.BeginTransaction(deferred:true);
        var sources=await ReadSourcesAsync(c,tx,filter,ct);
        var sessions=await Facts<SessionRecord>(c,tx,filter,Sessions,"s.StartedUtc DESC,s.Id",ct);
        var segments=await Facts<SegmentRecord>(c,tx,filter,Segments,"s.StartedUtc,g.StartMs,g.Id",ct);
        var timeline=await Facts<TimelineEventRecord>(c,tx,filter,Timeline,"s.StartedUtc,e.Sequence",ct);
        tx.Commit();return new(sources,sessions,segments,timeline);
    }
    internal static async Task<IReadOnlyList<LibrarySource>> ReadSourcesAsync(SqliteConnection c,SqliteTransaction? tx,HistoryFilter filter,CancellationToken ct)
    {
        using var cmd=Database.Command(c,tx,SourceQuery(filter));
        Filter(cmd,filter);
        using var r=await cmd.ExecuteReaderAsync(ct);var result=new List<LibrarySource>();
        while(await r.ReadAsync(ct))result.Add(Source(r));
        return result;
    }
    private static string SourceQuery(HistoryFilter filter) => $"""
            SELECT sg.SourceId,src.Path,sg.GroupId,m.DisplayName,s.Opens,s.PlayedMs,sg.SourceId=m.PrimaryId,sg.Fingerprint
            {SourceTotals(filter, includePath: true)}
            ORDER BY sg.GroupId,sg.SourceId=m.PrimaryId DESC,src.Path,sg.SourceId
            """;
    private static LibrarySource Source(SqliteDataReader r) =>
        new(Guid.Parse(r.GetString(0)),r.GetString(1),r.GetString(2),r.GetString(3),r.GetInt64(4),
            r.GetInt64(5),r.GetBoolean(6),r.IsDBNull(7)?null:r.GetString(7));

    // The iterator owns one WAL snapshot. Index only the selected session
    // keys in memory. Never sort a movie's entire set of segment payloads.
    internal IEnumerable<ExportBatch> ExportBatches(Guid[] selected, bool csv)
    {
        using var connection = database.Open();
        using var tx = connection.BeginTransaction(deferred: true);
        using (var init=Database.Command(connection,tx,"""
            CREATE TEMP TABLE ExportOrder(Started TEXT,Id TEXT,SourceId TEXT,Played INTEGER,
                PRIMARY KEY(Started,Id)) WITHOUT ROWID;
            """)) init.ExecuteNonQuery();

        long total=selected.Length;
        foreach (var ids in selected.Chunk(1024))
        {
            var json=JsonSerializer.Serialize(ids);
            using var insert=Database.Command(connection,tx,"""
                INSERT OR IGNORE INTO ExportOrder
                SELECT s.StartedUtc,s.Id,s.SourceId,s.PlayedMs
                FROM json_each($ids) j CROSS JOIN Session s ON s.Id=j.value
                JOIN SourceGroup sg ON sg.SourceId=s.SourceId JOIN LibraryMovie m ON m.GroupId=sg.GroupId
                WHERE s.Valid=1
                """,("$ids",json));
            if (insert.ExecuteNonQuery()!=ids.Length) throw new InvalidOperationException("Selection changed");
            if (!csv)
            {
                using var count=Database.Command(connection,tx,"""
                    SELECT sum((SELECT count(*) FROM Segment WHERE SessionId=j.value)
                             + (SELECT count(*) FROM TimelineEvent WHERE SessionId=j.value))
                    FROM json_each($ids) j
                    """,("$ids",json));
                total+=(long)count.ExecuteScalar()!;
            }
            // Return control to the host even during the counting phase so
            // cancellation and window revocation do not wait for a full scan.
            yield return new(0,null,Preparing:true);
        }
        if (!csv)
        {
            using var count=Database.Command(connection,tx,"SELECT count(DISTINCT SourceId) FROM ExportOrder");
            total+=(long)count.ExecuteScalar()!;
        }
        IEnumerable<LibrarySource> Sources()
        {
            using var command=Database.Command(connection,tx,$"""
                SELECT sg.SourceId,src.Path,sg.GroupId,m.DisplayName,s.Opens,s.Played,
                    sg.SourceId=m.PrimaryId,sg.Fingerprint
                FROM (SELECT SourceId,count(*) AS Opens,sum(Played) AS Played
                      FROM ExportOrder GROUP BY SourceId) s
                {Membership} JOIN MediaSource src ON src.Id=sg.SourceId
                ORDER BY sg.GroupId,sg.SourceId=m.PrimaryId DESC,src.Path,sg.SourceId
                """);
            using var reader=command.ExecuteReader();
            while (reader.Read()) yield return Source(reader);
        }
        // Drive each join from the time-ordered key table. SQLite can order
        // equal-start rows together without sorting the entire payload table.
        IEnumerable<T> Rows<T>(string sql)
        {
            using var command=Database.Command(connection,tx,sql);
            using var reader=command.ExecuteReader();
            while(reader.Read()) yield return JsonSerializer.Deserialize<T>(reader.GetString(0)) ?? throw new InvalidDataException();
        }
        foreach (var rows in Sources().Chunk(256))
            yield return new(total, new(rows, [], [], []));
        foreach (var rows in Rows<SessionRecord>("""
            SELECT s.Payload FROM ExportOrder o CROSS JOIN Session s ON s.Id=o.Id
            ORDER BY o.Started DESC,o.Id
            """).Chunk(256))
            yield return new(total, new([], rows, [], []));
        if (!csv)
        {
            foreach (var rows in Rows<SegmentRecord>("""
                SELECT g.Payload FROM ExportOrder o CROSS JOIN Segment g ON g.SessionId=o.Id
                ORDER BY o.Started,g.StartMs,g.Id
                """).Chunk(256))
                yield return new(total, new([], [], rows, []));
            foreach (var rows in Rows<TimelineEventRecord>("""
                SELECT e.Payload FROM ExportOrder o CROSS JOIN TimelineEvent e ON e.SessionId=o.Id
                ORDER BY o.Started,e.Sequence
                """).Chunk(256))
                yield return new(total, new([], [], [], rows));
        }
        // ExportOrder is temporary connection state. Roll back the read snapshot
        // so a pooled ordinary connection is also clean on its next export.
        tx.Rollback();
    }
    private const string Sessions="SELECT s.Payload FROM Session s";
    private const string Segments="SELECT g.Payload FROM Segment g JOIN Session s ON s.Id=g.SessionId";
    private const string Timeline="SELECT e.Payload FROM TimelineEvent e JOIN Session s ON s.Id=e.SessionId";
    private static async Task<IReadOnlyList<T>> Facts<T>(SqliteConnection c,SqliteTransaction? tx,HistoryFilter filter,string select,string order,CancellationToken ct)
    {
        using var cmd=Database.Command(c,tx,$"{select} {Membership} WHERE {Where(filter)} ORDER BY {order}");
        Filter(cmd,filter);return await ReadJson<T>(cmd,ct);
    }
    public async Task<IReadOnlyList<DailyUsage>> GetDailyUsageAsync(DailyUsageFilter filter,CancellationToken ct)
    {
        using var c=database.Open();using var cmd=Database.Command(c,null,"SELECT d.Date,sum(d.PlayedMs),sum(d.ShortPlayedMs) FROM SessionDay d JOIN Session s ON s.Id=d.SessionId WHERE s.Valid=1 AND d.Date >= $from AND d.Date <= $to GROUP BY d.Date ORDER BY d.Date",("$from",filter.From.ToString("yyyy-MM-dd",CultureInfo.InvariantCulture)),("$to",filter.To.ToString("yyyy-MM-dd",CultureInfo.InvariantCulture)));
        using var r=await cmd.ExecuteReaderAsync(ct);var result=new List<DailyUsage>();while(await r.ReadAsync(ct))result.Add(new(DateOnly.Parse(r.GetString(0),CultureInfo.InvariantCulture),r.GetInt64(1),r.GetInt64(2)));return result;
    }
    internal static async Task<IReadOnlyList<T>> ReadJson<T>(SqliteCommand cmd,CancellationToken ct)
    {using var r=await cmd.ExecuteReaderAsync(ct);var result=new List<T>();while(await r.ReadAsync(ct)){ct.ThrowIfCancellationRequested();result.Add(JsonSerializer.Deserialize<T>(r.GetString(0))!);}return result;}
}
