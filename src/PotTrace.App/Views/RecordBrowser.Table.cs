namespace PotTrace.App.Views;

using PotTrace.Core;
using PotTrace.Storage;
using System.ComponentModel;
using System.IO;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Data;
using System.Windows.Input;
using static PrivacyWindow;

public sealed partial class RecordBrowser
{
    internal static DateTime Local(SessionRecord session, DateTimeOffset at)
    {
        try { return TimeZoneInfo.ConvertTimeBySystemTimeZoneId(at, session.TimeZoneId).DateTime; }
        catch (Exception e) when (e is TimeZoneNotFoundException or InvalidTimeZoneException or ArgumentException)
        { return at.UtcDateTime; }
    }

    private static bool Eligible(RecordRow row) => row.Session is { IsValid: true, EndedUtc: not null };

    private sealed class Line(RecordRow record, bool selected, bool hidden) : INotifyPropertyChanged
    {
        internal RecordRow Record => record;
        internal Guid Id => record.Session.SessionId;
        public string Started => Local(record.Session, record.Session.StartedUtc).ToString("yyyy-MM-dd HH:mm:ss");
        public string Name => record.Name;
        public string Source => Path.GetFileName(Path.GetDirectoryName(record.Session.SourcePath)) ?? "";
        public string Played => TimeText(record.Session.PlayedMs);
        public string Stay => TimeText(record.Session.StayMs);
        public string Access => ViewModels.MainViewModel.HistoryAccess(record.Grant,record.Automatic,hidden);
        public string State => ViewModels.MainViewModel.PlaybackStatus(record.Session);
        public string Review => record.Reasons.Length > 0 ? string.Join(" · ",record.Reasons.Select(ReasonName)) :
            record.Parallel is { Length: > 0 } ? L.T("并行播放") : "";
        public string Star => record.Favorite ? "★" : "☆";
        public string StarName => L.T(record.Favorite ? "取消收藏影片" : "收藏影片");
        public bool CanSelect => Eligible(record);
        public bool Checked { get; private set; } = selected;
        public event PropertyChangedEventHandler? PropertyChanged;
        internal void Replace(RecordRow next,bool selectedNow)
        {
            record=next;
            Checked=selectedNow;
            PropertyChanged?.Invoke(this,new PropertyChangedEventArgs(null));
        }
        internal void SetChecked(bool value)
        {
            if (Checked == value) return;
            Checked = value;
            PropertyChanged?.Invoke(this, new(nameof(Checked)));
        }
        public override string ToString() => $"{Started}   {Name}";
    }

    internal sealed class ActionColumn(Func<FrameworkElement> create) : DataGridTemplateColumn
    {
        protected override FrameworkElement GenerateElement(DataGridCell cell, object dataItem) => create();
    }

    private DataGridColumn reviewColumn = null!;

    private void SetupTable()
    {
        UseRecordRows(table);
        table.RowHeight = 35;
        table.CanUserSortColumns = true;
        table.CanUserReorderColumns = false;
        table.Columns.Add(new ActionColumn(() =>
        {
            var check = new CheckBox { HorizontalAlignment = HorizontalAlignment.Center };
            AutomationProperties.SetName(check, L.T("选择观看"));
            check.SetBinding(IsEnabledProperty, new Binding(nameof(Line.CanSelect)));
            check.SetBinding(CheckBox.IsCheckedProperty, new Binding(nameof(Line.Checked)) { Mode = BindingMode.OneWay });
            check.Click += (_, _) =>
            {
                if (check.DataContext is Line row) Toggle(row);
            };
            return check;
        }) { Width = 38, CanUserSort = false, Header = L.T("选") });
        table.Columns.Add(new ActionColumn(() =>
        {
            var star = Link("", () => { });
            star.MinHeight = 26;
            star.Padding = new Thickness(1);
            star.FontSize = 18;
            star.SetBinding(ContentProperty, new Binding(nameof(Line.Star)));
            star.SetBinding(AutomationProperties.NameProperty, new Binding(nameof(Line.StarName)));
            star.SetBinding(ToolTipProperty, new Binding(nameof(Line.StarName)));
            star.Click += (_, _) =>
            {
                if (star.DataContext is Line row) Edit(new(row.Record.Favorite ?
                    RecordAction.Unfavorite : RecordAction.Favorite, MovieKey: row.Record.MovieKey));
            };
            return star;
        }) { Width = 42, CanUserSort = false });
        Column(table, "打开时间", nameof(Line.Started), 162);
        Column(table, "影片", nameof(Line.Name));
        Column(table, "来源", nameof(Line.Source), 105);
        Column(table, "实播", nameof(Line.Played), 80);
        Column(table, "停留", nameof(Line.Stay), 80);
        Column(table, "状态", nameof(Line.State), 94);
        if (owner) Column(table, "可见范围", nameof(Line.Access), 126);
        Column(table, "核对原因", nameof(Line.Review), 148);
        reviewColumn=table.Columns[^1];
        reviewColumn.Visibility=Visibility.Collapsed;
        foreach (var column in table.Columns)
        {
            column.CanUserSort = column.SortMemberPath is "Started" or "Name" or "Played" or "Stay";
            if (column.SortMemberPath == Filter.Sort)
                column.SortDirection = Filter.Descending ? ListSortDirection.Descending : ListSortDirection.Ascending;
        }
        table.Sorting += (_, e) =>
        {
            e.Handled = true;
            string sort = e.Column.SortMemberPath;
            bool descending = sort == Filter.Sort ? !Filter.Descending : sort != "Name";
            Filter = Filter with { Sort = sort, Descending = descending };
            foreach (var col in table.Columns) col.SortDirection = null;
            e.Column.SortDirection = descending ? ListSortDirection.Descending : ListSortDirection.Ascending;
            GoTo(0);
        };
        table.PreviewKeyDown += (_, e) =>
        {
            if (e.Key is not (Key.Space or Key.Enter) || e.IsRepeat ||
                e.OriginalSource is System.Windows.Controls.Primitives.ButtonBase ||
                table.CurrentItem is not Line line) return;
            e.Handled = true;
            if (e.Key == Key.Space) Toggle(line);
            else Inspect(line.Record);
        };
        table.MouseLeftButtonUp += (_, e) =>
        {
            if (e.OriginalSource is DependencyObject child &&
                ItemsControl.ContainerFromElement(table, child) is DataGridRow { Item: Line line })
                Inspect(line.Record);
        };
        table.SelectionChanged += (_, _) => DrawConditions();
    }

    private void Toggle(Line line)
    {
        if (!line.CanSelect || disposed) return;
        bool select = !selected.Contains(line.Id);
        int index = table.Items.IndexOf(line);
        int start = Keyboard.Modifiers.HasFlag(ModifierKeys.Shift) && anchor is int previous ? previous : index;
        for (int i = Math.Min(start, index); i <= Math.Max(start, index); i++)
            if (table.Items[i] is Line { CanSelect: true } item) SetSelected(item.Record, select);
        anchor = index;
        if (returnOffset.HasValue)
        {
            if (selected.Count == 0) ShowSelected(false);
            else Reload();
        }
        else UpdateChecks();
    }

    private void SetSelected(RecordRow row, bool select)
    {
        var id = row.Session.SessionId;
        if (select && selected.Add(id)) selectedMs += row.Session.PlayedMs;
        if (!select && selected.Remove(id)) selectedMs -= row.Session.PlayedMs;
    }

    private void Inspect(RecordRow row) => command(RecordCommand.Details, [row.Session.SessionId], row);
}
