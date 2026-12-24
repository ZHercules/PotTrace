using PotTrace.Contracts;
using PotTrace.Core;

namespace PotTrace.Storage.Tests;

public sealed class RecordGrantTests : IDisposable
{
    private const string Password = "correct horse battery staple";
    private readonly string root = Path.Combine(Path.GetTempPath(), "PotTrace-" + Guid.NewGuid().ToString("N"));
    private readonly Guid instance = Guid.NewGuid();
    private long sequence;
    private const VisibleFields All = VisibleFields.Summary | VisibleFields.Details;
    public RecordGrantTests() => PrivacyVault.BindingDirectory.Value = Path.Combine(root,"test-binding");

    private async Task<PrivacyService> Create()
    {
        var db = await Database.CreateAsync(Path.Combine(root,"pottrace.db"));
        return PrivacyService.Create(root, Password, PrivacyVault.NewRecoveryCode(), db, []);
    }

    private void Watch(PrivacyService service, string name = "movie", bool end = true)
    {
        var epoch = Guid.NewGuid();
        var path = Path.Combine(root, name + ".mp4");
        File.WriteAllBytes(path, []);
        foreach (var ms in new[] { 0, 12000 })
            service.Apply(new PlaybackEvent {
                InstanceId = instance, Sequence = ++sequence, MediaEpoch = epoch, MonotonicMs = ms,
                ObservedAtUtc = DateTimeOffset.UnixEpoch.AddMilliseconds(ms),
                Kind = ms == 0 ? PlaybackEventKind.MediaOpened : end ? PlaybackEventKind.Stopped : PlaybackEventKind.Snapshot,
                SourcePath = path, PositionMs = ms, Rate = 1, State = PlaybackState.Playing
            }, CaptureMode.Detailed);
    }

    private static void CountOnly(PrivacyMovie movie, int count)
    {
        Assert.Equal(count, movie.Count);
        Assert.Null(movie.PlayedMs);
        Assert.Null(movie.Last);
        Assert.Null(movie.Details);
    }

    [Fact]
    public async Task NeverIdleLockSurvivesReopenWithoutDisablingExplicitLock()
    {
        var service = await Create();
        using (var owner = service.Unlock(Password))
        {
            Assert.Equal(5, owner.Settings.IdleMinutes);
            owner.Save(owner.Settings with { IdleMinutes = 0 });
            Assert.Equal(0, owner.Settings.IdleMinutes);
            Assert.Throws<ArgumentException>(() => owner.Save(owner.Settings with { IdleMinutes = -1 }));
        }
        var reopened = PrivacyService.Open(root);
        using var session = reopened.Unlock(Password);
        Assert.Equal(0, session.Settings.IdleMinutes);
        reopened.Conceal();
        Assert.True(session.Revoked);
    }

    [Fact]
    public async Task DisablingAutoLockKeepsTheOwnerThroughPlaybackButStillEnforcesDirectoryDenialAndLock()
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        owner.Save(owner.Settings with { AutoLockDisabled = true, Active = true, Record = true,
            Directories = [new(root, Lock: true)] });
        Assert.False(owner.Revoked);
        Watch(service);
        Assert.Empty(owner.History());
        service.Apply(new PlaybackEvent { InstanceId = instance, Sequence = ++sequence,
            Kind = PlaybackEventKind.InstanceStarted, PrivacyLock = true }, CaptureMode.Detailed);
        Assert.False(owner.Revoked);
        service.Lock();
        Assert.True(owner.Revoked);
        using var again = PrivacyService.Open(root).Unlock(Password);
        Assert.True(again.Settings.AutoLockDisabled);
    }

    [Fact]
    public async Task OnlyChosenExistingManualAnonymousGrantsCanAdoptReviewedTitles()
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        Watch(service, "First");
        Watch(service, "Second");
        Watch(service, "NotShared");
        var ids = owner.History().ToDictionary(x => Path.GetFileNameWithoutExtension(x.Session.SourcePath), x => x.Session.SessionId);
        var firstTitle = owner.Sources().Single(s => Path.GetFileNameWithoutExtension(s.Path) == "First").DisplayName;
        owner.Share(false, [new(ids["First"], "", VisibleFields.Count), new(ids["Second"], "Custom")]);
        owner.Save(owner.Settings with { Rules = [new(root, "", VisibleFields.Count)] });
        Watch(service, "Automatic");
        var history = owner.History();
        var original = service.Guest().ToArray();
        var review = owner.PreviewGrants(new(history.Select(r => r.Session.SessionId).ToArray(), GrantAction.UseMovieTitle));
        Assert.Equal(1, review.Changed);
        Assert.Equal(1, review.SkippedAutomatic);
        Assert.Equal(firstTitle, Assert.Single(review.After).Name);
        CountOnly(Assert.Single(review.After), 1);
        Assert.Equal(original, service.Guest());
        owner.ApplyGrants(review.Token);
        var rows = owner.History();
        Assert.Equal(firstTitle, rows.Single(r => r.Session.SessionId == ids["First"]).Grant!.Alias);
        Assert.Equal("Custom", rows.Single(r => r.Session.SessionId == ids["Second"]).Grant!.Alias);
        Assert.Null(rows.Single(r => r.Session.SessionId == ids["NotShared"]).Grant);
        Assert.Empty(rows.Single(r => r.Automatic).Grant!.Alias);
        Assert.Equal(3,service.Guest().Count);
    }

    [Fact]
    public async Task RemovalRejectsWrongPasswordDuringLiveRecordingAndNeverReusesTheProtectedStore()
    {
        var service=await Create();
        using var owner=service.Unlock(Password);
        Watch(service,"Playing",false);
        Assert.Throws<System.Security.Cryptography.CryptographicException>(()=>owner.UninstallPrivacy("incorrect"));
        Assert.False(owner.Revoked);
        Assert.Null(Assert.Single(owner.History()).Session.EndedUtc);
        var backup=owner.UninstallPrivacy(Password);
        Assert.True(File.Exists(backup));
        var db=await Database.CreateAsync(Path.Combine(root,"pottrace.db"));
        var session=Assert.Single((await new HistoryRepository(db).GetSnapshotAsync(new(),default)).Sessions);
        Assert.NotNull(session.EndedUtc);
        Assert.Equal(12000,session.PlayedMs);
    }

    [Fact]
    public async Task SyncReviewsAllExistingAndRestoresOnlyGrantedAnonymousNames()
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        Watch(service,"Anonymous");
        Watch(service,"Custom");
        Watch(service,"NotShared");
        Watch(service,"Private");
        var ids = owner.History().ToDictionary(x=>Path.GetFileNameWithoutExtension(x.Session.SourcePath),x=>x.Session.SessionId);
        owner.Share(false,[new(ids["Anonymous"],"",VisibleFields.Count),new(ids["Custom"],"Keep")]);
        owner.ApplyGrants(owner.PreviewGrants(new([ids["Private"]],GrantAction.MakePrivate)).Token);
        owner.Save(owner.Settings with {Rules=[new(root,"",VisibleFields.Count)]});
        Watch(service,"Auto");
        var review=owner.PreviewSync(new(SyncScope.AnonymousTitles));
        Assert.Equal(2,review.Changed);
        Assert.Equal(2,service.Guest().Count(x=>x.HasAnonymousName()));
        owner.ApplyGrants(review.Token);
        Assert.Throws<InvalidOperationException>(()=>owner.ApplyGrants(review.Token));
        Assert.Equal(3,service.Guest().Count);
        Assert.Contains(service.Guest(),x=>x.Name=="Keep");
        Assert.Contains(service.Guest(),x=>x.Name=="Auto.mp4" && x.PlayedMs==null);
        Assert.DoesNotContain(service.Guest(),x=>x.HasAnonymousName());
        var all=owner.PreviewSync(new(SyncScope.AllExisting,VisibleFields.Count|VisibleFields.Played));
        Assert.Contains(all.After,x=>x.Name=="Anonymous.mp4" && x.PlayedMs!=null);
        Assert.Single(all.After,x=>x.Name=="NotShared.mp4" && x.PlayedMs!=null);
        Assert.DoesNotContain(all.After,x=>x.Name=="Private.mp4");
        Assert.Equal(3,service.Guest().Count);
        owner.ApplyGrants(all.Token);
        Assert.Equal(4,service.Guest().Count);
        Assert.Equal(new SelectionInfo(4,true),owner.SelectionStatus());
        owner.Save(owner.Settings with { Rules=[..owner.Settings.Rules,new(Path.Combine(root,"elsewhere"),"Other")] });
        Assert.Contains(service.Guest(),x=>x.Name=="Auto.mp4" && x.PlayedMs==null);
        owner.Save(owner.Settings with {Rules=[]});
        Assert.DoesNotContain(service.Guest(),x=>x.Name=="Auto.mp4");
        Watch(service,"Future");
        Assert.DoesNotContain(service.Guest(),x=>x.Name=="Future.mp4");
        Assert.False(owner.SelectionStatus().All);
        owner.ApplyGrants(owner.PreviewSync(new(SyncScope.Hidden)).Token);
        Assert.Empty(service.Guest());
        owner.ApplyGrants(owner.PreviewSync(new(SyncScope.Selected)).Token);
        Assert.Equal(3,service.Guest().Count);
    }

    [Fact]
    public async Task ManualPublicationUsesTheReviewedLibraryTitleWithoutFollowingLaterRenames()
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        Watch(service, "personal-source");
        var source = Assert.Single(owner.Sources());
        owner.Rename(source.MovieKey, "海边散步");
        var id = Assert.Single(owner.History()).Session.SessionId;
        owner.Share(false, []);
        var request = new GrantRequest([id], GrantAction.Add, Fields: VisibleFields.Count);
        var review = owner.PreviewGrants(request);
        Assert.Equal("海边散步", Assert.Single(review.After).Name);
        Assert.Empty(service.Guest());
        owner.Rename(source.MovieKey, "新标题");
        Assert.Throws<InvalidOperationException>(() => owner.ApplyGrants(review.Token));
        review = owner.PreviewGrants(request);
        owner.ApplyGrants(review.Token);
        owner.Rename(source.MovieKey, "不应公开");
        var movie = Assert.Single(service.Guest());
        Assert.Equal("新标题", movie.Name);
        CountOnly(movie, 1);
    }

    [Theory]
    [InlineData("delete")]
    [InlineData("revoke")]
    [InlineData("move")]
    [InlineData("rule")]
    public async Task RemovingStricterGrantKeepsAliasCapThroughLockedPublicationAndRebuild(string operation)
    {
        var service = await Create();
        using (var owner = service.Unlock(Password))
        {
            Watch(service);
            var wide = new PrivacyGrant(Assert.Single(owner.History()).Session.SessionId, "Trip", All);
            owner.Share(false, [wide]);
            owner.Save(owner.Settings with { Rules = [new(root, "Trip", VisibleFields.Count)] });
            Watch(service);
            var strict = Assert.Single(owner.History(), row => row.Automatic).Grant!;
            CountOnly(Assert.Single(service.Guest()), 2);
            if (operation == "rule")
            {
                var impact = owner.ReviewRules([]);
                Assert.Equal(VisibleFields.Count, Assert.Single(impact.Groups).Fields);
                owner.Save(owner.Settings with { Rules = [] }, impact.Expected);
            }
            else if (operation == "move")
            {
                owner.Revoke(strict.SessionId);
                owner.Share(false, [wide, strict with { Alias = "Trip" }]);
                owner.Share(false, [wide, strict with { Alias = "Other" }]);
            }
            else if (operation == "delete") owner.Delete(strict.SessionId);
            else owner.Revoke(strict.SessionId);
            CountOnly(Assert.Single(service.Guest(), x => x.Name == "Trip"), 1);
            Assert.Equal(wide, Assert.Single(owner.History(), x => x.Session.SessionId == wide.SessionId).Grant);
            owner.Save(owner.Settings with { Rules = [new(root, "Trip", All)] });
        }
        service = PrivacyService.Open(root);
        Watch(service);
        CountOnly(Assert.Single(service.Guest(), x => x.Name == "Trip"), 2);
        var revision = PrivacyPolicy.Decode(PrivacyVault.Open(root).Policy).Revision;
        using (service.Unlock(Password))
            Assert.Equal(revision, PrivacyPolicy.Decode(PrivacyVault.Open(root).Policy).Revision);
        File.WriteAllBytes(PublicationLedger.PathFor(root, revision), [1]);
        service = PrivacyService.Open(root);
        Assert.Empty(service.Guest());
        using var unlocked = service.Unlock(Password);
        CountOnly(Assert.Single(service.Guest(), x => x.Name == "Trip"), 2);
        service.Conceal();
        using var concealed = service.Unlock(Password);
        CountOnly(Assert.Single(concealed.PreviewAfterResume(), x => x.Name == "Trip"), 2);
        Assert.Empty(service.Guest());
        concealed.Resume();
        CountOnly(Assert.Single(service.Guest(), x => x.Name == "Trip"), 2);
    }

    [Fact]
    public async Task UnsharedEndedSessionMayBecomeExplicitlyPrivate()
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        Watch(service);
        owner.Revoke(Assert.Single(owner.History()).Session.SessionId);
        Assert.True(Assert.Single(owner.History()).ExplicitPrivate);
    }

    [Fact]
    public async Task CapRejectsLegacyReaderAndSurvivesCredentialRotationUntilLastGrantLeaves()
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        var legacy = PrivacyVault.Open(root).Policy;
        Assert.True(PrivacyPolicy.Decode(legacy).Options.Hidden);
        Watch(service);
        Watch(service);
        var rows = owner.History();
        var wide = new PrivacyGrant(rows[0].Session.SessionId, "Trip", All);
        var strict = new PrivacyGrant(rows[1].Session.SessionId, "Trip", VisibleFields.Count);
        owner.Share(false, [wide, strict]);
        owner.Revoke(strict.SessionId);
        var marked = PrivacyVault.Open(root).Policy;
        Assert.Throws<System.Text.Json.JsonException>(() =>
            System.Text.Json.JsonSerializer.Deserialize<PrivacyPolicy>(marked));
        const string next = "new credential for protected history";
        service.Reset(Password, false, next, PrivacyVault.NewRecoveryCode());
        using var changed = service.Unlock(next);
        CountOnly(Assert.Single(service.Guest()), 1);
        changed.Revoke(wide.SessionId);
        Assert.Empty(service.Guest());
        changed.Share(false, [wide]);
        Assert.Equal(12000, Assert.Single(service.Guest()).PlayedMs);
    }

    [Fact]
    public async Task PrivateReviewSeparatesWithdrawalNewDenialsAndNoOpsAndOnlyOneAuthorizationOverrides()
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        for (int i=0; i<4; i++) Watch(service);
        var ids = owner.History().Select(x=>x.Session.SessionId).ToArray();
        var keep = new PrivacyGrant(ids[3], "Keep");
        owner.Share(false, [new(ids[0], "Withdraw"), keep]);
        owner.Revoke(ids[2]);
        Watch(service, end:false);
        var active = Assert.Single(owner.Current()).Session.SessionId;
        var review = owner.PreviewGrants(new([ids[0], ids[1], ids[2], ids[0], active], GrantAction.MakePrivate));
        Assert.Equal((2, 1, 1, 1, 1),
            (review.Changed, review.Withdrawn, review.NewlyPrivate, review.Unchanged, review.SkippedIncomplete));
        Assert.Equal("Withdraw", Assert.Single(review.Before).Name);
        Assert.Empty(review.After);
        Assert.Equal(2, service.Guest().Count);
        owner.ApplyGrants(review.Token);
        Assert.Throws<InvalidOperationException>(()=>owner.ApplyGrants(review.Token));
        Assert.Equal(3, owner.History().Count(r=>r.ExplicitPrivate));
        Assert.Equal(keep, Assert.Single(owner.History(), x=>x.Grant!=null).Grant);
        var skipped = owner.PreviewGrants(new(ids, GrantAction.Add, "Skip"));
        Assert.Equal(3, skipped.SkippedPrivate);
        Assert.Equal(0, skipped.Changed);
        Assert.Throws<ArgumentException>(()=>owner.PreviewGrants(new(ids, GrantAction.AuthorizeOne, "Alias")));
        var authorize = owner.PreviewGrants(new([ids[1]], GrantAction.AuthorizeOne, "Alias", VisibleFields.Count));
        owner.ApplyGrants(authorize.Token);
        CountOnly(Assert.Single(service.Guest(), x=>x.Name=="Alias"), 1);
        Assert.Equal(2, owner.History().Count(r=>r.ExplicitPrivate));
    }

    [Fact]
    public async Task AutomaticGrantsCanNarrowButOnlyExplicitSingleTransferSurvivesRuleRemoval()
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        owner.Save(owner.Settings with { Hidden=false, Rules=[new(root,"Trip")] });
        Watch(service);
        Watch(service);
        var ids = owner.History().Select(x=>x.Session.SessionId).ToArray();
        Assert.Equal(2, owner.PreviewGrants(new(ids, GrantAction.Edit, "Other")).SkippedAutomatic);
        Assert.Equal(2, owner.PreviewGrants(new(ids, GrantAction.Edit, Fields:All)).SkippedAutomatic);
        Assert.Throws<ArgumentException>(()=>owner.PreviewGrants(new(ids, GrantAction.Transfer)));
        var narrower = owner.PreviewGrants(new(ids, GrantAction.Edit, Fields:VisibleFields.Count));
        owner.ApplyGrants(narrower.Token);
        Assert.All(owner.History(), x=>Assert.True(x.Automatic));
        var transfer = owner.PreviewGrants(new([ids[0]], GrantAction.Transfer));
        owner.ApplyGrants(transfer.Token);
        owner.Save(owner.Settings with { Rules=[] });
        CountOnly(Assert.Single(service.Guest()), 1);
        Assert.False(Assert.Single(owner.History(), x=>x.Session.SessionId==ids[0]).Automatic);
        Assert.True(Assert.Single(owner.History(), x=>x.Session.SessionId==ids[1]).ExplicitPrivate);
    }

    [Fact]
    public async Task ExplicitCapReleaseNeedsFreshPreviewAndDoesNotEndConcealment()
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        Watch(service);
        Watch(service);
        var ids = owner.History().Select(x=>x.Session.SessionId).ToArray();
        owner.Share(false, [new(ids[0], "Trip"), new(ids[1], "Trip", VisibleFields.Count)]);
        owner.Revoke(ids[1]);
        owner.Save(owner.Settings with { Rules=[new(root,"Trip")] });
        var request = new GrantRequest([ids[0]], GrantAction.ReleaseLimit);
        var first = owner.PreviewGrants(request);
        CountOnly(Assert.Single(first.Before), 1);
        Assert.Equal(12000, Assert.Single(first.After).PlayedMs);
        Watch(service);
        Assert.Throws<InvalidOperationException>(()=>owner.ApplyGrants(first.Token));
        CountOnly(Assert.Single(service.Guest()), 2);
        var expired = owner.PreviewGrants(request);
        service.Conceal();
        using var current = service.Unlock(Password);
        Assert.Throws<InvalidOperationException>(()=>current.ApplyGrants(expired.Token));
        var next = current.PreviewGrants(request);
        Assert.Equal(24000, Assert.Single(next.After).PlayedMs);
        current.ApplyGrants(next.Token);
        Assert.Empty(service.Guest());
        Assert.Equal(24000, Assert.Single(current.PreviewAfterResume()).PlayedMs);
    }

    [Fact]
    public async Task ChangingAnArchivedGrantKeepsUnrelatedLiveRuleIntact()
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        Watch(service);
        var past = Assert.Single(owner.History()).Session.SessionId;
        owner.Save(owner.Settings with { Hidden=false, Rules=[new(root,"Auto")] });
        Watch(service, end:false);
        Assert.True(Assert.Single(owner.Current()).MayPublish);
        owner.ApplyGrants(owner.PreviewGrants(new([past],GrantAction.MakePrivate)).Token);
        Assert.True(Assert.Single(owner.Current()).MayPublish);
    }

    [Fact]
    public async Task DirectoryLimitAppliesToBothSingleAuthorizationAndLegacyEditor()
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        Watch(service);
        var id = Assert.Single(owner.History()).Session.SessionId;
        owner.Save(owner.Settings with { Directories=[new(root,Record:true)] });
        var one = owner.PreviewGrants(new([id],GrantAction.AuthorizeOne,"Blocked"));
        Assert.Equal(1, one.SkippedRestricted);
        Assert.Equal(0, one.Changed);
        Assert.Throws<InvalidOperationException>(()=>owner.Share(false,[new(id,"Blocked")]));
        Assert.Empty(service.Guest());
    }

    [Fact]
    public async Task RemovingOriginalFileRuleDoesNotGiveControlToNewFolderRuleWithSameAlias()
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        var fileRule = new PublishRule(Path.Combine(root,"movie.mp4"),"Trip",FileSource:true);
        owner.Save(owner.Settings with { Hidden=false,Rules=[fileRule] });
        Watch(service);
        var original = Assert.Single(owner.History()).Grant!;
        owner.Share(false, [original with { Fields=VisibleFields.Count }]);
        Assert.True(Assert.Single(owner.History()).Automatic);
        owner.Save(owner.Settings with { Rules=[new(root,"Trip")] });
        Assert.Empty(service.Guest());
        Assert.True(Assert.Single(owner.History()).ExplicitPrivate);
    }

    [Fact]
    public async Task HiddenDraftUsesGlobalFieldLimitAndInvalidatesOnRegroup()
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        owner.Save(owner.Settings with { FieldLimit=VisibleFields.Count });
        Watch(service,"a");
        Watch(service,"b");
        var sessions = owner.History().Select(x=>x.Session).ToArray();
        var request = new GrantRequest([sessions[0].SessionId],GrantAction.Add,"Visit",All);
        var review = owner.PreviewGrants(request);
        Assert.True(review.Hidden);
        CountOnly(Assert.Single(review.After),1);
        owner.Merge(sessions.Select(s=>s.SourceId).ToArray(),sessions[1].SourceId,"Combined");
        Assert.Throws<InvalidOperationException>(()=>owner.ApplyGrants(review.Token));
        owner.ApplyGrants(owner.PreviewGrants(request).Token);
        Assert.Empty(service.Guest());
        owner.Save(owner.Settings with { Hidden=false });
        CountOnly(Assert.Single(service.Guest()),1);
    }

    [Fact]
    public async Task NewPublicIdDoesNotDetachAutomaticGrantFromItsRule()
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        owner.Save(owner.Settings with { Hidden=false, Rules=[new(root,"By rule")] });
        Watch(service);
        var original = Assert.Single(owner.History()).Grant!;
        var replacement = new PrivacyGrant(original.SessionId,"Replacement",VisibleFields.Count);
        Assert.Throws<InvalidOperationException>(()=>owner.Share(false,[replacement],new(false,[original])));
        Assert.Throws<InvalidOperationException>(()=>owner.Share(false,[replacement]));
        Assert.Throws<InvalidOperationException>(()=>owner.Preview(false,[replacement]));
        Assert.Throws<InvalidOperationException>(()=>owner.Share(false,[replacement with { Fields=All }]));
        Assert.Equal("By rule",Assert.Single(service.Guest()).Name);
        Assert.True(Assert.Single(owner.History()).Automatic);
        owner.Save(owner.Settings with { Rules=[] });
        Assert.Empty(service.Guest());
    }

    [Fact]
    public async Task ExclusionsOnlyStopCaptureAndCannotRevokeArchivedManualOrAutomaticGrants()
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        Watch(service);
        var manual = new PrivacyGrant(Assert.Single(owner.History()).Session.SessionId,"Manual");
        owner.Share(false,[manual]);
        var rule = new PublishRule(root,"Automatic");
        owner.Save(owner.Settings with { Rules=[rule] });
        Watch(service);
        var automatic = Assert.Single(owner.History(),x=>x.Automatic).Grant!;
        owner.SetExcludedDirectories([root]);
        Watch(service);
        Assert.Equal(2,owner.History().Count);
        Assert.Equal(2,service.Guest().Count);
        Assert.Equal(manual,Assert.Single(owner.History(),x=>!x.Automatic).Grant);
        Assert.Equal(automatic,Assert.Single(owner.History(),x=>x.Automatic).Grant);
        PublishRule[] narrowed = [rule with { Fields=VisibleFields.Count }];
        var impact = owner.ReviewRules(narrowed);
        Assert.Equal((0,1),(impact.Withdrawn,impact.Narrowed));
        owner.Save(owner.Settings with { Rules=narrowed },impact.Expected);
        CountOnly(Assert.Single(service.Guest(),x=>x.Name=="Automatic"),1);
        var edit = owner.PreviewGrants(new([manual.SessionId],GrantAction.Edit,Fields:VisibleFields.Count));
        Assert.Equal((1,0),(edit.Changed,edit.SkippedRestricted));
        owner.ApplyGrants(edit.Token);
        CountOnly(Assert.Single(service.Guest(),x=>x.Name=="Manual"),1);
    }

    [Fact]
    public async Task ProtectingFutureSessionsPreservesManualHistory()
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        Watch(service);
        var manual = new PrivacyGrant(Assert.Single(owner.History()).Session.SessionId,"Trip");
        owner.Share(false,[manual]);
        owner.Save(owner.Settings with { Directories=[new(root,Record:true,HideExisting:false)] });
        Assert.Equal(manual,Assert.Single(owner.History()).Grant);
        Assert.Equal("Trip",Assert.Single(service.Guest()).Name);
        var edit = owner.PreviewGrants(new([manual.SessionId],GrantAction.Edit,Fields:VisibleFields.Count));
        Assert.Equal((1,0),(edit.Changed,edit.SkippedRestricted));
        owner.ApplyGrants(edit.Token);
        CountOnly(Assert.Single(service.Guest()),1);
    }

    [Fact]
    public async Task DirectoryReviewRechecksAutomaticGrantsAndPreservesRemainingAliasLimit()
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        Watch(service);
        var manual = new PrivacyGrant(Assert.Single(owner.History()).Session.SessionId,"Trip");
        owner.Share(false,[manual]);
        owner.Save(owner.Settings with { Rules=[new(root,"Trip",VisibleFields.Count)] });
        Watch(service);
        PrivacyDirectory[] folders = [new(root,Record:true,HideExisting:false,AllowPublish:false)];
        var review = owner.ReviewDirectories(folders);
        Assert.Equal((1,0),(review.Withdrawn,review.Narrowed));
        Assert.Equal(new RuleGroup("Trip",1,VisibleFields.Count), Assert.Single(review.Groups));
        CountOnly(Assert.Single(service.Guest()),2);
        Watch(service);
        Assert.Throws<InvalidOperationException>(()=>owner.Save(owner.Settings with { Directories=folders },review.Expected));
        var current = owner.ReviewDirectories(folders);
        Assert.Equal(2,current.Withdrawn);
        owner.Save(owner.Settings with { Directories=folders },current.Expected);
        CountOnly(Assert.Single(service.Guest()),1);
        Assert.Equal(manual,Assert.Single(owner.History(),x=>x.Grant!=null).Grant);
        PrivacyDirectory[] hide = [folders[0] with { HideExisting=true }];
        var hideReview = owner.ReviewDirectories(hide);
        Assert.Equal(1, hideReview.Withdrawn);
        owner.Save(owner.Settings with { Directories=hide },hideReview.Expected);
        Assert.Empty(service.Guest());
    }

    [Theory]
    [InlineData("replace")]
    [InlineData("overlap")]
    [InlineData("duplicate")]
    [InlineData("mode")]
    public async Task SameFolderAndAliasCannotTakeOverAnotherRulesGrant(string scenario)
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        var day = DateTimeOffset.UnixEpoch.LocalDateTime.DayOfWeek;
        var daily = new PublishRule(root,"Trip");
        var specific = scenario=="mode" ? daily with { Mode=CaptureMode.Detailed }
            : daily with { Day=day,Fields=VisibleFields.Count };
        PublishRule[] prior = scenario switch
        {
            "overlap" => [specific,daily],
            "duplicate" => [daily,daily],
            _ => [specific]
        };
        owner.Save(owner.Settings with { Hidden=false,Rules=prior });
        Watch(service);
        Assert.True(Assert.Single(owner.History()).Automatic);
        var review = owner.ReviewRules([daily]);
        Assert.Equal(1,review.Withdrawn);
        Assert.Empty(review.Groups);
        Assert.Single(service.Guest());
        owner.Save(owner.Settings with { Rules=[daily] },review.Expected);
        Assert.True(Assert.Single(owner.History()).ExplicitPrivate);
        Assert.Empty(service.Guest());
        Watch(service);
        Assert.Equal(1,Assert.Single(service.Guest()).Count);
    }

    [Fact]
    public async Task FailedWithdrawalKeepsBothAuthorizedHistoryAndEffectiveDisplayLimit()
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        Watch(service);
        Watch(service);
        var ids = owner.History().Select(x=>x.Session.SessionId).ToArray();
        owner.Share(false, [new(ids[0],"Trip",All),new(ids[1],"Trip",VisibleFields.Count)]);
        var review = owner.ReviewDelete([ids[1]]);
        DiskSpace.Probe.Value = _=>60L<<20;
        try { Assert.Throws<InsufficientSpaceException>(()=>owner.DeleteReviewed(review)); }
        finally { DiskSpace.Probe.Value = null; }
        CountOnly(Assert.Single(service.Guest()), 2);
        Assert.Equal(2,owner.SelectedCount());
        Assert.Equal(RemovalResult.Deleted,owner.DeleteReviewed(review));
        CountOnly(Assert.Single(service.Guest()), 1);
        Assert.Single(owner.History());
    }

    [Fact]
    public async Task ConcealDuringStagingPreventsUnsignedDraftFromBecomingPublic()
    {
        var service = await Create();
        using var owner = service.Unlock(Password);
        owner.Save(owner.Settings with { Hidden=false });
        Watch(service);
        var id = Assert.Single(owner.History()).Session.SessionId;
        var review = owner.PreviewGrants(new([id],GrantAction.Add,"Trip"));
        Task? concealment = null;
        DiskSpace.Probe.Value = path =>
        {
            if (path.Contains(Path.DirectorySeparatorChar+"public"+Path.DirectorySeparatorChar))
                concealment ??= service.ConcealAsync();
            return long.MaxValue;
        };
        try { Assert.Throws<ObjectDisposedException>(()=>owner.ApplyGrants(review.Token)); }
        finally { DiskSpace.Probe.Value = null; }
        Assert.NotNull(concealment);
        await concealment;
        using var reopened = service.Unlock(Password);
        Assert.Empty(reopened.PreviewAfterResume());
        Assert.Equal(0,reopened.SelectedCount());
    }

    public void Dispose()
    {
        Microsoft.Data.Sqlite.SqliteConnection.ClearAllPools();
        if (Directory.Exists(root)) Directory.Delete(root, true);
    }
}
