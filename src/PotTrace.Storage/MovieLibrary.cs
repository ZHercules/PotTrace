using Microsoft.Data.Sqlite;
namespace PotTrace.Storage;

/// <summary>Edits display metadata. Playback identities and their facts stay unchanged.</summary>
public sealed class MovieLibrary(Database database)
{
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
        IReadOnlyDictionary<Guid,string> fingerprints,CancellationToken ct) =>
        WriteAsync((c,tx)=>{
            string title=Name(name);
            var ids=sources.Distinct().ToHashSet();
            if(ids.Count<2 || !ids.Contains(primary) || fingerprints.Keys.Any(id=>!ids.Contains(id)))
                throw new ArgumentException("Choose at least two sources and a primary source from that selection");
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
            return key;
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

    public Task<string> DetachAsync(Guid source,CancellationToken ct) =>
        WriteAsync((c,tx)=>{
            string key=Membership(c,tx,source);
            using var previous=Database.Command(c,tx,"SELECT PreviousGroup FROM SourceHistory WHERE SourceId=$id ORDER BY Step DESC LIMIT 1",
                ("$id",source.ToString()));
            if(previous.ExecuteScalar() is string prior)
            {
                using var remove=Database.Command(c,tx,"DELETE FROM SourceHistory WHERE Step=(SELECT max(Step) FROM SourceHistory WHERE SourceId=$id)",
                    ("$id",source.ToString()));remove.ExecuteNonQuery();
                Move(c,tx,source,prior);
                return prior;
            }
            using var count=Database.Command(c,tx,"SELECT count(*) FROM SourceGroup WHERE GroupId=$key",("$key",key));
            if(Equals(count.ExecuteScalar(),1L))return key;
            // Explicitly separate a same-name source from its automatic group.
            var alone=NewGroup(c,tx,source,2);
            Move(c,tx,source,alone);return alone;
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
