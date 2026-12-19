using PotTrace.Core;
using Microsoft.Data.Sqlite;
using System.Globalization;
using System.Text.Json;
namespace PotTrace.Storage;

public sealed class HistoryRepository(Database database)
{
    // Membership is one-to-one with the original source, including after nested merges.
    internal const string Membership=" JOIN SourceGroup sg ON sg.SourceId=s.SourceId JOIN LibraryMovie m ON m.GroupId=sg.GroupId ";
    internal static string Where(HistoryFilter filter)
    {
        var predicates=new List<string>{"s.Valid=1"};
        if(filter.SelectionJson!=null)predicates.Add("s.Id IN (SELECT value FROM json_each($selection))");
        if(filter.OpenedFrom is not null)predicates.Add("s.OpenedDate >= $from");
        if(filter.OpenedTo is not null)predicates.Add("s.OpenedDate <= $to");
        if(filter.MovieKey is not null)predicates.Add("sg.GroupId=$movie");
        if(filter.SourceId is not null)predicates.Add("s.SourceId=$source");
        if(!string.IsNullOrEmpty(filter.Search))
            predicates.Add("(name_contains(m.DisplayName,$search) OR EXISTS(SELECT 1 FROM SourceGroup other WHERE other.GroupId=sg.GroupId AND name_contains(other.OriginalName,$search)))");
        return string.Join(" AND ",predicates);
    }
    internal static void Filter(SqliteCommand command,HistoryFilter filter)
    {
        if(filter.SelectionJson!=null)command.Parameters.AddWithValue("$selection",filter.SelectionJson);
        command.Parameters.AddWithValue("$from",(object?)filter.OpenedFrom?.ToString("yyyy-MM-dd",CultureInfo.InvariantCulture)??DBNull.Value);
        command.Parameters.AddWithValue("$to",(object?)filter.OpenedTo?.ToString("yyyy-MM-dd",CultureInfo.InvariantCulture)??DBNull.Value);
        command.Parameters.AddWithValue("$search",(object?)filter.Search??DBNull.Value);
        command.Parameters.AddWithValue("$source",(object?)filter.SourceId?.ToString()??DBNull.Value);
        command.Parameters.AddWithValue("$movie",(object?)filter.MovieKey??DBNull.Value);
        command.Parameters.AddWithValue("$limit",Math.Clamp(filter.Limit,1,100000));command.Parameters.AddWithValue("$offset",Math.Max(0,filter.Offset));
    }
    public async Task<IReadOnlyList<MovieSummary>> GetMoviesAsync(HistoryFilter filter,CancellationToken ct)
    {
        using var c=database.Open();
        var order=filter.Sort switch
        {
            "Name"=>"m.DisplayName COLLATE NOCASE",
            "Count"=>"count(*)",
            "PlayedMs"=>"sum(s.PlayedMs)",
            _=>"max(s.StartedUtc)"
        };
        var direction=filter.Descending?"DESC":"ASC";
        using var cmd=Database.Command(c,null,$"""
            SELECT m.GroupId,m.DisplayName,count(*),sum(s.PlayedMs),max(s.StartedUtc)
            FROM Session s {Membership} WHERE {Where(filter)}
            GROUP BY m.GroupId ORDER BY {order} {direction},m.GroupId LIMIT $limit OFFSET $offset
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
            SELECT sg.SourceId,src.Path,sg.GroupId,m.DisplayName,count(*),sum(s.PlayedMs),sg.SourceId=m.PrimaryId,sg.Fingerprint
            FROM Session s {Membership} JOIN MediaSource src ON src.Id=sg.SourceId WHERE {Where(filter)}
            GROUP BY sg.SourceId ORDER BY sg.GroupId,sg.SourceId=m.PrimaryId DESC,src.Path,sg.SourceId
            """;
    private static LibrarySource Source(SqliteDataReader r) =>
        new(Guid.Parse(r.GetString(0)),r.GetString(1),r.GetString(2),r.GetString(3),r.GetInt64(4),
            r.GetInt64(5),r.GetBoolean(6),r.IsDBNull(7)?null:r.GetString(7));

    // The iterator owns a single WAL snapshot until the final batch or cancellation.
    internal IEnumerable<ExportBatch> ExportBatches(Guid[] selected, bool csv)
    {
        var filter = new HistoryFilter { SelectionJson = JsonSerializer.Serialize(selected) };
        using var connection = database.Open();
        using var tx = connection.BeginTransaction(deferred: true);
        string membership = $"{Membership} WHERE {Where(filter)}";
        IEnumerable<T> Read<T>(string sql, Func<SqliteDataReader, T> parse)
        {
            using var command = Database.Command(connection, tx, sql);
            Filter(command, filter);
            using var reader = command.ExecuteReader();
            while (reader.Read()) yield return parse(reader);
        }
        IEnumerable<T[]> Batches<T>(string query, string order) =>
            Read($"{query} {membership} ORDER BY {order}",
                r => JsonSerializer.Deserialize<T>(r.GetString(0)) ?? throw new InvalidDataException()).Chunk(256);

        var details = csv ? "0" : """
            count(DISTINCT s.SourceId) +
            coalesce(sum((SELECT count(*) FROM Segment WHERE SessionId=s.Id)
                       + (SELECT count(*) FROM TimelineEvent WHERE SessionId=s.Id)), 0)
            """;
        var counts = Read($"SELECT count(*), {details} FROM Session s {membership}",
            r => (Sessions: r.GetInt64(0), Details: r.GetInt64(1))).Single();
        if (counts.Sessions != selected.Length) throw new InvalidOperationException("Selection changed");
        long total = counts.Sessions + counts.Details;
        foreach (var rows in Read(SourceQuery(filter), Source).Chunk(256))
            yield return new(total, new(rows, [], [], []));
        foreach (var rows in Batches<SessionRecord>(Sessions, "s.StartedUtc DESC,s.Id"))
            yield return new(total, new([], rows, [], []));
        if (!csv)
        {
            foreach (var rows in Batches<SegmentRecord>(Segments, "s.StartedUtc,g.StartMs,g.Id"))
                yield return new(total, new([], [], rows, []));
            foreach (var rows in Batches<TimelineEventRecord>(Timeline, "s.StartedUtc,e.Sequence"))
                yield return new(total, new([], [], [], rows));
        }
        tx.Commit();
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
