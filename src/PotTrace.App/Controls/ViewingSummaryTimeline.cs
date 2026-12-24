using System.Globalization;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Automation.Peers;
using System.Windows.Input;
using System.Windows.Media;
using PotTrace.App.ViewModels;
using Brush = System.Windows.Media.Brush;
using Brushes = System.Windows.Media.Brushes;
using Pen = System.Windows.Media.Pen;
using Point = System.Windows.Point;
using ContextMenu = System.Windows.Controls.ContextMenu;
using MenuItem = System.Windows.Controls.MenuItem;

namespace PotTrace.App.Controls;

public sealed class ViewingSummaryTimeline : FrameworkElement
{
    private const double Left = 12, TrackTop = 27, TrackHeight = 32;
    private ClockOverlay overlay = new([]);
    private int focus = -1;
    private double clockMs, zoom = 1;
    private Guid? linkedGroup;
    private long? linkedMedia;
    private string? keyboardTip;
    private double PlotWidth => Math.Max(1, ActualWidth - 2 * Left);
    private CompactAxis axis = CompactAxis.Create(86400, 1, [], 900);
    private bool compact;
    internal bool OwnerOnly { get; set; }
    public double Offset { get; private set; }
    public double ViewportWidth => PlotWidth;
    public double MaxStart => Math.Max(0, axis.Width - PlotWidth);
    public event Action? FullRequested;
    public void SetCompact(bool value)
    {
        compact = value;
        zoom = 1;
        ClearFocus();
        RebuildAxis(0);
    }

    private void RebuildAxis(double fraction)
    {
        axis = CompactAxis.Create(86400, PlotWidth,
            overlay.Bands.Select(b => (b.Start.TotalSeconds, b.End.TotalSeconds)), 900, compact, zoom);
        SetViewport(fraction * axis.Width);
    }
    public event Action? ViewportChanged;
    public event Action<Guid?, long?>? PositionChanged;
    public event Action<Guid, Guid>? SegmentSelected;

    protected override AutomationPeer OnCreateAutomationPeer() => new FrameworkElementAutomationPeer(this);

    public ViewingSummaryTimeline()
    {
        Focusable = true;
        ClipToBounds = true;
        MouseMove += (_, e) => Hit(e.GetPosition(this));
        MouseLeave += (_, _) => ClearFocus();
        LostKeyboardFocus += (_, _) => { if (!IsMouseOver) ClearFocus(); };
        MouseLeftButtonDown += (_, e) => {
            Focus();
            var p = e.GetPosition(this);
            if (GapAt(p) != null) FullRequested?.Invoke();
            else if (Hit(p)) OpenAtClock();
        };
        MouseWheel += (_, e) => {
            if (MaxStart <= 0) return;
            SetViewport(Offset - Math.Sign(e.Delta) * PlotWidth / 6);
            e.Handled = true;
        };
        KeyDown += Navigate;
    }

    protected override void OnRenderSizeChanged(SizeChangedInfo info)
    {
        base.OnRenderSizeChanged(info);
        if (info.WidthChanged) RebuildAxis(Offset / axis.Width);
    }

    public void SetOverlay(ClockOverlay value)
    {
        var old = focus >= 0 ? overlay.Visits[focus] : null;
        overlay = value;
        focus = -1;
        if (old != null)
        {
            foreach (int i in overlay.VisitsAt(TimeSpan.FromMilliseconds(clockMs)))
            {
                var visit = overlay.Visits[i];
                if (visit.First.Segment.SegmentId != old.First.Segment.SegmentId ||
                    visit.Date != old.Date || visit.First.Offset != old.First.Offset) continue;
                SelectVisit(i, clockMs, keyboardTip != null);
                break;
            }
        }
        if (focus < 0) ClearFocus();
        RebuildAxis(Offset / axis.Width);
    }

    public void SetZoom(double value)
    {
        double center = Offset + PlotWidth / 2;
        double anchor = axis.Time(center) ?? axis.BreakAt(center)?.EmptyStart ?? axis.Sections[0].Start;
        zoom = Math.Max(1, value);
        RebuildAxis(0);
        SetViewport((axis.Pixel(anchor) ?? 0) - PlotWidth / 2);
    }

    public void SetViewport(double start)
    {
        Offset = Math.Clamp(start, 0, MaxStart);
        InvalidateVisual();
        ViewportChanged?.Invoke();
    }

    public void Locate()
    {
        if (overlay.Visits.Count > 0) FocusVisit(focus < 0 ? 0 : focus);
    }

    public void Highlight(Guid? group, long? media)
    {
        if ((linkedGroup, linkedMedia) == (group, media)) return;
        (linkedGroup, linkedMedia) = (group, media);
        InvalidateVisual();
    }

    private void ClearFocus()
    {
        focus = -1;
        ToolTip = keyboardTip = null;
        InvalidateMeasure();
        AutomationProperties.SetItemStatus(this, "");
        PositionChanged?.Invoke(null, null);
        InvalidateVisual();
    }

    internal bool LocalClockOnly { get; set; }

    private static string VisitTime(ClockVisit visit) =>
        $"{visit.Date:yyyy-MM-dd}  {Clock(visit.Start.TotalMilliseconds)}–{Clock(visit.End.TotalMilliseconds)}";

    private void SelectVisit(int index, double ms, bool keyboard)
    {
        var visit = overlay.Visits[index];
        focus = index;
        clockMs = Math.Clamp(ms, visit.Start.TotalMilliseconds, Math.BitDecrement(visit.End.TotalMilliseconds));
        var time = TimeSpan.FromTicks(Math.Clamp((long)(clockMs * TimeSpan.TicksPerMillisecond), visit.Start.Ticks, visit.End.Ticks - 1));
        int count = overlay.CountAt(time);
        var media = visit.PositionAt(clockMs);
        var offset = visit.First.Offset;
        string zone = $"UTC{(offset < TimeSpan.Zero ? "−" : "+")}{offset.Duration():hh\\:mm}";
        string position = media.HasValue ? L.F($"影片位置约 {Clock(media.Value)}") : L.T("影片位置未知");
        string tip = L.F($"{VisitTime(visit)}  {zone}{(visit.First.UtcFallback ? L.T("（时区缺失）") : "")}\n此钟点观看 {count} 次 · {position}\n{visit.First.Path}");
        if (LocalClockOnly) tip = VisitTime(visit) + "  " + position;
        ToolTip = tip;
        keyboardTip = keyboard || LocalClockOnly ? tip : null;
        InvalidateMeasure();
        AutomationProperties.SetItemStatus(this, tip);
        PositionChanged?.Invoke(visit.First.GroupId, media);
        InvalidateVisual();
    }

    private CompactAxis.Break? GapAt(Point p) => p.Y >= TrackTop - 3 && p.Y <= TrackTop + TrackHeight + 6
        ? axis.BreakAt(p.X - Left + Offset) : null;

    protected override System.Windows.Size MeasureOverride(System.Windows.Size availableSize) =>
        new(0, TrackTop + TrackHeight + (LocalClockOnly ? 26 : keyboardTip == null ? 10 : 68));

    private bool Hit(Point p)
    {
        if (GapAt(p) is {} gap)
        {
            ClearFocus();
            ToolTip = TimeAxisDrawing.Describe(gap);
            return false;
        }
        if (p.X >= Left && p.X <= Left + PlotWidth && p.Y >= TrackTop - 3 && p.Y <= TrackTop + TrackHeight + 6 &&
            axis.Time(p.X - Left + Offset) is double seconds)
        {
            double ms = seconds * 1000;
            var time = TimeSpan.FromMilliseconds(ms);
            int i = ViewingSummaryModel.First(overlay.Bands.Count, n => overlay.Bands[n].End > time);
            if (i >= overlay.Bands.Count || overlay.Bands[i].Start > time)
            {
                double next = i < overlay.Bands.Count ? overlay.Bands[i].Start.TotalMilliseconds - ms : double.PositiveInfinity;
                double prev = i > 0 ? ms - overlay.Bands[i-1].End.TotalMilliseconds : double.PositiveInfinity;
                if (Math.Min(next, prev) <= 3000 / axis.Scale)
                    time = prev < next ? overlay.Bands[i-1].End - TimeSpan.FromTicks(1) : overlay.Bands[i].Start;
            }
            var matches = overlay.VisitsAt(time);
            if (matches.Count > 0)
            {
                SelectVisit(matches.Contains(focus) ? focus : matches[0], time.TotalMilliseconds, false);
                return true;
            }
        }
        if (focus >= 0 || ToolTip != null) ClearFocus();
        return false;
    }

    private void Open(ClockVisit v) => SegmentSelected?.Invoke(v.First.Segment.SessionId, v.First.Segment.SegmentId);

    private void OpenAtClock()
    {
        var time = TimeSpan.FromTicks((long)(clockMs * TimeSpan.TicksPerMillisecond));
        var matches = overlay.VisitsAt(time);
        // A separate WPF popup would outlive window display protection.
        if (OwnerOnly || matches.Count <= 1) { Open(overlay.Visits[focus]); return; }
        var menu = new ContextMenu { PlacementTarget = this };
        foreach (int i in matches)
        {
            var v = overlay.Visits[i];
            var item = new MenuItem { Header = VisitTime(v), ToolTip = v.First.Path };
            item.Click += (_, _) => Open(v);
            menu.Items.Add(item);
        }
        menu.IsOpen = true;
    }

    private void FocusVisit(int index)
    {
        var visit = overlay.Visits[index];
        double start = axis.Pixel(visit.Start.TotalSeconds) ?? 0;
        if (start < Offset || start >= Offset + PlotWidth) SetViewport(start - PlotWidth / 4);
        SelectVisit(index, visit.Start.TotalMilliseconds, true);
    }

    private void Navigate(object sender, System.Windows.Input.KeyEventArgs e)
    {
        if (overlay.Visits.Count == 0) return;
        if (e.Key == Key.Enter && focus >= 0) Open(overlay.Visits[focus]);
        else if (e.Key is Key.Right or Key.Down) FocusVisit(Math.Min(focus + 1, overlay.Visits.Count - 1));
        else if (e.Key is Key.Left or Key.Up) FocusVisit(Math.Max(0, focus - 1));
        else return;
        e.Handled = true;
    }

    public static string Clock(double ms)
    {
        long t = (long)Math.Max(0, ms);
        return $"{t/3600000:00}:{t/60000%60:00}:{t/1000%60:00}.{t%1000:000}";
    }

    private Brush Theme(string key) => TryFindResource(key) as Brush ?? Brushes.Gray;
    private FormattedText Text(string value, Brush brush) => new(value, CultureInfo.CurrentCulture,
        System.Windows.FlowDirection.LeftToRight, new Typeface("Microsoft YaHei UI"), 12, brush, VisualTreeHelper.GetDpi(this).PixelsPerDip);
    private double X(TimeSpan time) => Left - Offset + (axis.Pixel(time.TotalSeconds) ?? 0);

    protected override void OnRender(DrawingContext dc)
    {
        var panel = Theme("PanelBrush");
        dc.DrawRectangle(panel, null, new Rect(RenderSize));
        if (ActualWidth < 32 || overlay.Visits.Count == 0) return;
        var accent = Theme("AccentBrush");
        var muted = Theme("MutedBrush");
        TimeAxisDrawing.Draw(dc, axis, Left - Offset, Left, Left + PlotWidth, 3, TrackTop + TrackHeight / 2,
            muted, VisualTreeHelper.GetDpi(this).PixelsPerDip, clock:true);
        double right = Left + PlotWidth;
        void Fill(double from, double to, int count)
        {
            if (to <= from) return;
            dc.PushOpacity(ViewingSummaryModel.Opacity(count));
            dc.DrawRectangle(accent, null, new Rect(from, TrackTop, to - from, TrackHeight));
            dc.Pop();
        }
        foreach (var section in axis.Sections)
        {
            double cursor = Math.Max(Left, Left + section.Left - Offset);
            double end = Math.Min(right, Left + section.Right - Offset);
            if (end <= cursor) continue;
            double from = section.Start + (cursor - Left - section.Left + Offset) / axis.Scale;
            int first = ViewingSummaryModel.First(overlay.Bands.Count, i => overlay.Bands[i].End.TotalSeconds > from);
            for (int i = first; i < overlay.Bands.Count; i++)
            {
                var band = overlay.Bands[i];
                double a = Math.Max(cursor, X(band.Start));
                if (a >= end) break;
                double b = Math.Min(end, X(band.End));
                Fill(cursor, a, 0);
                Fill(a, b, band.Count);
                if (b - a < 2) dc.DrawLine(new Pen(accent, 2), new(a, TrackTop + TrackHeight + 1), new(a, TrackTop + TrackHeight + 4));
                cursor = b;
            }
            Fill(cursor, end, 0);
        }
        var outline = new Pen(Theme("TextBrush"), 1);
        void Mark(TimeSpan start, TimeSpan end)
        {
            double a = Math.Max(Left, X(start)), b = Math.Min(right, X(end));
            if (b > a) dc.DrawRectangle(null, outline, new Rect(a, TrackTop, Math.Max(1,b-a), TrackHeight));
        }
        if (focus >= 0) Mark(overlay.Visits[focus].Start, overlay.Visits[focus].End);
        if (linkedMedia.HasValue && linkedGroup.HasValue)
            foreach (var visit in overlay.Visits.Where(v => v.First.GroupId == linkedGroup))
                foreach (var part in visit.Parts)
                    if (linkedMedia >= part.MediaStart && linkedMedia < part.MediaEnd) Mark(part.Start, part.End);
        if (keyboardTip != null && (IsKeyboardFocusWithin || LocalClockOnly))
        {
            var text = Text(keyboardTip, Theme("TextBrush"));
            text.MaxTextWidth = Math.Max(1, ActualWidth - 8);
            var top = TrackTop + TrackHeight + 5;
            text.MaxTextHeight = Math.Max(1, ActualHeight - top);
            text.Trimming = TextTrimming.CharacterEllipsis;
            dc.DrawText(text, new(3, top));
        }
    }
}
