using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Input;

namespace PotTrace.App.Views;

internal sealed class HistorySplit
{
    internal const double DefaultShare = .42;
    private readonly ColumnDefinition movies = new();
    private readonly ColumnDefinition details = new();
    private readonly GridSplitter divider = new()
    {
        Width = 14, HorizontalAlignment = System.Windows.HorizontalAlignment.Stretch,
        VerticalAlignment = VerticalAlignment.Stretch, Cursor = System.Windows.Input.Cursors.SizeWE,
        ResizeDirection = GridResizeDirection.Columns, ResizeBehavior = GridResizeBehavior.PreviousAndNext,
        Focusable = true, KeyboardIncrement = 12
    };
    private readonly FrameworkElement panel;
    private double share;

    internal HistorySplit(Grid grid, FrameworkElement panel, bool detailed, double initial = DefaultShare,
        Action<double>? remember = null)
    {
        this.panel = panel;
        share = initial;
        grid.ColumnDefinitions.Add(movies);
        grid.ColumnDefinitions.Add(new() { Width = GridLength.Auto });
        grid.ColumnDefinitions.Add(details);
        Grid.SetColumn(panel, 2);
        Grid.SetColumn(divider, 1);
        divider.SetResourceReference(FrameworkElement.StyleProperty, "HistoryDivider");
        divider.ToolTip = L.T("拖动调整影片记录与详情宽度，双击恢复默认");
        AutomationProperties.SetName(divider, L.T("调整影片记录与详情宽度"));
        grid.Children.Add(divider);
        ShowDetails(detailed);

        // Save star weights only. A rebuilt list must not retain the old controls or rows.
        void Remember()
        {
            var total = movies.Width.Value + details.Width.Value;
            if (total <= 0 || divider.Visibility != Visibility.Visible) return;
            share = movies.Width.Value / total;
            remember?.Invoke(share);
        }
        divider.DragCompleted += (_, e) => { if (!e.Canceled) Remember(); };
        divider.PreviewKeyUp += (_, e) => { if (e.Key is Key.Left or Key.Right) Remember(); };
        divider.MouseDoubleClick += (_, e) =>
        {
            if (e.ChangedButton != MouseButton.Left) return;
            e.Handled = true;
            share = DefaultShare;
            ShowDetails(true);
            remember?.Invoke(share);
        };
    }

    internal void ShowDetails(bool show)
    {
        panel.Visibility = divider.Visibility = show ? Visibility.Visible : Visibility.Collapsed;
        movies.MinWidth = show ? 320 : 0;
        details.MinWidth = show ? 384 : 0;
        movies.Width = new GridLength(show ? share : 1, GridUnitType.Star);
        details.Width = show ? new GridLength(1 - share, GridUnitType.Star) : new GridLength(0);
    }
}
