using System.Globalization;
using System.IO;
using PotTrace.BeautyPreview;
using static PotTrace.BeautyPreview.Look;

public class PreviewTests
{
    [Fact]
    public void InitialPlaybackOnlyAcceptsFirstConfirmedMovieOnTheSameWindow()
    {
        var opening = new InitialPlayback(42);
        Assert.True(opening.Matches(0, 0, -1, 42));
        Assert.True(opening.Matches(1, 0, -1, 42));
        Assert.True(opening.Matches(-1, 0, -1, 42));
        Assert.False(opening.Matches(0, 0, 0, 42)); // old bridge or close
        Assert.False(opening.Matches(1, 0, 0, 42));
        Assert.False(opening.Matches(2, 0, -1, 42));
        Assert.False(opening.Matches(int.MinValue, 0, -1, 42));
        Assert.False(opening.Matches(1, 0, -1, 43));
        Assert.False(opening.Matches(1, 1, -1, 42));
        Assert.False(default(InitialPlayback).Matches(1, 0, -1, 0));
    }

    [Fact]
    public void InitialWaitCanBeginBeforeTheFirstSurfaceButNeverAfterReplacement()
    {
        Assert.True(InitialPlayback.CanWait(0, 0, -1));
        Assert.True(InitialPlayback.CanWait(-1, 0, -1));
        Assert.False(InitialPlayback.CanWait(0, 0, 0));
        Assert.False(InitialPlayback.CanWait(1, 1, -1));
        Assert.False(InitialPlayback.CanWait(2, 0, -1));
        Assert.False(InitialPlayback.CanWait(int.MinValue, 0, -1));
        Assert.False(default(InitialPlayback).Matches(1, 0, -1, 42));
    }

    [Fact]
    public void OnlyVerifiedPlayingSurfaceCanWaitLongerForFirstCallback()
    {
        var recovery = new PreviewRecovery();
        recovery.Wait(100, initial: true);
        recovery.Wait(1100, initial: true, waitingForCallback: true);
        recovery.Wait(7700, initial: true, waitingForCallback: true);
        Assert.False(recovery.Expired(7700));
        Assert.True(recovery.Expired(12100));
        recovery.Wait(7800, initial: true);
        Assert.False(recovery.Expired(7800));
        recovery.Wait(9100, initial: true);
        Assert.True(recovery.Expired(9200));
        recovery.Clear();
        recovery.Wait(8000, waitingForCallback: true);
        Assert.True(recovery.Expired(9500));
    }

    [Fact]
    public void FirstCallbackGraceCannotOutliveTheOriginalDeadlineOrLeakIntoAnotherAttempt()
    {
        var recovery = new PreviewRecovery();
        recovery.Wait(100, initial: true, waitingForCallback: true);
        recovery.Wait(11600, initial: true, waitingForCallback: true);
        recovery.Wait(11700, initial: true);
        Assert.False(recovery.Expired(11800));
        Assert.True(recovery.Expired(12100));
        recovery.Clear();
        recovery.Wait(13000, initial: true);
        Assert.True(recovery.Expired(19000));
    }

    [Fact]
    public void DelayedFirstPlaybackIsBoundedAndDoesNotExtendOrdinaryRecovery()
    {
        var recovery = new PreviewRecovery();
        recovery.Wait(100, initial:true);
        recovery.Wait(3200, initial:true);
        Assert.False(recovery.Expired(3200));
        Assert.True(recovery.Expired(6100));
        recovery.Clear();
        recovery.Wait(6200, initial:true);
        recovery.Wait(7400);
        Assert.True(recovery.Expired(8900));
        recovery.Clear();
        Assert.False(recovery.Active);
    }

    [Fact]
    public void RecoveryDoesNotExtendItsDeadlineOrKeepRetryingAfterCancel()
    {
        var retry = new PreviewRecovery();
        retry.Wait(100);
        Assert.False(retry.Due(125));
        Assert.True(retry.Due(150));
        retry.Wait(550);
        Assert.False(retry.ShowProgress(599));
        Assert.True(retry.ShowProgress(600));
        Assert.False(retry.Due(620));
        Assert.True(retry.Due(650));
        retry.Wait(1599);
        Assert.False(retry.Expired(1599));
        Assert.True(retry.Expired(1600));
        retry.Clear();
        Assert.False(retry.Active);
        Assert.False(retry.ShowProgress(2600));
        retry.Wait(2700);
        Assert.False(retry.Expired(2700));
    }

    [Theory]
    [InlineData(7, 7, 11, true)]
    [InlineData(-7, 7, 11, true)]
    [InlineData(7, 0, 11, false)]
    [InlineData(0, 7, 11, false)]
    [InlineData(int.MinValue, 7, 11, false)]
    [InlineData(8, 7, 11, false)]
    [InlineData(7, 7, 12, false)]
    public void ResumeRequiresTheSameMovieAndBoundWindow(int active, int bound, int handle, bool valid)
    {
        Assert.Equal(valid, new PreviewTarget(7,11).Matches(active,bound,handle));
    }

    [Fact]
    public void RetryReplaysLatestLookButManualOffCancelsIt()
    {
        var queue = new PreviewQueue();
        var look = new Look(20,8,0,true);
        queue.Set(look);
        Assert.True(queue.Take(0,out _));
        Assert.True(queue.Take(50,out var same,retry:true));
        Assert.Equal(look,same);
        queue.Set(look with { Smooth=45 });
        queue.Set(look with { Smooth=60 });
        Assert.True(queue.Take(100,out var latest,retry:true));
        Assert.Equal(60,latest!.Value.Smooth);
        queue.Set(null);
        Assert.True(queue.Take(150,out var off,force:true));
        Assert.Null(off);
        Assert.False(queue.Take(200,out _,retry:true));
    }

    [Theory]
    [InlineData(false, true, "F5", "Direct3D 11")]
    [InlineData(false, false, "F5", "EVR")]
    [InlineData(true, true, "mpv.conf", "gpu-next")]
    public void StudioGuidanceNamesTheConfigurationPath(bool mpv, bool modern, string path, string target)
    {
        var message = PotTrace.Localization.StudioGuidance.For(mpv, modern);
        Assert.Contains(path, message);
        Assert.Contains(target, message);
    }

    [Theory]
    [InlineData(true, false, 15, true)]
    [InlineData(true, false, 1, false)]
    [InlineData(true, true, 15, false)]
    [InlineData(false, false, 15, false)]
    [InlineData(false, true, null, true)]
    [InlineData(false, true, 15, false)]
    public void StudioRequiresMatchedRendererAndProfile(bool registry, bool ini, int? renderer, bool expected)
    {
        Assert.Equal(expected, TestPlayer.ValidProfile(registry, ini, renderer));
    }

    [Theory]
    [InlineData("[Settings]\r\nVideoRen2=15\r\n", true, true)]
    [InlineData("[Settings]\n videoren2 = 15 \n", true, true)]
    [InlineData("[Settings]\nVideoRen2=15\n", false, false)]
    [InlineData("[Settings]\nVideoRen2=1\n", true, false)]
    [InlineData("[Settings]\n", true, false)]
    [InlineData("[Settings]\n", false, true)]
    [InlineData("[Settings]\n[Other]\nVideoRen2=15\n", true, false)]
    [InlineData("[Settings]\nVideoRen2=1\nVideoRen2=15\n", true, false)]
    [InlineData("[Settings]\n[Settings]\nVideoRen2=15\n", true, false)]
    [InlineData("[Settings]\nVideoRen2=15\0\n", true, false)]
    public void StudioIniMatchesPlayerBuild(string text, bool modern, bool expected)
    {
        Assert.Equal(expected, TestPlayer.ValidIni(text, modern));
    }

    [Theory]
    [InlineData(9)]
    [InlineData(11)]
    public void RendererProbeRequiresFreshPresentOnBoundSurface(int api)
    {
        using var player = System.Diagnostics.Process.GetCurrentProcess();
        var created = player.StartTime.ToFileTimeUtc();
        var name = FormattableString.Invariant($@"Local\PotTrace.Face8.{player.Id}.{created}");
        using var preview = new FacePreview(player, 1, "", basic: true);
        using var memory = System.IO.MemoryMappedFiles.MemoryMappedFile.OpenExisting(name);
        const long size = 16664 + 384 * 384 * 7 + 4 * 468 * 8 + 16 + 616 + 8 + 136;
        using var view = memory.CreateViewAccessor(0, size);
        view.Write(size - 4, api);
        int Observe() => PotTrace.Compatibility.GraphicsProbe.Observe(player.Id, created);
        Assert.Equal(0, Observe());
        preview.Bind(2);
        Assert.Equal(0, Observe());
        using var stop = new CancellationTokenSource();
        var thread = new Thread(() =>
        {
            int views = 0;
            while (!stop.IsCancellationRequested)
            {
                view.Write(48, ++views);
                Thread.Sleep(5);
            }
        });
        thread.Start();
        try { Assert.Equal(api, Observe()); }
        finally { stop.Cancel(); thread.Join(); }
    }

    [Fact]
    public void MissedPresentationSuspendsHitTestingWithoutReportingTargetLoss()
    {
        using var player = System.Diagnostics.Process.GetCurrentProcess();
        var name = FormattableString.Invariant($@"Local\PotTrace.Face8.{player.Id}.{player.StartTime.ToFileTimeUtc()}");
        using var preview = new FacePreview(player, 1, "", basic: true);
        using var memory = System.IO.MemoryMappedFiles.MemoryMappedFile.OpenExisting(name);
        using var view = memory.CreateViewAccessor(0, 16664);
        preview.Set(new Look(20, 40, 0));
        view.Write(84, 1); // acknowledged revision
        view.Write(40, 1); // Rendered
        view.Write(748, 1);
        view.Write(752, 7);
        Assert.Equal(7, Assert.Single(preview.ReadFrame(out bool expired)!.Tracks));
        Assert.False(expired);

        // The native timeout clears the hit map. No face was measured.
        view.Write(748, 0);
        view.Write(56, 1);
        view.Write(40, 3); // Late
        Assert.Null(preview.ReadFrame(out expired));
        Assert.True(expired);
        view.Write(40, 1);
        view.Write(748, 1);
        Assert.Equal(7, Assert.Single(preview.ReadFrame(out expired)!.Tracks));
        Assert.False(expired);

        // A full timeout and recovery can both happen between two UI ticks.
        view.Write(56, 2);
        Assert.Null(preview.ReadFrame(out expired));
        Assert.True(expired);
        Assert.Equal(7, Assert.Single(preview.ReadFrame(out expired)!.Tracks));
        Assert.False(expired);

        preview.Set(new Look(21, 40, 0));
        view.Write(56, 3); // a superseded version was dropped during this drag
        Assert.Null(preview.ReadFrame(out expired));
        Assert.False(expired); // pending slider change, keep the active drag
        view.Write(84, 2);
        Assert.Equal(7, Assert.Single(preview.ReadFrame(out expired)!.Tracks));
        Assert.False(expired);
        view.Write(40, 2); // NoFace is a real observation
        view.Write(748, 0);
        Assert.Empty(preview.ReadFrame(out expired)!.Tracks);
        Assert.False(expired);
    }

    [Fact]
    public void BusyFaceChannelIsNeverReusedOrReportedAsAFileOnDisk()
    {
        using var player = System.Diagnostics.Process.GetCurrentProcess();
        var name = FormattableString.Invariant($@"Local\PotTrace.Face8.{player.Id}.{player.StartTime.ToFileTimeUtc()}");
        using var old = System.IO.MemoryMappedFiles.MemoryMappedFile.CreateNew(name, 256);
        using var state = old.CreateViewAccessor();
        state.Write(0, 12345);
        var error = Assert.Throws<IOException>(() => new FacePreview(player, 1, "", basic: true));
        Assert.Equal(PotTrace.Localization.UiLanguage.T("另一个面部预览仍在退出"), error.Message);
        Assert.Equal(12345, state.ReadInt32(0));
    }

    [Fact]
    public void QuickRestartWaitsForOldMappingAndNeverReusesItsContents()
    {
        using var player = System.Diagnostics.Process.GetCurrentProcess();
        var name = FormattableString.Invariant($@"Local\PotTrace.Face8.{player.Id}.{player.StartTime.ToFileTimeUtc()}");
        using var old = System.IO.MemoryMappedFiles.MemoryMappedFile.CreateNew(name, 256);
        var release = new Thread(() => { Thread.Sleep(70); old.Dispose(); });
        release.Start();
        try
        {
            using var preview = new FacePreview(player, 1, "", basic: true);
            preview.Pulse(true);
            preview.Set(new Look(20, 40, 0));
            Assert.False(preview.Acknowledged);
        }
        finally { release.Join(); }
    }

    [Fact]
    public void ClearingEditsLeavesTheNativeRenderWriterLockAlone()
    {
        using var player = System.Diagnostics.Process.GetCurrentProcess();
        using var preview = new FacePreview(player, 1, "", basic: true);
        var name = FormattableString.Invariant($@"Local\PotTrace.Face8.{player.Id}.{player.StartTime.ToFileTimeUtc()}");
        using var memory = System.IO.MemoryMappedFiles.MemoryMappedFile.OpenExisting(name);
        using var view = memory.CreateViewAccessor(0, 16664);
        using var request = EventWaitHandle.OpenExisting(name + ".in");
        preview.Set(Natural);
        view.Write(16448, 80); // Last previous shape setting
        view.Write(16660, 1);  // Native presenter owns the write lock
        var worker = new Thread(() => { if (request.WaitOne(1000)) view.Write(104, 0); });
        worker.Start();
        try { preview.Clear(); }
        finally { worker.Join(); }
        Assert.Equal(0, view.ReadInt64(32));
        Assert.Equal(0, view.ReadInt32(16448));
        Assert.Equal(1, view.ReadInt32(16660));
    }

    [Fact]
    public void TurningEffectsOffImmediatelyClearsTheLiveCommandAndRejectsLateUpdates()
    {
        using var player = System.Diagnostics.Process.GetCurrentProcess();
        using var preview = new FacePreview(player, 1, "", basic: true);
        var name = FormattableString.Invariant($@"Local\PotTrace.Face8.{player.Id}.{player.StartTime.ToFileTimeUtc()}");
        using var memory = System.IO.MemoryMappedFiles.MemoryMappedFile.OpenExisting(name);
        using var view = memory.CreateViewAccessor(0, 16664);
        var queue = new PreviewQueue();
        queue.Set(Natural);
        Assert.True(queue.Take(0, out _));
        var command = queue.Command!;
        Assert.True(command.Publish(preview));
        Assert.NotEqual(0, view.ReadInt64(32));
        Assert.Equal(0, view.ReadInt64(15904));
        view.Write(84, 1);
        view.Write(40, 1);
        view.Write(748, 1);
        view.Write(752, 21);
        Assert.Equal(21, Assert.Single(preview.ReadFrame(out _)!.Tracks));
        queue.Set(null);
        Assert.Equal(0, view.ReadInt64(32));
        Assert.Null(preview.ReadFrame(out _));
        Assert.False(command.Publish(preview));
        Assert.Equal(0, view.ReadInt64(32));
    }

    [Fact]
    public void BasicStudioPathAcceptsOnlySkinControlsAndOriginal()
    {
        Assert.Equal(2L << 41, FacePreview.Pack(default, 2, basic: true));
        Assert.Equal((2L << 41) | 0x6565606f79L,
            FacePreview.Pack(new Look(20, 10, -5), 2, basic: true));
        Assert.Throws<ArgumentOutOfRangeException>(() =>
            FacePreview.Pack(new Look(0, 0, 0, Mesh: true), 2, basic: true));
        Assert.Throws<ArgumentOutOfRangeException>(() =>
            FacePreview.Pack(new Look(0, 0, 0, true), 2, basic: true));
    }

    [Fact]
    public void SignedSettingsRoundTripWithoutOverlappingTheMeshOrRevision()
    {
        for (int value = -100; value <= 100; ++value)
        {
            var look = new Look(value, -value, value, true, -value, value, Mesh: true);
            long command = FacePreview.Pack(look, 314);
            Assert.Equal(314, command >> 41);
            Assert.NotEqual(0, command & (1L << 40));
            for (int i = 0; i < 5; i++)
                Assert.Equal(i % 2 == 0 ? value : -value, (int)(command >> (8 * i) & 255) - 101);
        }
        var shape = new ShapeLook(-1,2,-3,4,-5,6,-7,8,-9,10,-11,12,-13,14,-15,16,-17,18,-19,20,
            -21,22,-23,24,-25,26,-27,28,-29,30,-31,32);
        Assert.Equal(Enumerable.Range(1, 32).Select(i => i % 2 == 0 ? i : -i), shape.Values);
        var brush = new Look(0, 0, 0, true, Shape: shape).WithPrerender(true);
        Assert.False(brush.Prerender);
        Assert.False(brush.Original);
        Assert.Equal(48, FacePreview.OverlayFlags(brush with { BodyMesh = true, BrushGuide = true }));
        Assert.Throws<ArgumentOutOfRangeException>(() =>
            FacePreview.Pack(brush with { Shape = shape with { Hips = -101 } }, 1));
        Assert.Throws<ArgumentOutOfRangeException>(() => FacePreview.Pack(brush with { Tone = 101 }, 1));
        Assert.Throws<ArgumentOutOfRangeException>(() => new Look(-101, 0, 0).Shader("neutral"));
        Assert.Contains("smoothing = -1.00", new Look(-100, -100, -100).Shader("neutral"));
    }

    [Fact]
    public void NegativeBrushStrengthReversesStrokeAndRemainsReplayable()
    {
        var pick = new Pick(7, 23, new(0, 0), new(10, 0));
        var move = pick.Drag(Tool.Move, new(2, -3), .5f, -.8f);
        Assert.True(move.Valid);
        Assert.Equal(-.2f, move.X);
        Assert.Equal(.3f, move.Y);
        Assert.Equal(.8f, move.Strength);
        Assert.Equal(Tool.Contract, pick.Drag(Tool.Expand, default, .4f, -1).Tool);
        Assert.Equal(Tool.Restore, pick.Drag(Tool.Protect, default, .4f, -1).Tool);
    }

    [Fact]
    public void PortraitLightIsIndependentSignedAndClearsOnCompare()
    {
        var look = new Look(0, 0, 0, true, Light: new(100, -100, -10));
        Assert.False(look.Original);
        Assert.NotEqual(3L << 41, FacePreview.Pack(look, 3));
        Assert.Equal(unchecked((int)0xF69C6400), FacePreview.SkinPacket(look));
        Assert.Equal(1, FacePreview.SkinPacket(new Look(20, 8, 0, true)));
        Assert.Equal(0, FacePreview.SkinPacket(new Look(20, 8, 0)));
        Assert.False(look.WithPrerender(true).Prerender);
        Assert.True((look with { Smooth = 5 }).WithPrerender(true).Prerender);
        Assert.Throws<ArgumentOutOfRangeException>(() => FacePreview.Pack(look with { Precise = false }, 3, true));
        Assert.Throws<ArgumentOutOfRangeException>(() => FacePreview.Pack(look with { Light = new(0, 101, 0) }, 3));
        Assert.Throws<InvalidOperationException>(() => (look with { Precise = false }).Shader("neutral"));
        Assert.True((look with { Light = default }).Original);
        foreach (var preset in new[] { Look.CoolPortrait, Look.WarmPortrait, Look.StudioPortrait })
        {
            Assert.True(preset.Precise);
            Assert.NotEqual(default, preset.Light);
            Assert.NotEqual(0, FacePreview.SkinPacket(preset));
            Assert.NotEqual(3L << 41, FacePreview.Pack(preset, 3));
        }
    }

    [Fact]
    public void ShapeSlidersAreIndependentAndRespectOriginalComparison()
    {
        var original = new Look(0, 0, 0, true);
        Assert.Equal(3L << 41, FacePreview.Pack(original, 3));
        var shape = new ShapeLook(10,20,30,40,50,60,70);
        Assert.Equal(new[] {10,20,30,40,50,60,70}, shape.Values[..7]);
        Assert.NotEqual(3L << 41, FacePreview.Pack(original with { Shape = shape }, 3));
        Assert.Throws<ArgumentOutOfRangeException>(() =>
            FacePreview.Pack(original with { Shape = shape with { LegLength = 101 } }, 2));
        Assert.Throws<InvalidOperationException>(() => new Look(0,0,0,Shape:shape).Shader("neutral"));
        var queue = new PreviewQueue();
        queue.Set(original with { Shape = shape });
        Assert.True(queue.Take(0, out _));
        queue.Set(original with { Shape = shape with { SmallFace = 15 } });
        Assert.True(queue.Take(1, out var look, true));
        Assert.Equal(15, look!.Value.Shape.SmallFace);
    }

    [Fact]
    public void MovieLettersAreIndependentOfTrackAndOfTheVisibleMesh()
    {
        var look = new Look(0, 0, 0, true, Edit: new(0, [], false, 0, 0, false, Sync: true));
        Assert.NotEqual(0, FacePreview.Pack(look, 2) & (1L << 40));
        var frame = new HitFrame(1, [70, 101, 24], 0, 0, 640, 360, [])
            { Letters = [66, 67, 65], SelectedLetter = 65 };
        Assert.Equal("当前画面  B · C · A     精修目标  A", frame.Legend());
        var unknown = frame with { Tracks = [70, 5], Letters = [66, 0] };
        Assert.Equal("当前画面  B · 待确认     精修目标  A", unknown.Legend());
        Assert.Equal("当前画面无可用人脸", (frame with { Tracks = [], Letters = [], SelectedLetter = 0 }).Legend());
    }

    [Fact]
    public void PersonSyncKeepsTheOriginalBrushesWhileAbsentAndDoesNotRetargetByPosition()
    {
        var history = new RetouchHistory();
        var op = new Stroke(Tool.Protect, 1, 0, 0, .4f, .75f);
        Assert.True(history.Add(3, op));
        Assert.False(history.Lost([], true));
        Assert.False(history.Lost([9, 11], true));
        Assert.False(history.Add(9, op));
        Assert.Equal(3, history.Target);
        Assert.True(history.Undo());
        Assert.False(history.Lost([], true));
        Assert.True(history.Redo());
        Assert.Equal(op, Assert.Single(history.Current));
        Assert.True(history.Lost([9], false));
        Assert.Empty(history.Current);
        Assert.False(history.CanRedo);
    }

    [Fact]
    public void PresetsAndOriginalComparisonApplyImmediatelyAndRestoreTheLastLook()
    {
        var queue = new PreviewQueue();
        Assert.False(queue.Take(0, out _));
        queue.Set(Natural);
        Assert.True(queue.Take(1, out var natural));
        Assert.Equal(new Look(20, 8, 0), natural);
        queue.Set(Look.Clear);
        Assert.True(queue.Take(2, out var clear, force: true));
        Assert.Equal(new Look(12, 18, 3), clear);
        var soft = Look.Soft with { Precise = true, Slim = 22, Eyes = 15 };
        queue.Set(soft);
        Assert.True(queue.Take(3, out var active, force: true));
        Assert.Equal(new Look(35, 10, 5, true, 22, 15), active);
        var command = queue.Command!;
        queue.Set(new Look(0, 0, 0, true));
        Assert.True(command.Cancelled);
        Assert.True(queue.Take(4, out var original, force: true));
        Assert.True(original!.Value.Original);
        queue.Set(soft);
        Assert.True(queue.Take(5, out var restored, force: true));
        Assert.Equal(active, restored);
    }

    [Fact]
    public void FacePreviewUsesSeparateControlsAndNeverWritesAMaskToTheShader()
    {
        var face = new Look(55, 6, -12, true, 44, 80);
        Assert.Throws<InvalidOperationException>(() => face.Shader("original"));
        var command = FacePreview.Pack(face, 17);
        Assert.Equal(156L | (107L << 8) | (89L << 16) | (145L << 24) | (181L << 32) | (17L << 41), command);
        Assert.Equal(18L << 41, FacePreview.Pack(new Look(0, 0, 0, true), 18));
        Assert.Throws<ArgumentOutOfRangeException>(() => FacePreview.Pack(face with { Eyes = 101 }, 1));
        Assert.Throws<ArgumentOutOfRangeException>(() => FacePreview.Pack(face with { Slim = -101 }, 1));
        Assert.Throws<ArgumentOutOfRangeException>(() => FacePreview.Pack(Natural, 1));
        var q = new PreviewQueue();
        q.Set(face);
        Assert.True(q.Take(0, out _));
        q.Set(face with { Slim = 0 });
        Assert.True(q.Take(1, out var next, true));
        Assert.Equal(80, next!.Value.Eyes);
    }

    [Fact]
    public void RetouchIsBoundToOneTrackAndSupportsUndoAndRedo()
    {
        var history = new RetouchHistory();
        var op = new Stroke(Tool.Move, 13, .05f, .03f, .4f, .8f);
        Assert.True(history.Add(7, op));
        Assert.False(history.Add(9, op));
        Assert.False(history.Add(7, op with { Index = 468 }));
        Assert.True(history.Undo());
        Assert.Empty(history.Current);
        Assert.True(history.Redo());
        Assert.Equal(op, Assert.Single(history.Current));
        Assert.True(history.Lost(new[] { 8, 9 }));
        Assert.False(history.Redo());
        Assert.Equal(0, history.Target);
        Assert.Empty(history.Current);
    }

    [Fact]
    public void UndoBranchDiscardAndHiddenMeshTracking()
    {
        var history = new RetouchHistory();
        var op = new Stroke(Tool.Correct, 1, -.1f, .1f, .5f, 1);
        Assert.False(history.Add(0, op));
        Assert.False(history.Add(1, op with { X = float.NaN }));
        Assert.True(history.Add(1, op));
        Assert.True(history.Undo());
        Assert.True(history.Add(1, op with { Tool = Tool.Contract }));
        Assert.False(history.CanRedo);
        for (int i = 1; i < RetouchHistory.Limit; ++i) Assert.True(history.Add(1, op));
        Assert.False(history.Add(1, op));
        Assert.False(history.Lost([2, 1]));
        var edit = new Retouch(1, history.Current, false, 0, 0, false);
        var look = new Look(0, 0, 0, true, Edit: edit);
        Assert.NotEqual(0, FacePreview.Pack(look, 1) & (1L << 40));
        history.Clear();
        Assert.False(history.CanRedo);
        Assert.Equal(0, history.Target);
    }

    [Fact]
    public void BodyMeshHasIndependentLiveOnlyControls()
    {
        var neutral = new Look(0, 0, 0, true);
        var body = (neutral with { BodyMesh = true }).WithPrerender(true);
        Assert.False(body.Original);
        Assert.False(body.Prerender);
        Assert.False(body.Mesh);
        Assert.Equal((3L << 41) | (1L << 40) | 0x6565656565L, FacePreview.Pack(body, 3));
        Assert.Equal(16, FacePreview.OverlayFlags(body));
        Assert.Equal(17, FacePreview.OverlayFlags(body with { Mesh = true }));
        Assert.True((body with { Shape = new(Waist: 50, SmallFace: 0, SmallHead: 0, ThinLeg: 0,
            LegLength: 0, BodySmooth: 0, BodyWhite: 0), BodyMesh = false }).Prerender);
        Assert.Throws<ArgumentOutOfRangeException>(() => FacePreview.Pack(body with { Precise = false }, 1, basic: true));
    }

    [Fact]
    public void MeshIsOptInAndWorksWithoutRetouching()
    {
        var original = new Look(0, 0, 0, true);
        var mesh = original with { Mesh = true };
        Assert.Equal((9L << 41) | (1L << 40) | 0x6565656565L, FacePreview.Pack(mesh, 9));
        Assert.Equal(9L << 41, FacePreview.Pack(original, 9));
        Assert.Throws<ArgumentOutOfRangeException>(() => FacePreview.Pack(mesh, 1 << 22));
        Assert.Throws<InvalidOperationException>(() => (Natural with { Mesh = true }).Shader("neutral"));
        var q = new PreviewQueue();
        q.Set(mesh);
        Assert.True(q.Take(1, out var on, true) && on == mesh);
        q.Set(original);
        Assert.True(q.Take(2, out var off, true) && off == original);
    }

    [Fact]
    public void SliderReplacementKeepsThePublishedPacketUntilTheNextOneIsReady()
    {
        using var player = System.Diagnostics.Process.GetCurrentProcess();
        using var preview = new FacePreview(player, 1, "", basic: true);
        var name = FormattableString.Invariant($@"Local\PotTrace.Face8.{player.Id}.{player.StartTime.ToFileTimeUtc()}");
        using var memory = System.IO.MemoryMappedFiles.MemoryMappedFile.OpenExisting(name);
        using var view = memory.CreateViewAccessor(0, 16664);
        var queue = new PreviewQueue();
        queue.Set(new(20, 8, 0));
        Assert.True(queue.Take(0, out _));
        var first = queue.Command!;
        Assert.True(first.Publish(preview));
        var shown = view.ReadInt64(32);
        Assert.NotEqual(0, shown);

        queue.Set(new(20, 40, 0));
        Assert.True(queue.Take(201, out _));
        Assert.False(first.Publish(preview));
        Assert.Equal(shown, view.ReadInt64(32)); // Player.Check and worker dispatch can span a Present.
        Assert.True(queue.Command!.Publish(preview));
        Assert.Equal(141, view.ReadInt64(32) >> 8 & 255);

        queue.Set(new(20, -30, 0));
        Assert.True(queue.Take(402, out _));
        var pending = queue.Command!;
        Assert.NotEqual(0, view.ReadInt64(32));
        queue.Set(null);
        Assert.Equal(0, view.ReadInt64(32));
        Assert.False(pending.Publish(preview));
    }

    [Fact]
    public void ContinuousInputProducesIntermediateFramesAndAlwaysFlushesLastValue()
    {
        var queue = new PreviewQueue();
        var sent = new List<Look?>();
        for (int i = 0; i <= 69; i++)
        {
            queue.Set(new(20, i, 0));
            if (queue.Take(i * 20, out var next)) sent.Add(next);
        }
        Assert.InRange(sent.Count, 5, 12);
        Assert.True(queue.Take(1410, out var final, force: true));
        Assert.Equal(new Look(20, 69, 0), final);
        Assert.False(queue.Take(2000, out _));
        queue.Set(final);
        Assert.False(queue.Take(3000, out _, force: true));
    }

    [Fact]
    public void CompareAndDisableSupersedePendingSliders()
    {
        var queue = new PreviewQueue();
        queue.Set(Natural);
        Assert.True(queue.Take(0, out _));
        queue.Set(new(20, 99, 0));
        queue.Set(default(Look));
        Assert.True(queue.Take(1, out var original, force: true));
        Assert.Equal(default(Look), original);
        queue.Set(Natural);
        queue.Set(null);
        Assert.True(queue.Take(2, out var disabled, force: true));
        Assert.Null(disabled);
        Assert.False(queue.Take(4000, out _));
    }

    [Theory]
    [InlineData("freeze", "freeze,resume,redraw")]
    [InlineData("send", "freeze,send,resume,redraw")]
    [InlineData("", "freeze,send,resume,redraw")]
    public void RedrawAlwaysResumesAfterCommandOrTimeout(string fault, string expected)
    {
        var calls = new List<string>();
        void Step(string name)
        {
            calls.Add(name);
            if (fault == name) throw new TimeoutException();
        }
        var error = Record.Exception(() => Redraw.Batch(
            () => Step("freeze"), () => Step("send"), () => Step("resume"), () => Step("redraw")));
        Assert.Equal(fault != "", error is TimeoutException);
        Assert.Equal(expected, string.Join(',', calls));
    }

    [Fact]
    public void ShaderUsesInvariantConstantsAndOriginalAtZero()
    {
        var culture = CultureInfo.CurrentCulture;
        try
        {
            CultureInfo.CurrentCulture = CultureInfo.GetCultureInfo("fr-FR");
            Assert.Equal("pass", default(Look).Shader("pass"));
            var shader = new Look(12, 18, -25).Shader("pass");
            Assert.StartsWith("// PotTraceBeauty=ps_3_0", shader);
            Assert.Contains("smoothing = 0.12", shader);
            Assert.Contains("warmth = -0.25", shader);
            Assert.Contains("lift = 0.18", shader);
            Assert.Contains("tex2Dlod", shader);
            Assert.Throws<ArgumentOutOfRangeException>(() => new Look(0, 101, 0).Shader("pass"));
        }
        finally { CultureInfo.CurrentCulture = culture; }
    }

    private sealed class TempFolder : IDisposable
    {
        private readonly DirectoryInfo dir = Directory.CreateDirectory(
            Path.Combine(AppContext.BaseDirectory, Guid.NewGuid().ToString("N")));
        public string FullName => dir.FullName;
        public void Dispose() => dir.Delete(recursive: true);
    }

    [Fact]
    public void OwnedShaderRestoresAndDoesNotOverwriteAnExternalEdit()
    {
        using var temp = new TempFolder();
        var path = Path.Combine(temp.FullName, "main.txt");
        File.WriteAllText(path, "pass");
        var shader = new OwnedShader(path, "pass");
        shader.Write(Natural);
        Assert.NotEqual("pass", File.ReadAllText(path));
        shader.Restore();
        Assert.Equal("pass", File.ReadAllText(path));
        shader.Write(Natural);
        File.WriteAllText(path, "external");
        Assert.Throws<InvalidOperationException>(shader.Restore);
        Assert.Equal("external", File.ReadAllText(path));
    }
}
