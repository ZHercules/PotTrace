using PotTrace.Contracts;
using PotTrace.Core;
using Microsoft.Data.Sqlite;
using System.Text.Json;
namespace PotTrace.Storage;
public sealed class IngestionWriter
{
    private readonly Database database;
    private readonly SessionTracker tracker;
    private volatile bool spacePaused;
    public bool SpacePaused => spacePaused;
    private readonly Dictionary<Guid,long> skipped = [];
    private readonly HashSet<Guid> restored;
    public bool AwaitingPlayers => restored.Count!=0;
    private IReadOnlyList<SessionRecord> activity=[];
    public IReadOnlyList<SessionRecord> Activity=>Volatile.Read(ref activity);
    public IngestionWriter(Database database,SessionTracker tracker)
    {
        this.database=database;this.tracker=tracker;
        using var c=database.Open();using var cmd=Database.Command(c,null,"SELECT Value FROM Metadata WHERE Key='tracker'");
        if(cmd.ExecuteScalar() is string json)tracker.ImportCheckpoint(json);
        restored=tracker.IdentifiedInstances.ToHashSet();
        PublishActivity();
    }
    public Task<IngestReceipt> ApplyAsync(PlaybackEvent e,CancellationToken ct)=>ApplyAsync(e,ct,null);
    public async Task<IngestReceipt> ApplyAsync(PlaybackEvent e,CancellationToken ct,PlayerProcess? owner)
    {
        var validation=EventValidator.Validate(e);if(!validation.IsValid)throw new InvalidDataException(validation.Error);
        await database.WriteGate.WaitAsync(ct);
        string before=tracker.ExportCheckpoint();
        try
        {
            if (skipped.TryGetValue(e.InstanceId,out long high) && high>=e.Sequence) return new(0,true);
            bool low=!DiskSpace.CanRecord(database.Path,spacePaused);
            if (low || spacePaused)
            {
                spacePaused=true;
                if (tracker.ActiveInstances.Count!=0)
                {
                    using var closing=database.Open();
                    using var finish=closing.BeginTransaction();
                    foreach (var id in tracker.ActiveInstances.ToArray())
                        Persist(closing,finish,tracker.Disconnect(id));
                    SaveCheckpoint(closing,finish);
                    finish.Commit();
                    PublishActivity();
                }
                if (low)
                {
                    skipped[e.InstanceId]=e.Sequence;
                    return new(0,false);
                }
            }
            spacePaused=false;
            using var c=database.Open();using var tx=c.BeginTransaction();
            using var last=Database.Command(c,tx,"SELECT Sequence FROM IngestionCheckpoint WHERE InstanceId=$id",("$id",e.InstanceId.ToString()));
            long sequence=Convert.ToInt64(last.ExecuteScalar()??0L);
            if(sequence>=e.Sequence)return new(sequence,true);
            using var deleted=Database.Command(c,tx,"SELECT 1 FROM DeletionTombstone WHERE InstanceId=$id AND MediaEpoch=$epoch",("$id",e.InstanceId.ToString()),("$epoch",e.MediaEpoch?.ToString()));
            bool awaiting=restored.Contains(e.InstanceId);
            bool handshake=awaiting && e.MediaEpoch==null && e.Kind==PlaybackEventKind.InstanceStarted;
            if(!handshake && deleted.ExecuteScalar() is null)
            {
                // A live or paused player can reconnect after the host
                // restarted. Its first new sample must not fill the gap.
                Persist(c,tx,tracker.Apply(e,afterReconnect:awaiting));
                if(owner is {} player)tracker.RememberProcess(e.InstanceId,player);
            }
            using var ack=Database.Command(c,tx,"INSERT INTO IngestionCheckpoint VALUES($id,$seq) ON CONFLICT(InstanceId) DO UPDATE SET Sequence=$seq",("$id",e.InstanceId.ToString()),("$seq",e.Sequence));ack.ExecuteNonQuery();
            SaveCheckpoint(c,tx);tx.Commit();skipped.Remove(e.InstanceId);
            if(e.MediaEpoch.HasValue)restored.Remove(e.InstanceId);
            PublishActivity();return new(e.Sequence,false);
        }
        catch{tracker.ImportCheckpoint(before);throw;}
        finally{database.WriteGate.Release();}
    }
    public void SetNextCaptureMode(CaptureMode mode)=>tracker.SetNextCaptureMode(mode);
    public IReadOnlyList<Guid> ActiveInstances=>tracker.ActiveInstances;
    public Task DisconnectAsync(Guid instanceId,CancellationToken ct)=>ChangeAsync(()=>tracker.Disconnect(instanceId),ct);
    public Task SetCaptureEnabledAsync(bool enabled,CancellationToken ct)=>ChangeAsync(()=>tracker.SetCaptureEnabled(enabled,DateTimeOffset.UtcNow,Environment.TickCount64),ct);
    public Task RecoverExitedAsync(Func<PlayerProcess,bool> confirmedExit,CancellationToken ct) =>
        ChangeAsync(()=>tracker.RecoverExited(restored,confirmedExit),ct,skipEmpty:true);
    private async Task ChangeAsync(Func<EngineUpdate> change,CancellationToken ct,bool skipEmpty=false)
    {
        await database.WriteGate.WaitAsync(ct);string before=tracker.ExportCheckpoint();
        try
        {
            var update=change();
            if(skipEmpty && update.Sessions.Count==0)return;
            using var c=database.Open();using var tx=c.BeginTransaction();
            Persist(c,tx,update);SaveCheckpoint(c,tx);tx.Commit();PublishActivity();
        }
        catch{tracker.ImportCheckpoint(before);throw;}
        finally{database.WriteGate.Release();}
    }
    internal void DiscardSessions(IReadOnlySet<Guid> sessionIds)=>tracker.DiscardSessions(sessionIds);
    internal string CaptureCheckpoint()=>tracker.ExportCheckpoint();
    internal void RestoreCheckpoint(string checkpoint)=>tracker.ImportCheckpoint(checkpoint);
    internal void PublishActivity()
    {
        if(restored.Count!=0)restored.IntersectWith(tracker.IdentifiedInstances);
        Volatile.Write(ref activity,tracker.CurrentSessions);
    }
    internal void ReloadCheckpoint(SqliteConnection c)
    {
        using var cmd=Database.Command(c,null,"SELECT Value FROM Metadata WHERE Key='tracker'");
        tracker.ImportCheckpoint(cmd.ExecuteScalar() is string json?json:new SessionTracker().ExportCheckpoint());
        restored.Clear();
        restored.UnionWith(tracker.IdentifiedInstances);
    }
    internal void SaveCheckpoint(SqliteConnection c,SqliteTransaction tx)
    {using var cmd=Database.Command(c,tx,"INSERT INTO Metadata VALUES('tracker',$json) ON CONFLICT(Key) DO UPDATE SET Value=$json",("$json",tracker.ExportCheckpoint()));cmd.ExecuteNonQuery();}

    internal static void Persist(SqliteConnection c,SqliteTransaction tx,EngineUpdate update)
    {
        foreach(var s in update.Sessions)
        {
            if(!s.IsValid && s.EndedUtc is not null)
            {using var remove=Database.Command(c,tx,"DELETE FROM Session WHERE Id=$id",("$id",s.SessionId.ToString()));remove.ExecuteNonQuery();continue;}
            using var movie=Database.Command(c,tx,"INSERT OR IGNORE INTO Movie VALUES($key,$name)",("$key",s.MovieKey),("$name",System.IO.Path.GetFileName(s.SourcePath)));movie.ExecuteNonQuery();
            using var source=Database.Command(c,tx,"INSERT OR IGNORE INTO MediaSource VALUES($id,$key,$path)",("$id",s.SourceId.ToString()),("$key",s.MovieKey),("$path",s.SourcePath));
            if(source.ExecuteNonQuery()==1)
            {
                using var group=Database.Command(c,tx,"INSERT OR IGNORE INTO LibraryGroup(GroupId,PrimaryId) VALUES($key,$id)",("$key",s.MovieKey),("$id",s.SourceId.ToString()));
                group.ExecuteNonQuery();
                using var rule=Database.Command(c,tx,"SELECT GroupId FROM SourcePathRule WHERE PathKey=$path",("$path",s.SourcePath.ToUpperInvariant()));
                string membershipKey=rule.ExecuteScalar() as string ?? s.MovieKey;
                using var membership=Database.Command(c,tx,"INSERT INTO SourceGroup(SourceId,GroupId,OriginalName) VALUES($id,$key,$name)",("$id",s.SourceId.ToString()),("$key",membershipKey),("$name",System.IO.Path.GetFileName(s.SourcePath)));
                membership.ExecuteNonQuery();
                if(membershipKey!=s.MovieKey)
                {
                    using var undo=Database.Command(c,tx,"INSERT INTO SourceHistory(SourceId,PreviousGroup) VALUES($id,$default)",("$id",s.SourceId.ToString()),("$default",s.MovieKey));
                    undo.ExecuteNonQuery();
                }
            }
            var local=TimeZoneInfo.ConvertTime(s.StartedUtc,TimeZoneInfo.FindSystemTimeZoneById(s.TimeZoneId));
            using var cmd=Database.Command(c,tx,"INSERT INTO Session VALUES($id,$source,$key,$date,$utc,$valid,$played,$json) ON CONFLICT(Id) DO UPDATE SET Valid=$valid,PlayedMs=$played,Payload=$json",
                ("$id",s.SessionId.ToString()),("$source",s.SourceId.ToString()),("$key",s.MovieKey),("$date",local.ToString("yyyy-MM-dd")),("$utc",s.StartedUtc.ToString("O")),("$valid",s.IsValid?1:0),("$played",s.PlayedMs),("$json",JsonSerializer.Serialize(s)));cmd.ExecuteNonQuery();
        }
        var retained=update.Sessions.Where(s=>s.IsValid||s.EndedUtc is null).Select(s=>s.SessionId).ToHashSet();
        foreach(var d in update.Days.Where(d=>retained.Contains(d.SessionId)))
        {using var cmd=Database.Command(c,tx,"INSERT INTO SessionDay VALUES($id,$date,$stay,$play,$short) ON CONFLICT(SessionId,Date) DO UPDATE SET StayMs=$stay,PlayedMs=$play,ShortPlayedMs=$short",("$id",d.SessionId.ToString()),("$date",d.Date.ToString("yyyy-MM-dd")),("$stay",d.StayMs),("$play",d.PlayedMs),("$short",d.ShortPlayedMs));cmd.ExecuteNonQuery();}
        foreach(var s in update.Segments)
        {using var cmd=Database.Command(c,tx,"INSERT INTO Segment VALUES($id,$session,$source,$start,$end,$json) ON CONFLICT(Id) DO UPDATE SET EndMs=$end,Payload=$json",("$id",s.SegmentId.ToString()),("$session",s.SessionId.ToString()),("$source",s.SourceId.ToString()),("$start",s.StartMs),("$end",s.EndMs),("$json",JsonSerializer.Serialize(s)));cmd.ExecuteNonQuery();}
        foreach(var e in update.Timeline)
        {using var cmd=Database.Command(c,tx,"INSERT OR IGNORE INTO TimelineEvent VALUES($session,$seq,$json)",("$session",e.SessionId.ToString()),("$seq",e.Sequence),("$json",JsonSerializer.Serialize(e)));cmd.ExecuteNonQuery();}
    }
}
