namespace PotTrace.App.ViewModels;

// Times are always original seconds. Pixels are relative to the start of the plot.
public sealed class CompactAxis
{
    public readonly record struct Section(double Start, double End, double Left, double Right);
    public readonly record struct Break(double Left, double Right, double EmptyStart, double EmptyEnd);
    private const double BreakWidth = 26;
    public IReadOnlyList<Section> Sections { get; }
    public IReadOnlyList<Break> Breaks { get; }
    public double Scale { get; }
    public double Width { get; }

    private CompactAxis(double start, double end, double width, double pad, List<(double From, double To)> gaps)
    {
        Width = width;
        var sections = new List<Section>();
        var breaks = new List<Break>();
        double visible = end - start - gaps.Sum(g => Math.Floor(g.To - pad) - Math.Ceiling(g.From + pad));
        Scale = (width - gaps.Count * BreakWidth) / visible;
        double left = 0;
        foreach (var gap in gaps)
        {
            double until = Math.Ceiling(gap.From + pad);
            double right = left + (until - start) * Scale;
            sections.Add(new(start, until, left, right));
            breaks.Add(new(right, right + BreakWidth, gap.From, gap.To));
            start = Math.Floor(gap.To - pad);
            left = right + BreakWidth;
        }
        sections.Add(new(start, end, left, width));
        Sections = sections;
        Breaks = breaks;
    }

    // Both callers supply non-overlapping positive runs in chronological order.
    public static CompactAxis Create(double end, double viewport, IEnumerable<(double Start, double End)> runs,
        double threshold, bool compact = true, double zoom = 1)
    {
        end = Math.Max(1, end);
        double width = Math.Max(1, viewport) * zoom;
        if (!compact) return new(0, end, width, 0, []);
        var gaps = new List<(double From, double To)>();
        double first = end, last = 0, occupied = 0;
        foreach (var (a,b) in runs)
        {
            if (b <= a) continue;
            if (last > 0 && a - last > threshold) gaps.Add((last, a));
            occupied += b - a;
            first = Math.Min(first, a);
            last = b;
        }
        if (occupied <= 0 || occupied > end * .7) return new(0, end, width, 0, []);
        int limit = Math.Clamp((int)(viewport / 110) - 1, 0, 8);
        var chosen = gaps.OrderByDescending(g => g.To - g.From).Take(limit).OrderBy(g => g.From).ToList();
        double pad = Math.Clamp(Math.Ceiling(occupied * .05 / (chosen.Count + 1)), 1, threshold / 15);
        return new(Math.Max(0, Math.Floor(first - pad)), Math.Min(end, Math.Ceiling(last + pad)), width, pad, chosen);
    }

    public double? Pixel(double time)
    {
        foreach (var part in Sections)
            if (time >= part.Start && time <= part.End)
                return time == part.End ? part.Right : part.Left + (time - part.Start) * Scale;
        return null;
    }

    public double? Time(double pixel)
    {
        foreach (var part in Sections)
            if (pixel >= part.Left && pixel <= part.Right)
                return pixel == part.Right ? part.End : part.Start + (pixel - part.Left) / Scale;
        return null;
    }

    public Break? BreakAt(double pixel)
    {
        foreach (var gap in Breaks)
            if (gap.Left < pixel && pixel < gap.Right) return gap;
        return null;
    }

    public long Step(long? current, int direction)
    {
        if (current is null) return (long)Sections[0].Start;
        long target = current.Value + direction;
        double previous = Sections[0].Start;
        foreach (var part in Sections)
        {
            if (target < part.Start) return (long)(direction > 0 ? part.Start : previous);
            if (target <= part.End) return target;
            previous = part.End;
        }
        return (long)previous;
    }
}
