using System.Globalization;
using System.Windows.Media;
using PotTrace.App.ViewModels;
using Brush = System.Windows.Media.Brush;
using Pen = System.Windows.Media.Pen;

namespace PotTrace.App.Controls;

internal static class TimeAxisDrawing
{
    private static readonly int[] Steps = [1,2,5,10,15,30,60,120,300,600,900,1800,3600,7200,10800,14400,21600,43200,86400];

    private static string Stamp(double seconds, bool shortClock = false)
    {
        long t = (long)Math.Round(seconds);
        return shortClock ? $"{t/3600:00}:{t/60%60:00}" : $"{t/3600:00}:{t/60%60:00}:{t%60:00}";
    }

    public static string Describe(CompactAxis.Break gap) =>
        L.F($"未观看 {ViewingSummaryTimeline.Clock(gap.EmptyStart * 1000)} – {ViewingSummaryTimeline.Clock(gap.EmptyEnd * 1000)}\n") +
        L.F($"间隔 {ViewingSummaryTimeline.Clock((gap.EmptyEnd - gap.EmptyStart) * 1000)} · 点击展开完整范围");

    public static void Draw(DrawingContext dc, CompactAxis axis, double origin, double left, double right,
        double labelY, double breakY, Brush muted, double dpi, bool clock)
    {
        bool shortClock = clock && axis.Scale * 60 < 52;
        double spacing = shortClock ? 52 : 70;
        double step = Steps.FirstOrDefault(n => n * axis.Scale >= spacing, Steps[^1]);
        double last = left - 5;
        var face = new Typeface("Microsoft YaHei UI");
        void Label(double seconds, double x, double anchor)
        {
            var label = new FormattedText(Stamp(seconds, shortClock), CultureInfo.CurrentCulture,
                System.Windows.FlowDirection.LeftToRight, face, 12.5, muted, dpi);
            double at = Math.Clamp(x - label.Width * anchor, left, Math.Max(left, right - label.Width));
            if (at < last + 4 || at + label.Width > right + .01) return;
            dc.DrawText(label, new(at, labelY));
            last = at + label.Width;
        }
        foreach (var part in axis.Sections)
        {
            double a = Math.Max(left, origin + part.Left);
            double b = Math.Min(right, origin + part.Right);
            if (b <= a) continue;
            double start = part.Start + (a - origin - part.Left) / axis.Scale;
            double end = part.End - (origin + part.Right - b) / axis.Scale;
            Label(start, a, 0);
            for (double t = Math.Ceiling(start / step) * step; t < end; t += step)
            {
                double x = a + (t - start) * axis.Scale;
                if (x + spacing * 1.45 < b) Label(t, x, .5);
            }
            Label(end, b, 1);
        }
        var pen = new Pen(muted, 1.6);
        foreach (var gap in axis.Breaks)
        {
            double x = origin + (gap.Left + gap.Right) / 2;
            if (x < left || x > right) continue;
            dc.DrawLine(pen, new(x-5,breakY+6), new(x-1,breakY-6));
            dc.DrawLine(pen, new(x+1,breakY+6), new(x+5,breakY-6));
        }
    }
}
