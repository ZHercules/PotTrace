using Microsoft.Data.Sqlite;
using PotTrace.Core;
using System.Globalization;
using System.Text.Json;

namespace PotTrace.Storage;

/// <summary>One snapshot per request. A null revision is the ordinary, unprotected history.</summary>
public sealed partial class RecordLibrary(Database db, Guid? revision=null) : IRecordLibrary
{
    // The bundled SQLite reevaluates indexed JSON expressions in aggregates.
    // A partial index over the few active rows keeps totals off the payload table.
    private const string Active="FROM Session s INDEXED BY IX_RecordActive WHERE s.Valid=1 AND "+
        "(CASE WHEN json_valid(s.Payload) THEN json_extract(s.Payload,'$.EndedUtc') END) IS NULL";
    private const string Ended="s.Id NOT IN (SELECT Id "+Active+")";
    private const string Stay="json_extract(s.Payload,'$.StayMs')";
    private const string Breaks="json_extract(s.Payload,'$.Interruptions')";

    public string[] Favorites()
    {
        using var c=db.Open();
        using var cmd=Database.Command(c,null,"""
            SELECT f.GroupId FROM RecordFavorite f WHERE EXISTS(
                SELECT 1 FROM SourceGroup sg JOIN Session s ON s.SourceId=sg.SourceId
                WHERE sg.GroupId=f.GroupId AND s.Valid=1)
            ORDER BY f.GroupId
            """);
        using var rows=cmd.ExecuteReader();
        var groups=new List<string>();
        while(rows.Read()) groups.Add(rows.GetString(0));
        return groups.ToArray();
    }

    public RecordPage Read(RecordFilter filter)
    {
        using var c=db.Open();
        using var tx=c.BeginTransaction(deferred:true);
        var query=new Query(c,tx,filter,revision);
        var review=query.Review(filter);
        int total,eligible;
        long played;
        using(var count=query.Totals())
        using(var rows=count.ExecuteReader())
        {
            rows.Read();
            total=rows.GetInt32(0);
            played=rows.GetInt64(1);
            eligible=rows.GetInt32(2);
        }

        var folders=Folders(c,tx,filter.Selected);
        var collections=folders.Where(f=>f.IsCollection).Select(f=>f.Id).ToHashSet();
        var page=new List<RecordRow>(100);
        // Limit the fact rows before resolving display names and organization.
        var grant=revision.HasValue ? "a.Payload" : "NULL";
        var authorization=revision.HasValue ? "LEFT JOIN Authorization a ON a.Id=p.Id AND a.Revision=$revision" : "";
        using(var window=query.Command("SELECT s.Id,s.SourceId,s.Payload,"+query.Sort+" AS SortValue",true,true))
        {
            window.CommandText=$"""
                SELECT p.Payload,sg.GroupId,m.DisplayName,f.GroupId,
                    (SELECT json_group_array(FolderId) FROM RecordMember WHERE SessionId=p.Id),{grant}
                FROM ({window.CommandText}) p
                JOIN SourceGroup sg ON sg.SourceId=p.SourceId JOIN LibraryMovie m ON m.GroupId=sg.GroupId
                LEFT JOIN RecordFavorite f ON f.GroupId=sg.GroupId {authorization}
                ORDER BY p.SortValue {query.Direction},p.Id
                """;
            using var rows=window.ExecuteReader();
            while(rows.Read())
            {
                var session=Parse<SessionRecord>(rows.GetString(0));
                var foldersForRow=Parse<Guid[]>(rows.GetString(4));
                var state=rows.IsDBNull(5) ? null : Parse<Authorization>(rows.GetString(5));
                var reasons=review?.Items.GetValueOrDefault(session.SessionId);
                page.Add(new(session,rows.GetString(1),rows.GetString(2),!rows.IsDBNull(3),
                    foldersForRow.Where(id=>!collections.Contains(id)).ToArray(),
                    foldersForRow.Where(collections.Contains).ToArray(),
                    reasons?.Reasons.ToArray()??[], reasons?.Duplicates.ToArray()??[],
                    state?.Grant,state?.ExplicitPrivate??false,state?.Automatic??false,reasons?.Parallel.ToArray()));
            }
        }
        tx.Commit();
        return new(page.ToArray(),total,played,eligible,folders,review?.Counts);
    }

    public RecordScope Select(RecordFilter filter)
    {
        using var c=db.Open();
        using var tx=c.BeginTransaction(deferred:true);
        var query=new Query(c,tx,filter,revision);
        query.Review(filter);
        query.Predicates.Add(Ended);
        var ids=new List<Guid>();
        long played=0;
        using(var cmd=query.Command("SELECT s.Id,s.PlayedMs",true))
        using(var rows=cmd.ExecuteReader())
            while(rows.Read())
            {
                ids.Add(rows.GetGuid(0));
                played=checked(played+rows.GetInt64(1));
            }
        tx.Commit();
        return new(ids.ToArray(),played);
    }

    private static T Parse<T>(string text) => JsonSerializer.Deserialize<T>(text) ?? throw new InvalidDataException();

    private static RecordFolder[] Folders(SqliteConnection c, SqliteTransaction tx, Guid[]? selected)
    {
        var scope=selected==null ? "" : "AND r.SessionId IN (SELECT value FROM json_each($ids))";
        using var cmd=Database.Command(c,tx,$"""
            SELECT f.Id,f.Name,f.IsCollection,
                (SELECT count(*) FROM RecordMember r WHERE r.FolderId=f.Id {scope}),f.Revision
            FROM RecordFolder f ORDER BY f.IsCollection,f.NameKey
            """,("$ids",JsonSerializer.Serialize(selected)));
        var result=new List<RecordFolder>();
        using var rows=cmd.ExecuteReader();
        while(rows.Read()) result.Add(new(rows.GetGuid(0),rows.GetString(1),rows.GetBoolean(2),rows.GetInt32(3),rows.GetString(4)));
        return result.ToArray();
    }

    private sealed class Query
    {
        private readonly SqliteConnection connection;
        private readonly SqliteTransaction transaction;
        private readonly string index;
        private readonly bool bySource;
        private readonly List<(string,object?)> args=[];
        internal List<string> Predicates {get;}=["s.Valid=1"];
        internal string Sort {get;}
        internal string Direction {get;}

        internal Query(SqliteConnection c, SqliteTransaction tx, RecordFilter f, Guid? revision)
        {
            connection=c;
            transaction=tx;
            // Keep broad name/date filters on the covering index. Let SQLite
            // choose a narrower plan when a source, folder or IDs are known.
            index=f.SourceId==null && f.MovieKey==null && f.Selected==null && f.Collection==null &&
                f.Tags is not {Length:>0} && f.Review==ReviewReason.None && !f.Favorites && f.Ended!=false ?
                "INDEXED BY IX_RecordPage" : "";
            Direction=f.Descending ? "DESC" : "ASC";
            Sort=f.Sort switch {
                "Played"=>"s.PlayedMs",
                "Stay"=>Stay,
                "Name"=>"(SELECT m.DisplayName FROM SourceGroup sg JOIN LibraryMovie m ON m.GroupId=sg.GroupId WHERE sg.SourceId=s.SourceId) COLLATE NOCASE",
                "Order" when f.Collection!=null=>"(SELECT Position FROM RecordMember WHERE SessionId=s.Id AND FolderId=$list)",
                _=>"s.StartedUtc"
            };
            args.Add(("$offset",Math.Max(0,f.Offset)));
            void Where(string sql,string parameter,object? value)
            {
                if(value==null) return;
                Predicates.Add(sql);
                args.Add((parameter,value));
            }
            Where("s.OpenedDate >= $from","$from",f.From?.ToString("yyyy-MM-dd",CultureInfo.InvariantCulture));
            Where("s.OpenedDate <= $to","$to",f.To?.ToString("yyyy-MM-dd",CultureInfo.InvariantCulture));
            Where("s.SourceId=$source","$source",f.SourceId?.ToString());
            Where("s.SourceId IN (SELECT SourceId FROM SourceGroup WHERE GroupId=$key)","$key",f.MovieKey);
            if(!string.IsNullOrWhiteSpace(f.Search) || !string.IsNullOrWhiteSpace(f.Source))
            {
                // Resolve group aliases and actual paths once per source in this
                // snapshot. Both the aggregate and the page use the same IDs.
                using var names=Database.Command(c,tx,"""
                    SELECT sg.SourceId FROM SourceGroup sg JOIN MediaSource src ON src.Id=sg.SourceId
                    WHERE ($path IS NULL OR name_contains(src.Path,$path))
                      AND ($search IS NULL OR sg.GroupId IN (
                        SELECT GroupId FROM LibraryMovie WHERE name_contains(DisplayName,$search)
                        UNION SELECT GroupId FROM SourceGroup WHERE name_contains(OriginalName,$search)))
                    """,("$search",f.Search?.Trim()),("$path",f.Source?.Trim()));
                using var rows=names.ExecuteReader();
                var sources=new List<string>();
                while(rows.Read()) sources.Add(rows.GetString(0));
                Where("s.SourceId IN (SELECT value FROM json_each($sources))","$sources",JsonSerializer.Serialize(sources));
            }
            Where("s.PlayedMs >= $pmin","$pmin",f.MinPlayedMs);
            Where("s.PlayedMs < $pmax","$pmax",f.MaxPlayedMs);
            int sourcePredicates=Predicates.Count;
            Where(Stay+" >= $smin","$smin",f.MinStayMs);
            Where(Stay+" < $smax","$smax",f.MaxStayMs);
            Where("json_extract(s.Payload,'$.Mode')=$mode","$mode",(int?)f.Mode);
            if(f.Ended is {} ended) Predicates.Add(ended ? Ended : "s.Id IN (SELECT Id "+Active+")");
            if(f.Interrupted is {} interrupted) Predicates.Add(Breaks+(interrupted?" > 0":" = 0"));
            if(f.Favorites)
                Predicates.Add("s.SourceId IN (SELECT sg.SourceId FROM SourceGroup sg JOIN RecordFavorite f ON f.GroupId=sg.GroupId)");
            if(f.Tags is {Length:>0})
            {
                var tags=f.Tags.Distinct().ToArray();
                var all=f.RequireAll ? "GROUP BY r.SessionId HAVING count(*)=$tagCount" : "";
                Where($"""
                    s.Id IN (SELECT r.SessionId FROM RecordMember r JOIN RecordFolder f ON r.FolderId=f.Id
                        WHERE f.IsCollection=0 AND f.Id IN (SELECT value FROM json_each($tags)) {all})
                    ""","$tags",JsonSerializer.Serialize(tags));
                if(f.RequireAll) args.Add(("$tagCount",tags.Length));
            }
            Where("""
                s.Id IN (SELECT r.SessionId FROM RecordMember r JOIN RecordFolder f ON r.FolderId=f.Id
                    WHERE f.IsCollection=1 AND f.Id=$list)
                ""","$list",f.Collection?.ToString());
            if(f.Selected!=null) Where("s.Id IN (SELECT value FROM json_each($ids))","$ids",JsonSerializer.Serialize(f.Selected));
            if(revision.HasValue) args.Add(("$revision",revision.ToString()));
            if(f.Visibility!=RecordVisibility.All)
            {
                if(!revision.HasValue) throw new InvalidOperationException("Visibility requires owner access");
                var automatic=f.Visibility==RecordVisibility.Automatic ? "AND json_extract(Payload,'$.Automatic')=1" : "";
                var include=f.Visibility==RecordVisibility.Private ? "NOT IN" : "IN";
                Predicates.Add($"""
                    s.Id {include} (SELECT Id FROM Authorization WHERE Revision=$revision
                        AND json_extract(Payload,'$.Grant') IS NOT NULL {automatic})
                    """);
            }
            bySource=sourcePredicates==Predicates.Count && f.Review==ReviewReason.None;
        }

        internal void Exclude(string ids)
        {
            Predicates.Add("s.Id NOT IN (SELECT value FROM json_each($removed))");
            args.Add(("$removed",ids));
        }

        internal SqliteCommand Command(string select,bool ordered=false,bool page=false)
        {
            var order=ordered ? $" ORDER BY {Sort} {Direction},s.Id" : "";
            var limit=page ? " LIMIT 100 OFFSET $offset" : "";
            return Database.Command(connection,transaction,
                $"{select} FROM Session s {index} WHERE {string.Join(" AND ",Predicates)}{order}{limit}",args.ToArray());
        }

        internal SqliteCommand Totals()
        {
            if(!bySource)
                return Command($"SELECT count(*),coalesce(sum(s.PlayedMs),0),count(*) FILTER (WHERE {Ended})");
            // Sum sources before joining display groups. A merged movie must not
            // count twice, and active valid watches are visible but not eligible.
            if(Predicates.Count==1 && HasMovieTotals(connection,transaction))
                return Database.Command(connection,transaction,$"""
                    SELECT coalesce(sum(Opens),0),coalesce(sum(PlayedMs),0),
                           coalesce(sum(Opens),0)-(SELECT count(*) {Active})
                    FROM MovieSourceTotal
                    """);
            var where=string.Join(" AND ",Predicates);
            return Database.Command(connection,transaction,$"""
                SELECT count(*),coalesce(sum(PlayedMs),0),count(*)-(SELECT count(*) {Active} AND {where})
                FROM Session s INDEXED BY IX_RecordSourceTotals WHERE {where}
                """,args.ToArray());
        }

        internal ReviewResult? Review(RecordFilter filter)
        {
            if(filter.Review==ReviewReason.None) return null;
            Predicates.Add(Ended);
            using var cmd=Command("SELECT s.Payload");
            var records=new List<SessionRecord>();
            using(var rows=cmd.ExecuteReader())
                while(rows.Read()) records.Add(Parse<SessionRecord>(rows.GetString(0)));
            var result=ReviewResult.Create(connection,transaction,records,filter);
            Predicates.Add("s.Id IN (SELECT value FROM json_each($review))");
            args.Add(("$review",JsonSerializer.Serialize(result.Items.Keys)));
            return result;
        }
    }
}
