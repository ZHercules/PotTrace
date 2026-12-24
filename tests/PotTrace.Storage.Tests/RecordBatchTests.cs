using PotTrace.Contracts;
using PotTrace.Core;
using System.Text.Json;

namespace PotTrace.Storage.Tests;

public sealed class RecordBatchTests
{
    private static async Task<Guid> Watch(Fixture f,int ms,bool ended=true)
    {
        f.Epoch=Guid.NewGuid();
        await f.Send(ms,PlaybackEventKind.MediaOpened);
        await f.Send(ms+12000,ended?PlaybackEventKind.MediaClosed:PlaybackEventKind.Snapshot);
        return (await f.Repo.GetSessionsAsync(new(),default)).First().SessionId;
    }

    [Fact] public async Task ExportAndDeleteStayOnReviewedRowsAcrossNewOpens()
    {
        using var f=await Fixture.Create();
        var first=await Watch(f,0);
        var second=await Watch(f,20000);
        var batch=new HistoryMaintenance(f.Db,f.Writer);
        var review=batch.Review([first,second]);
        Assert.Equal(24000L,review.PlayedMs);
        var newer=await Watch(f,40000);
        var path=f.Db.Path+".json";
        try
        {
            f.Repo.ExportRecords([first,second],path,false,true,default);
            using var json=JsonDocument.Parse(File.ReadAllBytes(path));
            f.Repo.ExportRecords([newer],path,false,true,default);
            using var next=JsonDocument.Parse(File.ReadAllBytes(path));
            Assert.Equal(newer,Assert.Single(next.RootElement.GetProperty("Sessions").EnumerateArray())
                .GetProperty("SessionId").GetGuid());
            foreach(var key in new[]{"Sessions","Segments"})
            {
                var ids=json.RootElement.GetProperty(key).EnumerateArray().Select(x=>x.GetProperty("SessionId").GetGuid()).ToArray();
                Assert.Equal(2,ids.Length);
                Assert.DoesNotContain(newer,ids);
            }
        }
        finally {File.Delete(path);}
        Assert.Equal(2,await batch.DeleteReviewedAsync(review,default));
        Assert.Equal(newer,Assert.Single(await f.Repo.GetSessionsAsync(new(),default)).SessionId);
        await Assert.ThrowsAsync<InvalidOperationException>(()=>batch.DeleteReviewedAsync(review,default));
    }

    [Theory]
    [InlineData("records")]
    [InlineData("text")]
    [InlineData("backup")]
    public async Task CancellationDuringFinalSpaceCheckPreservesOriginal(string operation)
    {
        using var f=await Fixture.Create();
        var id=await Watch(f,0);
        using var cancel=new CancellationTokenSource();
        var folder=Directory.CreateTempSubdirectory("PotTrace-test-export-");
        var path=Path.Combine(folder.FullName,"export");
        var staged=operation=="records" ? "*.tmp" : "*.part";
        File.WriteAllText(path,"original");
        try
        {
            DiskSpace.Probe.Value=directory=>
            {
                if (directory==folder.FullName && folder.EnumerateFiles(staged).Any(file=>file.Length>0))
                    cancel.Cancel();
                return long.MaxValue;
            };
            if (operation=="backup")
                await Assert.ThrowsAsync<OperationCanceledException>(()=>new BackupService(f.Db,f.Writer).CreateAsync(path,cancel.Token));
            else if (operation=="text")
                await Assert.ThrowsAsync<OperationCanceledException>(()=>f.Repo.SaveExportAsync(path,"replacement",false,cancel.Token));
            else
                Assert.Throws<OperationCanceledException>(()=>f.Repo.ExportRecords([id],path,false,true,cancel.Token));
            Assert.Equal("original",File.ReadAllText(path));
            Assert.Single(folder.GetFiles());
        }
        finally { DiskSpace.Probe.Value=null; folder.Delete(true); }
    }

    [Fact] public async Task ANewMatchRequiresAnUpdatedPreviewOfTheSameIds()
    {
        using var f=await Fixture.Create();
        var first=await Watch(f,0);
        var batch=new HistoryMaintenance(f.Db,f.Writer);
        var review=batch.Review([first],filter:new(Ended:true));
        var newer=await Watch(f,20000);
        await Assert.ThrowsAsync<InvalidOperationException>(()=>batch.DeleteReviewedAsync(review,default));
        var refreshed=batch.Review(review.Ids,filter:review.Filter);
        Assert.Equal(2,refreshed.Summary!.Total);
        Assert.Equal(1,refreshed.Summary.Matched);
        Assert.Equal(1,await batch.DeleteReviewedAsync(refreshed,default));
        Assert.Equal(newer,Assert.Single(await f.Repo.GetSessionsAsync(new(),default)).SessionId);
    }

    [Fact] public async Task FolderDeletionCannotRemoveMembershipsAddedSinceConfirmation()
    {
        using var f=await Fixture.Create();
        var first=await Watch(f,0);
        var records=new RecordLibrary(f.Db);
        var id=records.Edit(new(RecordAction.CreateCollection,Name:"Weekend")).Folder;
        var preview=Assert.Single(records.Read(new()).Folders);
        records.Edit(new(RecordAction.Add,[first],id));
        Assert.Throws<InvalidOperationException>(()=>records.Edit(new(RecordAction.Drop,Folder:id,Expected:preview.Revision)));
        Assert.Equal(first,Assert.Single(records.Select(new(Collection:id)).Ids));
    }

    [Fact] public async Task UnrelatedRunningTimerCannotInvalidateCompletedDeletion()
    {
        using var f=await Fixture.Create();
        var first=await Watch(f,0);
        var running=await Watch(f,20000,false);
        var batch=new HistoryMaintenance(f.Db,f.Writer);
        var review=batch.Review([first],filter:new());
        Assert.Equal(1,review.Summary!.Total);
        await f.Send(34000);
        Assert.Equal(1,await batch.DeleteReviewedAsync(review,default));
        Assert.Equal(running,Assert.Single(await f.Repo.GetSessionsAsync(new(),default)).SessionId);
    }

    [Fact] public async Task EditsInvalidateConfirmationAndActiveCannotEnterBatch()
    {
        using var f=await Fixture.Create();
        var first=await Watch(f,0);
        var second=await Watch(f,20000,false);
        var batch=new HistoryMaintenance(f.Db,f.Writer);
        Assert.Throws<InvalidOperationException>(()=>batch.Review([first,second]));
        var review=batch.Review([first]);
        var key=Assert.Single(await f.Repo.GetMoviesAsync(new(),default)).MovieKey;
        await new MovieLibrary(f.Db).RenameAsync(key,"Updated",default);
        await Assert.ThrowsAsync<InvalidOperationException>(()=>batch.DeleteReviewedAsync(review,default));
        var active=batch.Review([second],true);
        await f.Send(34000);
        Assert.Equal(1,await batch.DeleteReviewedAsync(active,default));
        await f.Send(36000);
        Assert.Equal(first,Assert.Single(await f.Repo.GetSessionsAsync(new(),default)).SessionId);
    }
}
