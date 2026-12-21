using Microsoft.Data.Sqlite;
using PotTrace.Contracts;

namespace PotTrace.Storage.Tests;
public class MigrationTests
{
    private static SqliteConnection Open(string path)
    {
        var c=new SqliteConnection(new SqliteConnectionStringBuilder{DataSource=path,Pooling=false}.ToString());
        c.Open();return c;
    }
    private static void Exec(SqliteConnection c,string sql)
    {
        using var cmd=c.CreateCommand();cmd.CommandText=sql;cmd.ExecuteNonQuery();
    }
    private static long Scalar(string path,string sql)
    {
        using var c=Open(path);using var cmd=c.CreateCommand();cmd.CommandText=sql;return (long)cmd.ExecuteScalar()!;
    }
    // The v1 fixture uses the original schema and original fact rows including the tracker checkpoint.
    private static void CreateV1(string legacy,string live)
    {
        using var c=Open(legacy);
        using var stream=typeof(Database).Assembly.GetManifestResourceStream("PotTrace.Storage.Migrations.001_initial.sql")!;
        using var reader=new StreamReader(stream);Exec(c,reader.ReadToEnd());
        using var attach=c.CreateCommand();attach.CommandText="ATTACH DATABASE $db AS old";attach.Parameters.AddWithValue("$db",live);attach.ExecuteNonQuery();
        foreach(var table in new[]{"Movie","MediaSource","Session","SessionDay","Segment","TimelineEvent","IngestionCheckpoint","Metadata","DeletionTombstone"})
            Exec(c,$"INSERT INTO {table} SELECT * FROM old.{table}");
    }
    [Fact] public async Task HistoryProbeRefusesLegacyFileInProtectedDirectory()
    {
        using var f=await Fixture.Create();
        var dir=Directory.CreateTempSubdirectory("PotTraceProbe-").FullName;
        try
        {
            var path=Path.Combine(dir,"pottrace.db");
            CreateV1(path,f.Db.Path);
            File.WriteAllText(Path.Combine(dir,"privacy.enabled"),"PTC1");
            await Assert.ThrowsAsync<InvalidDataException>(()=>Database.CheckUpgradeAsync(path,default));
        }
        finally { Directory.Delete(dir,true); }
    }
    [Fact] public async Task RealV1HistorySurvivesMigrationAndBothRestoreFormats()
    {
        using var f=await Fixture.Create(); await f.Send(0,PlaybackEventKind.MediaOpened); await f.Send(12000,PlaybackEventKind.MediaClosed);
        var fact=Assert.Single(await f.Repo.GetSessionsAsync(new(),default));
        string dir=Directory.CreateTempSubdirectory("PotTraceMigration-").FullName;
        try
        {
            string path=Path.Combine(dir,"legacy.db");CreateV1(path,f.Db.Path);
            Assert.Equal(1, await Database.CheckUpgradeAsync(path, default));
            Assert.Equal(1, Scalar(path, "SELECT max(Version) FROM SchemaVersion"));
            Assert.Empty(Directory.GetFiles(dir,"legacy.db.before-v2-*"));
            var upgraded=await Database.CreateAsync(path);var library=new MovieLibrary(upgraded);
            Assert.Equal(2, await Database.CheckUpgradeAsync(path, default));
            Assert.Equal(fact,Assert.Single(await new HistoryRepository(upgraded).GetAllSessionsAsync(new(),default)));
            var v1=Assert.Single(Directory.GetFiles(dir,"legacy.db.before-v2-*"));
            Assert.Equal(1,Scalar(v1,"SELECT max(Version) FROM SchemaVersion"));
            await library.RenameAsync(fact.MovieKey,"Restorable",default);
            var service=new BackupService(upgraded,new(upgraded,new()));
            string v2=Path.Combine(dir,"v2"); await service.CreateAsync(v2,default);
            await service.RestoreAsync(v1,default);
            Assert.Equal(fact,Assert.Single(await new HistoryRepository(upgraded).GetAllSessionsAsync(new(),default)));
            Assert.Equal("movie.avi",Assert.Single(await library.GetSourcesAsync(new(),default)).DisplayName);
            Assert.Equal(1,Scalar(v1,"SELECT max(Version) FROM SchemaVersion"));
            await service.RestoreAsync(v2,default);
            Assert.Equal("Restorable",Assert.Single(await library.GetSourcesAsync(new(),default)).DisplayName);
        }
        finally{SqliteConnection.ClearAllPools();Directory.Delete(dir,true);}
    }
    [Fact] public async Task FailedMigrationRollsBackSchemaAndNeverTouchesRestoredHistory()
    {
        using var f=await Fixture.Create();await f.Send(0,PlaybackEventKind.MediaOpened);await f.Send(12000,PlaybackEventKind.MediaClosed);
        string dir=Directory.CreateTempSubdirectory("PotTraceFailedMigration-").FullName;
        try
        {
            string path=Path.Combine(dir,"broken.db");CreateV1(path,f.Db.Path);
            using(var c=Open(path))Exec(c,"CREATE TRIGGER fail_upgrade BEFORE INSERT ON SchemaVersion WHEN NEW.Version=2 BEGIN SELECT RAISE(ABORT,'injected'); END");
            await Assert.ThrowsAsync<SqliteException>(()=>Database.CheckUpgradeAsync(path, default));
            await Assert.ThrowsAsync<SqliteException>(()=>Database.CreateAsync(path));
            Assert.Equal(1,Scalar(path,"SELECT max(Version) FROM SchemaVersion"));
            Assert.Equal(0,Scalar(path,"SELECT count(*) FROM sqlite_master WHERE name='LibraryGroup'"));
            var backup=Assert.Single(Directory.GetFiles(dir,"broken.db.before-v2-*"));
            Assert.Equal(1,Scalar(backup,"SELECT count(*) FROM Session"));
            await Assert.ThrowsAsync<SqliteException>(()=>new BackupService(f.Db,f.Writer).RestoreAsync(path,default));
            Assert.Equal(12000,Assert.Single(await f.Repo.GetMoviesAsync(new(),default)).PlayedMs);
        }
        finally{SqliteConnection.ClearAllPools();Directory.Delete(dir,true);}
    }
    [Fact] public async Task IncompleteLibraryMembershipCannotHideFactsAfterRestore()
    {
        using var f=await Fixture.Create();await f.Send(0,PlaybackEventKind.MediaOpened);await f.Send(12000,PlaybackEventKind.MediaClosed);
        string backup=f.Db.Path+".invalid-groups";
        try
        {
            var service=new BackupService(f.Db,f.Writer);await service.CreateAsync(backup,default);
            using(var c=Open(backup))Exec(c,"DELETE FROM SourceGroup");
            await Assert.ThrowsAsync<InvalidDataException>(()=>service.RestoreAsync(backup,default));
            Assert.Equal(12000,Assert.Single(await f.Repo.GetMoviesAsync(new(),default)).PlayedMs);
        }
        finally{File.Delete(backup);}
    }

    [Theory]
    [InlineData(1,"UPDATE Segment SET Payload='invalid json'")]
    [InlineData(2,"UPDATE TimelineEvent SET Payload='invalid json'")]
    [InlineData(2,"UPDATE Session SET Payload='null'")]
    [InlineData(2,"UPDATE Session SET Payload=json_set(Payload,'$.SessionId',SourceId)")]
    [InlineData(1,"UPDATE Session SET Payload=json_set(Payload,'$.SourceId',Id)")]
    [InlineData(2,"UPDATE Session SET Payload=json_set(Payload,'$.MovieKey','other')")]
    [InlineData(1,"UPDATE Segment SET Payload=json_set(Payload,'$.SegmentId',SessionId)")]
    [InlineData(2,"UPDATE Segment SET Payload=json_set(Payload,'$.SessionId',SourceId)")]
    [InlineData(1,"UPDATE Segment SET Payload=json_set(Payload,'$.SourceId',Id)")]
    [InlineData(2,"UPDATE TimelineEvent SET Payload=json_set(Payload,'$.SessionId','00000000-0000-0000-0000-000000000000')")]
    [InlineData(1,"UPDATE TimelineEvent SET Payload=json_set(Payload,'$.Sequence',Sequence+1)")]
    public async Task InvalidFactPayloadCannotReplaceCurrentHistory(int version,string corruption)
    {
        using var f=await Fixture.Create();
        await f.Send(0,PlaybackEventKind.MediaOpened);
        await f.Send(12000,PlaybackEventKind.MediaClosed);
        string backup=f.Db.Path+".invalid-fact";
        try
        {
            var service=new BackupService(f.Db,f.Writer);
            if(version==1)CreateV1(backup,f.Db.Path);
            else await service.CreateAsync(backup,default);
            using(var c=Open(backup))Exec(c,corruption);
            var movie=Assert.Single(await f.Repo.GetMoviesAsync(new(),default));
            await new MovieLibrary(f.Db).RenameAsync(movie.MovieKey,"Live title",default);
            await Assert.ThrowsAsync<InvalidDataException>(()=>service.RestoreAsync(backup,default));
            var current=await f.Repo.GetSnapshotAsync(new(),default);
            Assert.Equal("Live title",Assert.Single(current.Sources).DisplayName);
            Assert.Equal(12000,Assert.Single(current.Segments).PlayedMs);
            Assert.NotEmpty(current.Timeline);
            Assert.Equal(version,Scalar(backup,"SELECT max(Version) FROM SchemaVersion"));
        }
        finally{File.Delete(backup);}
    }
}
