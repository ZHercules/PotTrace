using Microsoft.Data.Sqlite;
using PotTrace.Core;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace PotTrace.Storage;

public enum RemovalResult { Deleted, WithdrawnOnly, StoppedOnly }

internal sealed record RemovalRequest(Guid[] Ids,RecordFilter? Filter,bool Playing=false);
public sealed record RemovalSummary(int Total,long PlayedMs,int After,long AfterMs,int Matched);
public sealed record RecordRemoval(Guid[] Ids, string Stamp, long PlayedMs, int Movies, int Sources,
    int Grants, Dictionary<string,int> Collections, int Tagged, Guid[][] Duplicates, bool Playing,
    RecordFilter? Filter=null, RemovalSummary? Summary=null);

public sealed partial class RecordLibrary
{
    // Read the filter totals and its intersection with the selection in the same
    // snapshot as the deletion evidence. Tags or review filters may have changed.
    internal static RemovalSummary RemovalTotals(SqliteConnection c,SqliteTransaction tx,
        RecordFilter filter,Guid? revision,string ids)
    {
        // Active timers must not invalidate a batch of completed sessions.
        if(filter.Ended==null)filter=filter with { Ended=true };
        var query=new Query(c,tx,filter,revision);
        query.Review(filter);
        int total;
        long played;
        using(var count=query.Totals())
        using(var reader=count.ExecuteReader())
        {
            reader.Read();
            total=reader.GetInt32(0);
            played=reader.GetInt64(1);
        }
        query.Predicates.Add("s.Id IN (SELECT value FROM json_each($removal))");
        using var match=query.Command("SELECT count(*),coalesce(sum(s.PlayedMs),0)");
        match.Parameters.AddWithValue("$removal",ids);
        int matched;
        long matchedMs;
        using(var rows=match.ExecuteReader())
        {
            rows.Read();
            matched=rows.GetInt32(0);
            matchedMs=rows.GetInt64(1);
        }
        if(filter.Review==ReviewReason.None)
            return new(total,played,total-matched,played-matchedMs,matched);
        // Removing one half of a pair can also clear the other half's warning.
        var after=new Query(c,tx,filter,revision);
        after.Exclude(ids);
        after.Review(filter);
        using var remaining=after.Totals();
        using var result=remaining.ExecuteReader();
        result.Read();
        return new(total,played,result.GetInt32(0),result.GetInt64(1),matched);
    }
}

internal static class RecordDeletion
{
    internal static RecordRemoval Review(Database db,Guid[] ids,bool playing,Guid? revision=null,RecordFilter? filter=null)
    {
        using var c=db.Open();
        using var tx=c.BeginTransaction(deferred:true);
        return Review(c,tx,ids,playing,revision,filter);
    }

    internal static RecordRemoval Review(SqliteConnection c,SqliteTransaction tx,Guid[] ids,bool playing,Guid? revision,RecordFilter? filter=null)
    {
        if (ids.Length==0 || playing && ids.Length!=1 || ids.Distinct().Count()!=ids.Length)
            throw new InvalidOperationException("Invalid selection");
        var selected=JsonSerializer.Serialize(ids);
        var rows=new List<SessionRecord>(ids.Length);
        var sources=new HashSet<Guid>();
        var movies=new HashSet<string>();
        using var hash=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        void Include(string part)
        {
            var bytes=Encoding.UTF8.GetBytes(part);
            hash.AppendData(BitConverter.GetBytes(bytes.Length));
            hash.AppendData(bytes);
        }
        int grants=0;
        var auth=revision==null ? "" : " LEFT JOIN Authorization a ON a.Id=s.Id AND a.Revision=$rev";
        var state=revision==null ? "NULL" : "a.Payload";
        Include(revision?.ToString()??"");
        using(var read=Database.Command(c,tx,$"""
            SELECT s.Payload,m.GroupId,m.DisplayName,{state},f.GroupId
            FROM json_each($ids) j CROSS JOIN Session s ON s.Id=j.value
            {HistoryRepository.Membership} {auth}
            LEFT JOIN RecordFavorite f ON f.GroupId=m.GroupId
            WHERE s.Valid=1
            """,("$ids",selected),("$rev",revision?.ToString()??"")))
        using(var reader=read.ExecuteReader())
        {
            while(reader.Read())
            {
                string payload=reader.GetString(0);
                var row=JsonSerializer.Deserialize<SessionRecord>(payload)??throw new InvalidDataException();
                if ((row.EndedUtc==null)!=playing || !row.IsValid) throw new InvalidOperationException("Playback changed");
                rows.Add(row);
                sources.Add(row.SourceId);
                movies.Add(reader.GetString(1));
                // Only the live timer can change during a stop-and-delete confirmation.
                Include(playing ? JsonSerializer.Serialize(row with { StayMs=0, PlayedMs=0, ShortPlayedMs=0 }) : payload);
                Include(reader.GetString(1));
                Include(reader.GetString(2));
                Include(reader.IsDBNull(4)?"":"favorite");
                var grant=reader.IsDBNull(3)?"":reader.GetString(3);
                Include(grant);
                if(grant.Length>0 && JsonSerializer.Deserialize<Authorization>(grant)?.Grant!=null) grants++;
            }
        }
        if (rows.Count!=ids.Length || !rows.Select(x=>x.SessionId).SequenceEqual(ids))
            throw new InvalidOperationException("Selection changed");
        // Another automatically published viewing may have joined a selected alias
        // without changing the policy revision. Invalidate its old impact preview.
        if(grants>0)
        {
            using var members=Database.Command(c,tx,"""
                SELECT a.Payload FROM Authorization a
                WHERE a.Revision=$rev AND json_extract(a.Payload,'$.Grant.Alias') IN (
                    SELECT json_extract(x.Payload,'$.Grant.Alias') FROM json_each($ids) j
                    JOIN Authorization x ON x.Id=j.value AND x.Revision=$rev
                    WHERE json_extract(x.Payload,'$.Grant.Alias')<>'')
                ORDER BY a.Id
                """,("$rev",revision.ToString()),("$ids",selected));
            using var reader=members.ExecuteReader();
            while(reader.Read()) Include(reader.GetString(0));
        }
        var collections=new Dictionary<string,int>();
        var tagged=new HashSet<Guid>();
        using(var read=Database.Command(c,tx,"""
            SELECT f.Id,f.Name,f.IsCollection,m.SessionId,m.Position
            FROM json_each($ids) j CROSS JOIN RecordMember m ON m.SessionId=j.value
            JOIN RecordFolder f ON f.Id=m.FolderId ORDER BY m.SessionId,f.Id
            """,("$ids",selected)))
        using(var reader=read.ExecuteReader())
        {
            while(reader.Read())
            {
                string name=reader.GetString(1);
                Include(reader.GetString(0)); Include(name);
                Include(reader.GetString(3)); Include(reader.GetInt64(4).ToString(System.Globalization.CultureInfo.InvariantCulture));
                if(reader.GetBoolean(2)) collections[name]=collections.GetValueOrDefault(name)+1;
                else tagged.Add(reader.GetGuid(3));
            }
        }
        Guid[][] pairs=ids.Length>1 ? RecordLibrary.DuplicatePairs(rows.ToArray(),c,tx) : [];
        return new(ids.ToArray(),Convert.ToHexString(hash.GetHashAndReset()),rows.Sum(x=>x.PlayedMs),
            movies.Count,sources.Count,grants,collections,tagged.Count,pairs,playing,filter,
            filter==null?null:RecordLibrary.RemovalTotals(c,tx,filter,revision,selected));
    }

    internal static void Validate(RecordRemoval current,RecordRemoval expected)
    {
        if(current.Summary!=expected.Summary || current.Stamp!=expected.Stamp || current.Playing!=expected.Playing ||
            current.Playing && current.PlayedMs<expected.PlayedMs || current.Duplicates.Length!=0 || expected.Duplicates.Length!=0)
            throw new InvalidOperationException("Review the selection again");
    }

    internal static void Remove(SqliteConnection c,SqliteTransaction tx,Guid[] ids,bool owner,
        CancellationToken ct, bool playing=false)
    {
        foreach(var group in ids.Chunk(512))
        {
            ct.ThrowIfCancellationRequested();
            var json=JsonSerializer.Serialize(group);
            if (playing)
            {
                using var block=Database.Command(c,tx,"""
                    INSERT OR IGNORE INTO DeletionTombstone
                    SELECT json_extract(Payload,'$.InstanceId'),json_extract(Payload,'$.MediaEpoch')
                    FROM Session WHERE Id IN (SELECT value FROM json_each($ids))
                    """,("$ids",json));
                block.ExecuteNonQuery();
            }
            if (owner)
            {
                using var withdraw=Database.Command(c,tx,
                    "DELETE FROM Authorization WHERE Id IN (SELECT value FROM json_each($ids))",("$ids",json));
                withdraw.ExecuteNonQuery();
            }
            using var delete=Database.Command(c,tx,
                "DELETE FROM Session WHERE Id IN (SELECT value FROM json_each($ids))",("$ids",json));
            if(delete.ExecuteNonQuery()!=group.Length) throw new InvalidOperationException("Selection changed");
        }
        RecordLibrary.CleanupAfterDelete(c,tx);
    }
}

public sealed class HistoryMaintenance(Database database, IngestionWriter writer)
{
    public RecordRemoval Review(Guid[] ids,bool playing=false,RecordFilter? filter=null)=>
        RecordDeletion.Review(database,ids,playing,filter:filter);

    public async Task<int> DeleteReviewedAsync(RecordRemoval review,CancellationToken ct)
    {
        await database.WriteGate.WaitAsync(ct);
        var before=writer.CaptureCheckpoint();
        try
        {
            using var c=database.Open();
            using var tx=c.BeginTransaction();
            var current=RecordDeletion.Review(c,tx,review.Ids,review.Playing,null,review.Filter);
            RecordDeletion.Validate(current,review);
            RecordDeletion.Remove(c,tx,current.Ids,false,ct,current.Playing);
            if(current.Playing)
            {
                writer.DiscardSessions(current.Ids.ToHashSet());
                writer.SaveCheckpoint(c,tx);
            }
            ct.ThrowIfCancellationRequested();
            tx.Commit();
            writer.PublishActivity();
            return current.Ids.Length;
        }
        catch {writer.RestoreCheckpoint(before);throw;}
        finally {database.WriteGate.Release();}
    }
}
