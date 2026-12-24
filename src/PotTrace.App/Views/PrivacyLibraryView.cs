namespace PotTrace.App.Views;

using PotTrace.App.Controls;
using PotTrace.Core;
using PotTrace.Storage;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;

public sealed partial class PrivacyWindow
{
    private void MovieActions(DataGrid table)
    {
        var menu = new ContextMenu();
        table.ContextMenu = menu;
        table.PreviewMouseRightButtonDown += (_, e) =>
        {
            if (e.OriginalSource is DependencyObject child &&
                ItemsControl.ContainerFromElement(table, child) is DataGridRow row) row.IsSelected = true;
        };
        menu.Opened += (_, _) =>
        {
            if (access is not { Revoked: false } || table.SelectedItem is not MovieLine line)
            { menu.IsOpen = false; return; }
            activeMenu = menu;
            string key = line.Movie.Key;
            void Item(string label, Action action)
            {
                var option = new MenuItem { Header = L.T(label) };
                option.Click += (_, _) => action();
                menu.Items.Add(option);
            }
            Item("查看这些观看",()=>BrowseRecords(key));
            Item("将筛选内的观看加入清单…",()=>BrowseRecords(key,collection:true));
            Item(stars.Contains(key)?"取消收藏影片":"收藏影片",()=>ToggleFavorite(key));
            Item("重命名…", () => RenameMovie(key));
            Item("管理文件来源…", () => ManageSources(key));
            Item("导出所选影片…", () => Export(key));
        };
        menu.Closed += (_, _) => { activeMenu = null; menu.Items.Clear(); };
    }

    private void RenameMovie(string key)
    {
        if (LoadForEditing(() => RenameMovie(key), library: true)) return;
        if (access == null || sources.Values.FirstOrDefault(x => x.MovieKey == key) is not { } source) return;
        var title = Input("影片显示名称", source.DisplayName);
        title.MaxLength = 200;
        title.SelectAll();
        void Save(string? name)
        {
            if (name != null && string.IsNullOrWhiteSpace(name)) { title.Focus(); return; }
            Dismiss(false);
            _ = OwnerAction(a => a.Rename(key, name), () => ReloadOwner());
        }
        Dialog(Stack(Heading("重命名影片"), Text(source.Path), title, Note("名称仅用于 PotTrace 中的展示、搜索和导出。"),
            Note("不会更改公开别名或访客权限。"),
            Bar(Link("恢复原始名称", () => Save(null)), Command("取消", () => Dismiss()),
                Command("保存", () => Save(title.Text.Trim()), true))), 550, focus: title);
    }

    private sealed record SourceLine(LibrarySource Source, HashSet<Guid> Selection)
    {
        public string Mark => Selection.Contains(Source.SourceId) ? "☑" : "☐";
        public string Name => Source.DisplayName;
        public string Path => Source.Path;
        public string Primary => Source.IsPrimary ? "✓" : "";
        public long Count => Source.OpenCount;
        public override string ToString() => $"{Mark} {Name} {Path}";
    }

    internal static StackPanel FavoritePanel(MovieFavoritePreview preview, bool merge, string summary,
        Button cancel, Action<bool> commit)
    {
        string label = merge ? "确认合并" : "解除关联";
        var favorite = Check(merge ? "收藏合并后的影片" : "收藏解除关联后的影片", preview.Suggested);
        var groups = Stack();
        foreach (var group in preview.Groups)
            groups.Children.Add(Text((group.Favorite ? "★ " : "☆ ") + group.Name + " · " +
                L.T(group.Favorite ? "已收藏" : "未收藏")));
        var scroll = new ScrollViewer { Content = groups, MaxHeight = 145,
            VerticalScrollBarVisibility = ScrollBarVisibility.Auto };
        var destination = merge ? null : Text(preview.Returning ?
            L.T("返回原分组") + " · " + preview.PreviousName : L.T("新建独立影片"));
        return Stack(Heading(label), Text(summary), Heading("核对收藏状态"), scroll, destination,
            merge ? Note("原分组的收藏状态保持不变。") : null, favorite,
            Bar(new Border(), cancel, Command(label, () => commit(favorite.IsChecked == true), true)));
    }

    private void ManageSources(string? key)
    {
        if (access == null || LoadForEditing(() => ManageSources(key), library: true)) return;
        var selected = sources.Values.Where(x => x.MovieKey == key).Select(x => x.SourceId).ToHashSet();
        var lines = sources.Values.OrderByDescending(x => selected.Contains(x.SourceId))
            .ThenBy(x => x.DisplayName).ThenByDescending(x => x.IsPrimary)
            .Select(x => new SourceLine(x, selected)).ToArray();
        var table = Table("影片库来源");
        table.Height = 232;
        table.SelectionMode = DataGridSelectionMode.Extended;
        Column(table, "选择", "Mark", 65);
        Column(table, "所属影片", "Name", 164);
        Column(table, "来源路径", "Path");
        Column(table, "主来源", "Primary", 79);
        Column(table, "次数", "Count", 72);
        var find = Input("按影片名、文件名或路径查找来源", width: 285);
        var path = Text("", 13, "MutedBrush");
        var title = Input("合并后显示名称", lines.FirstOrDefault(x => x.Source.MovieKey == key)?.Name ?? "", 230);
        title.MaxLength = 200;
        var primary = new ComboBox { MinHeight = 32, Width = 360, DisplayMemberPath = "Path" };
        System.Windows.Automation.AutomationProperties.SetName(primary, L.T("合并后的主来源"));
        var totals = Text("", 13, "MutedBrush");
        void Change(Func<PrivacyAccess, string> update)
        {
            Dismiss(false);
            string? result = null;
            _ = OwnerAction(a => result = update(a), () =>
            {
                ownerList.Key = result;
                ownerList.TopKey = null;
                ReloadOwner();
            });
        }
        async void ReviewFavorites(Guid[] ids,string summary,Func<PrivacyAccess,bool,string,string> commit)
        {
            if (access is not { Revoked:false } current) return;
            var before = modal;
            try
            {
                var preview = await Task.Run(() => current.PreviewFavorites(ids));
                if (before != modal || current != access || current.Revoked) return;
                var cancel = Command("取消", () => Dismiss());
                Dialog(FavoritePanel(preview, ids.Length > 1, summary, cancel,
                    favorite => Change(a => commit(a, favorite, preview.Stamp))), 570, focus: cancel);
            }
            catch
            {
                if (before == modal && current == access && !current.Revoked)
                    totals.Text = L.T("选择的来源已变化，请重新核对。");
            }
        }
        var setPrimary = Command("设为当前影片主来源", () =>
        {
            if (table.SelectedItem is not SourceLine line) return;
            var source = line.Source;
            Change(a => { a.SetPrimary(source.MovieKey, source.SourceId); return source.MovieKey; });
        });
        var detach = Command("解除关联", () =>
        {
            if (table.SelectedItem is not SourceLine line) return;
            ReviewFavorites([line.Source.SourceId], line.Path + "\n" + L.T("将此来源移回上一个分组或单独显示。访客权限不变。"),
                (a, favorite, stamp) => a.Detach(line.Source.SourceId, favorite, stamp));
        });
        var merge = Command("确认合并", () =>
        {
            if (primary.SelectedItem is not LibrarySource source || selected.Count < 2 || string.IsNullOrWhiteSpace(title.Text)) return;
            var name = title.Text.Trim();
            var ids = selected.ToArray();
            var summary = totals.Text + "\n" + name + "\n" + source.Path + "\n" + L.T("不会更改公开别名或访客权限。");
            ReviewFavorites(ids, summary, (a, favorite, stamp) => a.Merge(ids, source.SourceId, name, favorite, stamp));
        }, true);
        void Refresh()
        {
            var picked = selected.Select(id => sources[id]).ToArray();
            var previous = primary.SelectedItem as LibrarySource;
            primary.ItemsSource = picked;
            primary.SelectedItem = previous != null && selected.Contains(previous.SourceId)
                ? previous : picked.FirstOrDefault(x => x.IsPrimary) ?? picked.FirstOrDefault();
            totals.Text = L.F($"已选 {picked.Length} 个来源 · {picked.Sum(x => x.OpenCount)} 次 · {TimeText(picked.Sum(x => x.PlayedMs))}");
            merge.IsEnabled = picked.Length > 1 && !string.IsNullOrWhiteSpace(title.Text);
        }
        void Highlight()
        {
            var source = (table.SelectedItem as SourceLine)?.Source;
            path.Text = source?.Path ?? "";
            detach.IsEnabled = source != null && table.SelectedItems.Count == 1;
            setPrimary.IsEnabled = detach.IsEnabled && source?.IsPrimary == false;
        }
        void Toggle(bool include)
        {
            foreach (var line in table.SelectedItems.OfType<SourceLine>())
            {
                if (include) selected.Add(line.Source.SourceId);
                else selected.Remove(line.Source.SourceId);
            }
            table.Items.Refresh();
            Refresh();
        }
        table.PreviewKeyDown += (_, e) =>
        {
            if (e.Key != Key.Space || table.SelectedItem is not SourceLine line) return;
            e.Handled = true;
            Toggle(!selected.Contains(line.Source.SourceId));
        };
        table.PreviewMouseLeftButtonDown += (_, e) =>
        {
            if (e.GetPosition(table).X >= 65 || e.OriginalSource is not DependencyObject element ||
                ItemsControl.ContainerFromElement(table, element) is not DataGridRow { Item: SourceLine line }) return;
            e.Handled = true;
            table.SelectedItem = line;
            Toggle(!selected.Contains(line.Source.SourceId));
        };
        table.SelectionChanged += (_, _) => Highlight();
        find.TextChanged += (_, _) =>
        {
            var query = find.Text.Trim();
            table.ItemsSource = lines.Where(x => x.Name.Contains(query, StringComparison.CurrentCultureIgnoreCase) ||
                x.Path.Contains(query, StringComparison.OrdinalIgnoreCase)).ToArray();
        };
        title.TextChanged += (_, _) => Refresh();
        table.ItemsSource = lines;
        table.SelectedItem = lines.FirstOrDefault();
        Highlight();
        Refresh();
        Dialog(Stack(Bar(Heading("管理影片来源"), Link("关闭", () => Dismiss())), Note("合并影响勾选来源的全部历史和后续播放。"),
            Row(Note("查找来源"), find, Link("勾选高亮行", () => Toggle(true)), Link("取消勾选高亮行", () => Toggle(false))),
            table, Bar(path, setPrimary, detach), Gap(totals, 8), Row(Stack(Note("合并后显示名称"), title),
                Stack(Note("合并后的主来源"), primary)), Bar(Note("不会更改公开别名或访客权限。"), merge)), 860, focus: find);
    }

    private async void SessionDetails(PrivacyHistory item)
    {
        if (access is not { } current) return;
        var session = item.Session;
        var close = Command("关闭", () => Dismiss());
        var content = new ContentControl();
        Dialog(Stack(Bar(Heading("会话详情"), close), Text(session.SourcePath),
            Row(Text(Opened(session).ToString("yyyy-MM-dd HH:mm:ss")), Note("实际播放"), Text(TimeText(session.PlayedMs)),
                Note("停留"), Text(TimeText(session.StayMs)), Text(L.F($"  短片段合计：{TimeText(session.ShortPlayedMs)}"))),
            Text(ViewModels.MainViewModel.QualityNotice(session),13,"MutedBrush"),content), 844, focus: close);
        if (session.Mode == PotTrace.Core.CaptureMode.Simple) { content.Content = Note("精简记录未保存片段。"); return; }
        var dialog = modal;
        content.Content = Note("正在加载…");
        try
        {
            var details = await Task.Run(() => current.Details(session.SessionId));
            if (modal != dialog || access != current || current.Revoked) return;
            content.Content = RenderDetails(session,details);
        }
        catch { if (modal == dialog && access == current) content.Content = Note("操作未完成"); }
    }

    internal static UIElement RenderDetails(SessionRecord session,PrivacySessionDetails details)
    {
        var timeline = new TimelineControl { Height = 80 };
        ToolTipService.SetIsEnabled(timeline, false);
        timeline.SetSegments(details.Segments,session.Quality);
        var heat = new HeatLineChart { Height = 145 };
        ToolTipService.SetIsEnabled(heat, false);
        heat.SetHeat(HeatmapBuilder.Build(details.Segments));
        var segments = Table("播放片段");
        segments.Height = 160;
        Column(segments, "现实开始时间", "Start", 155);
        Column(segments, "影片区间", "Range");
        Column(segments, "实际播放", "Played", 129);
        Column(segments, "结束原因", "Reason", 130);
        segments.ItemsSource = details.Segments.Select(x => new
        {
            Start = x.StartedUtc.LocalDateTime.ToString("HH:mm:ss.fff"),
            Range = $"{TimelineControl.Media(x.StartMs)} — {TimelineControl.Media(x.EndMs)}",
            Played = TimelineControl.Media(x.PlayedMs), Reason = x.EndReason
        }).ToArray();
        var events = Table("播放事件");
        events.Height = 160;
        Column(events, "现实开始时间", "Time", 172);
        Column(events, "播放事件", "Kind");
        Column(events, "影片位置", "Position", 156);
        events.ItemsSource = details.Timeline.Select(x => new
        {
            Time = x.AtUtc.LocalDateTime.ToString("HH:mm:ss.fff"), x.Kind,
            Position = x.PositionMs is long value ? TimelineControl.Media(value) : "—"
        }).ToArray();
        var tabs = new TabControl();
        tabs.Items.Add(new TabItem { Header = L.T("播放片段"), Content = segments });
        tabs.Items.Add(new TabItem { Header = L.T("播放事件"), Content = events });
        return Stack(Heading("现实时间轴"), timeline,
            details.Segments.Length == 0 ? null : Stack(Heading("片段热度"), heat), tabs);
    }
}
