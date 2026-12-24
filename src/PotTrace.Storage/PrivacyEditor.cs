using PotTrace.Core;
using System.Globalization;
using System.Text.Json.Serialization;

namespace PotTrace.Storage;

// Selection and rule drafts need the source, opening time, eligibility and
// approved fields. Never use this projection for details, archive or export.
internal readonly record struct EditorEntry(
    [property: JsonPropertyName("i")] Guid Id, [property: JsonPropertyName("s")] Guid Source,
    [property: JsonPropertyName("a")] DateTimeOffset Started, [property: JsonPropertyName("b")] DateTimeOffset? Ended,
    [property: JsonPropertyName("p")] long Played, [property: JsonPropertyName("m")] CaptureMode Mode,
    [property: JsonPropertyName("z")] string Zone,
    [property: JsonPropertyName("g"), JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] Authorization? State);

internal sealed record EditorPage(LibrarySource[]? Sources = null, EditorEntry[]? Entries = null);
public sealed record SelectionInfo(int Count, bool All);

public sealed partial class PrivacyService
{
    // Let an interactive editor use the worker between export pages. Never
    // wait while holding the installation gate, or starve a running export.
    private readonly object editorGate = new();
    private int editors;

    internal void BeginEditor() { lock (editorGate) editors++; }
    internal void EndEditor()
    {
        lock (editorGate)
            if (--editors == 0) Monitor.PulseAll(editorGate);
    }

    internal void YieldToEditor()
    {
        // Wake as soon as the last editor exits. During a long scan
        // admit one export page per 200 ms, outside the capture lock.
        lock (editorGate)
            if (editors > 0) Monitor.Wait(editorGate, 200);
    }
}

internal sealed partial class PrivacyArchive
{
    internal SelectionInfo SelectionStatus()
    {
        int count = SelectedCount();
        if (count == 0) return new(0,false);
        using var c = db.Open();
        using var cmd = Database.Command(c,null,"""
            SELECT EXISTS(SELECT 1 FROM Session s
                WHERE s.Valid=1 AND NOT EXISTS(
                    SELECT 1 FROM Authorization a WHERE a.Revision=$r AND a.Id=s.Id
                    AND (json_type(a.Payload,'$.Grant')='object' OR json_extract(a.Payload,'$.ExplicitPrivate')=1))
                AND json_extract(s.Payload,'$.EndedUtc') IS NOT NULL)
            """,("$r",revision.ToString()));
        return new(count,(long)cmd.ExecuteScalar()! == 0);
    }

    internal int SelectedCount()
    {
        using var c = db.Open();
        using var cmd = Database.Command(c, null, """
            SELECT count(*) FROM Authorization a CROSS JOIN Session s ON s.Id=a.Id
            WHERE a.Revision=$r AND s.Valid=1 AND json_type(a.Payload,'$.Grant')='object'
            """, ("$r", revision.ToString()));
        return checked((int)(long)cmd.ExecuteScalar()!);
    }

    internal IEnumerable<EditorPage> EditorPages()
    {
        using var c = db.Open();
        using var tx = c.BeginTransaction(deferred: true);
        // A single snapshot keeps membership and authorizations consistent
        // even if a source is renamed or a new session arrives between pages.
        // Avoid an uninterruptible aggregate over the entire history before
        // the first IPC page. Count valid sessions as we read them below.
        IEnumerable<LibrarySource> Sources()
        {
            using var query = Database.Command(c, tx, """
                SELECT sg.SourceId,src.Path,sg.GroupId,m.DisplayName,sg.SourceId=m.PrimaryId,sg.Fingerprint
                FROM SourceGroup sg JOIN LibraryMovie m ON m.GroupId=sg.GroupId
                JOIN MediaSource src ON src.Id=sg.SourceId
                WHERE EXISTS(SELECT 1 FROM Session s WHERE s.Valid=1 AND s.SourceId=sg.SourceId)
                """);
            using var r = query.ExecuteReader();
            while (r.Read())
                yield return new(r.GetGuid(0), r.GetString(1), r.GetString(2), r.GetString(3),
                    0, 0, r.GetBoolean(4), r.IsDBNull(5) ? null : r.GetString(5));
        }
        foreach (var page in Sources().Chunk(256)) yield return new(Sources: page);

        using var cmd = Database.Command(c, tx, """
            SELECT s.Id,s.SourceId,s.StartedUtc,json_extract(s.Payload,'$.EndedUtc'),
                s.PlayedMs,json_extract(s.Payload,'$.Mode'),json_extract(s.Payload,'$.TimeZoneId'),a.Payload
            FROM Session s LEFT JOIN Authorization a ON a.Revision=$r AND a.Id=s.Id
            WHERE s.Valid=1 ORDER BY s.StartedUtc DESC,s.Id
            """, ("$r",revision.ToString()));
        // StartedUtc uses round-trip format. EndedUtc comes from JSON,
        // which trims trailing fractional zeros. Preserve offsets and keep
        // the provider's parser for older databases.
        static DateTimeOffset Timestamp(Microsoft.Data.Sqlite.SqliteDataReader row, int column)
        {
            var value=row.GetString(column);
            return DateTimeOffset.TryParseExact(value, value.Length==33 ? "O" : "yyyy-MM-dd'T'HH:mm:ss.FFFFFFFzzz",
                CultureInfo.InvariantCulture, DateTimeStyles.None, out var time) ? time : row.GetDateTimeOffset(column);
        }
        IEnumerable<EditorEntry> Entries()
        {
            using var r = cmd.ExecuteReader();
            while (r.Read())
                yield return new(r.GetGuid(0), r.GetGuid(1), Timestamp(r,2),
                    r.IsDBNull(3) ? null : Timestamp(r,3), r.GetInt64(4),
                    r.IsDBNull(5) ? CaptureMode.Simple : (CaptureMode)r.GetInt32(5),
                    r.IsDBNull(6) ? "UTC" : r.GetString(6),
                    r.IsDBNull(7) ? null : Parse<Authorization>(r.GetString(7)));
        }
        foreach (var page in Entries().Chunk(1024)) yield return new(Entries: page);
        tx.Commit();
    }
}

public sealed partial class PrivacyAccess
{
    private IEnumerator<EditorPage>? editorReader;

    public int SelectedCount() => Worker != null ? Remote<int>(Operation.SelectedCount, true)
        : service.Use(this, archive => archive.SelectedCount(), true);

    public SelectionInfo SelectionStatus() => Worker != null ? Remote<SelectionInfo>(Operation.SelectionStatus)
        : service.Use(this, archive => archive.SelectionStatus(), true);

    internal EditorPage ReadEditor(HistoryRead op)
    {
        if (Worker != null) return Remote<EditorPage>(Operation.Editor, op);
        return service.Use(this, archive =>
        {
            if (op == HistoryRead.Start)
            {
                if (editorReader != null) throw new InvalidOperationException();
                editorReader = archive.EditorPages().GetEnumerator();
            }
            if (op != HistoryRead.Close && editorReader?.MoveNext() == true) return editorReader.Current;
            editorReader?.Dispose();
            editorReader = null;
            return new EditorPage();
        }, op == HistoryRead.Start);
    }

    public (IReadOnlyList<PrivacyHistory> Rows, Dictionary<Guid, LibrarySource> Sources) EditorSnapshot()
    {
        lock (historyGate)
        {
            var rows = new List<PrivacyHistory>();
            var sources = new Dictionary<Guid, LibrarySource>();
            var totals = new Dictionary<Guid, (long Count, long Played)>();
            service.BeginEditor();
            try
            {
                for (var op = HistoryRead.Start; ; op = HistoryRead.Next)
                {
                    var page = ReadEditor(op);
                    ObjectDisposedException.ThrowIf(Revoked, this);
                    if (page.Sources != null)
                    {
                        foreach (var source in page.Sources) sources.Add(source.SourceId, source);
                        continue;
                    }
                    if (page.Entries == null)
                    {
                        foreach (var (id, total) in totals)
                            sources[id] = sources[id] with { OpenCount = total.Count, PlayedMs = total.Played };
                        ObjectDisposedException.ThrowIf(Revoked, this);
                        return (rows, sources);
                    }
                    foreach (var entry in page.Entries)
                    {
                        var source = sources[entry.Source];
                        var total = totals.GetValueOrDefault(entry.Source);
                        totals[entry.Source] = (total.Count + 1, checked(total.Played + entry.Played));
                        rows.Add(new(new SessionRecord
                        {
                            SessionId = entry.Id, SourceId = entry.Source, SourcePath = source.Path,
                            MovieKey = source.MovieKey, StartedUtc = entry.Started, EndedUtc = entry.Ended,
                            PlayedMs = entry.Played, TimeZoneId = entry.Zone, Mode = entry.Mode, IsValid = true
                        }, entry.State?.Grant, entry.State?.ExplicitPrivate ?? false, entry.State?.Automatic ?? false));
                    }
                }
            }
            catch
            {
                if (!Revoked) ReadEditor(HistoryRead.Close);
                throw;
            }
            finally { service.EndEditor(); }
        }
    }
}
