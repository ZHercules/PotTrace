namespace PotTrace.App.ViewModels;

public sealed record ClockVisit(DateOnly Date, SummarySpan[] Parts)
{
    public SummarySpan First => Parts[0];
    public TimeSpan Start => First.Start;
    public TimeSpan End => Parts[^1].End;

    public long? PositionAt(double clockMs)
    {
        int index = ViewingSummaryModel.First(Parts.Length, i => Parts[i].End.TotalMilliseconds > clockMs);
        var part = Parts[Math.Min(index, Parts.Length - 1)];
        return part.MediaAt((clockMs - part.Start.TotalMilliseconds) / (part.End - part.Start).TotalMilliseconds);
    }
}

public readonly record struct ClockBand(TimeSpan Start, TimeSpan End, int Count);

public sealed class ClockOverlay
{
    public IReadOnlyList<ClockVisit> Visits { get; }
    public IReadOnlyList<ClockBand> Bands { get; }
    public int DateCount { get; }
    private readonly TimeSpan[] latestEnd;

    public ClockOverlay(IReadOnlyList<SummaryDateRow> rows)
    {
        var visits = new List<ClockVisit>();
        DateCount = rows.Select(r => r.Date).Distinct().Count();
        foreach (var row in rows)
        {
            // Heat boundaries and rate observations can split one real visit into many pieces.
            for (int i = 0; i < row.Spans.Count;)
            {
                var first = row.Spans[i];
                var parts = new List<SummarySpan> { first };
                i++;
                while (i < row.Spans.Count && row.Spans[i].Segment.SegmentId == first.Segment.SegmentId &&
                    row.Spans[i].Offset == first.Offset && row.Spans[i].Start == parts[^1].End)
                    parts.Add(row.Spans[i++]);
                visits.Add(new(row.Date, parts.ToArray()));
            }
        }
        Visits = visits.OrderBy(v => v.Start).ThenBy(v => v.Date).ThenBy(v => v.First.Segment.StartedUtc).ToArray();
        var changes = new SortedDictionary<TimeSpan, int>();
        latestEnd = new TimeSpan[Visits.Count];
        for (int i = 0; i < Visits.Count; i++)
        {
            var v = Visits[i];
            latestEnd[i] = i > 0 && latestEnd[i - 1] > v.End ? latestEnd[i - 1] : v.End;
            changes[v.Start] = changes.GetValueOrDefault(v.Start) + 1;
            changes[v.End] = changes.GetValueOrDefault(v.End) - 1;
        }
        var bands = new List<ClockBand>();
        TimeSpan start = TimeSpan.Zero;
        int count = 0;
        foreach (var (boundary, delta) in changes)
        {
            if (delta == 0) continue;
            if (count > 0 && boundary > start) bands.Add(new(start, boundary, count));
            count += delta;
            start = boundary;
        }
        Bands = bands;
    }

    public int CountAt(TimeSpan time)
    {
        int i = ViewingSummaryModel.First(Bands.Count, j => Bands[j].End > time);
        return i < Bands.Count && Bands[i].Start <= time ? Bands[i].Count : 0;
    }

    public List<int> VisitsAt(TimeSpan time)
    {
        var result = new List<int>();
        int start = ViewingSummaryModel.First(latestEnd.Length, i => latestEnd[i] > time);
        for (int i = start; i < Visits.Count && Visits[i].Start <= time; i++)
            if (Visits[i].End > time) result.Add(i);
        return result;
    }
}
