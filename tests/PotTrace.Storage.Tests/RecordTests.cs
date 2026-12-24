using Microsoft.Data.Sqlite;
using PotTrace.Core;
using static PotTrace.Storage.RecordAction;

namespace PotTrace.Storage.Tests;

public sealed class RecordTests
{
    private static SessionRecord Watch(int seconds = 0, string path = @"D:\A\film.avi", int played = 12_000)
    {
        var start = new DateTimeOffset(2026,11,16,23,59,50,TimeSpan.Zero).AddSeconds(seconds);
        return new SessionRecord {
            SessionId=Guid.NewGuid(), SourceId=MovieIdentity.SourceId(path,"v1"), SourcePath=path,
            MediaEpoch=Guid.NewGuid(), InstanceId=Guid.NewGuid(), MovieKey=MovieIdentity.GetKey(path),
            StartedUtc=start, EndedUtc=start.AddSeconds(20), StayMs=20_000, PlayedMs=played,
            Interruptions=0, IsValid=true
        };
    }

    private static void Seed(Database db, params SessionRecord[] sessions)
    {
        using var c=db.Open();
        using var tx=c.BeginTransaction();
        IngestionWriter.Persist(c,tx,new(sessions,[],[],[]));
        tx.Commit();
    }

    [Fact]
    public async Task UnfilteredTotalsNeedNoSeparatePerSessionIndexAndTrackLiveRows()
    {
        using var f=await Fixture.Create();
        var active=Watch(1,played:3100) with { EndedUtc=null };
        Seed(f.Db,Watch(),active,Watch(2,@"D:\B\other.avi",6000),Watch(3) with { IsValid=false });
        using(var c=f.Db.Open())
        using(var drop=Database.Command(c,null,"DROP INDEX IF EXISTS IX_RecordTotal"))
            drop.ExecuteNonQuery();
        var library=new RecordLibrary(f.Db);
        var page=library.Read(new());
        Assert.Equal((3,2,21100L),(page.Total,page.Eligible,page.PlayedMs));
        Seed(f.Db,active with { EndedUtc=active.StartedUtc.AddSeconds(30),PlayedMs=7500 });
        page=library.Read(new());
        Assert.Equal((3,3,25500L),(page.Total,page.Eligible,page.PlayedMs));
        var filtered=library.Read(new(MinPlayedMs:7000));
        Assert.Equal((2,2,19500L),(filtered.Total,filtered.Eligible,filtered.PlayedMs));
    }

    [Fact]
    public async Task StablePagesAndFullSelectionSkipActiveAndRespectOpeningDay()
    {
        using var f=await Fixture.Create();
        var sessions=Enumerable.Range(0,1001).Select(_=>Watch()).ToArray();
        Seed(f.Db,sessions);
        Seed(f.Db,Watch(1) with { EndedUtc=null },Watch(60),Watch(80) with { IsValid=false });
        var library=new RecordLibrary(f.Db);
        var filter=new RecordFilter(To:new(2026,11,16));
        var first=library.Read(filter);
        Assert.Equal((100,1002,1001,12024000L),(first.Rows.Length,first.Total,first.Eligible,first.PlayedMs));
        var last=library.Read(filter with { Offset=1000 });
        Assert.Equal(sessions.Select(s=>s.SessionId).Order().TakeLast(2),last.Rows.Select(row=>row.Session.SessionId));
        var scope=library.Select(filter with { Offset=900 });
        Assert.Equal(12012000L,scope.PlayedMs);
        Assert.Equal(sessions.Select(s=>s.SessionId).Order(),scope.Ids);
        Assert.Empty(library.Select(new(Selected:[])).Ids);
        Assert.Equal(1,library.Read(new(Ended:false)).Total);
    }

    [Fact]
    public async Task TagsIntersectAndUndoOnlyChangedRelationships()
    {
        using var f=await Fixture.Create();
        var a=Watch(); var b=Watch(30);
        Seed(f.Db,a,b);
        var lib=new RecordLibrary(f.Db);
        var tag=lib.Edit(new(CreateTag,Name:" Lesson ")).Folder!.Value;
        Assert.Equal(tag,lib.Edit(new(CreateTag,Name:"lesson")).Folder);
        var second=lib.Edit(new(CreateTag,Name:"Two")).Folder!.Value;
        lib.Edit(new(Add,[a.SessionId],tag));
        lib.Edit(new(Add,[b.SessionId],second));
        var change=lib.Edit(new(Add,[a.SessionId,b.SessionId,b.SessionId],tag));
        Assert.Equal(1,change.Changed);
        var filter=new RecordFilter(Tags:[tag,second]);
        Assert.Equal(2,lib.Read(filter).Total);
        Assert.Equal(b.SessionId,Assert.Single(lib.Read(filter with { RequireAll=true }).Rows).Session.SessionId);
        Assert.Equal(1,lib.Edit(change.Undo!).Changed);
        Assert.Throws<InvalidOperationException>(()=>lib.Edit(change.Undo!));
        Assert.Equal(a.SessionId,Assert.Single(lib.Read(new(Tags:[tag])).Rows).Session.SessionId);
        var stale=lib.Edit(new(Remove,[b.SessionId],second)).Undo!;
        lib.Edit(new(Rename,Folder:second,Name:"Renamed"));
        Assert.Throws<InvalidOperationException>(()=>lib.Edit(stale));
        lib.Edit(new(Drop,Folder:tag));
        Assert.Equal(2,lib.Read(new()).Total);
    }

    [Fact]
    public async Task CollectionEditsPreserveOrderAndNeverIncludeReplays()
    {
        using var f=await Fixture.Create();
        var a=Watch(); var b=Watch(30); var c=Watch(60);
        Seed(f.Db,a,b,c);
        var lib=new RecordLibrary(f.Db);
        var list=lib.Edit(new(CreateCollection,Name:"Lesson")).Folder!.Value;
        Guid[] ids=[a.SessionId,b.SessionId,c.SessionId];
        lib.Edit(new(Add,ids,list));
        Seed(f.Db,Watch(90));
        var filter=new RecordFilter(Collection:list,Sort:"Order",Descending:false);
        Assert.Equal(ids,lib.Select(filter).Ids);
        var change=lib.Edit(new(Remove,[b.SessionId],list));
        lib.Edit(change.Undo!);
        Assert.Equal(ids,lib.Select(filter).Ids);
        lib.Edit(new(MoveUp,[c.SessionId],list));
        Assert.Equal([a.SessionId,c.SessionId,b.SessionId],lib.Select(filter).Ids);
        lib.Edit(new(MoveDown,[c.SessionId],list));
        Assert.Equal(ids,lib.Select(filter).Ids);
        Assert.Equal(1,Assert.Single(lib.Read(new(Selected:[c.SessionId])).Folders).Count);
        Assert.Throws<InvalidOperationException>(()=>lib.Edit(new(Remove,[a.SessionId,Guid.NewGuid()],list)));
        Assert.Equal(ids,lib.Select(filter).Ids);
    }

    [Fact]
    public async Task FavoritesFollowMergeAndDetachButDoNotOutliveLastValidWatch()
    {
        using var f=await Fixture.Create();
        var a=Watch(); var b=Watch(30,@"E:\B\copy.mp4");
        Seed(f.Db,a,b);
        var lib=new RecordLibrary(f.Db);
        var movies=new MovieLibrary(f.Db);
        var change=lib.Edit(new(Favorite,MovieKey:a.MovieKey));
        lib.Edit(change.Undo!);
        Assert.Empty(lib.Read(new(Favorites:true)).Rows);
        lib.Edit(new(Favorite,MovieKey:a.MovieKey));
        await movies.MergeAsync([a.SourceId,b.SourceId],a.SourceId,"Joined",new Dictionary<Guid,string>(),default);
        Assert.Equal(Assert.Single(await f.Repo.GetMoviesAsync(new(),default)).MovieKey,Assert.Single(lib.Favorites()));
        Assert.Equal(2,lib.Read(new(Favorites:true,Search:"copy")).Total);
        Assert.Equal(b.SessionId,Assert.Single(lib.Read(new(Source:"copy")).Rows).Session.SessionId);
        await movies.DetachAsync(b.SourceId,default);
        await movies.DetachAsync(a.SourceId,default);
        Assert.Equal([a.MovieKey],lib.Favorites());
        Assert.Equal(a.SessionId,Assert.Single(lib.Read(new(Favorites:true)).Rows).Session.SessionId);
        await new HistoryMaintenance(f.Db,f.Writer).DeleteAsync(new(MovieKey:a.MovieKey),default);
        Seed(f.Db,Watch(90));
        Assert.Empty(lib.Read(new(Favorites:true)).Rows);
    }

    [Fact]
    public async Task MergePreviewAndDetachRespectOverridesAndRejectStaleFavorites()
    {
        using var f=await Fixture.Create();
        var a=Watch(); var b=Watch(30,@"E:\B\copy.mp4");
        Seed(f.Db,a,b);
        var records=new RecordLibrary(f.Db);
        var movies=new MovieLibrary(f.Db);
        Guid[] ids=[a.SourceId,b.SourceId];
        var stale=movies.PreviewFavorites(ids);
        records.Edit(new(Favorite,MovieKey:a.MovieKey));
        await Assert.ThrowsAsync<InvalidOperationException>(()=>movies.MergeAsync(ids,a.SourceId,"Joined",
            new Dictionary<Guid,string>(),default,false,stale.Stamp));
        var preview=movies.PreviewFavorites(ids);
        Assert.True(preview.Suggested);
        Assert.Equal("film.avi",Assert.Single(preview.Groups,g=>g.Favorite).Name);
        await movies.MergeAsync(ids,a.SourceId,"Joined",new Dictionary<Guid,string>(),default,false,preview.Stamp);
        Assert.Empty(records.Favorites());
        var original=movies.PreviewFavorites([a.SourceId]);
        Assert.True(original.Suggested);
        Assert.True(original.Returning);
        await movies.DetachAsync(a.SourceId,default,false,original.Stamp);
        Assert.Empty(records.Favorites());
        var other=movies.PreviewFavorites([b.SourceId]);
        Assert.False(other.Suggested);
        await movies.DetachAsync(b.SourceId,default,true,other.Stamp);
        Assert.Equal([b.MovieKey],records.Favorites());
        Assert.Equal(2,records.Read(new()).Total);
    }

    [Fact]
    public async Task IndependentSplitDefaultsToUnfavoritedWhileRemainingSourcesKeepTheirStar()
    {
        using var f=await Fixture.Create();
        var a=Watch(); var b=Watch(30,@"E:\B\film.avi");
        Seed(f.Db,a,b);
        var records=new RecordLibrary(f.Db);
        var movies=new MovieLibrary(f.Db);
        records.Edit(new(Favorite,MovieKey:a.MovieKey));
        var preview=movies.PreviewFavorites([a.SourceId]);
        Assert.False(preview.Returning);
        Assert.False(preview.Suggested);
        await movies.DetachAsync(a.SourceId,default,null,preview.Stamp);
        Assert.Equal(b.SessionId,Assert.Single(records.Read(new(Favorites:true)).Rows).Session.SessionId);
    }

    [Fact]
    public async Task DuplicatePairsRequireVersionAndInstanceAndAreNeverTransitive()
    {
        using var f=await Fixture.Create();
        var a=Watch(); var b=Watch(2) with {InstanceId=a.InstanceId}; var c=Watch(4) with {InstanceId=a.InstanceId};
        var parallel=Watch(1);
        var legacy=Watch(1) with { InstanceId=a.InstanceId, Interruptions=null };
        var unversioned=a with { SourceId=MovieIdentity.SourceId(a.SourcePath), SessionId=Guid.NewGuid() };
        Seed(f.Db,a,b,c,parallel,legacy,unversioned,unversioned with {SessionId=Guid.NewGuid()});
        var lib=new RecordLibrary(f.Db);
        var filter=new RecordFilter(Review:ReviewReason.Duplicate);
        var page=lib.Read(filter);
        Assert.Equal(3,page.Total);
        Assert.Equal([b.SessionId],page.Rows.Single(r=>r.Session.SessionId==a.SessionId).Duplicates);
        Assert.Equal(2,page.Rows.Single(r=>r.Session.SessionId==b.SessionId).Duplicates.Length);
        Assert.Empty(lib.Select(filter with { Selected=[a.SessionId,c.SessionId] }).Ids);
        var keep=new RecordEdit(Keep,[a.SessionId],Reason:ReviewReason.Duplicate,Other:b.SessionId);
        lib.Edit(keep);
        Assert.Equal(2,lib.Read(filter).Total);
        Assert.Equal(2,lib.Read(new(Review:ReviewReason.Reviewed)).Total);
        lib.Edit(keep with { Action=Restore });
        Assert.Equal(3,lib.Read(filter).Total);
    }

    [Fact]
    public async Task ShortReviewOnlyLinksDuplicatePartnersInsideTheFilter()
    {
        using var f=await Fixture.Create();
        var a=Watch(played:59000) with { StayMs=62000 };
        a=a with { EndedUtc=a.StartedUtc.AddSeconds(62) };
        var b=a with { SessionId=Guid.NewGuid(), PlayedMs=61000 };
        Seed(f.Db,a,b);
        var library=new RecordLibrary(f.Db);
        var shortOnly=new RecordFilter(Review:ReviewReason.Short);
        var row=Assert.Single(library.Read(shortOnly).Rows);
        Assert.Equal(a.SessionId,row.Session.SessionId);
        Assert.Empty(row.Duplicates);
        Assert.Equal([ReviewReason.Short],row.Reasons);
        var both=library.Read(shortOnly with { ShortSeconds=62 });
        Assert.Equal(2,both.Rows.Length);
        Assert.All(both.Rows,item=>Assert.Single(item.Duplicates));
        Assert.Equal(2,library.Read(new(Review:ReviewReason.Duplicate)).Total);
    }

    [Fact]
    public async Task DismissalIsPerReasonAndDependsOnRuleAndEvidence()
    {
        using var f=await Fixture.Create();
        var a=Watch() with { Interruptions=1 };
        Seed(f.Db,a,Watch(90,played:0),Watch(120) with { EndedUtc=null });
        var lib=new RecordLibrary(f.Db);
        Assert.Equal(2,lib.Read(new(Review:ReviewReason.All)).Total);
        Assert.Equal(1,lib.Read(new(Review:ReviewReason.Idle)).Total);
        var filter=new RecordFilter(Review:ReviewReason.Short);
        lib.Edit(new(Keep,[a.SessionId],Reason:ReviewReason.Short));
        Assert.Empty(lib.Read(filter).Rows);
        Assert.Equal(1,lib.Read(filter with { ShortSeconds=30 }).Total);
        Assert.Equal(1,lib.Read(new(Review:ReviewReason.Interrupted)).Total);
        Seed(f.Db,a with { PlayedMs=13000 });
        Assert.Equal(1,lib.Read(filter).Total);
        Assert.Empty(lib.Read(new(Review:ReviewReason.Reviewed)).Rows);
    }

    [Fact]
    public async Task OwnerFiltersUseOnlyTheRequestedAuthorizationRevision()
    {
        using var f=await Fixture.Create();
        var a=Watch();var b=Watch(30);
        Seed(f.Db,a,b);
        var revision=Guid.NewGuid();
        var owner=new PrivacyArchive(f.Db,revision);
        owner.Initialize();
        owner.Stage(new(new(),[]),new() { [a.SessionId]=new(new(a.SessionId,"travel"),false,true) });
        new PrivacyArchive(f.Db,Guid.NewGuid()).Stage(new(new(),[]),new() { [b.SessionId]=new(new(b.SessionId,"off"),false,false) });
        var library=new RecordLibrary(f.Db,revision);
        Assert.Equal("travel",Assert.Single(library.Read(new(Visibility:RecordVisibility.Automatic)).Rows).Grant?.Alias);
        Assert.Equal([b.SessionId],library.Select(new(Visibility:RecordVisibility.Private)).Ids);
        Assert.Equal([a.SessionId],library.Select(new(Visibility:RecordVisibility.Granted)).Ids);
    }

    [Fact]
    public async Task UndoExpiresOnReopenReplacementOrDeletingTheOtherListEntry()
    {
        using var f=await Fixture.Create();
        var a=Watch(); var b=Watch(30); var c=Watch(60);
        Seed(f.Db,a,b,c);
        var lib=new RecordLibrary(f.Db);
        var first=lib.Edit(new(Favorite,MovieKey:a.MovieKey)).Undo!;
        var reopened=new RecordLibrary(await Database.CreateAsync(f.Db.Path));
        Assert.Throws<InvalidOperationException>(()=>reopened.Edit(first));
        lib.Edit(new(Unfavorite,MovieKey:a.MovieKey));
        lib.Edit(new(Favorite,MovieKey:a.MovieKey));
        Assert.Throws<InvalidOperationException>(()=>lib.Edit(first));
        var list=lib.Edit(new(CreateCollection,Name:"Ordered")).Folder;
        lib.Edit(new(Add,[a.SessionId,b.SessionId,c.SessionId],list));
        var undo=lib.Edit(new(MoveUp,[b.SessionId],list)).Undo!;
        using(var conn=f.Db.Open())
        using(var delete=Database.Command(conn,null,"DELETE FROM Session WHERE Id=$id",("$id",a.SessionId.ToString())))
            delete.ExecuteNonQuery();
        Assert.Throws<InvalidOperationException>(()=>lib.Edit(undo));
        Assert.Equal([b.SessionId,c.SessionId],lib.Select(new(Collection:list,Sort:"Order",Descending:false)).Ids);
    }

    [Fact]
    public async Task MembershipRejectsLiveOrReplacedSelectionsAndRollsBackOnLowDisk()
    {
        using var f=await Fixture.Create();
        var a=Watch(); var b=Watch(30) with { EndedUtc=null };
        Seed(f.Db,a,b);
        var lib=new RecordLibrary(f.Db);
        var tag=lib.Edit(new(CreateTag,Name:"Music")).Folder;
        Assert.Throws<InvalidOperationException>(()=>lib.Edit(new(Add,[a.SessionId,b.SessionId],tag)));
        Assert.Equal(0,Assert.Single(lib.Read(new()).Folders).Count);
        try
        {
            int checks=0;
            DiskSpace.Probe.Value=_=>++checks==1 ? 256L<<20 : 32L<<20;
            Assert.Throws<InsufficientSpaceException>(()=>lib.Edit(new(Add,[a.SessionId],tag)));
        }
        finally { DiskSpace.Probe.Value=null; }
        Assert.Equal(0,Assert.Single(lib.Read(new()).Folders).Count);
        Assert.Equal(2,lib.Read(new()).Total);
    }

    [Fact]
    public async Task DuplicateThresholdsUseUtcAndReviewCountsDeduplicateReasons()
    {
        using var f=await Fixture.Create();
        var a=Watch();
        var b=Watch(2,played:14_000) with {InstanceId=a.InstanceId};
        b=b with { StartedUtc=b.StartedUtc.ToOffset(TimeSpan.FromHours(8)), EndedUtc=b.EndedUtc?.ToOffset(TimeSpan.FromHours(8)) };
        var parallel=Watch(1);
        Seed(f.Db,a,b,parallel);
        var page=new RecordLibrary(f.Db).Read(new(Review:ReviewReason.All));
        Assert.Equal(3,page.Counts![ReviewReason.All]);
        Assert.Equal(3,page.Counts[ReviewReason.Short]);
        Assert.Equal(1,page.Counts[ReviewReason.Duplicate]);
        Assert.Contains(parallel.SessionId,page.Rows.Single(r=>r.Session.SessionId==a.SessionId).Parallel!);
        Assert.Empty(RecordLibrary.DuplicatePairs([a,b with {PlayedMs=14_001}]));
        Assert.Empty(RecordLibrary.DuplicatePairs([a,b with { StartedUtc=b.StartedUtc.AddTicks(1) }]));
        Assert.Empty(RecordLibrary.DuplicatePairs([a,b with { Interruptions=1 }]));
        Assert.Empty(RecordLibrary.DuplicatePairs([a,b with { InstanceId=Guid.Empty }]));
        Assert.Empty(RecordLibrary.DuplicatePairs([a,b with { SourceId=MovieIdentity.SourceId(b.SourcePath,"v2") }]));
    }

    private static void Organize(Database db, SessionRecord session)
    {
        Seed(db,session);
        var library=new RecordLibrary(db);
        var folder=library.Edit(new(CreateTag,Name:"Travel")).Folder;
        library.Edit(new(Add,[session.SessionId],folder));
        library.Edit(new(Favorite,MovieKey:session.MovieKey));
        library.Edit(new(Keep,[session.SessionId],Reason:ReviewReason.Short));
    }

    private static void CheckRestored(Database db)
    {
        var page=new RecordLibrary(db).Read(new(Favorites:true,Review:ReviewReason.Reviewed));
        Assert.Equal(Assert.Single(page.Folders).Id,Assert.Single(Assert.Single(page.Rows).Tags));
    }

    [Fact]
    public async Task OrdinaryBackupRestoresFolderAndReviewAndRejectsBrokenLinks()
    {
        using var f=await Fixture.Create();
        Organize(f.Db,Watch());
        var backup=new BackupService(f.Db,f.Writer);
        var path=f.Db.Path+".backup";
        try
        {
            await backup.CreateAsync(path,default);
            await new HistoryMaintenance(f.Db,f.Writer).DeleteAsync(new(),default);
            await backup.RestoreAsync(path,default);
            CheckRestored(f.Db);
            using(var c=new SqliteConnection($"Data Source={path};Pooling=False;Foreign Keys=False"))
            {
                c.Open();
                using var corrupt=Database.Command(c,null,"UPDATE RecordMember SET SessionId='missing'");
                corrupt.ExecuteNonQuery();
            }
            await Assert.ThrowsAsync<InvalidDataException>(()=>backup.RestoreAsync(path,default));
            CheckRestored(f.Db);
        }
        finally
        {
            foreach(var file in Directory.GetFiles(Path.GetDirectoryName(path)!,Path.GetFileName(f.Db.Path)+".before-restore-*"))
                File.Delete(file);
            foreach(var suffix in new[]{"","-wal","-shm"}) File.Delete(path+suffix);
        }
    }

    [Fact]
    public async Task EncryptedMigrationAndRestoreRetainOwnerOrganization()
    {
        var root=Directory.CreateTempSubdirectory("RecordBackup-");
        PrivacyVault.BindingDirectory.Value=Path.Combine(root.FullName,"binding");
        try
        {
            var folder=Path.Combine(root.FullName,"data");
            var db=await Database.CreateAsync(Path.Combine(folder,"pottrace.db"));
            Organize(db,Watch());
            const string password="synthetic test password";
            var vault=PrivacyVault.Create(folder,password,PrivacyVault.NewRecoveryCode(),db,[1]);
            using var owner=vault.Unlock(password);
            CheckRestored(owner.Database);
            var path=Path.Combine(root.FullName,"test.ptbackup");
            vault.Backup(owner,path);
            vault.Restore(password,path,password,false,[2]);
            using var restored=vault.Unlock(password);
            CheckRestored(restored.Database);
        }
        finally
        {
            PrivacyVault.BindingDirectory.Value=null;
            SqliteConnection.ClearAllPools();
            root.Delete(true);
        }
    }
}
