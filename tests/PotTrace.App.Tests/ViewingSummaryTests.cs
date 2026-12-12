using PotTrace.App.ViewModels;
using PotTrace.App.Controls;
using PotTrace.App.Views;
using PotTrace.Core;
using PotTrace.Storage;
using System.Runtime.ExceptionServices;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;

namespace PotTrace.App.Tests;

public class ViewingSummaryTests
{
    private static readonly Guid SourceA = Guid.NewGuid(), SourceB = Guid.NewGuid();
    private static readonly DateTimeOffset Night = new(2026, 12, 11, 19, 0, 0, TimeSpan.Zero);
    private static LibrarySource Source(Guid id, string? hash = null) =>
        new(id, $"{id}.mkv", "film", "film", 1, 0, id == SourceA, hash);
    private static SessionRecord Watch(Guid source, DateTimeOffset at, long played) =>
        new() { SessionId = Guid.NewGuid(), SourceId = source, StartedUtc = at, SourcePath = $"{source}.mkv",
            IsValid = true, StayMs = Math.Max(10001, played), PlayedMs = played, Mode = CaptureMode.Detailed };
    private static SegmentRecord Segment(SessionRecord session, long from, long to) =>
        new(Guid.NewGuid(), session.SessionId, session.SourceId, 1, session.StartedUtc,
            session.StartedUtc.AddMilliseconds(session.PlayedMs), from, to, session.PlayedMs, 1, "Paused");

    [Fact]
    public void BothEveningsUseSharedMediaCountsAndRealClocks()
    {
        var first = Watch(SourceA, Night, 1200000);
        var second = Watch(SourceA, Night.AddHours(25), 1200000);
        var a = Segment(first, 0, 1200000);
        var b = Segment(second, 600000, 1800000);
        var result = ViewingSummaryModel.Build([Source(SourceA)], [first, second, first], [a,b,a], []);
        Assert.Equal(2400000, result.PlayedMs);
        Assert.Equal(2, result.OpenCount);
        Assert.Equal(new[] { 2, 1, 1, 2 }, result.Rows.SelectMany(r => r.Spans).Select(s => s.Count!.Value));
        Assert.Equal(new[] {20d, 20d + 1d/6, 19d, 19d + 1d/6}, result.Rows.SelectMany(r => r.Spans).Select(s => s.Start.TotalHours));
        Assert.Equal(new[] {1, 2, 1}, Assert.Single(result.Groups).Heat.Select(h => h.Count));
        var oneDay = ViewingSummaryModel.Build([Source(SourceA)], [second], [a,b], []);
        Assert.Equal(1, Assert.Single(Assert.Single(oneDay.Rows).Spans).Count);
    }

    [Fact]
    public void OnlyVerifiedContentCanShareHeatAndTheSourceFilterAppliesFirst()
    {
        var first = Watch(SourceA, Night, 30000);
        var second = Watch(SourceB, Night, 30000);
        SegmentRecord[] parts = [Segment(first, 0, 30000), Segment(second, 0, 30000)];
        var separate = ViewingSummaryModel.Build([Source(SourceB),Source(SourceA)], [first,second], parts, []);
        Assert.Equal(2, separate.Groups.Count);
        Assert.Equal(SourceA, separate.Groups[0].Id);
        Assert.All(separate.Rows, row => Assert.Equal(1, Assert.Single(row.Spans).Count));
        Assert.Equal(2, separate.Rows.Count); // simultaneous sessions need distinct lanes
        LibrarySource[] same = [Source(SourceA, "hash"),Source(SourceB, "hash")];
        var combined = ViewingSummaryModel.Build(same, [first,second], parts, []);
        Assert.Equal(2, Assert.Single(Assert.Single(combined.Groups).Heat).Count);
        var filtered = ViewingSummaryModel.Build(same, [first,second], parts, [], SourceB);
        Assert.Equal(1, filtered.OpenCount);
        Assert.Equal(1, Assert.Single(Assert.Single(filtered.Groups).Heat).Count);
    }

    [Fact]
    public void ClockCountsOverlappingVisitsAcrossDaysIndependentlyOfFilmPosition()
    {
        var first = Watch(SourceA, Night, 30000);
        var second = Watch(SourceB, Night.AddDays(1).AddSeconds(15), 30000);
        var a = Segment(first, 0, 30000);
        var b = Segment(second, 15000, 45000);
        var c = Watch(SourceB, Night.AddDays(2).AddMinutes(5), 30000);
        var third = Segment(c, 15000,45000);
        var model = ViewingSummaryModel.Build([Source(SourceA),Source(SourceB)], [first,second,c], [a,b,a,third], [],
            combineByPosition:true);
        var heat = Assert.Single(model.Groups);
        Assert.Equal(3,heat.Series.CountAt(20));
        Assert.Equal(3,heat.Hotspots[0].Count);
        var clock = new ClockOverlay(model.Rows);
        var start = Night.TimeOfDay;
        Assert.Equal(3,clock.Visits.Count);
        Assert.Equal(3,clock.DateCount);
        Assert.Equal(2,clock.CountAt(start.Add(TimeSpan.FromSeconds(20))));
        Assert.Equal(1,clock.CountAt(start.Add(TimeSpan.FromSeconds(30))));
        Assert.Equal(0,clock.CountAt(start.Add(TimeSpan.FromSeconds(45))));
        Assert.Equal(2,clock.VisitsAt(start.Add(TimeSpan.FromSeconds(20))).Count);
        Assert.Equal(1,clock.CountAt(start.Add(TimeSpan.FromMinutes(5))));
        var filtered = ViewingSummaryModel.Build([Source(SourceA),Source(SourceB)], [first,second,c], [a,b,third], [],
            SourceA,combineByPosition:true);
        Assert.Equal(1,Assert.Single(filtered.Groups).Series.CountAt(20));
    }

    [Fact]
    public void MidnightSplitsDisplayAfterThresholdAndFallbackTimezoneIsVisible()
    {
        var session = Watch(SourceA, new DateTimeOffset(2026, 12, 11, 23, 59, 57, TimeSpan.Zero), 6000)
            with {TimeZoneId = "missing/zone"};
        var part = Segment(session, 0, 6000);
        var model = ViewingSummaryModel.Build([Source(SourceA)], [session], [part], []);
        Assert.Equal(2, model.Rows.Count);
        Assert.True(model.Rows[0].Continuation);
        Assert.All(model.Rows, r => {
            var span = Assert.Single(r.Spans);
            Assert.Equal(part.SegmentId, span.Segment.SegmentId);
            Assert.Equal(TimeSpan.FromSeconds(3), span.End - span.Start);
            Assert.True(span.UtcFallback);
        });
        Assert.Equal(6000, model.PlayedMs);
    }

    [Fact]
    public void BackwardClockChangeGetsDistinctLanesAndOffsets()
    {
        var session = Watch(SourceA, new DateTimeOffset(2026, 11, 1, 5, 30, 0, TimeSpan.Zero), 3600000)
            with {TimeZoneId = "Eastern Standard Time"};
        // 01:30 EDT to 01:30 EST, with another playback occupying 01:10 EST.
        var second = Watch(SourceA, session.StartedUtc.AddMinutes(40), 600000) with {TimeZoneId = session.TimeZoneId};
        var model = ViewingSummaryModel.Build([Source(SourceA)], [session,second],
            [Segment(session,0,3600000),Segment(second,5000000,5600000)], []);
        Assert.Equal(2, model.Rows.Count);
        var spans = model.Rows.SelectMany(x => x.Spans).ToArray();
        Assert.Contains(spans, s => s.Offset == TimeSpan.FromHours(-4) && s.End == TimeSpan.FromHours(2));
        Assert.Contains(spans, s => s.Offset == TimeSpan.FromHours(-5) && s.Start == TimeSpan.FromHours(1));
    }

    [Fact]
    public void RateObservationDeterminesWallTimeOfRepeatBoundary()
    {
        var first = Watch(SourceA, Night, 60000);
        var second = Watch(SourceA, Night.AddDays(1), 30000);
        var model = ViewingSummaryModel.Build([Source(SourceA)], [first,second],
            [Segment(first,0,90000),Segment(second,30000,90000)],
            [new(first.SessionId, 3, Night.AddSeconds(30), "RateChanged", 30000)]);
        var before = model.Rows[^1].Spans.First();
        Assert.Equal(TimeSpan.FromSeconds(30), before.End - before.Start);
        Assert.Equal(1, before.Count);
    }

    [Fact]
    public void CompleteSessionsCountShortAndSimplePlaybackButCannotFabricateSpans()
    {
        var sessions = Enumerable.Range(0, 1002).Select(i => Watch(SourceA, Night.AddSeconds(i), 5000)).ToArray();
        sessions[0] = sessions[0] with {Mode = CaptureMode.Simple};
        var result = ViewingSummaryModel.Build([Source(SourceA)], sessions.Append(sessions[0] with {
            SessionId = Guid.NewGuid(), StayMs = 10000, IsValid = false }), sessions.Select(s => Segment(s,0,5000)), []);
        Assert.Equal(1002, result.OpenCount);
        Assert.Equal(5010000, result.PlayedMs);
        Assert.Empty(Assert.Single(result.Rows).Spans);
        Assert.Contains("精简", result.Notice);
        Assert.Contains("5 秒", result.Rows[0].Note);
    }

    [Theory]
    [InlineData(0, .15)]
    [InlineData(1, .30)]
    [InlineData(2, .45)]
    [InlineData(10, 1)]
    [InlineData(20, 1)]
    public void OpacityIsAbsoluteAndClamped(int count, double expected) =>
        Assert.Equal(expected, ViewingSummaryModel.Opacity(count));

    [Fact]
    public void UnmappablePlaybackKeepsAnUnknownMarkerAndPausedDaysHaveOnlyText()
    {
        var first = Watch(SourceA, Night, 10000);
        var pause = Watch(SourceA, Night.AddDays(1), 0);
        var model = ViewingSummaryModel.Build([Source(SourceA)], [first, pause], [Segment(first, -1, -1)], []);
        Assert.Contains("仅暂停", model.Rows[0].Note);
        Assert.Empty(model.Rows[0].Spans);
        Assert.Null(Assert.Single(model.Rows[1].Spans).Count);
        Assert.Empty(Assert.Single(model.Groups).Heat);
    }

    [Theory]
    [InlineData("Light")]
    [InlineData("Dark")]
    public void BothThemesRenderOneAbsoluteOpacityPerInterval(string theme) => OnSta(() =>
    {
        var timeline = new ViewingSummaryTimeline();
        var assembly = typeof(ViewingSummaryTimeline).Assembly.GetName().Name;
        timeline.Resources.MergedDictionaries.Add(new ResourceDictionary {
            Source = new Uri($"pack://application:,,,/{assembly};component/Themes/{theme}.xaml") });
        var segment = Segment(Watch(SourceA, Night, 10000), 0, 10000);
        int[] counts = [1, 2, 10, 20];
        timeline.SetOverlay(new(counts.SelectMany((count,i) => Enumerable.Range(0,count).Select(day =>
            new SummaryDateRow(new DateOnly(2026,12,1).AddDays(day), false, "",
                [new SummarySpan(segment, "clip", SourceA, TimeSpan.FromHours(4*(i+1)), TimeSpan.FromHours(4*(i+2)),
                    TimeSpan.Zero, false, 0, 10000, 1)]))).ToArray()));
        timeline.Measure(new System.Windows.Size(600, 100));
        timeline.Arrange(new Rect(0, 0, 600, 100));
        timeline.UpdateLayout();
        var pixels = new RenderTargetBitmap(600, 100, 96, 96, PixelFormats.Pbgra32);
        pixels.Render(timeline);
        var accent = ((SolidColorBrush)timeline.FindResource("AccentBrush")).Color;
        var panel = ((SolidColorBrush)timeline.FindResource("PanelBrush")).Color;
        int[] expectedCounts = [0, 1, 2, 10, 20];
        for (int i = 0; i < expectedCounts.Length; i++)
        {
            byte[] pixel = new byte[4];
            pixels.CopyPixels(new Int32Rect(60 + i*96, 42, 1, 1), pixel, 4, 0);
            double alpha = ViewingSummaryModel.Opacity(expectedCounts[i]);
            foreach (var (actual, background, foreground) in new[] {
                (pixel[0], panel.B, accent.B), (pixel[1], panel.G, accent.G), (pixel[2], panel.R, accent.R) })
                Assert.InRange(Math.Abs(actual - (background*(1-alpha) + foreground*alpha)), 0, 2);
        }
    });

    [Fact]
    public void ActualSummaryControlProjectsOnlyTheLatestSnapshotAndClearsCharts() => OnSta(() =>
    {
        var view = new ViewingSummary();
        var old = Watch(SourceA, Night, 10000);
        var session = Watch(SourceB, Night, 1200000);
        view.SetSnapshot(new([Source(SourceA)], [old], [Segment(old,0,10000)], []), "旧影片", null);
        view.SetSnapshot(new([Source(SourceB)], [session], [Segment(session,0,1200000)], []), "当前影片", SourceB);
        var totals = (TextBlock)view.FindName("Totals");
        var timeout = System.Diagnostics.Stopwatch.StartNew();
        while (!totals.Text.Contains("00:20:00") && timeout.ElapsedMilliseconds < 5000)
            Dispatcher.CurrentDispatcher.Invoke(() => { }, DispatcherPriority.ApplicationIdle);
        Assert.Contains("00:20:00", totals.Text);
        Assert.Equal("当前影片", ((TextBlock)view.FindName("MovieTitle")).Text);
        Assert.Equal(Visibility.Collapsed, ((TextBlock)view.FindName("Notice")).Visibility);
        view.Clear();
        var notice = (TextBlock)view.FindName("Notice");
        Assert.Equal(Visibility.Visible, notice.Visibility);
        Assert.Contains("没有符合", notice.Text);
        Assert.Equal("", totals.Text);
    });

    private static void OnSta(Action action)
    {
        Exception? error = null;
        var thread = new Thread(() => {
            try
            {
                SynchronizationContext.SetSynchronizationContext(new DispatcherSynchronizationContext());
                action();
            }
            catch (Exception ex) { error = ex; }
            finally { Dispatcher.CurrentDispatcher.InvokeShutdown(); }
        });
        thread.SetApartmentState(ApartmentState.STA);
        thread.Start();
        Assert.True(thread.Join(TimeSpan.FromSeconds(15)));
        if (error != null) ExceptionDispatchInfo.Capture(error).Throw();
    }
}
