using System.Diagnostics;
using System.Security.Cryptography;
using PotTrace.Contracts;
using PotTrace.Core;

namespace PotTrace.Storage.Tests;

// Exercise the real executable-to-itself handshake with synthetic history.
// dotnet test runs in testhost, so it cannot impersonate the worker's parent.
public sealed class WorkerTests
{
    [Fact]
    public async Task OwnerWorkerAndPublisherAreSeparateAndFollowTheInstallLock()
    {
        using var child = Process.Start(new ProcessStartInfo(
            Path.Combine(AppContext.BaseDirectory,"PotTrace.Storage.Tests.exe"),"--probe")
            { UseShellExecute=false,CreateNoWindow=true,RedirectStandardError=true })!;
        using var timeout = new CancellationTokenSource(TimeSpan.FromMinutes(2));
        var error = child.StandardError.ReadToEndAsync(timeout.Token);
        await child.WaitForExitAsync(timeout.Token);
        Assert.True(child.ExitCode==0,await error);
    }

    public static async Task<int> Main(string[] args)
    {
        if (args is ["--privacy-worker",var name])
        {
            // Pause only this test child inside publication staging. Its host must
            // be able to revoke the lease without waiting for the RPC to return.
            if (Environment.GetEnvironmentVariable("POTTRACE_TEST_STAGE") is {} marker)
                DiskSpace.Probe.Value=path=>
                {
                    if(path.Contains(Path.DirectorySeparatorChar+"public"+Path.DirectorySeparatorChar) && File.Exists(marker))
                    {
                        File.WriteAllText(marker+".ready","");
                        if(!SpinWait.SpinUntil(()=>!File.Exists(marker),TimeSpan.FromSeconds(10)))
                            throw new TimeoutException();
                    }
                    return long.MaxValue;
                };
            return PrivacyService.RunWorker(name);
        }
        if (args is ["--history-scale"]) return await HistoryScaleProbe.Run();
        if (args is ["--privacy-contention"]) return await HistoryScaleProbe.Run(contention: true);
        if (args is not ["--probe"]) return 2;
        var folder=Directory.CreateTempSubdirectory("PotTrace-Worker-");
        try
        {
            var root=folder.FullName;
            PrivacyVault.BindingDirectory.Value=Path.Combine(root,"bindings");
            const string password="synthetic setup password";
            const string replacement="synthetic replacement password";
            var legacy=await Database.CreateAsync(Path.Combine(root,"pottrace.db"));
            var service=PrivacyService.CreateHost(root,password,PrivacyVault.NewRecoveryCode(),legacy,[],false);
            Assert.False(File.Exists(legacy.Path));
            Assert.Throws<CryptographicException>(()=>service.Unlock("wrong password"));
            using var owner=service.Unlock(password);
            using var other=service.Unlock(password);
            Assert.NotEqual(Environment.ProcessId,owner.Worker!.Id);
            Assert.NotEqual(other.Worker!.Id,owner.Worker.Id);
            Assert.Null(owner.Owner);
            owner.Save(owner.Settings with { Hidden=false, Rules=[new(root,"Shared")] });
            Assert.True(other.Revoked);
            Assert.Throws<ObjectDisposedException>(()=>other.History());
            var path=Path.Combine(root,"synthetic.mp4");
            File.WriteAllBytes(path,[]);
            Guid instance=Guid.NewGuid(),epoch=Guid.NewGuid();
            long sequence=0;
            void Observe(long ms,bool end=false) => service.Apply(new PlaybackEvent {
                InstanceId=instance,MediaEpoch=epoch,SourcePath=path,MonotonicMs=ms,Sequence=++sequence,
                ObservedAtUtc=DateTimeOffset.UnixEpoch.AddMilliseconds(ms),State=PlaybackState.Playing,
                Rate=1,PositionMs=ms,Kind=end ? PlaybackEventKind.Stopped : PlaybackEventKind.Snapshot
            },CaptureMode.Detailed);
            Observe(0);
            owner.Save(owner.Settings with { IdleMinutes=15,MouseEntry=false });
            Assert.True(Assert.Single(owner.Current()).MayPublish);
            owner.Save(owner.Settings with { IdleMinutes=PrivacySettings.NeverIdleLock,AutoLockDisabled=true });
            Assert.True(owner.Settings.AutoLockDisabled);
            Assert.Equal(PrivacySettings.NeverIdleLock,owner.Settings.IdleMinutes);
            Assert.True(Assert.Single(owner.Current()).MayPublish);
            Observe(12500);
            using (var viewer=service.Unlock(password))
            {
                Assert.Null(Assert.Single(viewer.History()).Session.EndedUtc);
                Assert.Null(Assert.Single(viewer.EditorSnapshot().Rows).Session.EndedUtc);
            }
            Assert.Empty(service.Guest());
            using var process=Process.GetProcessById(owner.Worker.Id);
            service.Lock();
            Assert.True(process.HasExited);
            Assert.Throws<ObjectDisposedException>(()=>owner.Current());
            Observe(15000,true);
            Assert.Equal(1,Assert.Single(service.Guest()).Count);
            using var check=service.Unlock(password);
            Assert.True(check.Settings.AutoLockDisabled);
            Assert.Equal(PrivacySettings.NeverIdleLock,check.Settings.IdleMinutes);
            var item=Assert.Single(check.History());
            Assert.Equal(1,check.SelectedCount());
            var projected = Assert.Single(check.EditorSnapshot().Rows);
            Assert.Equal(item.Grant, projected.Grant);
            Assert.True(projected.Automatic);
            Assert.Equal(item.Session.SourcePath, projected.Session.SourcePath);
            var summary=Assert.Single(check.Movies(new()));
            Assert.Equal(item,Assert.Single(check.MovieSessions(new(MovieKey:summary.Key))));
            var snapshot=check.MovieSnapshot(new(MovieKey:summary.Key));
            Assert.Equal(item.Session,Assert.Single(snapshot.Sessions));
            Assert.NotEmpty(snapshot.Segments);
            Assert.Null(Assert.Single(service.Guest()).Details);
            var id=item.Session.SessionId;
            Assert.Equal(id,Assert.Single(check.Read(new(Visibility:RecordVisibility.Automatic)).Rows).Session.SessionId);
            Assert.Equal(1,check.Edit(new(RecordAction.Favorite,MovieKey:summary.Key)).Changed);
            Assert.Equal(summary.Key,Assert.Single(check.Favorites()));
            var list=check.Edit(new(RecordAction.CreateCollection,Name:"Local watchlist")).Folder;
            check.Edit(new(RecordAction.Add,[id],list));
            Assert.Equal(id,Assert.Single(check.Select(new(Favorites:true,Collection:list)).Ids));
            Assert.Equal(1,check.ReviewDelete([id],new(Favorites:true)).Collections["Local watchlist"]);
            var plan=check.PreviewGrants(new([id],GrantAction.MakePrivate));
            Assert.Equal(1,plan.Withdrawn);
            Assert.Single(service.Guest());
            Assert.Equal(item.Session.SessionId,Assert.Single(check.SelectExport(new()).SessionIds));
            Assert.NotEmpty(check.Details(item.Session.SessionId).Segments);
            var source=Assert.Single(check.Sources());
            check.Rename(source.MovieKey,"Private name");
            Assert.Equal("Private name",Assert.Single(check.Sources()).DisplayName);
            check.Rename(source.MovieKey,"第一部《试播》 🎥");
            Assert.Equal(summary with { Name="第一部《试播》 🎥" },Assert.Single(check.Movies(new())));
            Assert.Empty(check.Movies(new(Search:"No match")));
            Assert.Equal("Shared",Assert.Single(service.Guest()).Name);
            check.Rename(source.MovieKey,"Private name");
            string export = folder.FullName + ".json";
            try
            {
                check.ExportHistory(new(export, false, true, [item.Session.SessionId]));
                using var json = System.Text.Json.JsonDocument.Parse(File.ReadAllBytes(export));
                var row = Assert.Single(json.RootElement.GetProperty("Sessions").EnumerateArray());
                Assert.Equal(item.Session.SessionId, row.GetProperty("SessionId").GetGuid());
            }
            finally { File.Delete(export); }
            string backup = folder.FullName + ".ptbackup";
            try
            {
                check.Backup(backup);
                Assert.True(new FileInfo(backup).Length > 0);
            }
            finally { File.Delete(backup); }
            epoch=Guid.NewGuid();
            Observe(15500);
            Observe(27500);
            var current=Assert.Single(check.Current()).Session;
            var playing=check.ReviewPlaying(current.InstanceId,current.MediaEpoch,current.SessionId);
            check.Rename(source.MovieKey,"Renamed during confirmation");
            Assert.Throws<InvalidOperationException>(()=>check.DeletePlaying(instance,epoch,playing));
            Assert.False(service.AnyTimingBlock(instance));
            playing=check.ReviewPlaying(instance,epoch,current.SessionId);
            Observe(28000);
            Assert.Equal(RemovalResult.Deleted,check.DeletePlaying(instance,epoch,playing));
            Assert.Empty(check.Current());
            Assert.Single(check.History());
            Assert.True(service.AnyTimingBlock(instance));
            Assert.Equal(1,check.ReviewRules([]).Withdrawn);
            check.ApplyGrants(check.PreviewGrants(new([id],GrantAction.MakePrivate)).Token);
            Assert.Empty(service.Guest());
            Assert.True(Assert.Single(check.History()).ExplicitPrivate);
            check.Share(true,[]);
            Assert.Equal(0,check.SelectedCount());
            Assert.Empty(service.Guest());
            service.Pause();
            check.Resume();
            Assert.False(service.Paused);
            service.Conceal();
            Assert.True(check.Revoked && service.Concealed);
            using var resume=service.Unlock(password);
            resume.Resume();
            Assert.False(service.Concealed || service.Paused);
            service.Reset(password,false,replacement,PrivacyVault.NewRecoveryCode());
            Assert.True(resume.Revoked);
            Assert.Throws<CryptographicException>(()=>service.Unlock(password));
            using (var again=service.Unlock(replacement)) Assert.Single(again.History());
            epoch=Guid.NewGuid();
            Observe(30000);
            Observe(46000,true);
            File.Delete(VaultFiles.BindingPath(root));
            service=PrivacyService.OpenHost(root);
            Assert.True(service.NeedsRescue && service.CaptureStopped);
            Assert.Empty(service.Guest());
            Assert.Throws<CryptographicException>(()=>service.Unlock(replacement));
            service.Reset(replacement,false,password,PrivacyVault.NewRecoveryCode());
            Assert.True(service.Paused && !service.NeedsRescue);
            var marker=Path.Combine(root,"test-stage");
            Environment.SetEnvironmentVariable("POTTRACE_TEST_STAGE",marker);
            using var recovered=service.Unlock(password);
            Environment.SetEnvironmentVariable("POTTRACE_TEST_STAGE",null);
            Assert.Single(recovered.History());
            Assert.True(recovered.PendingRescue().PendingBatches>0);
            recovered.ConfirmRescue();
            Assert.Equal(2,recovered.History().Count);
            Assert.Empty(service.Guest());
            Assert.Equal(RemovalResult.Deleted,recovered.DeleteReviewed(recovered.ReviewDelete([id])));
            Assert.NotEqual(id,Assert.Single(recovered.History()).Session.SessionId);
            Assert.Empty(recovered.Select(new(Collection:list)).Ids);
            var last=Assert.Single(recovered.History()).Session.SessionId;
            recovered.Share(false,[]);
            var publish=recovered.PreviewGrants(new([last],GrantAction.AuthorizeOne,"Must not publish",VisibleFields.Count));
            Assert.Equal(1,publish.Changed);
            File.WriteAllText(marker,"");
            var saving=Task.Run(()=>recovered.ApplyGrants(publish.Token));
            Assert.True(SpinWait.SpinUntil(()=>File.Exists(marker+".ready"),TimeSpan.FromSeconds(8)));
            var locking=service.ConcealAsync();
            File.Delete(marker);
            Assert.NotNull(await Record.ExceptionAsync(()=>saving));
            await locking;
            using var afterLock=service.Unlock(password);
            Assert.Equal(0,afterLock.SelectedCount());
            Assert.Empty(service.Guest());
            Assert.Throws<InvalidOperationException>(()=>afterLock.UninstallPrivacy(password));
            afterLock.Resume();
            var review=afterLock.PreviewSync(new(SyncScope.AllExisting));
            // A recovered batch is explicitly private until individually approved.
            Assert.True(Assert.Single(afterLock.History()).ExplicitPrivate);
            Assert.Empty(review.After);
            Assert.Throws<CryptographicException>(()=>afterLock.UninstallPrivacy("wrong password"));
            var saved=afterLock.UninstallPrivacy(password);
            Assert.True(afterLock.Revoked && File.Exists(saved));
            Assert.False(PrivacyVault.Exists(root));
            var plain=await Database.CreateAsync(Path.Combine(root,"pottrace.db"));
            Assert.Equal(last,Assert.Single((await new HistoryRepository(plain).GetSnapshotAsync(new(),default)).Sessions).SessionId);
            return 0;
        }
        catch (Exception e) { Console.Error.WriteLine(e); return 1; }
        finally
        {
            Microsoft.Data.Sqlite.SqliteConnection.ClearAllPools();
            folder.Delete(true);
        }
    }
}
