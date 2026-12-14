using PotTrace.App.Settings;
using PotTrace.App.ViewModels;

namespace PotTrace.App.Tests;

public class CompactAxisTests
{
    [Fact]
    public void KeyboardCrossesOnlyTheHiddenSecondsAndZoomPreservesTheTimeMapping()
    {
        var axis = CompactAxis.Create(3600, 540, [(10.4,30.2),(900.2,951.9)], 60, zoom:12);
        var first = axis.Sections[0];
        var second = axis.Sections[1];
        Assert.Equal(6480, axis.Width);
        Assert.Equal(second.Start, axis.Step((long)first.End,1));
        Assert.Equal(first.End, axis.Step((long)second.Start,-1));
        Assert.Equal(940.625, axis.Time(axis.Pixel(940.625)!.Value)!.Value, 6);
        Assert.Equal((long)first.Start, axis.Step(null,1));
        Assert.Equal((long)second.End, axis.Step((long)second.End,1));
    }

    [Fact]
    public void ClockKeepsRealTimesAndOneScaleAcrossSeparatedVisits()
    {
        var axis = CompactAxis.Create(86400, 600, [(12000, 12120), (79000, 79240)], 900);
        Assert.Equal(2, axis.Sections.Count);
        Assert.InRange(axis.Sections[0].Start, 11940, 11999);
        Assert.InRange(axis.Sections[1].End, 79241, 79300);
        double first = axis.Pixel(12060)!.Value - axis.Pixel(12000)!.Value;
        Assert.Equal(first, axis.Pixel(79060)!.Value - axis.Pixel(79000)!.Value, 6);
        Assert.Equal(79030.75, axis.Time(axis.Pixel(79030.75)!.Value)!.Value, 6);
        var gap = Assert.Single(axis.Breaks);
        Assert.Null(axis.Time((gap.Left + gap.Right) / 2));
        Assert.Null(axis.Pixel(30000));
        Assert.Equal(12120, gap.EmptyStart);
        Assert.Equal(79000, gap.EmptyEnd);
    }

    [Fact]
    public void DenseEmptyAndFullViewsKeepTheOriginalExtent()
    {
        var dense = CompactAxis.Create(1000, 500, [(20, 420), (500, 900)], 60);
        var empty = CompactAxis.Create(1000, 500, [], 60);
        var full = CompactAxis.Create(1000, 500, [(20, 40), (500, 510)], 60, compact:false);
        foreach (var axis in new[] { dense, empty, full })
        {
            Assert.Empty(axis.Breaks);
            Assert.Equal(0, axis.Pixel(0));
            Assert.Equal(500, axis.Pixel(1000));
        }
    }

    [Theory]
    [InlineData(60)]
    [InlineData(900)]
    public void FoldsStrictlyLongerGapsOnlyAndPicksLongestFirstOnNarrowScreens(int limit)
    {
        (double,double)[] ranges = [(0,10),(10+limit,20+limit),(21+limit*2,31+limit*2),(5000,5050)];
        var narrow = CompactAxis.Create(5100, 230, ranges, limit);
        Assert.Equal(5000,Assert.Single(narrow.Breaks).EmptyEnd);
        var wide = CompactAxis.Create(5100, 800, ranges, limit);
        Assert.Equal(2,wide.Breaks.Count);
        foreach (var (from,to) in ranges)
        {
            Assert.NotNull(wide.Pixel(from));
            Assert.NotNull(wide.Pixel(to));
        }
    }

    [Fact]
    public async Task OldSettingsUseCompactDefaultsAndSaveTheModesSeparately()
    {
        var path = Path.GetTempFileName();
        try
        {
            await File.WriteAllTextAsync(path, """{"Theme":"Light","RecordingPaused":true}""");
            var store = new SettingsStore(path);
            var old = await store.LoadAsync(default);
            Assert.True(old.CompactClock && old.CompactHeat);
            await store.SaveAsync(old with { CompactHeat=false },default);
            var saved = await store.LoadAsync(default);
            Assert.True(saved.CompactClock && saved.RecordingPaused);
            Assert.False(saved.CompactHeat);
            Assert.Equal("Light",saved.Theme);
        }
        finally { File.Delete(path); }
    }
}
