using Microsoft.Data.Sqlite;
using PotTrace.Contracts;
namespace PotTrace.Storage.Tests;

public class LibraryTests
{
    private static async Task Watch(Fixture f,string path,long at)
    {
        f.Path=path; f.Epoch=Guid.NewGuid();
        await f.Send(at,PlaybackEventKind.MediaOpened); await f.Send(at+12000,PlaybackEventKind.MediaClosed);
    }

    [Fact] public async Task MergeSearchDetachAndMaintenanceRespectSourceAndDate()
    {
        using var f=await Fixture.Create();
        await Watch(f,@"D:\A\film.avi",0); await Watch(f,@"E:\B\copy.mp4",20000); await Watch(f,@"D:\other\third.avi",40000);
        var library=new MovieLibrary(f.Db);
        var sources=await library.GetSourcesAsync(new(),default);
        var a=sources.Single(s=>s.Path.EndsWith("film.avi")); var b=sources.Single(s=>s.Path.EndsWith("copy.mp4"));
        await library.RenameAsync(a.MovieKey,"First",default);
        await library.RenameAsync(b.MovieKey,"First",default);
        Assert.Equal(2,(await f.Repo.GetMoviesAsync(new(Search:"first"),default)).Count);
        Guid[] ids=[a.SourceId,b.SourceId]; string hash=new('a',64); var hashes=ids.ToDictionary(id=>id,id=>hash);
        string key=await library.MergeAsync(ids,a.SourceId," Joined ",hashes,default);
        Assert.Equal(key,await library.MergeAsync(ids,a.SourceId,"Joined",hashes,default));
        var matched=Assert.Single(await f.Repo.GetMoviesAsync(new(Search:"copy"),default));
        Assert.Equal((key,"Joined",2L,24000L),(matched.MovieKey,matched.FileName,matched.OpenCount,matched.PlayedMs));
        var snap=await f.Repo.GetSnapshotAsync(new(Search:"copy",OpenedTo:new(2026,11,16),Limit:1,Offset:500),default);
        Assert.Equal(a.SourceId,Assert.Single(snap.Sessions).SourceId);
        Assert.Equal(a.MovieKey,snap.Sessions[0].MovieKey);
        Assert.Equal(a.SourceId,Assert.Single(snap.Segments).SourceId);
        Assert.Equal(hash,Assert.Single(snap.Sources).Fingerprint,StringComparer.OrdinalIgnoreCase);
        Assert.Equal(a.MovieKey,await library.DetachAsync(a.SourceId,default));
        Assert.Equal("First",Assert.Single(await f.Repo.GetMoviesAsync(new(MovieKey:a.MovieKey),default)).FileName);
        Assert.Equal(key,Assert.Single(await library.GetSourcesAsync(new(Search:"Joined"),default)).MovieKey);
        await library.MergeAsync(ids,b.SourceId,"Again",new Dictionary<Guid,string>(),default);
        Assert.All(await library.GetSourcesAsync(new(Search:"Again"),default),s=>Assert.Null(s.Fingerprint));
        Assert.Equal(1,await new HistoryMaintenance(f.Db,f.Writer).DeleteAsync(new(Search:"film",SourceId:b.SourceId),default));
        Assert.Equal(a.SourceId,Assert.Single(await f.Repo.GetAllSessionsAsync(new(Search:"Again"),default)).SourceId);
    }

    [Fact] public async Task SameNameSourcesSplitIndependentlyAndRenameActiveHistory()
    {
        using var f=await Fixture.Create(); await Watch(f,@"D:\A\same.avi",0);
        f.Path=@"E:\B\same.avi"; f.Epoch=Guid.NewGuid(); await f.Send(20000,PlaybackEventKind.MediaOpened); await f.Send(31000);
        var library=new MovieLibrary(f.Db); var sources=await library.GetSourcesAsync(new(),default);
        Assert.Single(sources.Select(x=>x.MovieKey).Distinct());
        var b=sources.Single(x=>x.Path==f.Path); string split=await library.DetachAsync(b.SourceId,default);
        await library.RenameAsync(split," Split title ",default); await f.Send(33000,PlaybackEventKind.MediaClosed);
        Assert.Equal(13000,Assert.Single(await f.Repo.GetMoviesAsync(new(Search:"split"),default)).PlayedMs);
        await Assert.ThrowsAsync<ArgumentException>(()=>library.RenameAsync(split,"broken\nname",default));
        Assert.Equal(2,(await f.Repo.GetMoviesAsync(new(Search:"same"),default)).Count);
        var reopened=new MovieLibrary(await Database.CreateAsync(f.Db.Path));
        Assert.Equal("Split title",Assert.Single(await reopened.GetSourcesAsync(new(MovieKey:split),default)).DisplayName);
        await reopened.RenameAsync(split,null,default);
        Assert.Equal("same.avi",Assert.Single(await reopened.GetSourcesAsync(new(MovieKey:split),default)).DisplayName);
    }
    [Fact] public async Task NestedMergeRestoresPreviousPrimaryTitleAndMembership()
    {
        using var f=await Fixture.Create();
        await Watch(f,@"D:\A\a.mp4",0);await Watch(f,@"E:\B\b.mp4",20000);await Watch(f,@"C:\C\c.mp4",40000);
        var library=new MovieLibrary(f.Db);
        var sources=await library.GetSourcesAsync(new(),default);
        Guid a=sources.Single(x=>x.Path.EndsWith("a.mp4")).SourceId;
        Guid b=sources.Single(x=>x.Path.EndsWith("b.mp4")).SourceId;
        Guid c=sources.Single(x=>x.Path.EndsWith("c.mp4")).SourceId;
        var noHashes=new Dictionary<Guid,string>();
        string ab=await library.MergeAsync([a,b],a,"AB",noHashes,default);
        await library.SetPrimaryAsync(ab,b,default);
        await library.RenameAsync(ab,null,default);
        Assert.Equal("b.mp4",Assert.Single(await f.Repo.GetMoviesAsync(new(MovieKey:ab),default)).FileName);
        await Assert.ThrowsAsync<ArgumentException>(()=>library.SetPrimaryAsync(ab,c,default));
        await Assert.ThrowsAsync<ArgumentException>(()=>library.MergeAsync([b,c],c,"Failed",new Dictionary<Guid,string>{{c,"invalid"}},default));
        Assert.Equal(2,Assert.Single(await f.Repo.GetMoviesAsync(new(MovieKey:ab),default)).OpenCount);
        string bc=await library.MergeAsync([b,c],c,"BC",noHashes,default);
        Assert.Equal("a.mp4",Assert.Single(await f.Repo.GetMoviesAsync(new(MovieKey:ab),default)).FileName);
        Assert.Equal(ab,await library.DetachAsync(b,default));
        var restored=await library.GetSourcesAsync(new(MovieKey:ab),default);
        Assert.Equal(b,Assert.Single(restored,x=>x.IsPrimary).SourceId);
        Assert.All(restored,x=>Assert.Equal("b.mp4",x.DisplayName));
        Assert.Equal(c,Assert.Single(await library.GetSourcesAsync(new(MovieKey:bc),default)).SourceId);
        await library.UpdateFingerprintsAsync(new Dictionary<Guid,string?>{{a,new('a',64)},{b,new('A',64)}},default);
        Assert.Single((await library.GetSourcesAsync(new(MovieKey:ab),default)).Select(s=>s.Fingerprint).Distinct());
        await library.UpdateFingerprintsAsync(new Dictionary<Guid,string?>{{a,null}},default);
        Assert.Null(Assert.Single(await library.GetSourcesAsync(new(SourceId:a),default)).Fingerprint);
    }

    [Fact] public async Task SnapshotIncludesOlderSessionsAndTheirFactsBeyondDisplayLimit()
    {
        using var f=await Fixture.Create(); await Watch(f,@"D:\A\a.mp4",0);
        var first=await f.Repo.GetSnapshotAsync(new(),default);
        var session=Assert.Single(first.Sessions);
        var segment=Assert.Single(first.Segments);
        var observation=first.Timeline.First();
        using(var c=new SqliteConnection(new SqliteConnectionStringBuilder{DataSource=f.Db.Path,Pooling=false}.ToString()))
        {
            c.Open();using var tx=c.BeginTransaction();
            using var cmd=c.CreateCommand();cmd.Transaction=tx;
            cmd.CommandText="""
                INSERT INTO Session SELECT $id,SourceId,MovieKey,OpenedDate,StartedUtc,Valid,PlayedMs,$json FROM Session WHERE Id=$original;
                INSERT INTO Segment SELECT $segment,$id,SourceId,StartMs,EndMs,$detail FROM Segment WHERE Id=$originalSegment;
                INSERT INTO TimelineEvent VALUES($id,1,$event);
                """;
            cmd.Parameters.AddWithValue("$original",session.SessionId.ToString());cmd.Parameters.AddWithValue("$originalSegment",segment.SegmentId.ToString());
            foreach(var arg in new[]{"$id","$segment","$json","$detail","$event"})cmd.Parameters.Add(arg,SqliteType.Text);
            for(int i=0;i<1001;i++)
            {
                var id=Guid.NewGuid();var segmentId=Guid.NewGuid();
                cmd.Parameters["$id"].Value=id.ToString();cmd.Parameters["$segment"].Value=segmentId.ToString();
                cmd.Parameters["$json"].Value=System.Text.Json.JsonSerializer.Serialize(session with{SessionId=id});
                cmd.Parameters["$detail"].Value=System.Text.Json.JsonSerializer.Serialize(segment with{SessionId=id,SegmentId=segmentId});
                cmd.Parameters["$event"].Value=System.Text.Json.JsonSerializer.Serialize(observation with{SessionId=id,Sequence=1});
                cmd.ExecuteNonQuery();
            }
            tx.Commit();
        }
        var full=await f.Repo.GetSnapshotAsync(new(MovieKey:session.MovieKey,Offset:7,Limit:1),default);
        Assert.Equal(1002,full.Sessions.Select(s=>s.SessionId).Distinct().Count());
        Assert.Equal(1002,full.Segments.Select(s=>s.SegmentId).Distinct().Count());
        Assert.Equal(1002,full.Timeline.Select(s=>s.SessionId).Distinct().Count());
        Assert.Equal((1002L,12000L*1002),(full.Sources.Single().OpenCount,full.Sources.Single().PlayedMs));
    }
    [Fact] public async Task NewVersionFollowsExplicitPathMembershipWithoutInheritingVerification()
    {
        using var f=await Fixture.Create(); await Watch(f,@"D:\A\a.mp4",0);await Watch(f,@"E:\B\b.mp4",20000);
        var library=new MovieLibrary(f.Db);
        var sources=await library.GetSourcesAsync(new(),default);var a=sources.Single(x=>x.Path.EndsWith("a.mp4"));
        Guid[] ids=sources.Select(x=>x.SourceId).ToArray();
        string group=await library.MergeAsync(ids,a.SourceId,"Collection",ids.ToDictionary(x=>x,x=>new string('a',64)),default);
        f.Path=a.Path;f.Epoch=Guid.NewGuid();
        await f.Writer.ApplyAsync(f.Event(40000,PlaybackEventKind.MediaOpened) with{SourceVersion="second"},default);
        await f.Writer.ApplyAsync(f.Event(52000,PlaybackEventKind.MediaClosed) with{SourceVersion="second"},default);
        var after=await library.GetSourcesAsync(new(MovieKey:group),default);
        var added=Assert.Single(after,x=>!ids.Contains(x.SourceId));
        Assert.Null(added.Fingerprint);
        Assert.Equal(a.MovieKey,await library.DetachAsync(added.SourceId,default));
        Assert.Equal(2L,Assert.Single(await f.Repo.GetMoviesAsync(new(MovieKey:group),default)).OpenCount);
    }
}
