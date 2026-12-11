using System.Globalization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Data;
using PotTrace.App.Controls;
using PotTrace.App.ViewModels;
using PotTrace.Core;
using PotTrace.Storage;

namespace PotTrace.App.Views;

public sealed class ViewingSummaryClock : IValueConverter
{
    public static ViewingSummaryClock Instance { get; } = new();
    public object Convert(object value, Type targetType, object parameter, CultureInfo culture) =>
        value is long ms ? ViewingSummaryTimeline.Clock(ms) : "";
    public object ConvertBack(object value, Type targetType, object parameter, CultureInfo culture) =>
        throw new NotSupportedException();
}

public partial class ViewingSummary : System.Windows.Controls.UserControl
{
    private CancellationTokenSource? pending;
    internal bool IsBuilding => pending != null;
    private bool applying, updatingBars;
    private IReadOnlyDictionary<Guid, SummaryHeatGroup> groups = new Dictionary<Guid, SummaryHeatGroup>();
    private SummaryHeatGroup? shown;
    private static readonly HeatSeries EmptySeries = new([]);
    private (string? Movie, Guid? Source)? scope;
    public event Action<Guid, Guid>? SegmentSelected;

    public ViewingSummary()
    {
        InitializeComponent();
        Timeline.ViewportChanged += UpdateBars;
        Timeline.PositionChanged += TimelinePositionChanged;
        Timeline.SegmentSelected += (session, segment) => SegmentSelected?.Invoke(session, segment);
        Chart.PositionChanged += second => Timeline.Highlight(shown?.Id, second * 1000);
        Clear();
    }

    public async void SetSnapshot(HistorySnapshot snapshot, string title, Guid? sourceId)
    {
        var key = (snapshot.Sources.FirstOrDefault()?.MovieKey, sourceId);
        if (scope != key) Clear();
        scope = key;
        pending?.Cancel();
        using var request = new CancellationTokenSource();
        pending = request;
        MovieTitle.Text = title;
        MovieTitle.ToolTip = title;
        if (Totals.Text.Length == 0)
        {
            Notice.Visibility = Visibility.Visible;
            Notice.Text = "正在汇总观看记录…";
        }
        try
        {
            var model = await Task.Run(() => ViewingSummaryModel.Build(snapshot.Sources, snapshot.Sessions,
                snapshot.Segments, snapshot.Timeline, sourceId, request.Token), request.Token);
            if (pending == request) Show(model);
        }
        catch (OperationCanceledException) when (request.IsCancellationRequested) { }
        catch (Exception ex)
        {
            if (pending == request)
            {
                Clear();
                Notice.Text = $"观看汇总读取失败。{ex.Message}";
            }
        }
        finally { if (pending == request) pending = null; }
    }

    public void Clear()
    {
        pending?.Cancel();
        pending = null;
        scope = null;
        applying = true;
        MovieTitle.Text = Totals.Text = "";
        MovieTitle.ToolTip = null;
        Notice.Text = "没有符合当前筛选的观看记录。";
        Notice.Visibility = Visibility.Visible;
        groups = new Dictionary<Guid, SummaryHeatGroup>();
        HeatSources.ItemsSource = null;
        Zoom.IsEnabled = LocateButton.IsEnabled = false;
        Legend.Visibility = Visibility.Collapsed;
        ScopePanel.Visibility = HotspotSection.Visibility = HoverScope.Visibility = Visibility.Collapsed;
        Hotspots.ItemsSource = null;
        shown = null;
        Chart.SetSeries(EmptySeries);
        Chart.HighlightSecond(null);
        Timeline.Highlight(null, null);
        Timeline.SetRows([]);
        Zoom.Value = 1;
        Timeline.SetViewport(0, 0);
        applying = false;
    }

    private void Show(ViewingSummaryModel model)
    {
        var previous = (HeatSources.SelectedItem as SummaryHeatGroup)?.Id;
        var chartSecond = Chart.SelectedSecond;
        var chartId = shown?.Id;
        applying = true;
        Totals.Text = $"实际播放 {ViewingSummaryTimeline.Clock(model.PlayedMs)[..^4]}    有效打开 {model.OpenCount} 次    来源 {model.SourceCount} 个";
        Notice.Text = model.Notice;
        Notice.Visibility = model.Notice.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
        groups = model.Groups.ToDictionary(g => g.Id);
        HeatSources.ItemsSource = model.Groups;
        var active = model.Groups.FirstOrDefault(g => g.Id == previous) ?? model.Groups.FirstOrDefault();
        HeatSources.SelectedItem = active;
        ScopePanel.Visibility = active == null ? Visibility.Collapsed : Visibility.Visible;
        HeatSources.Visibility = model.Groups.Count > 1 ? Visibility.Visible : Visibility.Collapsed;
        SingleScope.Visibility = model.Groups.Count == 1 ? Visibility.Visible : Visibility.Collapsed;
        SingleScope.Text = active?.Label ?? "";
        SingleScope.ToolTip = SingleScope.Text;
        bool drawable = model.Rows.Any(r => r.Spans.Count > 0);
        Zoom.IsEnabled = LocateButton.IsEnabled = drawable;
        Legend.Visibility = drawable ? Visibility.Visible : Visibility.Collapsed;
        applying = false;
        ChooseGroup(active);
        if (chartId == active?.Id && chartSecond <= active?.Series.EndSecond)
        {
            Chart.HighlightSecond(chartSecond);
            Timeline.Highlight(chartId, chartSecond * 1000);
        }
        Timeline.SetRows(model.Rows);
    }

    private void UpdateBars()
    {
        updatingBars = true;
        Dates.Maximum = Timeline.MaxRow;
        Dates.ViewportSize = Dates.LargeChange = Timeline.VisibleRows;
        Dates.Value = Timeline.FirstRow;
        Dates.Visibility = Timeline.MaxRow > 0 ? Visibility.Visible : Visibility.Collapsed;
        Clocks.Maximum = Timeline.MaxStart;
        Clocks.ViewportSize = Clocks.LargeChange = Timeline.WindowMs;
        Clocks.SmallChange = Timeline.WindowMs / 12;
        Clocks.Value = Timeline.StartMs;
        Clocks.Visibility = Timeline.MaxStart > 0 ? Visibility.Visible : Visibility.Collapsed;
        updatingBars = false;
    }

    private void ScrollChanged(object sender, RoutedPropertyChangedEventArgs<double> e)
    {
        if (!updatingBars && IsInitialized) Timeline.SetViewport((int)Math.Round(Dates.Value), Clocks.Value);
    }

    private void ZoomChanged(object sender, RoutedPropertyChangedEventArgs<double> e)
    {
        if (Timeline != null) Timeline.SetZoom(e.NewValue);
    }

    private void LocateClicked(object sender, RoutedEventArgs e)
    {
        if (Zoom.Value == 1) Zoom.Value = 12;
        Timeline.Focus();
        Timeline.Locate();
    }

    private void ChooseGroup(SummaryHeatGroup? group)
    {
        ShowChart(group);
        Timeline.Highlight(null, null);
        Hotspots.ItemsSource = group?.Hotspots;
        HotspotSection.Visibility = group?.Hotspots.Count > 0 ? Visibility.Visible : Visibility.Collapsed;
        HoverScope.Visibility = Visibility.Collapsed;
    }

    private void ShowChart(SummaryHeatGroup? group)
    {
        if (ReferenceEquals(shown, group)) return;
        shown = group;
        Chart.SetSeries(group?.Series ?? EmptySeries);
        Chart.HighlightSecond(null);
    }

    private void HeatSourceChanged(object sender, SelectionChangedEventArgs e)
    {
        if (!applying) ChooseGroup(HeatSources.SelectedItem as SummaryHeatGroup);
    }

    private void TimelinePositionChanged(Guid? groupId, long? media)
    {
        if (applying) return;
        var selected = HeatSources.SelectedItem as SummaryHeatGroup;
        var group = groupId is {} id ? groups.GetValueOrDefault(id) : selected;
        ShowChart(group);
        bool preview = groupId.HasValue && group != selected;
        if (preview) HoverScope.Text = $"当前片段 · {group?.Label}";
        HoverScope.Visibility = preview ? Visibility.Visible : Visibility.Collapsed;
        Chart.HighlightSecond(media / 1000);
    }

    private void HotspotChanged(object sender, SelectionChangedEventArgs e)
    {
        if (applying || Hotspots.SelectedItem is not HeatInterval spot) return;
        Chart.HighlightSecond(spot.StartMs / 1000);
        Timeline.Highlight(shown?.Id, spot.StartMs);
    }
}
