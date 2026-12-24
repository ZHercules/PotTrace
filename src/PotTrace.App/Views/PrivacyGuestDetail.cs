namespace PotTrace.App.Views;

using PotTrace.App.ViewModels;
using PotTrace.Core;
using PotTrace.Storage;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Data;

public sealed partial class PrivacyWindow
{
    private sealed class GuestLine(int number,PrivacyPlayback playback,bool showDate)
    {
        // Transient chart selection only. No lookup against the owner's database.
        internal Guid Id { get; } = Guid.NewGuid();
        internal PrivacyPlayback Playback => playback;
        public int Number => number;
        public string Date => showDate ? playback.Day?.ToString("yyyy-MM-dd") ?? "" : "";
        public string Played => TimeText(playback.PlayedMs);
    }

    internal static UIElement GuestDetail(PrivacyMovie movie, PrivacyLayout layout) => GuestDetail(movie,layout,new());

    private static UIElement GuestDetail(PrivacyMovie movie,PrivacyLayout layout,ListState state)
    {
        var tabs=new TabControl();
        var summary=new TabItem {Header=L.T("观看汇总")};
        var sessions=new TabItem {Header=L.T("观看会话")};
        tabs.Items.Add(summary);
        tabs.Items.Add(sessions);
        tabs.SelectedIndex=state.DetailTab;
        tabs.SelectionChanged+=(_,e)=>{ if (e.Source==tabs) state.DetailTab=tabs.SelectedIndex; };
        var title=DetailTitle(movie.Name);
        if (movie.Details is not { Length:>0 } rows || movie.Count==null || movie.PlayedMs==null ||
            !layout.Count || !layout.Played)
        {
            summary.Content=Scroll(Summary(movie,layout));
            sessions.Content=Note("暂无可显示的记录");
            return Layout(tabs,Gap(title,bottom:6));
        }

        bool dates=layout.Last && movie.Last!=null;
        bool clock=dates && rows.All(r=>r.Day!=null && r.Clock!=null);
        var lines=rows.Select((row,i)=>new GuestLine(i+1,row,dates)).ToArray();
        var table=Table("观看会话");
        table.Margin=new Thickness(0,0,4,0);
        table.RowHeight=32;
        Column(table,"序号","Number",60);
        if (dates) Column(table,"打开日期","Date",114);
        Column(table,"实际播放","Played");
        table.ItemsSource=new ListCollectionView(lines);
        void Show(ViewingSummary view, GuestLine[] selection)
        {
            var parts=selection.SelectMany(row=>row.Playback.Heat)
                .Select(h=>new HeatInterval(Guid.Empty,h.StartMs,h.EndMs,h.Count));
            var heat=HeatmapBuilder.Combine(parts);
            var visits=new List<SummaryDateRow>();
            if (clock)
            {
                foreach (var line in selection)
                foreach (var slice in line.Playback.Clock!)
                {
                    var from=TimeSpan.FromMilliseconds(slice.StartMs);
                    var to=TimeSpan.FromMilliseconds(slice.EndMs);
                    var duration=slice.EndMs-slice.StartMs;
                    // These are authorized wall-clock slices. Use local sequence
                    // identities only to support navigation within this public view.
                    var segment=new SegmentRecord(Guid.NewGuid(),line.Id,Guid.Empty,0,default,default,
                        slice.MediaStartMs??-1,slice.MediaEndMs??-1,duration,null,"");
                    var span=new SummarySpan(segment,"",Guid.Empty,from,to,TimeSpan.Zero,false,
                        slice.MediaStartMs,slice.MediaEndMs,null);
                    visits.Add(new(slice.Day,false,"",[span]));
                }
            }
            var played=selection.Sum(line=>line.Playback.PlayedMs);
            var model=new ViewingSummaryModel(selection.Length,played,0,"",visits,[new(Guid.Empty,"",heat)]);
            string? totals=null;
            if (selection==lines)
            {
                totals=L.F($"实际播放 {TimeText(played)}    有效打开 {selection.Length} 次");
                if (dates) totals+="    "+L.T("最近观看")+"  "+selection.Max(x=>x.Playback.Day)?.ToString("yyyy-MM-dd");
            }
            view.SetGuest(model,totals,clock);
        }
        var overview=new ViewingSummary();
        Show(overview,lines);
        summary.Content=overview;
        overview.SegmentSelected+=(id,_)=>
        {
            var target=lines.FirstOrDefault(x=>x.Id==id);
            if (target==null) return;
            table.SelectedItem=target;
            tabs.SelectedIndex=1;
            table.ScrollIntoView(target);
        };

        // The table scrolls with the charts on short screens. Keeping one chart
        // instance also preserves the selected display modes when changing rows.
        ViewingSummary? chart=null;
        GuestLine? drawn=null;
        void Draw()
        {
            if (tabs.SelectedIndex!=1 || table.SelectedItem is not GuestLine line || line==drawn) return;
            if (chart==null)
            {
                chart=new ViewingSummary();
                // Leave room for the time axis even on a short, scaled desktop.
                table.MaxHeight=134;
                chart.SizeChanged+=(_,e)=>
                {
                    if (e.HeightChanged)
                        table.MaxHeight=e.NewSize.Height switch { < 350 => 70, < 510 => 102, _ => 134 };
                };
                chart.AttachSessions(table);
                sessions.Content=chart;
            }
            else chart.Clear();
            drawn=line;
            Show(chart,[line]);
        }
        table.SelectionChanged+=(_,_)=>Draw();
        tabs.SelectionChanged+=(_,e)=>{ if (e.Source==tabs) Draw(); };
        table.SelectedIndex=0;
        return Layout(tabs,Gap(title,bottom:6));
    }
}
