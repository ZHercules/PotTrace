using Microsoft.Data.Sqlite;
using System.Security.Cryptography;
using System.Text.Json;
namespace PotTrace.Storage;

public sealed record MovieFavoriteGroup(string Name,bool Favorite);
public sealed record MovieFavoritePreview(MovieFavoriteGroup[] Groups,bool Returning,string? PreviousName,
    bool Suggested,string Stamp);

/// <summary>Edits display metadata. Playback identities and their facts stay unchanged.</summary>
public sealed class MovieLibrary(Database database)
{
    public MovieFavoritePreview PreviewFavorites(Guid[] sources)
    {
        using var c=database.Open();
        using var tx=c.BeginTransaction(deferred:true);
        return PreviewFavorites(c,tx,sources.ToHashSet());
    }

    private static MovieFavoritePreview PreviewFavorites(SqliteConnection c,SqliteTransaction tx,HashSet<Guid> ids)
    {
        using var cmd=Database.Command(c,tx,"""
            SELECT sg.SourceId,sg.GroupId,m.DisplayName,f.GroupId IS NOT NULL,h.PreviousGroup,
                coalesce(g.DisplayName,p.OriginalName,sg.OriginalName),prior.GroupId IS NOT NULL
            FROM json_each($ids) j CROSS JOIN SourceGroup sg ON sg.SourceId=j.value
            JOIN LibraryMovie m ON m.GroupId=sg.GroupId
            LEFT JOIN RecordFavorite f ON f.GroupId=m.GroupId
            LEFT JOIN SourceHistory h ON h.Step=(SELECT max(Step) FROM SourceHistory WHERE SourceId=sg.SourceId)
            LEFT JOIN LibraryGroup g ON g.GroupId=h.PreviousGroup
            LEFT JOIN SourceGroup p ON p.SourceId=g.PrimaryId
            LEFT JOIN RecordFavorite prior ON prior.GroupId=h.PreviousGroup
            WHERE EXISTS(SELECT 1 FROM Session s WHERE s.SourceId=sg.SourceId AND s.Valid=1)
            ORDER BY sg.SourceId
            """,("$ids",JsonSerializer.Serialize(ids)));
        var groups=new Dictionary<string,MovieFavoriteGroup>();
        var membership=new List<(Guid Source,string Group)>();
        string? previous=null,previousName=null;
        bool suggested=false;
        using var rows=cmd.ExecuteReader();
        while(rows.Read())
        {
            membership.Add((rows.GetGuid(0),rows.GetString(1)));
            groups.TryAdd(rows.GetString(1),new(rows.GetString(2),rows.GetBoolean(3)));
            if(ids.Count==1 && !rows.IsDBNull(4))
            {
                previous=rows.GetString(4);
                previousName=rows.GetString(5);
                suggested=rows.GetBoolean(6);
            }
        }
        if(ids.Count==0 || ids.Count!=membership.Count) throw new InvalidOperationException("Selection changed");
        if(ids.Count>1) suggested=groups.Values.Any(g=>g.Favorite);
        var bytes=JsonSerializer.SerializeToUtf8Bytes(new {
            groups,members=membership.Select(m=>new {m.Source,m.Group}),previous,previousName,suggested
        });
        return new(groups.Values.ToArray(),previous!=null,previousName,suggested,Convert.ToHexString(SHA256.HashData(bytes)));
    }

    private static string ApplyFavorite(SqliteConnection c,SqliteTransaction tx,string key,bool? favorite)
    {
        if(favorite.HasValue)
        {
            using var cmd=Database.Command(c,tx,favorite.Value ?
                "INSERT OR IGNORE INTO RecordFavorite VALUES($key)" :
                "DELETE FROM RecordFavorite WHERE GroupId=$key",("$key",key));
            cmd.ExecuteNonQuery();
        }
        return key;
    }

    public async Task<string?> GetDisplayNameAsync(Guid source,CancellationToken ct)
    {
        using var c=database.Open();
        using var cmd=Database.Command(c,null,"SELECT m.DisplayName FROM SourceGroup sg JOIN LibraryMovie m ON m.GroupId=sg.GroupId WHERE sg.SourceId=$id",("$id",source.ToString()));
        return await cmd.ExecuteScalarAsync(ct) as string;
    }

    public async Task<IReadOnlyList<LibrarySource>> GetSourcesAsync(HistoryFilter filter,CancellationToken ct)
    {
        using var c=database.Open();
        return await HistoryRepository.ReadSourcesAsync(c,null,filter,ct);
    }

    public Task RenameAsync(string movieKey,string? name,CancellationToken ct) =>
        WriteAsync((c,tx)=>{
            string? value=name is null ? null : Name(name);
            using var cmd=Database.Command(c,tx,"UPDATE LibraryGroup SET DisplayName=$name WHERE GroupId=$key",
                ("$name",value),("$key",movieKey));
            if(cmd.ExecuteNonQuery()!=1)throw new ArgumentException("Unknown movie");
            return true;
        },ct);

    public Task SetPrimaryAsync(string movieKey,Guid source,CancellationToken ct) =>
        WriteAsync((c,tx)=>{
            if(Membership(c,tx,source)!=movieKey)throw new ArgumentException("Source does not belong to this movie");
            using var cmd=Database.Command(c,tx,"UPDATE LibraryGroup SET PrimaryId=$id WHERE GroupId=$key",
                ("$id",source.ToString()),("$key",movieKey));cmd.ExecuteNonQuery();
            return true;
        },ct);

    public Task<string> MergeAsync(IReadOnlyList<Guid> sources,Guid primary,string name,
        IReadOnlyDictionary<Guid,string> fingerprints,CancellationToken ct,bool? favorite=null,string? expected=null) =>
        WriteAsync((c,tx)=>{
            string title=Name(name);
            var ids=sources.Distinct().ToHashSet();
            if(ids.Count<2 || !ids.Contains(primary) || fingerprints.Keys.Any(id=>!ids.Contains(id)))
                throw new ArgumentException("Choose at least two sources and a primary source from that selection");
            var preview=PreviewFavorites(c,tx,ids);
            if(expected!=null && expected!=preview.Stamp) throw new InvalidOperationException("Selection changed");
            var previous=ids.ToDictionary(id=>id,id=>Membership(c,tx,id));
            string key=previous[primary];
            using var check=Database.Command(c,tx,"SELECT Kind=1 AND (SELECT count(*) FROM SourceGroup WHERE GroupId=$key)=$size FROM LibraryGroup WHERE GroupId=$key",
                ("$key",key),("$size",ids.Count));
            bool unchanged=previous.Values.All(value=>value==key) && Equals(check.ExecuteScalar(),1L);
            if(!unchanged)
            {
                key=NewGroup(c,tx,primary,1);
                foreach(var (id,prior) in previous)
                {
                    ct.ThrowIfCancellationRequested();
                    using var save=Database.Command(c,tx,"INSERT INTO SourceHistory(SourceId,PreviousGroup) VALUES($id,$prior)",
                        ("$id",id.ToString()),("$prior",prior));
                    save.ExecuteNonQuery();
                    Move(c,tx,id,key);
                }
            }
            using var edit=Database.Command(c,tx,"UPDATE LibraryGroup SET DisplayName=$name,PrimaryId=$id WHERE GroupId=$key",
                ("$name",title),("$id",primary.ToString()),("$key",key));edit.ExecuteNonQuery();
            foreach(var id in ids)
            {
                ct.ThrowIfCancellationRequested();
                SetFingerprint(c,tx,id,fingerprints.GetValueOrDefault(id));
            }
            return ApplyFavorite(c,tx,key,favorite??preview.Suggested);
        },ct);

    public Task UpdateFingerprintsAsync(IReadOnlyDictionary<Guid,string?> fingerprints,CancellationToken ct) =>
        WriteAsync((c,tx)=>{
            foreach(var (id,value) in fingerprints)
            {
                ct.ThrowIfCancellationRequested();
                SetFingerprint(c,tx,id,value);
            }
            return true;
        },ct);

    public Task<string> DetachAsync(Guid source,CancellationToken ct,bool? favorite=null,string? expected=null) =>
        WriteAsync((c,tx)=>{
            if(expected!=null && expected!=PreviewFavorites(c,tx,[source]).Stamp)
                throw new InvalidOperationException("Selection changed");
            string key=Membership(c,tx,source);
            using var previous=Database.Command(c,tx,"SELECT PreviousGroup FROM SourceHistory WHERE SourceId=$id ORDER BY Step DESC LIMIT 1",
                ("$id",source.ToString()));
            if(previous.ExecuteScalar() is string prior)
            {
                using var remove=Database.Command(c,tx,"DELETE FROM SourceHistory WHERE Step=(SELECT max(Step) FROM SourceHistory WHERE SourceId=$id)",
                    ("$id",source.ToString()));remove.ExecuteNonQuery();
                Move(c,tx,source,prior);
                return ApplyFavorite(c,tx,prior,favorite);
            }
            using var count=Database.Command(c,tx,"SELECT count(*) FROM SourceGroup WHERE GroupId=$key",("$key",key));
            if(Equals(count.ExecuteScalar(),1L))return key;
            // Explicitly separate a same-name source from its automatic group.
            var alone=NewGroup(c,tx,source,2);
            Move(c,tx,source,alone);return ApplyFavorite(c,tx,alone,favorite);
        },ct);

    private static void SetFingerprint(SqliteConnection c,SqliteTransaction tx,Guid source,string? value)
    {
        if(value is not null && (value.Length!=64 || !value.All(Uri.IsHexDigit)))throw new ArgumentException("Expected a complete SHA-256 fingerprint");
        using var cmd=Database.Command(c,tx,"UPDATE SourceGroup SET Fingerprint=$hash WHERE SourceId=$id",
            ("$hash",value?.ToUpperInvariant()),("$id",source.ToString()));
        if(cmd.ExecuteNonQuery()!=1)throw new ArgumentException("Unknown source");
    }
    private static string Name(string name)
    {
        if(name.IndexOfAny(['\n','\r','\u0085','\u2028','\u2029'])>=0 || name.Trim().Length is 0 or >200)
            throw new ArgumentException("Use a single-line name of 1 to 200 characters");
        return name.Trim();
    }
    private static string Membership(SqliteConnection c,SqliteTransaction tx,Guid id)
    {
        using var cmd=Database.Command(c,tx,"SELECT GroupId FROM SourceGroup WHERE SourceId=$id",("$id",id.ToString()));
        return cmd.ExecuteScalar() as string ?? throw new ArgumentException("Unknown source");
    }
    private static void Move(SqliteConnection c,SqliteTransaction tx,Guid source,string key)
    {
        using var cmd=Database.Command(c,tx,"UPDATE SourceGroup SET GroupId=$key WHERE SourceId=$id",("$key",key),("$id",source.ToString()));
        cmd.ExecuteNonQuery();
        using var rule=Database.Command(c,tx,"INSERT OR REPLACE INTO SourcePathRule(PathKey,GroupId) SELECT path_key(Path),$key FROM MediaSource WHERE Id=$id",
            ("$key",key),("$id",source.ToString()));
        rule.ExecuteNonQuery();
    }
    private static string NewGroup(SqliteConnection c,SqliteTransaction tx,Guid primary,int kind)
    {
        string key="group:"+Guid.NewGuid().ToString("N");
        using var cmd=Database.Command(c,tx,"INSERT INTO LibraryGroup(GroupId,PrimaryId,Kind) VALUES($key,$id,$kind)",
            ("$key",key),("$id",primary.ToString()),("$kind",kind));cmd.ExecuteNonQuery();return key;
    }
    private async Task<T> WriteAsync<T>(Func<SqliteConnection,SqliteTransaction,T> action,CancellationToken ct)
    {
        await database.WriteGate.WaitAsync(ct);
        try
        {
            using var c=database.Open();using var tx=c.BeginTransaction();
            T result=action(c,tx);ct.ThrowIfCancellationRequested();tx.Commit();return result;
        }
        finally{database.WriteGate.Release();}
    }
}
