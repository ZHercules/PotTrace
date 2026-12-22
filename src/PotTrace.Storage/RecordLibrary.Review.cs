using Microsoft.Data.Sqlite;
using PotTrace.Core;
using System.Security.Cryptography;
using System.Text.Json;

namespace PotTrace.Storage;

public sealed partial class RecordLibrary
{
    private readonly record struct ReviewKey(Guid A,ReviewReason Reason,Guid B);
    private readonly record struct Pair(SessionRecord A,SessionRecord B)
    {
        internal bool Parallel=>A.InstanceId!=B.InstanceId;
        internal ReviewKey Key=>new(A.SessionId,ReviewReason.Duplicate,B.SessionId);
    }

    private static bool Candidate(SessionRecord s) => s.IsValid && s.StayMs>10_000 && s.EndedUtc!=null;
    private static bool Comparable(SessionRecord s) => Candidate(s) && s.Interruptions==0 && s.PlayedMs>0
        && s.StartedUtc!=default && s.EndedUtc>s.StartedUtc && s.InstanceId!=Guid.Empty
        && s.SourceId!=Guid.Empty && !string.IsNullOrWhiteSpace(s.SourcePath)
        && s.SourceId!=MovieIdentity.SourceId(s.SourcePath);

    private static IEnumerable<Pair> Pairs(IEnumerable<SessionRecord> records)
    {
        // SourceId includes the original version. A merge, a matching filename,
        // or an equal playback position is never evidence for another pair.
        var ordered=records.Where(Comparable).OrderBy(s=>s.SourceId).ThenBy(s=>s.StartedUtc)
            .ThenBy(s=>s.SessionId).ToArray();
        for(int i=0;i<ordered.Length;i++)
        {
            var a=ordered[i];
            for(int j=i+1;j<ordered.Length;j++)
            {
                var b=ordered[j];
                if(a.SourceId!=b.SourceId || (b.StartedUtc-a.StartedUtc).TotalSeconds>3) break;
                if(a.SessionId==b.SessionId || Math.Abs(a.PlayedMs-b.PlayedMs)>2000) continue;
                var endA=a.EndedUtc!.Value.UtcTicks;
                var endB=b.EndedUtc!.Value.UtcTicks;
                var shorter=Math.Min(endA-a.StartedUtc.UtcTicks,endB-b.StartedUtc.UtcTicks);
                var intersection=Math.Min(endA,endB)-b.StartedUtc.UtcTicks;
                if(intersection<shorter*0.9m) continue;
                yield return a.SessionId.CompareTo(b.SessionId)<0 ? new(a,b) : new(b,a);
            }
        }
    }

    internal static Guid[][] DuplicatePairs(SessionRecord[] records,SqliteConnection? c=null,SqliteTransaction? tx=null)
    {
        var kept=c==null ? null : Kept(c,tx,records,onlyPairs:true);
        return Pairs(records).Where(p=>!p.Parallel && (kept==null || !kept.TryGetValue(p.Key,out var evidence)
            || evidence!=Evidence(p.Key.Reason,p.A,p.B,0))).Select(p=>new[]{p.Key.A,p.Key.B}).ToArray();
    }

    private static IEnumerable<ReviewReason> Reasons(SessionRecord s,int seconds)
    {
        if(!Candidate(s)) yield break;
        if(s.PlayedMs==0) yield return ReviewReason.Idle;
        if(s.PlayedMs>0 && s.PlayedMs<seconds*1000L) yield return ReviewReason.Short;
        if(s.Interruptions>0) yield return ReviewReason.Interrupted;
    }

    private static string Evidence(ReviewReason reason,SessionRecord a,SessionRecord b,int seconds)
    {
        // Persist only a digest of the facts relevant to this rule.
        object facts=reason switch {
            ReviewReason.Short=>new {seconds,a.PlayedMs},
            ReviewReason.Idle=>new {a.PlayedMs,a.StayMs},
            ReviewReason.Interrupted=>new {a.Interruptions,a.LastInterruption,a.Quality},
            ReviewReason.Duplicate=>new {a.SourceId,a.InstanceId,a.PlayedMs,a.StartedUtc,a.EndedUtc,
                OtherPlayed=b.PlayedMs,OtherStarted=b.StartedUtc,OtherEnded=b.EndedUtc},
            _=>throw new ArgumentException("Choose one review reason")
        };
        return Convert.ToHexString(SHA256.HashData(JsonSerializer.SerializeToUtf8Bytes(new {Version=1,reason,facts})));
    }

    private static Dictionary<ReviewKey,string> Kept(SqliteConnection c,SqliteTransaction? tx,
        IEnumerable<SessionRecord> records,bool onlyPairs=false)
    {
        var kept=new Dictionary<ReviewKey,string>();
        var restrict=onlyPairs ? "AND Reason=4" : "";
        using var cmd=Database.Command(c,tx,$"""
            SELECT A,Reason,B,Evidence FROM RecordReview
            WHERE A IN (SELECT value FROM json_each($ids)) {restrict}
            """,("$ids",JsonSerializer.Serialize(records.Select(s=>s.SessionId))));
        using var rows=cmd.ExecuteReader();
        while(rows.Read()) kept.Add(new(rows.GetGuid(0),(ReviewReason)rows.GetInt32(1),rows.GetGuid(2)),rows.GetString(3));
        return kept;
    }

    private sealed class Findings
    {
        internal readonly HashSet<ReviewReason> Reasons=[];
        internal readonly List<Guid> Duplicates=[];
        internal readonly List<Guid> Parallel=[];
    }

    private sealed class ReviewResult
    {
        internal readonly Dictionary<Guid,Findings> Items=[];
        internal readonly Dictionary<ReviewReason,int> Counts=[];

        internal static ReviewResult Create(SqliteConnection c,SqliteTransaction tx,List<SessionRecord> records,RecordFilter filter)
        {
            if(filter.ShortSeconds<=0) throw new ArgumentOutOfRangeException(nameof(filter));
            var result=new ReviewResult();
            var kept=Kept(c,tx,records);
            bool reviewed=filter.Review==ReviewReason.Reviewed;
            bool Include(ReviewKey key,SessionRecord a,SessionRecord b) =>
                reviewed==(kept.TryGetValue(key,out var evidence) && evidence==Evidence(key.Reason,a,b,filter.ShortSeconds));
            Findings Row(Guid id)
            {
                if(!result.Items.TryGetValue(id,out var item)) result.Items.Add(id,item=new());
                return item;
            }
            foreach(var s in records)
                foreach(var reason in Reasons(s,filter.ShortSeconds))
                    if(Include(new(s.SessionId,reason,s.SessionId),s,s))
                    {
                        Row(s.SessionId).Reasons.Add(reason);
                        result.Counts[reason]=result.Counts.GetValueOrDefault(reason)+1;
                    }
            foreach(var pair in Pairs(records))
            {
                var key=pair.Key;
                if(pair.Parallel)
                {
                    Row(key.A).Parallel.Add(key.B);
                    Row(key.B).Parallel.Add(key.A);
                }
                else if(Include(key,pair.A,pair.B))
                {
                    Row(key.A).Reasons.Add(key.Reason);
                    Row(key.B).Reasons.Add(key.Reason);
                    Row(key.A).Duplicates.Add(key.B);
                    Row(key.B).Duplicates.Add(key.A);
                    result.Counts[key.Reason]=result.Counts.GetValueOrDefault(key.Reason)+1;
                }
            }
            result.Counts[ReviewReason.All]=result.Items.Values.Count(item=>item.Reasons.Count!=0);
            foreach(var (id,item) in result.Items)
                if(item.Reasons.Count==0 || (!reviewed && filter.Review!=ReviewReason.All && !item.Reasons.Contains(filter.Review)))
                    result.Items.Remove(id);
            // Counts describe all reasons, but comparison links must stay within
            // the chosen reason's result set, including partners on other pages.
            foreach(var item in result.Items.Values)
            {
                item.Duplicates.RemoveAll(id=>!result.Items.ContainsKey(id));
                if(item.Duplicates.Count==0) item.Reasons.Remove(ReviewReason.Duplicate);
            }
            return result;
        }
    }

    private static RecordChange SetReview(SqliteConnection c,SqliteTransaction tx,RecordEdit edit,Guid[] ids)
    {
        if(ids.Length!=1 || edit.ShortSeconds<=0) throw new ArgumentException("Select one review item");
        bool pair=edit.Reason==ReviewReason.Duplicate;
        if(pair && (edit.Other==null || edit.Other==ids[0])) throw new ArgumentException("Select both records");
        using var cmd=Database.Command(c,tx,"SELECT Payload FROM Session WHERE Id IN ($a,$b) AND Valid=1 ORDER BY Id",
            ("$a",ids[0].ToString()),("$b",pair ? edit.Other.ToString() : null));
        var records=new List<SessionRecord>();
        using(var rows=cmd.ExecuteReader())
            while(rows.Read()) records.Add(Parse<SessionRecord>(rows.GetString(0)));
        if(pair ? !Pairs(records).Any(p=>!p.Parallel)
            : records.Count!=1 || !Reasons(records[0],edit.ShortSeconds).Contains(edit.Reason))
            throw new InvalidOperationException("Review item changed");
        var evidence=Evidence(edit.Reason,records[0],records[^1],edit.ShortSeconds);
        using var change=Database.Command(c,tx,edit.Action==RecordAction.Keep ? """
            INSERT INTO RecordReview VALUES($a,$reason,$b,$digest)
            ON CONFLICT(A,Reason,B) DO UPDATE SET Evidence=$digest WHERE Evidence<>$digest
            """ : "DELETE FROM RecordReview WHERE A=$a AND Reason=$reason AND B=$b AND Evidence=$digest",
            ("$a",records[0].SessionId.ToString()),("$b",records[^1].SessionId.ToString()),
            ("$reason",(int)edit.Reason),("$digest",evidence));
        return new(change.ExecuteNonQuery());
    }
}
