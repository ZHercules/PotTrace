namespace PotTrace.App.Views;

using PotTrace.App.Services;
using PotTrace.App.Controls;
using PotTrace.Core;
using PotTrace.Storage;
using System.IO;
using System.Text.Json;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;

public sealed partial class PrivacyWindow
{
    // Keep the signed group identity unchanged. Assign readable labels before
    // filtering, so searches and the manager use the same names as the grid.
    internal static IReadOnlyList<PrivacyMovie> GuestTitles(IReadOnlyList<PrivacyMovie> rows)
    {
        if (!rows.Any(x => x.HasAnonymousName())) return rows;
        var names = rows.Select(x => x.Name).ToHashSet(StringComparer.OrdinalIgnoreCase);
        var result = rows.ToArray();
        int number = 0;
        foreach (var index in Enumerable.Range(0, result.Length).Where(i => result[i].HasAnonymousName())
                     .OrderBy(i => result[i].Key, StringComparer.Ordinal))
        {
            string name;
            do { name = L.F($"影片 {++number}"); } while (!names.Add(name));
            result[index] = result[index] with { Name = name };
        }
        return result;
    }

    private sealed class ListState
    {
        internal PrivacyLayout Layout = new();
        internal bool Details = true;
        internal double ListShare = HistorySplit.DefaultShare;
        internal int Page;
        internal string? Key;
        internal Guid? Session;
        internal int DetailTab;
        internal string? TopKey;
        internal string Search = "";
        internal DateTime? From, To;

        internal PrivacyMovie[] Filter(IReadOnlyList<PrivacyMovie> movies, bool order = true)
        {
            movies = GuestTitles(movies);
            bool dates = movies.Any(x => x.Last != null);
            if (!dates) From = To = null;
            var query = Search.Trim();
            var filtered = movies.Where(x => (query.Length == 0 || Matches(x, query)) &&
                (From == null || x.Last?.Date >= From) && (To == null || x.Last?.Date <= To));
            return order ? Layout.Available(movies).Order(filtered).ToArray() : filtered.ToArray();
        }
    }

    private sealed record Installation(string Product, string Edition, string Version, string[] Components);
    private readonly Installation? product = ReadProduct();
    private bool HasBeauty => product?.Components?.Contains("Beauty") == true;
    private static Installation? ReadProduct()
    {
        try { return JsonSerializer.Deserialize<Installation>(File.ReadAllText(Path.Combine(AppContext.BaseDirectory, "installation.json"))); }
        catch (Exception ex) when (ex is IOException or JsonException or UnauthorizedAccessException) { return null; }
    }

    private string MovieName(PrivacyHistory item) => sources.GetValueOrDefault(item.Session.SourceId)?.DisplayName ??
        Path.GetFileNameWithoutExtension(item.Session.SourcePath);
    private string MovieKey(PrivacyHistory item) => sources.GetValueOrDefault(item.Session.SourceId)?.MovieKey ??
        (string.IsNullOrEmpty(item.Session.MovieKey) ? item.Session.SourceId.ToString() : item.Session.MovieKey);

    // The owner filters by the day a session opened. The guest only knows
    // the approved summary date, so its filter stays in ListState.Filter.
    internal static DateTime Opened(SessionRecord session)
    {
        try { return TimeZoneInfo.ConvertTime(session.StartedUtc, TimeZoneInfo.FindSystemTimeZoneById(session.TimeZoneId)).DateTime; }
        catch (Exception e) when (e is TimeZoneNotFoundException or InvalidTimeZoneException) { return session.StartedUtc.UtcDateTime; }
    }
    private void GuestHome()
    {
        if (closed || access != null || editor) return;
        var badge = Badge();
        ShowPage(Layout(MovieList(guest, guestList, false, GuestHome, LoadGuest, guestFailed),
            Gap(Bar(Row(badge, Text(L.T("播放统计"), 22, strong: true)), GuestMenu()), bottom: 13),
            StatusBar(false)), badge: badge);
        refreshStatus = UpdateStatus;
        UpdateStatus();
    }

    private UIElement GuestMenu()
    {
        var menu = new Menu();
        void Item(string name, Action action)
        {
            var item = new MenuItem { Header = L.T(name) };
            item.Click += (_, _) => action();
            menu.Items.Add(item);
        }
        if (HasBeauty) Item("美颜与美体", () =>
        {
            if (EventWaitHandle.TryOpenExisting(@"Local\PotTrace.Studio." + app.StudioId, out var opened))
            { using (opened) opened.Set(); }
            else Notify("请先打开播放器。");
        });
        if (product != null) Item("组件管理", () =>
            Dialog(Stack(Heading("组件管理"), Text($"{product.Product} · {product.Edition} · v{product.Version}"),
                Text(string.Join("   ·   ", product.Components ?? [])),
                Note("请使用安装包中的组件管理工具调整已安装组件。"), Command("完成", () => Dismiss())), 510));
        var language = new MenuItem { Header = "语言 / Language" };
        foreach (var (key, label) in new[] { ("auto", L.T("跟随系统")), ("zh-CN", "简体中文"), ("en-US", "English") })
        {
            var item = new MenuItem { Header = label, IsChecked = app.Settings.Language == key };
            item.Click += async (_, _) =>
            {
                try { await app.SaveLanguageAsync(key); GuestHome(); }
                catch { Notify("设置未保存"); }
            };
            language.Items.Add(item);
        }
        if (access == null)
        {
            menu.Items.Add(language);
            Item("设置", () => GuestSettings());
            Item("规则说明", () => Dialog(Stack(Heading("规则说明"),
            Text(L.T("影片停留超过 10 秒后计入，时长按实际播放时间累计。")), Command("完成", () => Dismiss())), 435));
        }
        Item("检查更新", () => new UpdateWindow(product?.Version, product?.Product, product?.Edition,
            app.IsMpv ? ReleaseChecker.Portable : ReleaseChecker.Public) { Owner = this }.ShowDialog());
        return menu;
    }

    private TextBlock? status;
    private Button? pause;
    private FrameworkElement StatusBar(bool owner)
    {
        status = Text("", 14, strong: true);
        pause = Command("暂停统计", () => ChangeCapture(false));
        var note = owner && settings.Active ? "隐私播放已开启" : "时长按实际播放时间累计";
        return Gap(Bar(Row(status, Note("  ·  "), Note(note)), pause), 10);
    }

    private void UpdateStatus()
    {
        if (status == null || pause == null) return;
        bool running = app.Settings.Enabled && !app.Settings.RecordingPaused && !service.Paused && !service.Concealed;
        status.Text = "●   " + app.RecordingSummary(service);
        pause.Visibility = running ? Visibility.Visible : Visibility.Collapsed;
    }

    private async void ChangeCapture(bool resume)
    {
        if (resume && access == null) return;
        try
        {
            await app.SaveSettingsAsync(app.Settings with { Enabled = resume || app.Settings.Enabled, RecordingPaused = !resume });
            UpdateStatus();
        }
        catch { Notify("统计开关未能保存，请重试。"); }
    }

    private void GuestSettings(bool focusManager = false)
    {
        if (!IsGuest) return;
        var panel=SettingsContents(app,GuestManager,()=>Dismiss(),focusManager,out var focus);
        Dialog(panel,485,focus:focus);
    }

    internal static FrameworkElement SettingsContents(App app,Action manage,Action close,bool focusManager,out IInputElement focus)
    {
        var theme = Options("界面主题", app.Settings.Theme == "Light" ? 1 : 0, "深色", "浅色");
        var shortcut = Input("打开播放统计", HotkeyManager.Format(app.Settings.HotKeyModifiers, app.Settings.HotKey), 158);
        var message = Note("播放记录仅保存在本机。");
        async void Save()
        {
            try
            {
                var key = HotkeyManager.Parse(shortcut.Text,app.Privacy?.Shortcuts);
                if((key.Modifiers,key.Key)!=(app.Settings.HotKeyModifiers,app.Settings.HotKey) &&
                    ReadProduct()?.Components?.Contains("Beauty")==true && app.StudioUses(new(key.Modifiers,key.Key)))
                    throw new ArgumentException();
                await app.SaveSettingsAsync(app.Settings with
                {
                    Theme = theme.SelectedIndex == 1 ? "Light" : "Dark",
                    HotKey = key.Key, HotKeyModifiers = key.Modifiers
                });
                app.ApplyTheme();
                if (shortcut.IsLoaded) close();
            }
            catch (ArgumentException) { message.Text = L.T("该快捷键不可用，请换一个。"); }
            catch { message.Text = L.T("设置未保存"); }
        }
        var manager = Command("管理记录…", manage);
        focus=focusManager ? manager : theme;
        return Stack(Bar(Text(L.T("统计设置"), 20, strong: true), Link("×", close)),
            Gap(Heading("外观与快捷键"), 11), Note("主题和打开统计窗口的快捷键"),
            Gap(Bar(Text(L.T("界面主题")), theme), 13), Gap(Bar(Text(L.T("打开播放统计")), shortcut), 12),
            Bar(Note("使用修饰键搭配字母、数字或 F1–F11。"),
                Link("恢复默认快捷键",()=>shortcut.Text=app.IsMpv ? "Ctrl+Alt+P" : "Ctrl+Alt+H")),
            Gap(Bar(Stack(Heading("观看记录"), Note("查找影片、调整排序和列表显示。")), manager), 20, 24),
            Bar(message, Command("完成", Save, true)));
    }

    private void GuestManager()
    {
        if (!IsGuest) return;
        void Finish(bool? ok)
        {
            if (ok == false) GuestSettings(true);
            else Dismiss();
        }
        void Apply(PrivacyLayout layout, string? key)
        {
            guestList.Layout = layout;
            if (key != null)
            {
                guestList.Key = key;
                guestList.TopKey = null;
                guestList.Page = Math.Max(0, Array.FindIndex(guestList.Filter(guest), x => x.Key == key)) / 100;
            }
            GuestHome();
        }
        if (guestFailed)
            Dialog(Stack(Heading("管理记录"), Command("暂时无法加载，重试", LoadGuest), Command("取消", () => Finish(false))),
                500, () => Finish(false));
        else
        {
            var contents = ManagerContents(guestList.Filter(guest, order: false), guestList.Layout, Apply, Finish, out var search);
            Dialog(contents, 690, () => Finish(false), search);
        }
        refreshManager = GuestManager;
    }

    private void OwnerHome()
    {
        if (access == null) return;
        edits = null;
        var badge = Badge();
        var notice = new FavoriteNotice();
        ShowPage(Layout(MovieList(summaries, ownerList, true, OwnerHome, () => ReloadOwner()),
            Gap(Bar(Row(badge, Text(L.T("播放统计"), 22, strong: true)), Accent("本人视图"),
                Command("本次播放", Playback), Command("统计预览", () => Preview(OwnerHome)),
                Command("隐私设置", () => SettingsPage(0)), settings.Active ? Command("退出隐私播放",ExitPlayback) : null,
                Command("更多", More), LockButton()), bottom: 13),
            Stack(notice,StatusBar(true))), badge: badge);
        favoriteNotice=notice;
        refreshStatus = UpdateStatus;
        UpdateStatus();
    }

    private UIElement MovieList(IReadOnlyList<PrivacyMovie> rows, ListState state, bool owner,
        Action redraw, Action reload, bool failed = false)
    {
        var filtered = owner ? state.Layout.Order(rows).ToArray() : state.Filter(rows);
        var layout = state.Layout.Available(rows);
        var search = Input("影片名称", state.Search, 220);
        var from = Calendar("开始日期", state.From);
        var to = Calendar("结束日期", state.To);
        bool dates = owner || rows.Any(x => x.Last != null);
        void Apply()
        {
            state.Page = 0; state.TopKey = null; state.Search = search.Text.Trim();
            state.From = from.SelectedDate; state.To = to.SelectedDate;
            if (!owner) redraw();
            reload();
        }
        void Clear()
        {
            search.Clear(); from.SelectedDate = to.SelectedDate = null;
            Apply();
        }
        search.KeyDown += (_, e) => { if (e.Key == Key.Enter) { e.Handled = true; Apply(); } };
        bool active = state.Search.Length > 0 || state.From != null || state.To != null;
        var filter = Card(Row(Text(L.T("影片名称")), search,
            dates ? Row(Text(L.T(owner ? "打开日期" : "最近日期")), from, Note("至"), to) : null, Command("筛选 / 刷新", Apply, true),
            active ? Link("清除筛选", Clear) : null), 10);

        var pages = Math.Max(1, (filtered.Length + 99) / 100);
        int anchor = state.TopKey == null ? -1 : Array.FindIndex(filtered, row => row.Key == state.TopKey);
        if (anchor >= 0) state.Page = anchor / 100;
        state.Page = Math.Clamp(state.Page, 0, pages - 1);
        var data = filtered.Skip(state.Page * 100).Take(100).ToArray();
        var table = Table("影片记录");
        table.ClipboardCopyMode = DataGridClipboardCopyMode.ExcludeHeader;
        SetMovies(table, data, layout, state.Key, owner ? stars : null, owner ? ToggleFavorite : null);
        if (owner)
        {
            MovieActions(table);
            table.MouseDoubleClick+=(_,e)=>
            {
                if (e.OriginalSource is DependencyObject hit && ItemsControl.ContainerFromElement(table,hit) is DataGridRow &&
                    table.CurrentColumn!=table.Columns[0] && table.SelectedItem is MovieLine row) BrowseRecords(row.Movie.Key);
            };
        }
        table.CanUserSortColumns = true;
        table.Sorting += (_, e) =>
        {
            e.Handled = true;
            string key = e.Column.SortMemberPath;
            state.Layout = state.Layout with { Sort = key, Descending = key == layout.Sort ? !layout.Descending : key != "Name" };
            state.Page = 0;
            state.TopKey = null;
            redraw();
        };
        var detail = new ContentControl();
        bool detailed = state.Details;
        if (detailed && table.SelectedItem==null && data.Length>0) table.SelectedIndex=0;
        void Selection()
        {
            var selected = (table.SelectedItem as MovieLine)?.Movie;
            state.Key = selected?.Key;
            if (!detailed) return;
            if (owner)
            {
                clearOwnerDetail?.Invoke();
                clearOwnerDetail = null;
            }
            detail.Content = selected == null ? Note("请选择影片") : owner
                ? OwnerDetail(selected) : GuestDetail(selected, layout,state);
        }
        table.SelectionChanged += (_, _) => Selection();
        table.Loaded += (_, _) =>
        {
            if (anchor >= 0 && table.Template.FindName("DG_ScrollViewer", table) is ScrollViewer viewer)
                viewer.ScrollToVerticalOffset(anchor % 100);
            else if (table.SelectedItem != null) table.ScrollIntoView(table.SelectedItem);
        };
        table.AddHandler(ScrollViewer.ScrollChangedEvent, new ScrollChangedEventHandler((_, e) =>
        {
            if (table.IsVisible && e.VerticalChange != 0 && data.Length > 0)
                state.TopKey = data[Math.Clamp((int)e.VerticalOffset, 0, data.Length - 1)].Key;
        }));
        Selection();
        var note = failed ? (UIElement)Command("暂时无法加载，重试", reload) :
            Text(L.T(active ? "当前筛选无匹配记录" : "暂无可显示的记录"), 14, "MutedBrush");
        var empty = Stack(note);
        empty.HorizontalAlignment = HorizontalAlignment.Center;
        empty.VerticalAlignment = VerticalAlignment.Center;
        empty.Visibility = data.Length > 0 ? Visibility.Collapsed : Visibility.Visible;
        var next = Command("下一页", () => { state.Page++; state.TopKey = null; redraw(); });
        var previous = Command("上一页", () => { state.Page--; state.TopKey = null; redraw(); });
        previous.IsEnabled = state.Page > 0;
        next.IsEnabled = state.Page + 1 < pages;
        string countText = data.Length > 0 && layout.Count && data.All(x => x.Count.HasValue)
            ? L.F($"本页 {data.Length} 部 · {data.Sum(x => x.Count)} 次") : L.F($"本页 {data.Length} 部");
        var list = Card(Layout(new Grid { Children = { table, empty } },
            Bar(Stack(Heading("影片记录"), Text(countText, 13, "MutedBrush")),
                owner ? Command("按次观看", () => BrowseRecords()) : null,
                Choice("精简", !detailed, () => { state.Details = false; redraw(); }),
                Choice("详细", detailed, () => { state.Details = true; redraw(); })),
            Row(previous, Text(L.F($"第 {state.Page + 1} / {pages} 页")), next)));
        UIElement body = list;
        if (detailed)
        {
            var right = Card(detail);
            var split = new Grid { Children = { list, right } };
            _ = new HistorySplit(split, right, true, state.ListShare, share => state.ListShare = share);
            body = split;
        }
        return Layout(body, Gap(filter, bottom: 12));
    }

    private static UIElement Summary(PrivacyMovie movie, PrivacyLayout layout) =>
        Stack(layout.Count && movie.Count != null ? Row(Note("次数"), Text(movie.Count.ToString()!, 19, strong: true)) : null,
            layout.Played && movie.PlayedMs != null ? Row(Note("累计播放"), Text(TimeText(movie.PlayedMs), 19, strong: true)) : null,
            layout.Last && movie.Last != null ? Row(Note("最近观看"), Text(movie.Last.Value.ToString("yyyy-MM-dd"), 19, strong: true)) : null);

    private sealed class SessionLine(PrivacyHistory item, bool hidden)
    {
        internal PrivacyHistory Item => item;
        public string Name => Path.GetFileName(item.Session.SourcePath);
        public string Date => Opened(item.Session).ToString("yyyy-MM-dd HH:mm");
        public string Played => TimeText(item.Session.PlayedMs);
        public string Source => Path.GetFileName(Path.GetDirectoryName(item.Session.SourcePath)) ?? "";
        public string Access => item.Session.EndedUtc == null ? L.T("结束后可选择") :
            ViewModels.MainViewModel.HistoryAccess(item.Grant,item.Automatic,hidden);
        public override string ToString() => $"{Name}   {Date}";
    }

    private static TextBlock DetailTitle(string name)
    {
        var title = Text(name, 18, strong: true);
        title.TextWrapping = TextWrapping.NoWrap;
        title.TextTrimming = TextTrimming.CharacterEllipsis;
        return title;
    }

    private UIElement OwnerDetail(PrivacyMovie movie)
    {
        var overview = new ViewingSummary();
        overview.ProtectOwnerContent();
        overview.SetModes(app.Settings.CompactClock,app.Settings.CompactHeat);
        var lifetime = new CancellationTokenSource();
        var stop = lifetime.Token;
        var source = Options("文件来源筛选",0,"全部来源");
        var summaryStatus = new ContentControl { Content=Note("正在加载…") };
        HistorySnapshot? snapshot = null;
        Guid? sourceId = null;
        var tabs = new TabControl();
        var sessions = Table("观看会话");
        sessions.MaxHeight = 148;
        Column(sessions, "打开时间", "Date", 162);
        Column(sessions, "实际播放", "Played", 99);
        Column(sessions, "来源", "Source");
        Column(sessions, "可见范围", "Access", 126);
        const int pageSize = 100;
        int index = 0, pages = Math.Max(1, ((movie.Count ?? 0) + pageSize - 1) / pageSize);
        var paging = new ContentControl();
        var filter = OwnerFilter() with { MovieKey = movie.Key, Limit = pageSize };
        int fetchVersion = 0;
        async void Fetch(int pageIndex)
        {
            if (stop.IsCancellationRequested || access is not { } current) return;
            var id = generation;
            var stamp = ++fetchVersion;
            var query = filter with { SourceId = sourceId, Offset = pageIndex * pageSize };
            paging.Content = Note("正在加载…");
            try
            {
                var rows = await Task.Run(() => current.MovieSessions(query),stop);
                if (stop.IsCancellationRequested || stamp!=fetchVersion || current != access || current.Revoked || id != generation) return;
                index = pageIndex;
                var data = rows.Select(x => new SessionLine(x, settings.Hidden || service.Concealed)).ToArray();
                sessions.ItemsSource = data;
                sessions.SelectedItem = data.FirstOrDefault(x => x.Item.Session.SessionId == ownerList.Session) ?? data.FirstOrDefault();
                var prev = Command("上一页", () => Fetch(index - 1));
                var next = Command("下一页", () => Fetch(index + 1));
                prev.IsEnabled = index > 0;
                next.IsEnabled = index + 1 < pages;
                paging.Content = pages == 1 ? null : Row(prev, Text(L.F($"第 {index + 1} / {pages} 页")), next);
            }
            catch
            {
                if (!stop.IsCancellationRequested && stamp==fetchVersion && current == access && !current.Revoked && id == generation)
                    paging.Content = Command("暂时无法加载，重试", () => Fetch(pageIndex));
            }
        }
        sessions.Loaded += (_, _) => Fetch(index);
        var actions = new ContentControl();
        var charts = new ContentControl();
        var context = new ContextMenu();
        sessions.ContextMenu = context;
        sessions.PreviewMouseRightButtonDown += (_, e) =>
        {
            if (e.OriginalSource is DependencyObject source && ItemsControl.ContainerFromElement(sessions, source) is DataGridRow row)
                row.IsSelected = true;
        };
        context.Opened += (_, _) => activeMenu = context;
        context.Closed += (_, _) => activeMenu = null;
        void Update()
        {
            context.Items.Clear();
            actions.Content = null;
            charts.Content = null;
            if (sessions.SelectedItem is not SessionLine row) return;
            var item = row.Item;
            ownerList.Session = item.Session.SessionId;
            DrawSession(item);
            var details = Command("会话详情", () => SessionDetails(item));
            bool active = item.Session.EndedUtc == null;
            void Delete()
            {
                var s=item.Session;
                if (!active) { BrowseRecords(movie.Key,s.SessionId); return; }
                BrowseRecords(movie.Key);
                records?.StopAndDelete(s);
            }
            if (active)
            {
                actions.Content = Row(Note("进行中"), details, Command("停止本次记录并删除…", Delete));
                return;
            }
            var label = item.Grant == null ? "对访客公开…" : "设为仅本人";
            void Act()
            {
                if (access == null) return;
                if (item.Grant == null) SettingsPage(1, item);
                else _ = OwnerAction(a => a.Revoke(item.Session.SessionId), () => ReloadOwner());
            }
            var menu = new MenuItem { Header = L.T(label) };
            menu.Click += (_, _) => Act();
            context.Items.Add(menu);
            actions.Content = Stack(Row(Text(row.Date, 15, strong: true),
                    Text(ViewModels.MainViewModel.PlaybackStatus(item.Session)), Text(row.Access)),
                Text(item.Session.SourcePath, 13, "MutedBrush"), Row(details, Command(label, Act),
                    item.Grant != null ? Command("编辑展示字段", () => SettingsPage(1, item)) : null, Command("删除观看会话", Delete)),
                Hint(L.T("只更改选中的这次观看，其他记录保持原样。")));
        }
        async void DrawSession(PrivacyHistory item)
        {
            if (access is not { Revoked:false } current || stop.IsCancellationRequested) return;
            if (item.Session.Mode == PotTrace.Core.CaptureMode.Simple) { charts.Content = Note("精简记录未保存片段。"); return; }
            charts.Content = Note("正在加载…");
            bool Valid() => !stop.IsCancellationRequested && current == access && !current.Revoked &&
                (sessions.SelectedItem as SessionLine)?.Item == item;
            try
            {
                var details = await Task.Run(() => current.Details(item.Session.SessionId),stop);
                if (Valid()) charts.Content = RenderDetails(item.Session,details);
            }
            catch { if (Valid()) charts.Content = Note("操作未完成"); }
        }
        sessions.SelectionChanged += (_, _) => Update();
        Update();
        tabs.Items.Add(new TabItem { Header = L.T("观看汇总"), Content = Layout(overview, summaryStatus) });
        tabs.Items.Add(new TabItem { Header = L.T("观看会话"), Content = Scroll(Stack(sessions,paging,actions,charts)) });
        tabs.SelectedIndex = ownerList.DetailTab;
        tabs.SelectionChanged += (_,e) => { if (e.Source == tabs) ownerList.DetailTab = tabs.SelectedIndex; };
        overview.ModesChanged += async (clock,heat) =>
        {
            if (stop.IsCancellationRequested || access is not { Revoked:false }) return;
            try { await app.SaveChartModesAsync(clock,heat); }
            catch { if (!stop.IsCancellationRequested) Notify("设置未保存"); }
        };
        overview.SegmentSelected += (session,_) =>
        {
            if (snapshot == null || stop.IsCancellationRequested) return;
            int offset = snapshot.Sessions.Where(x => sourceId==null || x.SourceId==sourceId)
                .TakeWhile(x => x.SessionId!=session).Count();
            ownerList.Session = session;
            index = offset / pageSize;
            tabs.SelectedIndex = 1;
            if (sessions.IsLoaded) Fetch(index);
        };
        async void LoadSummary()
        {
            if (access is not { Revoked:false } current || stop.IsCancellationRequested) return;
            summaryStatus.Content = Note("正在加载…");
            try
            {
                var loaded = await Task.Run(()=>current.MovieSnapshot(filter,stop),stop);
                if (stop.IsCancellationRequested || access!=current || current.Revoked) return;
                snapshot = loaded;
                source.ItemsSource = new[]{ L.T("全部来源") }.Concat(loaded.Sources.Select(s=>Path.GetFileName(s.Path))).ToArray();
                source.SelectedIndex = 0;
                source.Visibility = loaded.Sources.Count > 1 ? Visibility.Visible : Visibility.Collapsed;
                source.SelectionChanged += (_,_) =>
                {
                    if (stop.IsCancellationRequested || source.SelectedIndex < 0) return;
                    var selected = source.SelectedIndex == 0 ? null : loaded.Sources[source.SelectedIndex-1];
                    sourceId = selected?.SourceId;
                    pages = Math.Max(1,(int)(((selected?.OpenCount ?? loaded.Sessions.Count) + pageSize-1)/pageSize));
                    index = 0;
                    if (sessions.IsLoaded) Fetch(0);
                    overview.SetSnapshot(loaded,movie.Name,sourceId);
                };
                summaryStatus.Content = null;
                overview.SetSnapshot(loaded,movie.Name,null);
            }
            catch
            {
                if (!stop.IsCancellationRequested && current==access && !current.Revoked)
                    summaryStatus.Content=Command("暂时无法加载，重试", LoadSummary);
            }
        }
        source.Visibility=Visibility.Collapsed;
        var panel = Layout(tabs, Gap(Stack(DetailTitle(movie.Name),
            Row(Command("查看这些观看",()=>BrowseRecords(movie.Key)),
                Command(stars.Contains(movie.Key)?"★ 已收藏":"☆ 收藏影片",()=>ToggleFavorite(movie.Key))),
            Row(Link("重命名…", () => RenameMovie(movie.Key)), Link("管理文件来源…", () => ManageSources(movie.Key)),
                Link("管理可见范围", () => SettingsPage(1))),source), bottom: 10));
        void Release()
        {
            if (stop.IsCancellationRequested) return;
            lifetime.Cancel();
            lifetime.Dispose();
            snapshot=null;
            context.IsOpen=false;
            sessions.ItemsSource=null;
            overview.Clear();
            if (clearOwnerDetail==Release) clearOwnerDetail=null;
        }
        panel.Unloaded+=(_,_)=>Release();
        clearOwnerDetail=Release;
        LoadSummary();
        return panel;
    }
}
