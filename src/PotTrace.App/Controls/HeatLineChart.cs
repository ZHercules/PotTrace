using System.Globalization;
using System.Windows;
using System.Windows.Automation.Peers;
using System.Windows.Input;
using System.Windows.Media;
using PotTrace.App.ViewModels;
using PotTrace.Core;
using Brush=System.Windows.Media.Brush;
using Brushes=System.Windows.Media.Brushes;
using Pen=System.Windows.Media.Pen;
using Point=System.Windows.Point;

namespace PotTrace.App.Controls;

public sealed class HeatLineChart:FrameworkElement
{
    private HeatSeries series=new([]);
    private StreamGeometry? line;
    private CompactAxis axis = CompactAxis.Create(1, 1, [], 60);
    private bool compact;
    public event Action? FullRequested;
    protected override AutomationPeer OnCreateAutomationPeer() => new FrameworkElementAutomationPeer(this);

    public void SetCompact(bool value)
    {
        compact = value;
        RebuildAxis();
        SetSelection(null);
    }

    private void RebuildAxis()
    {
        axis = CompactAxis.Create(series.EndSecond, Plot.Width,
            series.Intervals.Where(i => i.Count > 0).Select(i => (i.StartMs / 1000d, i.EndMs / 1000d)), 60, compact);
        line = null;
        ToolTip = null;
        InvalidateVisual();
    }
    private long? selected;
    public long? SelectedSecond => selected;
    public event Action<long?>? PositionChanged;
    private Rect Plot=>new(30,16,Math.Max(1,ActualWidth-42),Math.Max(1,ActualHeight-42));

    public HeatLineChart()
    {
        Focusable=true;
        MouseMove+=(_,args)=>
        {
            var plot=Plot;
            var position=args.GetPosition(this);
            double pixel = position.X - plot.Left;
            ToolTip = plot.Contains(position) && axis.BreakAt(pixel) is {} gap ? TimeAxisDrawing.Describe(gap) : null;
            SetSelection(plot.Contains(position) && axis.Time(pixel) is double seconds ? (long)Math.Round(seconds) : null);
        };
        MouseLeave+=(_,_)=>SetSelection(null);
        MouseLeftButtonDown+=(_,args)=>
        {
            Focus();
            var p = args.GetPosition(this);
            if (Plot.Contains(p) && axis.BreakAt(p.X - Plot.Left) != null) FullRequested?.Invoke();
        };
        LostKeyboardFocus+=(_,_)=>SetSelection(null);
        KeyDown+=(_,args)=>
        {
            if(args.Key is not (Key.Left or Key.Right)||series.Points.Count==0)return;
            SetSelection(axis.Step(selected, args.Key == Key.Left ? -1 : 1));
            args.Handled=true;
        };
    }

    protected override void OnRenderSizeChanged(SizeChangedInfo info)
    {
        base.OnRenderSizeChanged(info);
        RebuildAxis();
    }

    public void SetHeat(IReadOnlyList<HeatInterval> intervals)
        => SetSeries(new HeatSeries(intervals));

    public void SetSeries(HeatSeries value)
    {
        series=value;
        RebuildAxis();
        if(selected is long s && (axis.Pixel(s) is null || series.Points.Count==0))selected=null;
    }

    public void HighlightSecond(long? second) => SetSelection(second, false);

    private void SetSelection(long? second, bool notify=true)
    {
        if(selected==second)return;
        selected=second;
        InvalidateVisual();
        if(notify)PositionChanged?.Invoke(second);
    }

    private Point Position(Rect plot,long second,int count)=>new(
        plot.Left + axis.Pixel(second)!.Value,
        plot.Bottom-plot.Height*count/Math.Max(1,series.Peak));

    private StreamGeometry BuildLine(Rect plot)
    {
        var geometry=new StreamGeometry();
        using(var context=geometry.Open())
        {
            foreach (var section in axis.Sections)
            {
                long start = (long)section.Start, end = (long)section.End;
                var previous = Position(plot, start, series.CountAt(start));
                context.BeginFigure(previous, false, false);
                void Add(long second, int count)
                {
                    var current = Position(plot, second, count);
                    if (current.Y == previous.Y)
                        context.LineTo(current, true, false);
                    else
                    {
                        double mid = (previous.X + current.X) / 2;
                        context.BezierTo(new(mid, previous.Y), new(mid, current.Y), current, true, true);
                    }
                    previous = current;
                }
                int i = ViewingSummaryModel.First(series.Points.Count, j => series.Points[j].Second > start);
                for (; i < series.Points.Count && series.Points[i].Second < end; i++)
                    Add(series.Points[i].Second, series.Points[i].Count);
                Add(end, series.CountAt(end));
            }
        }
        geometry.Freeze();
        return geometry;
    }

    protected override void OnRender(DrawingContext dc)
    {
        var panel=Theme("PanelBrush");
        var muted=Theme("MutedBrush");
        var accent=Theme("AccentBrush");
        var plot=Plot;
        dc.DrawRectangle(panel,null,new Rect(RenderSize));
        if(series.Points.Count==0)
        {
            dc.DrawText(Label(L.T("暂无有效片段"),muted),new Point(plot.Left,plot.Top));
            return;
        }
        var grid = new Pen(Theme("BorderBrush"), 1);
        int peak = Math.Max(1, series.Peak);
        int divisions = Math.Min(peak, Math.Max(1, (int)(plot.Height / 23)));
        for (int i = 0; i <= divisions; i++)
        {
            int n = (int)Math.Round((double)i * peak / divisions);
            double y = plot.Bottom - plot.Height * n / peak;
            foreach (var section in axis.Sections)
                dc.DrawLine(grid, new(plot.Left + section.Left, y), new(plot.Left + section.Right, y));
            var label = Label(n.ToString(), muted);
            dc.DrawText(label, new(Math.Max(0, plot.Left - label.Width - 6), y - label.Height / 2));
        }
        dc.DrawGeometry(null,new Pen(accent,2),line??=BuildLine(plot));
        TimeAxisDrawing.Draw(dc, axis, plot.Left, plot.Left, plot.Right, plot.Bottom+4,
            (plot.Top+plot.Bottom)/2, muted, VisualTreeHelper.GetDpi(this).PixelsPerDip, clock:false);
        if (selected is not {} second || axis.Pixel(second) is null) return;
        int count=series.CountAt(second);
        var point=Position(plot,second,count);
        var marker=new Pen(accent,1);
        dc.DrawLine(marker,new Point(point.X,plot.Top-4),new Point(point.X,plot.Bottom+2));
        dc.DrawEllipse(accent,new Pen(panel,1.5),point,4,4);
        var value=Label(L.F($"{Clock(second)}\n{count} 次"),Theme("TextBrush"));
        double width=value.Width+16,height=value.Height+8;
        double left=point.X+10+width<=ActualWidth?point.X+10:Math.Max(0,point.X-width-10);
        double top=Math.Clamp(point.Y-height/2,0,Math.Max(0,plot.Bottom-height));
        dc.DrawRoundedRectangle(panel,new Pen(Theme("BorderBrush"),1),new Rect(left,top,width,height),4,4);
        dc.DrawText(value,new Point(left+8,top+4));
    }

    private Brush Theme(string key)=>TryFindResource(key) as Brush??Brushes.Gray;
    private FormattedText Label(string value,Brush brush)=>new(value,CultureInfo.CurrentCulture,
        System.Windows.FlowDirection.LeftToRight,new Typeface("Microsoft YaHei UI"),12,brush,VisualTreeHelper.GetDpi(this).PixelsPerDip);
    private static string Clock(long second)=>$"{second/3600:00}:{second/60%60:00}:{second%60:00}";
}
