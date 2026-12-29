using PotTrace.Contracts;
using PotTrace.Core;
namespace PotTrace.Storage.Tests;

public class PersistenceTests
{
    [Fact] public async Task LivePlayerCanReconnectWithoutFillingTheUnobservedInterval()
    {
        using var f=await Fixture.Create();
        var owner=new PlayerProcess(47,100);
        await f.Writer.ApplyAsync(f.Event(0,PlaybackEventKind.MediaOpened),default,owner);
        await f.Writer.ApplyAsync(f.Event(12000),default,owner);
        var restarted=new IngestionWriter(f.Db,new());
        Assert.True(restarted.AwaitingPlayers);
        await restarted.RecoverExitedAsync(_=>false,default);
        await restarted.ApplyAsync(f.Event(14500,PlaybackEventKind.InstanceStarted) with
            { MediaEpoch=null,SourcePath=null,State=PlaybackState.Unknown },default,owner);
        Assert.True(restarted.AwaitingPlayers);
        await restarted.ApplyAsync(f.Event(15000),default,owner);
        Assert.False(restarted.AwaitingPlayers);
        await restarted.RecoverExitedAsync(_=>true,default);
        var active=Assert.Single(restarted.Activity);
        Assert.Null(active.EndedUtc);
        Assert.Equal(12000,active.PlayedMs);
        Assert.Equal(12000,active.StayMs);
        // Two fresh, reliable samples after reconnect form a valid interval.
        await restarted.ApplyAsync(f.Event(15500),default,owner);
        var continued=Assert.Single(restarted.Activity);
        Assert.Equal(active.SessionId,continued.SessionId);
        Assert.Equal(12500,continued.PlayedMs);
        Assert.Equal(12500,continued.StayMs);
        Assert.Equal(1,continued.Interruptions);
        Assert.Equal("Gap",continued.LastInterruption);

        // An explicit gap supplied by the player still requires a new anchor.
        var interrupted=new IngestionWriter(f.Db,new());
        await interrupted.ApplyAsync(f.Event(17000) with {Quality=ObservationQuality.Gap},default,owner);
        await interrupted.ApplyAsync(f.Event(17500),default,owner);
        Assert.Equal(12500,Assert.Single(interrupted.Activity).PlayedMs);
    }

    [Fact] public async Task RestartClosesOnlyConfirmedExitedPlayersAtTheirLastObservation()
    {
        using var f=await Fixture.Create();
        var exited=new PlayerProcess(51,100);
        var live=new PlayerProcess(52,200);
        var other=Guid.NewGuid();
        var unknown=Guid.NewGuid();
        var start=f.Event(0,PlaybackEventKind.MediaOpened);
        var last=f.Event(12000,PlaybackEventKind.Paused) with {State=PlaybackState.Paused};
        foreach(var e in new[]{start,last})
        {
            await f.Writer.ApplyAsync(e,default,exited);
            await f.Writer.ApplyAsync(e with {InstanceId=other},default,live);
            await f.Writer.ApplyAsync(e with {InstanceId=unknown},default);
        }
        var restarted=new IngestionWriter(f.Db,new());
        await restarted.RecoverExitedAsync(p=>p==exited,default);
        var rows=await f.Repo.GetSessionsAsync(new(),default);
        var closed=Assert.Single(rows,s=>s.EndedUtc!=null);
        Assert.Equal(last.ObservedAtUtc,closed.EndedUtc);
        Assert.Equal(12000,closed.PlayedMs);
        Assert.Equal("Interrupted",closed.EndReason);
        Assert.Equal(2,restarted.ActiveInstances.Count);
        var reloaded=new IngestionWriter(f.Db,new());
        Assert.Contains(other,reloaded.ActiveInstances);
        Assert.Contains(unknown,reloaded.ActiveInstances);
        Assert.DoesNotContain(f.Instance,reloaded.ActiveInstances);
        await reloaded.ApplyAsync(last,default,exited);
        Assert.Equal(3,(await f.Repo.GetSessionsAsync(new(),default)).Count);
    }

    [Fact] public async Task DiskPressureSkipsProgressAndProtectsThePreviousBackup()
    {
        using var f=await Fixture.Create();
        await f.Send(0,PlaybackEventKind.MediaOpened);
        await f.Send(12000);
        var target=f.Db.Path+".backup";
        File.WriteAllText(target,"original");
        try
        {
            long free=20L<<20;
            DiskSpace.Probe.Value=_=>free;
            var skipped=f.Event(15000);
            Assert.Equal(0,(await f.Writer.ApplyAsync(skipped,default)).CommittedSequence);
            Assert.True(f.Writer.SpacePaused);
            Assert.Empty(f.Writer.Activity);
            await Assert.ThrowsAsync<InsufficientSpaceException>(()=>f.Repo.SaveExportAsync(target,"new",false,default));
            Assert.Equal("original",File.ReadAllText(target));
            var backup=new BackupService(f.Db,f.Writer);
            await Assert.ThrowsAsync<InsufficientSpaceException>(()=>backup.CreateAsync(target,default));
            Assert.Equal("original",File.ReadAllText(target));
            free=256L<<20;
            Assert.Equal(0,(await f.Writer.ApplyAsync(skipped,default)).CommittedSequence);
            await f.Send(19000);
            await f.Send(31000,PlaybackEventKind.MediaClosed);
            Assert.False(f.Writer.SpacePaused);
            var rows=await f.Repo.GetAllSessionsAsync(new(),default);
            Assert.Equal(2,rows.Count);
            Assert.All(rows,s=>Assert.Equal(12000,s.PlayedMs));
        }
        finally { File.Delete(target); }
    }

    [Fact] public async Task ExportQueryIncludesAllSessionsBeyondTheDisplayPage()
    {
        using var f=await Fixture.Create();await f.Send(0,PlaybackEventKind.MediaOpened);await f.Send(12000,PlaybackEventKind.MediaClosed);
        f.Epoch=Guid.NewGuid();await f.Send(20000,PlaybackEventKind.MediaOpened);await f.Send(32000,PlaybackEventKind.MediaClosed);
        Assert.Single(await f.Repo.GetSessionsAsync(new(Limit:1),default));
        Assert.Equal(2,(await f.Repo.GetAllSessionsAsync(new(Limit:1,Offset:1),default)).Count);
    }
    [Fact] public async Task FailedWriteHasNoAcknowledgementAndReplayCommitsOnce()
    {
        using var f=await Fixture.Create();await f.Send(0,PlaybackEventKind.MediaOpened);var e=f.Event(12000);
        using var c=new Microsoft.Data.Sqlite.SqliteConnection($"Data Source={f.Db.Path}");c.Open();
        using var cmd=c.CreateCommand();cmd.CommandText="CREATE TRIGGER fail_ack BEFORE UPDATE ON IngestionCheckpoint BEGIN SELECT RAISE(FAIL,'injected disk failure'); END;";cmd.ExecuteNonQuery();
        await Assert.ThrowsAsync<Microsoft.Data.Sqlite.SqliteException>(()=>f.Writer.ApplyAsync(e,default));
        Assert.Empty(await f.Repo.GetMoviesAsync(new(),default));
        cmd.CommandText="DROP TRIGGER fail_ack";cmd.ExecuteNonQuery();
        Assert.Equal(e.Sequence,(await f.Writer.ApplyAsync(e,default)).CommittedSequence);
        await f.Writer.ApplyAsync(e,default);
        var movie=Assert.Single(await f.Repo.GetMoviesAsync(new(),default));Assert.Equal(1,movie.OpenCount);Assert.Equal(12000,movie.PlayedMs);
    }
    [Fact] public async Task RestartAndReplayCannotDuplicateSession()
    {
        using var f=await Fixture.Create();await f.Send(0,PlaybackEventKind.MediaOpened);var e=f.Event(11000);
        await f.Writer.ApplyAsync(e,default);
        var restarted=new IngestionWriter(f.Db,new(CaptureMode.Detailed,TimeZoneInfo.Utc));
        await restarted.ApplyAsync(e,default);await restarted.ApplyAsync(f.Event(12000),default);
        var row=Assert.Single(await f.Repo.GetMoviesAsync(new(),default));
        Assert.Equal(1,row.OpenCount);Assert.Equal(12000,row.PlayedMs);
        var session=Assert.Single(await f.Repo.GetSessionsAsync(new(),default));
        Assert.Equal(CaptureMode.Detailed,session.Mode);
        Assert.Equal(12000,Assert.Single(await f.Repo.GetSegmentsAsync(session.SessionId,default)).PlayedMs);
        Assert.Equal("ok",await f.Db.IntegrityCheckAsync());
    }
    [Fact] public async Task SimpleModeKeepsDailyFactsWithoutSegments()
    {
        using var f=await Fixture.Create(CaptureMode.Simple);await f.Send(0,PlaybackEventKind.MediaOpened);await f.Send(20000);
        var sessions=await f.Repo.GetSessionsAsync(new(),default);
        Assert.Empty(await f.Repo.GetSegmentsAsync(Assert.Single(sessions).SessionId,default));
        Assert.Equal(new long[]{10000,10000},(await f.Repo.GetDailyUsageAsync(new(new(2026,11,16),new(2026,11,17)),default)).Select(x=>x.PlayedMs));
    }
    [Fact] public async Task InvalidOpenDoesNotAppearInHistory()
    {
        using var f=await Fixture.Create();await f.Send(0,PlaybackEventKind.MediaOpened);await f.Send(9000,PlaybackEventKind.MediaClosed);
        Assert.Empty(await f.Repo.GetMoviesAsync(new(),default));
    }
    [Fact] public async Task SameNameSourcesShareSummaryButNotHeat()
    {
        using var f=await Fixture.Create();await f.Send(0,PlaybackEventKind.MediaOpened);await f.Send(12000,PlaybackEventKind.MediaClosed);
        f.Epoch=Guid.NewGuid();f.Path=@"E:\Other\movie.avi";await f.Send(15000,PlaybackEventKind.MediaOpened);await f.Send(27000,PlaybackEventKind.MediaClosed);
        var movies=await f.Repo.GetMoviesAsync(new(),default);Assert.Equal(2,Assert.Single(movies).OpenCount);
        var sessions=await f.Repo.GetSessionsAsync(new(),default);Assert.Equal(2,sessions.Select(x=>x.SourceId).Distinct().Count());
    }
}

internal sealed class Fixture:IDisposable
{
    public required Database Db {get;init;}
    public required IngestionWriter Writer {get;init;}
    public required HistoryRepository Repo {get;init;}
    public Guid Instance {get;}=Guid.NewGuid(); public Guid Epoch {get;set;}=Guid.NewGuid();
    public string Path {get;set;}=@"D:\Movies\movie.avi";private long sequence;private long origin;
    public static async Task<Fixture> Create(CaptureMode mode=CaptureMode.Detailed)
    {
        var path=System.IO.Path.Combine(System.IO.Path.GetTempPath(),"PotTraceTests",Guid.NewGuid()+".db");
        var db=await Database.CreateAsync(path);
        return new(){Db=db,Writer=new(db,new(mode,TimeZoneInfo.Utc)),Repo=new(db)};
    }
    public PlaybackEvent Event(long ms,PlaybackEventKind kind=PlaybackEventKind.Snapshot)
    {
        if(kind==PlaybackEventKind.MediaOpened)origin=ms;
        return new(){InstanceId=Instance,MediaEpoch=Epoch,Sequence=++sequence,Kind=kind,SourcePath=Path,MonotonicMs=ms,
            ObservedAtUtc=new DateTimeOffset(2026,11,16,23,59,50,TimeSpan.Zero).AddMilliseconds(ms),PositionMs=ms-origin,DurationMs=60000,Rate=1,State=PlaybackState.Playing};
    }
    public Task<IngestReceipt> Send(long ms,PlaybackEventKind kind=PlaybackEventKind.Snapshot)=>Writer.ApplyAsync(Event(ms,kind),default);
    public Task<int> DeleteCompleted(RecordFilter filter)
    {
        var ids = new RecordLibrary(Db).Select(filter).Ids;
        var maintenance = new HistoryMaintenance(Db, Writer);
        return maintenance.DeleteReviewedAsync(maintenance.Review(ids, filter: filter), default);
    }
    public void Dispose(){ Microsoft.Data.Sqlite.SqliteConnection.ClearAllPools(); foreach(var suffix in new[]{"","-wal","-shm"})try{File.Delete(Db.Path+suffix);}catch(IOException){} }
}
