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
    private HistorySnapshot? currentSnapshot;
    private SummaryHeatGroup? shown;
    private static readonly HeatSeries EmptySeries = new([]);
    private (string? Movie, Guid? Source)? scope;
    public event Action<Guid, Guid>? SegmentSelected;
    public event Action<bool, bool>? ModesChanged;
    private bool loadingModes;

    public ViewingSummary()
    {
        InitializeComponent();
        Timeline.ViewportChanged += UpdateBars;
        Timeline.PositionChanged += TimelinePositionChanged;
        Timeline.SegmentSelected += (session, segment) => SegmentSelected?.Invoke(session, segment);
        Chart.PositionChanged += second => Timeline.Highlight(shown?.Id, second * 1000);
        Timeline.FullRequested += () => ClockFull.IsChecked = true;
        Chart.FullRequested += () => HeatFull.IsChecked = true;
        ClockCompact.Checked += ClockModeChanged;
        ClockFull.Checked += ClockModeChanged;
        HeatCompact.Checked += HeatModeChanged;
        HeatFull.Checked += HeatModeChanged;
        SetModes(true, true);
        Clear();
    }

    public void SetModes(bool clock, bool heat)
    {
        loadingModes = true;
        (clock ? ClockCompact : ClockFull).IsChecked = true;
        (heat ? HeatCompact : HeatFull).IsChecked = true;
        loadingModes = false;
    }

    internal void ProtectOwnerContent()
    {
        // The surrounding detail pane already displays the movie name.
        MovieTitle.Visibility = Visibility.Collapsed;
        Timeline.OwnerOnly = true;
        foreach (var element in new DependencyObject[] { Timeline, Chart, MovieTitle, SingleScope, HeatSources })
            ToolTipService.SetIsEnabled(element, false);
    }

    internal void AttachSessions(System.Windows.Controls.DataGrid table) => SummaryHeader.Children.Insert(0, table);

    internal void SetGuest(ViewingSummaryModel model,string? totals,bool clock)
    {
        // The guest projection contains no source identities, paths or UTC offsets.
        ProtectOwnerContent();
        Timeline.LocalClockOnly = true;
        Show(model,new ClockOverlay(model.Rows),false);
        Totals.Text=totals ?? "";
        Totals.Visibility=totals == null ? Visibility.Collapsed : Visibility.Visible;
        ScopePanel.Visibility=Visibility.Collapsed;
        ClockTools.Visibility=ClockPanel.Visibility=clock ? Visibility.Visible : Visibility.Collapsed;
    }

    private void ClockModeChanged(object sender, RoutedEventArgs args)
    {
        Zoom.Value = 1;
        Timeline.SetCompact(ClockCompact.IsChecked == true);
        if (!loadingModes) ModesChanged?.Invoke(ClockCompact.IsChecked == true, HeatCompact.IsChecked == true);
    }

    private void HeatModeChanged(object sender, RoutedEventArgs args)
    {
        Chart.SetCompact(HeatCompact.IsChecked == true);
        if (!loadingModes) ModesChanged?.Invoke(ClockCompact.IsChecked == true, HeatCompact.IsChecked == true);
    }

    public async void SetSnapshot(HistorySnapshot snapshot, string title, Guid? sourceId)
    {
        var key = (snapshot.Sources.FirstOrDefault()?.MovieKey, sourceId);
        if (scope != key) Clear();
        scope = key;
        currentSnapshot = snapshot;
        bool combine = CombinePositions.IsChecked == true && sourceId is null;
        pending?.Cancel();
        using var request = new CancellationTokenSource();
        pending = request;
        MovieTitle.Text = title;
        MovieTitle.ToolTip = title;
        if (Totals.Text.Length == 0)
        {
            Notice.Visibility = Visibility.Visible;
            Notice.Text = L.T("正在汇总观看记录…");
        }
        try
        {
            var result = await Task.Run(() => {
                var model = ViewingSummaryModel.Build(snapshot.Sources, snapshot.Sessions, snapshot.Segments,
                    snapshot.Timeline, sourceId, request.Token, combine);
                return (Model: model, Overlay: new ClockOverlay(model.Rows));
            }, request.Token);
            if (pending == request) Show(result.Model, result.Overlay, combine);
        }
        catch (OperationCanceledException) when (request.IsCancellationRequested) { }
        catch (Exception ex)
        {
            if (pending == request)
            {
                Clear();
                Notice.Text = Timeline.OwnerOnly ? L.T("操作未完成") : L.F($"观看汇总读取失败。{ex.Message}");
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
        Notice.Text = L.T("没有符合当前筛选的观看记录。");
        Notice.Visibility = Visibility.Visible;
        currentSnapshot = null;
        CombinePositions.IsChecked = false;
        ClockTitle.Text = L.T("现实时间轴");
        HeatTitle.Text = L.T("片段热度");
        HeatSources.ItemsSource = null;
        SingleScope.Text = "";
        SingleScope.ToolTip = null;
        Zoom.IsEnabled = LocateButton.IsEnabled = false;
        Legend.Visibility = Visibility.Collapsed;
        ScopePanel.Visibility = HotspotSection.Visibility = Visibility.Collapsed;
        Hotspots.ItemsSource = null;
        shown = null;
        Chart.SetSeries(EmptySeries);
        Chart.HighlightSecond(null);
        Timeline.Highlight(null, null);
        Timeline.SetOverlay(new([]));
        Zoom.Value = 1;
        Timeline.SetViewport(0);
        applying = false;
    }

    private void Show(ViewingSummaryModel model, ClockOverlay overlay, bool combine)
    {
        var previous = (HeatSources.SelectedItem as SummaryHeatGroup)?.Id;
        var chartSecond = Chart.SelectedSecond;
        var chartId = shown?.Id;
        applying = true;
        Totals.Text = L.F($"实际播放 {ViewingSummaryTimeline.Clock(model.PlayedMs)[..^4]}    有效打开 {model.OpenCount} 次    来源 {model.SourceCount} 个");
        Notice.Text = model.Notice;
        Notice.Visibility = model.Notice.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
        ClockTitle.Text = L.F($"现实时间轴 · {overlay.DateCount} 天按钟点叠加");
        CombinePositions.Visibility = (combine || model.Groups.Count > 1) ? Visibility.Visible : Visibility.Collapsed;
        HeatSources.ItemsSource = model.Groups;
        var active = model.Groups.FirstOrDefault(g => g.Id == previous) ?? model.Groups.FirstOrDefault();
        HeatSources.SelectedItem = active;
        ScopePanel.Visibility = active == null ? Visibility.Collapsed : Visibility.Visible;
        HeatSources.Visibility = model.Groups.Count > 1 ? Visibility.Visible : Visibility.Collapsed;
        SingleScope.Visibility = model.Groups.Count == 1 ? Visibility.Visible : Visibility.Collapsed;
        SingleScope.Text = active?.Label ?? "";
        SingleScope.ToolTip = SingleScope.Text;
        bool drawable = overlay.Visits.Count > 0;
        if (!drawable && model.Rows.Count > 0 && model.Notice.Length == 0)
        {
            Notice.Text = string.Join(" · ", model.Rows.Select(row => row.Note).Where(note => note.Length > 0).Distinct());
            Notice.Visibility = Visibility.Visible;
        }
        Zoom.IsEnabled = LocateButton.IsEnabled = drawable;
        Legend.Visibility = drawable ? Visibility.Visible : Visibility.Collapsed;
        applying = false;
        ChooseGroup(active);
        if (chartId == active?.Id && chartSecond <= active?.Series.EndSecond)
        {
            Chart.HighlightSecond(chartSecond);
            Timeline.Highlight(chartId, chartSecond * 1000);
        }
        Timeline.SetOverlay(overlay);
    }

    private void CombineChanged(object sender, RoutedEventArgs e)
    {
        if (!applying && currentSnapshot is {} snapshot)
            SetSnapshot(snapshot, MovieTitle.Text, scope?.Source);
    }

    private void UpdateBars()
    {
        updatingBars = true;
        Clocks.Maximum = Timeline.MaxStart;
        Clocks.ViewportSize = Clocks.LargeChange = Timeline.ViewportWidth;
        Clocks.SmallChange = Timeline.ViewportWidth / 12;
        Clocks.Value = Timeline.Offset;
        Clocks.Visibility = Timeline.MaxStart > 0 ? Visibility.Visible : Visibility.Collapsed;
        updatingBars = false;
    }

    private void ScrollChanged(object sender, RoutedPropertyChangedEventArgs<double> e)
    {
        if (!updatingBars && IsInitialized) Timeline.SetViewport(Clocks.Value);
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
        var peak = group?.Heat.MaxBy(interval => interval.Count)?.Count ?? 0;
        var range = CombinePositions.IsChecked == true ? L.T("手动合计") : HeatSources.Items.Count > 1 ? L.T("当前内容组") : "";
        HeatTitle.Text = L.F($"片段热度 · {range}最高覆盖 {peak} 次");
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
        Chart.HighlightSecond(groupId == shown?.Id ? media / 1000 : null);
    }

    private void HotspotChanged(object sender, SelectionChangedEventArgs e)
    {
        if (applying || Hotspots.SelectedItem is not HeatInterval spot) return;
        Chart.HighlightSecond(spot.StartMs / 1000);
        Timeline.Highlight(shown?.Id, spot.StartMs);
    }
}
