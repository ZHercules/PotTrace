namespace PotTrace.App.Views;

using PotTrace.Storage;
using System.ComponentModel;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Data;
using System.Windows.Input;

public sealed record PrivacyLayout(string Sort = "Last", bool Descending = true, bool Count = true,
    bool Played = true, bool Last = true, bool Compact = false)
{
    public PrivacyLayout Available(IReadOnlyList<PrivacyMovie> rows)
    {
        bool count = rows.Any(x => x.Count != null), played = rows.Any(x => x.PlayedMs != null),
            last = rows.Any(x => x.Last != null);
        bool valid = Sort switch { "Count" => count, "PlayedMs" => played, "Last" => last, "Name" => true, _ => false };
        return this with
        {
            Count = Count && count, Played = Played && played, Last = Last && last,
            Sort = valid ? Sort : "Name", Descending = valid && Descending
        };
    }

    public IEnumerable<PrivacyMovie> Order(IEnumerable<PrivacyMovie> rows)
    {
        // Do not use storage IDs or the source order as a guest sort key.
        var result = Sort switch
        {
            "Count" => Descending ? rows.OrderByDescending(x => x.Count) : rows.OrderBy(x => x.Count),
            "PlayedMs" => Descending ? rows.OrderByDescending(x => x.PlayedMs) : rows.OrderBy(x => x.PlayedMs),
            "Last" => Descending ? rows.OrderByDescending(x => x.Last?.Date) : rows.OrderBy(x => x.Last?.Date),
            _ => Descending ? rows.OrderByDescending(x => x.Name) : rows.OrderBy(x => x.Name)
        };
        return result.ThenBy(x => x.Name, StringComparer.CurrentCultureIgnoreCase);
    }
}

public sealed partial class PrivacyWindow
{
    private sealed class MovieLine(PrivacyMovie movie, bool favorite=false)
    {
        internal PrivacyMovie Movie => movie;
        public string Name => movie.Name;
        public string Star => favorite ? "★" : "☆";
        public string StarName => L.T(favorite ? "取消收藏影片" : "收藏影片");
        public string Count => movie.Count?.ToString() ?? "—";
        public string PlayedMs => TimeText(movie.PlayedMs);
        public string Last => movie.Last?.ToString("yyyy-MM-dd") ?? "—";
        public override string ToString() => Name;
    }

    private static void SetMovies(DataGrid grid, IEnumerable<PrivacyMovie> rows, PrivacyLayout layout, string? selected, HashSet<string>? favorites=null, Action<string>? toggle=null)
    {
        grid.Columns.Clear();
        grid.RowHeight = layout.Compact ? 29 : 37;
        if (toggle!=null) grid.Columns.Add(FavoriteNotice.Star<MovieLine>(row=>toggle(row.Movie.Key)));
        // Immutable movie rows are replaced on refresh. Listening for
        // property changes would root them through WPF's descriptor cache.
        Column(grid, "影片名称", "Name", mode: BindingMode.OneTime);
        if (layout.Count) Column(grid, "次数", "Count", 73, BindingMode.OneTime);
        if (layout.Played) Column(grid, "累计播放", "PlayedMs", 104, BindingMode.OneTime);
        if (layout.Last) Column(grid, "最近观看", "Last", 136, BindingMode.OneTime);
        foreach (var column in grid.Columns)
            if (column.SortMemberPath == layout.Sort)
                column.SortDirection = layout.Descending ? ListSortDirection.Descending : ListSortDirection.Ascending;

        var items = rows.Select(x => new MovieLine(x, favorites?.Contains(x.Key)==true)).ToArray();
        // A default WPF view of an array can outlive the page and retain
        // every movie, even after a filter change or a privacy lock.
        grid.ItemsSource = new ListCollectionView(items);
        grid.SelectedItem = items.FirstOrDefault(x => x.Movie.Key == selected);
    }

    private static bool Matches(PrivacyMovie movie, string query)
        => movie.Name.Contains(query, StringComparison.CurrentCultureIgnoreCase);

    // Both the ordinary statistics window and protected installations use the
    // same control. Its input contains only the rows in the applied filter.
    internal static FrameworkElement ManagerContents(IReadOnlyList<PrivacyMovie> movies, PrivacyLayout initial,
        Action<PrivacyLayout, string?> apply, Action<bool?> finish, out TextBox input)
    {
        HistoryViewStartup.Begin();
        var layout = initial.Available(movies);
        // This input is a snapshot of the current public list. Sort it while
        // constructing the controls, without reading UI state on the worker.
        var firstOrder = layout;
        var ordering = Task.Run(() => firstOrder.Order(movies).ToArray());
        var message = new StackPanel();
        var list = new Grid { Children = { message } };
        var allowed = new PrivacyLayout().Available(movies);
        var columns = new List<(string Key, string Label)> { ("Name", "影片名称") };
        if (allowed.Count) columns.Add(("Count", "次数"));
        if (allowed.Played) columns.Add(("PlayedMs", "累计播放"));
        if (allowed.Last) columns.Add(("Last", "最近观看"));
        var orders = columns.SelectMany(x => new[] { (x.Key, x.Label, Desc: false), (x.Key, x.Label, Desc: true) }).ToList();
        var sort = Options("排序", orders.FindIndex(x => x.Key == layout.Sort && x.Desc == layout.Descending),
            orders.Select(x => L.T(x.Label) + (x.Desc ? " ↓" : " ↑")).ToArray());
        var search = input = Input("查找影片名称", width: 220);
        var grid = Table("影片记录");
        UseRecordRows(grid);
        grid.Height = 232;
        list.Children.Insert(0, grid);
        var empty = Note("暂无可显示的记录");
        var resetQuery = Link("清除筛选", search.Clear);
        message.Children.Add(empty);
        message.Children.Add(resetQuery);
        message.HorizontalAlignment = HorizontalAlignment.Center;
        message.VerticalAlignment = VerticalAlignment.Center;
        var chooser = new ContentControl();
        // Filtering and column/density changes preserve the current ordering.
        var sorted = ordering.GetAwaiter().GetResult();
        void Update()
        {
            var query = search.Text.Trim();
            var items = query.Length == 0 ? sorted : sorted.Where(x => Matches(x, query)).ToArray();
            var selected = (grid.SelectedItem as MovieLine)?.Movie.Key;
            SetMovies(grid, items, layout, selected);
            message.Visibility = items.Length == 0 ? Visibility.Visible : Visibility.Collapsed;
            var active = query.Length > 0;
            empty.Text = L.T(active ? "当前筛选无匹配记录" : "暂无可显示的记录");
            resetQuery.Visibility = active ? Visibility.Visible : Visibility.Collapsed;
        }
        void Change(PrivacyLayout value)
        {
            if (layout.Sort != value.Sort || layout.Descending != value.Descending)
                sorted = value.Order(movies).ToArray();
            layout = value;
            Update();
        }
        void Controls()
        {
            chooser.Content = Row(
                allowed.Count ? Check("次数", layout.Count, v => Change(layout with { Count = v })) : null,
                allowed.Played ? Check("累计播放", layout.Played, v => Change(layout with { Played = v })) : null,
                allowed.Last ? Check("最近观看", layout.Last, v => Change(layout with { Last = v })) : null,
                Choice("标准", !layout.Compact, () => { Change(layout with { Compact = false }); Controls(); }),
                Choice("紧凑", layout.Compact, () => { Change(layout with { Compact = true }); Controls(); }));
        }
        void Reset()
        {
            Change(allowed);
            sort.SelectedIndex = orders.FindIndex(x => x.Key == layout.Sort && x.Desc == layout.Descending);
            Controls();
        }
        void Apply()
        {
            apply(layout, (grid.SelectedItem as MovieLine)?.Movie.Key);
            finish(true);
        }
        search.TextChanged += (_, _) => Update();
        sort.SelectionChanged += (_, _) =>
        {
            if (sort.SelectedIndex < 0) return;
            var item = orders[sort.SelectedIndex];
            Change(layout with { Sort = item.Key, Descending = item.Desc });
        };
        grid.MouseDoubleClick += (_, _) => { if (grid.SelectedItem != null) Apply(); };
        grid.PreviewKeyDown += (_, e) => { if (e.Key == Key.Enter) { e.Handled = true; Apply(); } };
        Update();
        Controls();
        return Stack(
            Bar(Row(Link("←", () => finish(false)), Text(L.T("管理记录"), 20, strong: true)), Link("×", () => finish(null))),
            Gap(Bar(Row(Text(L.T("查找影片名称")), search), Text(L.T("排序")), sort), 10, 4),
            list,
            Bar(Heading("列表显示"), Link("重置显示", Reset)), chooser,
            Gap(Bar(Note("仅调整当前窗口的列表。"), Command("取消", () => finish(false)), Command("应用", Apply, true)), 12));
    }
}
