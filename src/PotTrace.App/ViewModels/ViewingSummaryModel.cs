using PotTrace.Core;
using PotTrace.Storage;

namespace PotTrace.App.ViewModels;

public sealed record SummaryHeatGroup(Guid Id, string Label, IReadOnlyList<HeatInterval> Heat)
{
    public HeatSeries Series { get; } = new(Heat);
    public IReadOnlyList<HeatInterval> Hotspots { get; } = Heat.Where(s => s.Count >= 2)
        .OrderByDescending(s => s.Count).ThenByDescending(s => s.EndMs - s.StartMs).ToArray();
}
public sealed record SummarySpan(SegmentRecord Segment, string Path, Guid GroupId, TimeSpan Start,
    TimeSpan End, TimeSpan Offset, bool UtcFallback, long? MediaStart, long? MediaEnd, int? Count)
{
    public long? MediaAt(double fraction) => MediaStart is {} from && MediaEnd is {} to
        ? from + (long)Math.Round((to - from) * Math.Clamp(fraction, 0, 1)) : null;
}
public sealed record SummaryDateRow(DateOnly Date, bool Continuation, string Note, IReadOnlyList<SummarySpan> Spans);

public sealed record ViewingSummaryModel(int OpenCount, long PlayedMs, int SourceCount, string Notice,
    IReadOnlyList<SummaryDateRow> Rows, IReadOnlyList<SummaryHeatGroup> Groups)
{
    private static readonly double[] Opacities = [.15, .30, .45, .55, .65, .75, .80, .85, .90, .95, 1];
    public static double Opacity(int count) => Opacities[Math.Clamp(count, 0, Opacities.Length - 1)];

    public static ViewingSummaryModel Build(IEnumerable<LibrarySource> sources, IEnumerable<SessionRecord> sessions,
        IEnumerable<SegmentRecord> segments, IEnumerable<TimelineEventRecord> timeline, Guid? sourceId = null,
        CancellationToken ct = default, bool combineByPosition = false)
    {
        var valid = sessions.Where(s => s.IsValid && (sourceId == null || sourceId == s.SourceId))
            .DistinctBy(s => s.SessionId).ToDictionary(s => s.SessionId);
        var sourceIds = valid.Values.Select(s => s.SourceId).ToHashSet();
        var parts = segments.Where(s => s.PlayedMs > 5000 && valid.TryGetValue(s.SessionId, out var session)
                && session.Mode == CaptureMode.Detailed && s.SourceId == session.SourceId)
            .DistinctBy(s => s.SegmentId).ToLookup(s => s.SourceId);
        var observations = timeline.Where(e => e.PositionMs.HasValue && valid.ContainsKey(e.SessionId))
            .GroupBy(e => e.SessionId).ToDictionary(g => g.Key, g => g.OrderBy(e => e.AtUtc).ToArray());
        var days = new Dictionary<DateOnly, Day>();
        Day GetDay(DateOnly date)
        {
            if (!days.TryGetValue(date, out var day)) days.Add(date, day = new Day());
            return day;
        }

        var zones = new Dictionary<string, (TimeZoneInfo Zone, bool Fallback)>();
        foreach (var session in valid.Values)
        {
            ct.ThrowIfCancellationRequested();
            var zoneId = session.TimeZoneId ?? "";
            if (!zones.TryGetValue(zoneId, out var info))
            {
                bool found = TimeZoneInfo.TryFindSystemTimeZoneById(zoneId, out var zone);
                zones.Add(zoneId, info = (zone ?? TimeZoneInfo.Utc, !found));
            }
            var day = GetDay(LocalDate(session.StartedUtc, info.Zone));
            day.Sessions.Add(session);
            day.UtcFallback |= info.Fallback;
        }

        var groups = new List<SummaryHeatGroup>();
        // The group representative also determines the default heat source in the UI.
        var grouped = sources.Where(s => sourceIds.Contains(s.SourceId)).DistinctBy(s => s.SourceId).OrderByDescending(s => s.IsPrimary)
            .ThenBy(s => s.Path, StringComparer.OrdinalIgnoreCase)
            .GroupBy(s => combineByPosition ? "all" : string.IsNullOrWhiteSpace(s.Fingerprint) ? $"source/{s.SourceId}" : $"sha/{s.Fingerprint}",
                StringComparer.OrdinalIgnoreCase);
        foreach (var group in grouped)
        {
            ct.ThrowIfCancellationRequested();
            var representative = group.First();
            var members = group.ToArray();
            var groupedSegments = members.SelectMany(s => parts[s.SourceId]).ToArray();
            var heat = HeatmapBuilder.Build(groupedSegments.Where(s => s.StartMs >= 0)
                .Select(s => s with { SourceId = representative.SourceId }));
            var scope = members.Length > 1 ? L.F($"已验证 · {members.Length} 个来源") :
                string.IsNullOrEmpty(representative.Fingerprint) ? L.T("未经验证") : L.T("已验证");
            var label = combineByPosition && members.Length > 1 ? L.F($"按影片位置合计 · {members.Length} 个来源") : $"{representative.Path}（{scope}）";
            groups.Add(new(representative.SourceId, label, heat));
            foreach (var segment in groupedSegments)
            {
                ct.ThrowIfCancellationRequested();
                if (segment.EndedUtc <= segment.StartedUtc) continue;
                var session = valid[segment.SessionId];
                var info = zones[session.TimeZoneId ?? ""];
                var openDate = LocalDate(session.StartedUtc, info.Zone);
                var knots = BuildKnots(segment, observations.GetValueOrDefault(session.SessionId) ?? []);
                foreach (var slice in WallSlices(segment, info.Zone))
                {
                    var spans = ColorSlice(segment, session.SourcePath, representative.SourceId, info.Fallback,
                        heat, slice, knots);
                    var day = GetDay(slice.Date);
                    day.Continuation |= slice.Date > openDate;
                    day.UtcFallback |= info.Fallback;
                    day.Blocks.Add(spans);
                }
            }
        }
        var rows = days.OrderByDescending(x => x.Key).SelectMany(pair => pair.Value.Rows(pair.Key)).ToArray();
        string notice = valid.Count == 0 ? L.T("没有符合当前筛选的观看记录。") :
            valid.Values.All(s => s.Mode == CaptureMode.Simple) ? L.T("精简记录未保存片段。") :
            valid.Values.Any(s => s.Mode == CaptureMode.Simple) ? L.T("含精简记录。时间轴与热度仅包含有效详细片段。") : "";
        return new(valid.Count, valid.Values.Sum(s => s.PlayedMs), sourceIds.Count, notice, rows, groups);
    }

    private sealed class Day
    {
        public List<SessionRecord> Sessions { get; } = [];
        public List<List<SummarySpan>> Blocks { get; } = [];
        public bool Continuation, UtcFallback;

        public IEnumerable<SummaryDateRow> Rows(DateOnly date)
        {
            var notes = new List<string>();
            if (Continuation) notes.Add(L.T("前日会话延续"));
            if (UtcFallback) notes.Add(L.T("时区缺失，按 UTC 显示"));
            if (Blocks.Count == 0)
            {
                if (Sessions.Any(s => s.Mode == CaptureMode.Simple)) notes.Add(L.T("精简记录未保存片段"));
                if (Sessions.Any(s => s.Mode == CaptureMode.Detailed))
                    notes.Add(Sessions.Where(s => s.Mode == CaptureMode.Detailed).All(s => s.PlayedMs == 0)
                        ? L.T("本次仅暂停停留") : L.T("暂无超过 5 秒的连续播放片段"));
                yield return new(date, Continuation, string.Join(" · ", notes), []);
                yield break;
            }
            // Allocate an uninterrupted wall slice as a whole, even if its color changes.
            var lanes = new List<List<SummarySpan>>();
            var free = new PriorityQueue<int, TimeSpan>();
            foreach (var block in Blocks.OrderBy(b => b[0].Start))
            {
                int lane;
                if (free.TryPeek(out _, out var end) && end <= block[0].Start) lane = free.Dequeue();
                else { lane = lanes.Count; lanes.Add([]); }
                lanes[lane].AddRange(block);
                free.Enqueue(lane, block[^1].End);
            }
            foreach (var lane in lanes) yield return new(date, Continuation, string.Join(" · ", notes), lane);
        }
    }

    private readonly record struct Knot(long UtcTicks, long Media);
    private readonly record struct WallSlice(long From, long To, DateOnly Date, TimeSpan Start, TimeSpan Offset);
    private static DateOnly LocalDate(DateTimeOffset utc, TimeZoneInfo zone) =>
        DateOnly.FromDateTime(TimeZoneInfo.ConvertTime(utc, zone).DateTime);

    // Keep each midnight and offset transition as a hard boundary. In a fall-back hour
    // the preceding strip ends at the old wall clock and the new strip starts at the new clock.
    private static IEnumerable<WallSlice> WallSlices(SegmentRecord segment, TimeZoneInfo zone)
    {
        for (var utc = segment.StartedUtc.ToUniversalTime(); utc < segment.EndedUtc;)
        {
            var local = TimeZoneInfo.ConvertTime(utc, zone);
            var midnight = local.Date.AddDays(1);
            long end = Math.Min(segment.EndedUtc.UtcTicks, new DateTimeOffset(midnight, local.Offset).UtcTicks);
            if (zone.GetUtcOffset(new DateTimeOffset(end - 1, TimeSpan.Zero)) != local.Offset)
            {
                long lo = utc.UtcTicks, hi = end - 1;
                while (lo + 1 < hi)
                {
                    long mid = lo + (hi - lo) / 2;
                    if (zone.GetUtcOffset(new DateTimeOffset(mid, TimeSpan.Zero)) == local.Offset) lo = mid;
                    else hi = mid;
                }
                end = hi;
            }
            yield return new(utc.UtcTicks, end, DateOnly.FromDateTime(local.DateTime), local.TimeOfDay, local.Offset);
            utc = new(end, TimeSpan.Zero);
        }
    }

    private static List<Knot> BuildKnots(SegmentRecord segment, TimelineEventRecord[] observations)
    {
        if (segment.StartMs < 0 || segment.EndMs <= segment.StartMs) return [];
        var knots = new List<Knot> { new(segment.StartedUtc.UtcTicks, segment.StartMs) };
        int index = First(observations.Length, i => observations[i].AtUtc > segment.StartedUtc);
        for (; index < observations.Length && observations[index].AtUtc < segment.EndedUtc; index++)
        {
            var point = observations[index];
            long position = point.PositionMs!.Value;
            var previous = knots[^1];
            if (point.AtUtc.UtcTicks == previous.UtcTicks && position == previous.Media) continue;
            if (point.AtUtc.UtcTicks <= previous.UtcTicks || position <= previous.Media || position >= segment.EndMs)
                return []; // These observations cannot map a continuous forward interval.
            knots.Add(new(point.AtUtc.UtcTicks, position));
        }
        knots.Add(new(segment.EndedUtc.UtcTicks, segment.EndMs));
        return knots;
    }

    private static List<SummarySpan> ColorSlice(SegmentRecord segment, string path, Guid groupId, bool utcFallback,
        IReadOnlyList<HeatInterval> heat, WallSlice slice, List<Knot> knots)
    {
        var spans = new List<SummarySpan>();
        void Add(long start, long end, long? mediaStart, long? mediaEnd, int? count) =>
            spans.Add(new(segment, path, groupId, slice.Start + TimeSpan.FromTicks(start - slice.From),
                slice.Start + TimeSpan.FromTicks(end - slice.From), slice.Offset, utcFallback, mediaStart, mediaEnd, count));
        if (knots.Count == 0) { Add(slice.From, slice.To, null, null, null); return spans; }
        int startKnot = Math.Max(1, First(knots.Count, i => knots[i].UtcTicks > slice.From));
        for (int k = startKnot; k < knots.Count && knots[k-1].UtcTicks < slice.To; k++)
        {
            var left = knots[k-1];
            var right = knots[k];
            long ToWall(long media) => left.UtcTicks + (long)Math.Round(
                (double)(media - left.Media) / (right.Media - left.Media) * (right.UtcTicks - left.UtcTicks));
            long ToMedia(long wall) => left.Media + (long)Math.Round(
                (double)(wall - left.UtcTicks) / (right.UtcTicks - left.UtcTicks) * (right.Media - left.Media));
            long from = Math.Max(left.UtcTicks, slice.From), to = Math.Min(right.UtcTicks, slice.To);
            int i = First(heat.Count, index => heat[index].EndMs > Math.Max(left.Media, ToMedia(from) - 1));
            for (; i < heat.Count && heat[i].StartMs < right.Media; i++)
            {
                long start = Math.Max(from, ToWall(Math.Max(left.Media, heat[i].StartMs)));
                long end = Math.Min(to, ToWall(Math.Min(right.Media, heat[i].EndMs)));
                if (start >= to) break;
                if (end > start) Add(start, end, ToMedia(start), ToMedia(end), heat[i].Count);
            }
        }
        if (spans.Count == 0) Add(slice.From, slice.To, null, null, null);
        return spans;
    }

    internal static int First(int count, Func<int, bool> predicate)
    {
        int lo = 0, hi = count;
        while (lo < hi)
        {
            int mid = lo + (hi - lo) / 2;
            if (predicate(mid)) hi = mid;
            else lo = mid + 1;
        }
        return lo;
    }
}
