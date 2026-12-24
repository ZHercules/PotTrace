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
        Assert.Equal(3L << 36, FacePreview.Pack(active with { Smooth = 0 }, 3));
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
        const long command = 1L << 36 | 7;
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

    public void Dispose() => Directory.Delete(root, true);
}
