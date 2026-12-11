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

namespace PotTrace.App.Controls;

public sealed class ViewingSummaryTimeline : FrameworkElement
{
    private const double AxisHeight = 26, RowHeight = 38, DayMs = 86400000;
    private static readonly Typeface Font = new("Microsoft YaHei UI");
    private IReadOnlyList<SummaryDateRow> rows = [];
    private int focusRow, focusSpan = -1;
    private double focusFraction;
    private Guid? linkedGroup;
    private long? linkedMedia;
    private double zoom = 1;
    private string? tip;
    private double PlotLeft => Math.Min(112, Math.Floor(ActualWidth * .3));
    private double PlotWidth => Math.Max(1, ActualWidth - PlotLeft - 8);
    public int VisibleRows => Math.Max(1, (int)Math.Floor((ActualHeight - AxisHeight) / RowHeight));
    public int MaxRow => Math.Max(0, rows.Count - VisibleRows);
    public int FirstRow { get; private set; }
    public double StartMs { get; private set; }
    public double WindowMs => DayMs / zoom;
    public double MaxStart => DayMs - WindowMs;
    public event Action? ViewportChanged;
    public event Action<Guid?, long?>? PositionChanged;
    public event Action<Guid, Guid>? SegmentSelected;
    protected override AutomationPeer OnCreateAutomationPeer() => new FrameworkElementAutomationPeer(this);

    public ViewingSummaryTimeline()
    {
        Focusable = true;
        ClipToBounds = true;
        SizeChanged += (_, _) => SetViewport(FirstRow, StartMs);
        MouseMove += (_, e) => Hit(e.GetPosition(this));
        MouseLeave += (_, _) => ClearHover();
        LostKeyboardFocus += (_, _) => { if (!IsMouseOver) ClearHover(); };
        MouseLeftButtonDown += (_, e) => {
            Focus();
            if (Hit(e.GetPosition(this))) OpenSelection();
        };
        MouseWheel += (_, e) => {
            if ((Keyboard.Modifiers & ModifierKeys.Shift) != 0)
                SetViewport(FirstRow, StartMs - Math.Sign(e.Delta) * WindowMs / 6);
            else SetViewport(FirstRow - Math.Sign(e.Delta) * 3, StartMs);
            e.Handled = true;
        };
        KeyDown += Navigate;
    }

    public void SetRows(IReadOnlyList<SummaryDateRow> value)
    {
        var oldRow = rows.Count > FirstRow ? rows[FirstRow] : null;
        int lane = oldRow == null ? 0 : FirstRow - ViewingSummaryModel.First(rows.Count, i => rows[i].Date <= oldRow.Date);
        var oldFocus = Current();
        DateOnly? focusDate = focusRow >= 0 && focusRow < rows.Count ? rows[focusRow].Date : null;
        rows = value;
        int first = oldRow is null ? 0 : ViewingSummaryModel.First(rows.Count, i => rows[i].Date <= oldRow.Date);
        if (oldRow != null && first + lane < rows.Count && rows[first + lane].Date == oldRow.Date) first += lane;
        focusSpan = -1;
        focusRow = -1;
        if (oldFocus != null && focusDate.HasValue)
        {
            int i = ViewingSummaryModel.First(rows.Count, i => rows[i].Date <= focusDate.Value);
            for (; i < rows.Count && rows[i].Date == focusDate.Value; i++)
            {
                var spans = rows[i].Spans;
                int j = ViewingSummaryModel.First(spans.Count, j => spans[j].End > oldFocus.Start);
                if (j < spans.Count && spans[j].Segment.SegmentId == oldFocus.Segment.SegmentId)
                { focusRow = i; focusSpan = j; break; }
            }
        }
        if (focusSpan >= 0) SelectSpan(focusRow, focusSpan, focusFraction, keyboardTip);
        else if (oldFocus != null) ClearHover();
        SetViewport(first, StartMs);
    }

    public void SetZoom(double value)
    {
        var center = StartMs + WindowMs / 2;
        zoom = Math.Max(1, value);
        SetViewport(FirstRow, center - WindowMs / 2);
    }

    public void SetViewport(int row, double start)
    {
        FirstRow = Math.Clamp(row, 0, MaxRow);
        StartMs = Math.Clamp(start, 0, MaxStart);
        InvalidateVisual();
        ViewportChanged?.Invoke();
    }

    public void Locate()
    {
        for (int i = FirstRow; i < rows.Count; i++)
        {
            if (rows[i].Spans.Count == 0) continue;
            FocusSpan(i, 0);
            return;
        }
    }

    public void Highlight(Guid? group, long? media)
    {
        if ((linkedGroup, linkedMedia) == (group, media)) return;
        (linkedGroup, linkedMedia) = (group, media);
        InvalidateVisual();
    }

    private SummarySpan? Current() => focusRow >= 0 && focusRow < rows.Count &&
        focusSpan >= 0 && focusSpan < rows[focusRow].Spans.Count ? rows[focusRow].Spans[focusSpan] : null;

    private void OpenSelection()
    {
        if (Current() is {} span) SegmentSelected?.Invoke(span.Segment.SessionId, span.Segment.SegmentId);
    }

    private void ClearHover()
    {
        focusSpan = -1;
        tip = null;
        ToolTip = null;
        AutomationProperties.SetItemStatus(this, "");
        PositionChanged?.Invoke(null, null);
        InvalidateVisual();
    }

    private void SelectSpan(int row, int index, double fraction, bool keyboard)
    {
        (focusRow, focusSpan) = (row, index);
        focusFraction = fraction;
        var span = rows[row].Spans[index];
        string content = Describe(rows[row].Date, span);
        if (content != tip)
        {
            tip = content;
            ToolTip = content;
            AutomationProperties.SetItemStatus(this, content);
        }
        keyboardTip = keyboard;
        PositionChanged?.Invoke(span.GroupId, span.MediaAt(fraction));
        InvalidateVisual();
    }
    private bool keyboardTip;

    private static string Describe(DateOnly date, SummarySpan s)
    {
        var offset = $"UTC{(s.Offset < TimeSpan.Zero ? "−" : "+")}{s.Offset.Duration():hh\\:mm}";
        string position = s.MediaStart is {} from && s.MediaEnd is {} to
            ? $"影片 {Clock(from)} — {Clock(to)}（区间位置为估算）" : "影片区间未知";
        return $"{date:yyyy-MM-dd}   {Clock(s.Start.TotalMilliseconds)} — {Clock(s.End.TotalMilliseconds)}   {offset}"
            + (s.UtcFallback ? "（时区缺失）" : "") + $"\n{position}   {s.Count?.ToString() ?? "未知"} 次"
            + $"\n原片段实际播放 {s.Segment.PlayedMs/1000d:0.###} 秒\n{s.Path}";
    }

    public static string Clock(double ms)
    {
        long t = (long)Math.Max(0, ms);
        return $"{t/3600000:00}:{t/60000%60:00}:{t/1000%60:00}.{t%1000:000}";
    }

    private bool Hit(Point p)
    {
        int row = FirstRow + (int)Math.Floor((p.Y - AxisHeight) / RowHeight);
        double within = (p.Y - AxisHeight) % RowHeight;
        if (p.X < PlotLeft || p.X > PlotLeft + PlotWidth || p.Y < AxisHeight || within < 6 || within > 32 ||
            row < 0 || row >= rows.Count) { if (focusSpan >= 0) ClearHover(); return false; }
        var spans = rows[row].Spans;
        double ms = StartMs + WindowMs * (p.X - PlotLeft) / PlotWidth;
        double tolerance = 3 * WindowMs / PlotWidth;
        int i = ViewingSummaryModel.First(spans.Count, j => spans[j].End.TotalMilliseconds > ms);
        if (i >= spans.Count || spans[i].Start.TotalMilliseconds > ms)
        {
            double ahead = i < spans.Count ? spans[i].Start.TotalMilliseconds - ms : double.PositiveInfinity;
            double behind = i > 0 ? ms - spans[i-1].End.TotalMilliseconds : double.PositiveInfinity;
            if (Math.Min(ahead, behind) > tolerance) { if (focusSpan >= 0) ClearHover(); return false; }
            if (behind < ahead) i--;
        }
        var span = spans[i];
        SelectSpan(row, i, (ms - span.Start.TotalMilliseconds) / (span.End - span.Start).TotalMilliseconds, false);
        return true;
    }

    private void FocusSpan(int row, int index)
    {
        var span = rows[row].Spans[index];
        double ms = span.Start.TotalMilliseconds;
        SetViewport(Math.Clamp(FirstRow, Math.Max(0, row - VisibleRows + 1), row),
            ms < StartMs || ms >= StartMs + WindowMs ? ms - WindowMs / 4 : StartMs);
        SelectSpan(row, index, 0, true);
    }

    private void Navigate(object sender, System.Windows.Input.KeyEventArgs e)
    {
        if (e.Key == Key.Enter) { OpenSelection(); e.Handled = true; return; }
        if (e.Key is not (Key.Up or Key.Down or Key.Left or Key.Right) || rows.Count == 0) return;
        bool forward = e.Key is Key.Down or Key.Right;
        int step = forward ? 1 : -1;
        int row = Current() == null ? FirstRow : focusRow;
        int index = Current() == null ? 0 : focusSpan + step;
        if (Current() != null && (e.Key is Key.Up or Key.Down || index < 0 || index >= rows[row].Spans.Count))
        { row += step; index = forward ? 0 : int.MaxValue; }
        while (row >= 0 && row < rows.Count && rows[row].Spans.Count == 0) row += step;
        if (row >= 0 && row < rows.Count) FocusSpan(row, Math.Min(index, rows[row].Spans.Count - 1));
        e.Handled = true;
    }

    private Brush Theme(string key) => TryFindResource(key) as Brush ?? Brushes.Gray;
    private FormattedText Text(string value, Brush brush, double size = 11) => new(value, CultureInfo.CurrentCulture,
        System.Windows.FlowDirection.LeftToRight, Font, size, brush, VisualTreeHelper.GetDpi(this).PixelsPerDip);
    private double X(double ms) => PlotLeft + (ms - StartMs) / WindowMs * PlotWidth;

    protected override void OnRender(DrawingContext dc)
    {
        var accent = Theme("AccentBrush");
        var muted = Theme("MutedBrush");
        var panel = Theme("PanelBrush");
        var edge = new Pen(Theme("BorderBrush"), 1);
        var outline = new Pen(Theme("TextBrush"), 1);
        dc.DrawRectangle(panel, null, new Rect(RenderSize));
        if (rows.Count == 0 || ActualWidth < 12 || ActualHeight <= AxisHeight) return;
        double[] steps = [1,2,5,10,15,30,60,120,180,240,360,720,1440];
        double tickMs = 60000 * steps.First(s => s * 60000 >= WindowMs / Math.Max(1, PlotWidth / 56));
        for (double t = Math.Ceiling(StartMs / tickMs) * tickMs; t <= StartMs + WindowMs; t += tickMs)
        {
            var label = Text($"{(long)t/3600000:00}:{(long)t/60000%60:00}", muted);
            dc.DrawText(label, new Point(Math.Clamp(X(t) - label.Width/2, PlotLeft,
                Math.Max(PlotLeft, ActualWidth - label.Width)), 3));
        }
        for (int r = FirstRow; r < Math.Min(rows.Count, FirstRow + VisibleRows + 1); r++)
        {
            var row = rows[r];
            double y = AxisHeight + (r - FirstRow) * RowHeight;
            dc.DrawLine(edge, new(0,y), new(ActualWidth,y));
            dc.DrawText(Text(row.Date.ToString("yyyy-MM-dd"), Theme("TextBrush")), new(0, y + 3));
            string note = row.Continuation ? "前日会话延续" : row.Note.Contains("UTC") ? "UTC（时区缺失）" : "";
            if (note.Length > 0) dc.DrawText(Text(note, muted, 10), new(0, y + 19));
            if (row.Spans.Count == 0)
            { dc.DrawText(Text(row.Note, muted), new(PlotLeft, y + 9)); continue; }
            var track = new Rect(PlotLeft, y + 9, PlotWidth, 18);
            DrawTrack(dc, r, track, accent, outline);
        }
        if (keyboardTip && tip != null && IsKeyboardFocusWithin)
        {
            var text = Text(tip, Theme("TextBrush"));
            text.MaxTextWidth = Math.Max(1, ActualWidth - 18);
            text.Trimming = TextTrimming.CharacterEllipsis;
            var bounds = new Rect(3, Math.Max(0, ActualHeight - text.Height - 10),
                Math.Min(ActualWidth, text.Width + 14), text.Height + 8);
            dc.DrawRoundedRectangle(panel, edge, bounds, 3, 3);
            dc.DrawText(text, new(bounds.Left + 5, bounds.Top + 3));
        }
    }

    private void DrawTrack(DrawingContext dc, int row, Rect track, Brush accent, Pen outline)
    {
        void Fill(double from, double to, int? count)
        {
            if (to <= from) return;
            var bounds = new Rect(from, track.Top, to-from, track.Height);
            if (count.HasValue)
            {
                dc.PushOpacity(ViewingSummaryModel.Opacity(count.Value));
                dc.DrawRectangle(accent, null, bounds);
                dc.Pop();
            }
            else
            {
                dc.PushClip(new RectangleGeometry(bounds));
                var pen = new Pen(accent, 1.5);
                for (double x = from - track.Height; x < to; x += 5)
                    dc.DrawLine(pen, new(x,track.Bottom), new(x + track.Height,track.Top));
                dc.Pop();
            }
        }
        double cursor = track.Left;
        var spans = rows[row].Spans;
        int start = ViewingSummaryModel.First(spans.Count, i => spans[i].End.TotalMilliseconds > StartMs);
        for (int i = start; i < spans.Count; i++)
        {
            var span = spans[i];
            double left = Math.Max(track.Left, X(span.Start.TotalMilliseconds));
            if (left >= track.Right) break;
            double right = Math.Min(track.Right, X(span.End.TotalMilliseconds));
            Fill(cursor, left, 0);
            Fill(left, right, span.Count);
            if (right - left < 2)
            {
                // A separate tick supplies a visible target at full-day scale without extending the fill.
                dc.DrawLine(new Pen(accent, 2), new(left,track.Bottom+1), new(left,track.Bottom+4));
            }
            if (row == focusRow && focusSpan == i || linkedGroup == span.GroupId &&
                linkedMedia >= span.MediaStart && linkedMedia < span.MediaEnd)
                dc.DrawRectangle(null, outline, new Rect(left, track.Top, Math.Max(1, right-left), track.Height));
            cursor = right;
        }
        Fill(cursor, track.Right, 0);
    }
}
