using System.IO.MemoryMappedFiles;
using PotTrace.BeautyPreview;

public sealed class PrerenderTests : IDisposable
{
    private readonly string root = Directory.CreateTempSubdirectory("studio-prerender-").FullName;

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public void PerformancePreferenceIgnoresOldGrantsAndWorksWithOrWithoutProtectedStatistics(bool locked)
    {
        File.WriteAllText(Path.Combine(root, "studio-read-ahead.txt"), "1");
        var settings = Path.Combine(root, "settings.json");
        File.WriteAllText(settings, """{"RecordingPaused":true}""");
        if (locked) Directory.CreateDirectory(Path.Combine(root, "vault"));
        var preference = new PrerenderPreference(root);
        Assert.False(preference.Load());
        preference.Save(true);
        Assert.True(new PrerenderPreference(root).Load());
        preference.Save(false);
        Assert.False(new PrerenderPreference(root).Load());
        Assert.Equal("""{"RecordingPaused":true}""", File.ReadAllText(settings));
        Assert.Equal("1", File.ReadAllText(Path.Combine(root, "studio-read-ahead.txt")));
    }

    [Fact]
    public void MalformedSettingsCannotEnablePrerender()
    {
        var preference = new PrerenderPreference(root);
        preference.Save(false);
        var file = Assert.Single(Directory.GetFiles(root));
        File.WriteAllText(file, "123456");
        Assert.False(preference.Load());
        File.WriteAllText(file, "1\0");
        Assert.False(preference.Load());
    }

    [Fact]
    public void OnlyActivePreciseEffectsRequestFutureFrames()
    {
        var zero = new Look(0,0,0,true);
        var face = zero with { Smooth = 15 };
        Assert.False(face.Prerender);
        Assert.True(face.WithPrerender(true).Prerender);
        Assert.True((zero with { Shape = new(0,0,12,0,0,0,0) }).WithPrerender(true).Prerender);
        Assert.False(new Look(18,10,0).WithPrerender(true).Prerender);
        Assert.False(zero.WithPrerender(true).Prerender);
        Assert.False((face with { Edit = new(7,[],false,0,0,false,Compare:true) }).WithPrerender(true).Prerender);
        Assert.False((face with { Mesh = true }).WithPrerender(true).Prerender);
        var active = face.WithPrerender(true);
        Assert.False((active with { Smooth = 0 }).Prerender);
        Assert.False((active with { Mesh = true }).Prerender);
        Assert.Equal(3L << 41, FacePreview.Pack(active with { Smooth = 0 }, 3));
    }

    [Fact]
    public void PendingPrerenderAndRetouchCommandsCannotPublishAfterSliderChangesOrUndo()
    {
        var queue = new PreviewQueue();
        var face = new Look(18,10,0,true).WithPrerender(true);
        queue.Set(face);
        Assert.True(queue.Take(0, out _));
        var pending = queue.Command!;
        queue.Set(face with { Smooth = 80 });
        Assert.True(pending.Cancelled);
        var stroke = new Stroke(Tool.Move, 1, .1f, 0, .5f, .5f);
        var edit = new Retouch(7,[stroke],true,0,0,false);
        queue.Set(face with { Edit = edit });
        Assert.True(queue.Take(2, out _, force:true));
        pending = queue.Command!;
        queue.Set(face with { Edit = edit with { Strokes = [] } });
        Assert.True(pending.Cancelled);
    }

    [Fact]
    public void MeshOnlySwitchKeepsTheCurrentFrameUntilTheReplacementIsTaken()
    {
        var queue = new PreviewQueue();
        var start = new Look(20, 8, 0, true, Shape: new(10, 60, 36, 0, 0, 0, 0)).WithPrerender(true);
        queue.Set(start);
        Assert.True(queue.Take(0, out _));
        foreach (var next in new[] { start with { BodyMesh = true }, start,
                                    start with { Mesh = true }, start })
        {
            var previous = queue.Command!;
            queue.Set(next);
            Assert.False(previous.Cancelled);
            Assert.True(queue.Take(1, out var actual, force: true));
            Assert.True(previous.Cancelled);
            Assert.Equal(next, actual);
            Assert.Equal(next == start, actual!.Value.Prerender);
        }
        queue.Set(start with { BodyMesh = true });
        queue.Set(null);
        Assert.True(queue.Command!.Cancelled);
    }

    [Fact]
    public void PotPlayerPresetAndBodyResetPreserveAutomaticFaceUntilReplaced()
    {
        var queue = new PreviewQueue();
        var face = Look.WarmPortrait.WithPrerender(true) with { Slim = 48 };
        var both = face with { Shape = new(0, 0, 75, 0, 0, 0, 0) };
        queue.Set(both);
        Assert.True(queue.Take(0, out _));
        foreach (var look in new[] { face, Look.CoolPortrait.WithPrerender(true), both })
        {
            var old = queue.Command!;
            queue.Set(look, retainAnalysis: true);
            Assert.False(old.Cancelled);
            Assert.True(queue.Take(1, out var active, force: true));
            Assert.Equal(look, active);
            Assert.True(old.Cancelled);
            Assert.False(queue.Command!.Cancelled);
        }
        queue.Set(new Look(0, 0, 0, true), retainAnalysis: true);
        Assert.True(queue.Command!.Cancelled);
        queue.Set(face, retainAnalysis: true);
        Assert.True(queue.Take(2, out _, force: true));
        queue.Set(face.WithPrerender(false), retainAnalysis: true);
        Assert.True(queue.Command!.Cancelled);
    }

    [Fact]
    public void PotPlayerDragKeepsDecodedInputsAndDoesNotRepublishOnRelease()
    {
        var queue = new PreviewQueue();
        var start = new Look(20, 8, 0, true, Shape: new(10, 0, 36, 0, 0, 0, 0)).WithPrerender(true);
        queue.Set(start);
        Assert.True(queue.Take(0, out _));
        var old = queue.Command!;
        var negative = start with { Shape = start.Shape with { Waist = -77 } };
        queue.Adjust(negative, 10, retainAnalysis: true);
        Assert.False(old.Cancelled);
        Assert.True(queue.Take(10, out var first) && first == negative);
        Assert.True(queue.Command!.Look.Prerender);
        queue.Adjust(start, 15, retainAnalysis: true);
        Assert.False(queue.Take(16, out _));
        Assert.True(queue.Take(40, out var next) && next == start);
        Assert.False(queue.Take(210, out _));
        Assert.False(queue.Adjusting);
        var last = queue.Command!;
        queue.Adjust(new Look(0, 0, 0, true), 211, retainAnalysis: true);
        Assert.True(last.Cancelled);
    }

    [Fact]
    public void SliderDragUsesOnlyTheLatestLiveLookAndRebuildsTheFinalReserveOnce()
    {
        var queue = new PreviewQueue();
        var start = new Look(20, 8, 0, true, Shape: new(10, 0, 36, 0, 0, 0, 0)).WithPrerender(true);
        queue.Set(start);
        Assert.True(queue.Take(0, out _));
        var waist = start with { Shape = start.Shape with { Waist = -22 } };
        queue.Adjust(waist, 10);
        Assert.False(queue.Command!.Cancelled);
        Assert.True(queue.Take(10, out var first));
        Assert.Equal(waist.WithPrerender(false), first);
        queue.Adjust(waist with { Lift = 25 }, 12);
        Assert.False(queue.Take(12, out _));
        queue.Adjust(waist with { Lift = 39 }, 25);
        Assert.True(queue.Take(40, out var intermediate));
        Assert.Equal(39, intermediate!.Value.Lift);
        Assert.False(intermediate.Value.Prerender);

        var final = waist with { Lift = -54 };
        queue.Adjust(final, 45);
        Assert.True(queue.Take(45, out var released, force: true));
        Assert.Equal(final.WithPrerender(false), released);
        Assert.False(queue.Take(170, out _));
        Assert.True(queue.Take(195, out var restored));
        Assert.Equal(final, restored);
        Assert.False(queue.Take(500, out _));
    }

    [Fact]
    public void SliderCaptureDoesNotRestartPrerenderWhileThumbIsHeldStill()
    {
        var queue = new PreviewQueue();
        var start = new Look(18, 10, 0, true).WithPrerender(true);
        queue.Set(start);
        queue.Take(0, out _);
        var final = start with { Eyes = -35 };
        queue.Adjust(final, 10);
        Assert.True(queue.Take(20, out var live));
        Assert.False(live!.Value.Prerender);
        Assert.False(queue.Take(400, out _, holding: true));
        Assert.False(queue.Take(600, out _, holding: true));
        Assert.False(queue.Take(620, out _, force: true));
        Assert.True(queue.Take(750, out var settled));
        Assert.Equal(final, settled);
    }

    [Fact]
    public void SliderDragCannotRearmPrerenderAfterOriginalDisableOrRetouch()
    {
        var start = new Look(18, 10, 0, true).WithPrerender(true);
        foreach (var next in new Look?[] { null, new(0, 0, 0, true), start.WithPrerender(false),
                     start with { Edit = new(7, [], true, 0, 0, false) } })
        {
            var queue = new PreviewQueue();
            queue.Set(start);
            queue.Take(0, out _);
            queue.Adjust(start with { Lift = 30 }, 10);
            queue.Take(10, out _);
            var rendered = queue.Command!;
            queue.Set(next);
            Assert.True(queue.Take(11, out var actual, force: true));
            Assert.True(rendered.Cancelled);
            Assert.Equal(next, actual);
            Assert.False(queue.Take(500, out _));
        }
    }

    [Fact]
    public void RapidPerformanceChangesRetireThePreviousCommandEvenWhenFinalValuesMatch()
    {
        var queue = new PreviewQueue();
        var face = new Look(18,10,0,true);
        queue.Set(face.WithPrerender(true));
        Assert.True(queue.Take(1, out _));
        var first = queue.Command!;
        queue.Set(face);
        Assert.True(first.Cancelled);
        queue.Set(face.WithPrerender(true));
        Assert.True(queue.Take(2, out var next, force:true));
        Assert.True(next!.Value.Prerender);
        Assert.NotSame(first, queue.Command);
        var current = queue.Command!;
        queue.Set(new Look(0,0,0,true));
        Assert.True(current.Cancelled);
    }

    [Fact]
    public void OnlyFreshMatchingNativeMeasurementsCanReportFutureFrames()
    {
        using var memory = MemoryMappedFile.CreateNew(null, 32);
        using var view = memory.CreateViewAccessor();
        const long command = 1L << 41 | 7;
        Assert.Null(RenderStatus.Read(view, command, 2000));
        view.Write(0, command);
        view.Write(8, 1980L);
        view.Write(16, 2);
        view.Write(20, 83);
        view.Write(24, 5);
        view.Write(28, 127);
        var status = RenderStatus.Read(view, command, 2000);
        Assert.Equal(new RenderStatus(2,83,5,127), status);
        Assert.Null(RenderStatus.Read(view, command + 1, 2000));
        Assert.Null(RenderStatus.Read(view, command, 2130)); // 150 ms since the last measurement
        Assert.Null(RenderStatus.Read(view, command, 5000));
        Assert.Null(RenderStatus.Read(view, command, 1900));
        view.Write(24, -2);
        Assert.Null(RenderStatus.Read(view, command, 2000));
        view.Write(16, 1);
        view.Write(20, 0);
        view.Write(24, 0);
        Assert.Equal(new RenderStatus(1,0,0,127), RenderStatus.Read(view, command, 2000));
        view.Write(16, 99);
        Assert.Null(RenderStatus.Read(view, command, 2000));
    }

    private static PreviewCommand Active() => new(new Look(24, 0, 0, true).WithPrerender(true));

    [Fact]
    public void PausingClearsReserveAndResumeStartsWithANewBuffer()
    {
        var monitor = new PrerenderMonitor();
        var command = Active();
        var sample = new PrerenderSample(new RenderStatus(2, 133, 4, 167), 20, 1);
        Assert.Equal(PrerenderPhase.Ready, monitor.Observe(command, false, sample, 1000));
        Assert.Equal(PrerenderPhase.Paused, monitor.Observe(command, true, sample, 1100));
        Assert.Equal(PrerenderPhase.Paused, monitor.Observe(command, true, default, 6000));
        Assert.Equal(PrerenderPhase.Buffering, monitor.Observe(command, false, default, 6100));
        Assert.Equal(PrerenderPhase.Ready, monitor.Observe(command, false, sample, 6300));
        Assert.Equal(PrerenderPhase.Buffering, monitor.Observe(command, false, default, 6550));
    }

    [Fact]
    public void EmptyQueuesAndMissingMeasurementsAreNotProofOfIncompatibilityOrOverload()
    {
        var monitor = new PrerenderMonitor();
        var command = Active();
        Assert.Equal(PrerenderPhase.Buffering, monitor.Observe(command, false, default, 0));
        Assert.Equal(PrerenderPhase.Buffering, monitor.Observe(command, false, new(new(2, 66, 0, 99), 30, 1), 1000));
        Assert.Equal(PrerenderPhase.Realtime, monitor.Observe(command, false, new(null, 60, 1), 2000));
        Assert.Equal(PrerenderPhase.Analysis, monitor.Observe(command, false, new(new(1, 0, 0, 90), 70, 1), 2400));
        Assert.Equal(PrerenderPhase.Unsupported, monitor.Observe(command, false, new(new(4, 0, 0, 0), 80, 1), 2600));
        Assert.Equal(PrerenderPhase.Ready, monitor.Observe(command, false, new(new(3, 90, 3, 95), 90, 1), 2900));
    }

    [Fact]
    public void RepeatedDeadlineMissesNeedTwoWindowsAndDoNotCarryOverToNewCommands()
    {
        var monitor = new PrerenderMonitor();
        var command = Active();
        monitor.Observe(command, false, new(null, 100, 40), 0);
        Assert.Equal(PrerenderPhase.Buffering, monitor.Observe(command, false, new(null, 115, 46), 500));
        Assert.Equal(PrerenderPhase.Slow, monitor.Observe(command, false, new(null, 130, 51), 1000));
        Assert.Equal(PrerenderPhase.Slow, monitor.Observe(command, false, new(null, 135, 52), 1250));
        Assert.Equal(PrerenderPhase.Ready, monitor.Observe(command, false, new(new(2, 66, 2, 100), 145, 55), 1500));
        monitor.Observe(command, false, new(null, 150, 56), 1750);
        monitor.Observe(command, false, new(null, 165, 63), 2250);
        var next = Active();
        Assert.Equal(PrerenderPhase.Buffering, monitor.Observe(next, false, new(null, 180, 70), 2750));
        Assert.Equal(PrerenderPhase.Buffering, monitor.Observe(next, false, new(null, 195, 75), 3250));
        Assert.Equal(PrerenderPhase.Realtime, monitor.Observe(next, false, new(null, 225, 75), 4750));
    }

    [Fact]
    public void IncompatibilityNoticeCannotCarryQueueDataOrSurviveItsRetryInterval()
    {
        using var memory = MemoryMappedFile.CreateNew(null, RenderStatus.Size);
        using var view = memory.CreateViewAccessor();
        view.Write(0, 7L);
        view.Write(8, 500L);
        view.Write(16, 4);
        Assert.Equal(new RenderStatus(4, 0, 0, 0), RenderStatus.Read(view, 7, 750));
        Assert.Null(RenderStatus.Read(view, 8, 750));
        Assert.Null(RenderStatus.Read(view, 7, 750, resumed: 600));
        Assert.Null(RenderStatus.Read(view, 7, 2000));
        view.Write(20, 60);
        Assert.Null(RenderStatus.Read(view, 7, 501));
    }

    public void Dispose() => Directory.Delete(root, true);
}
