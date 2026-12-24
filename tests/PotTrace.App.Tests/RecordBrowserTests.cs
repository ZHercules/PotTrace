using System.Runtime.ExceptionServices;
using System.Runtime.CompilerServices;
using System.Text.Json;
using Microsoft.Data.Sqlite;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Threading;
using PotTrace.App.Views;
using PotTrace.Core;
using PotTrace.Localization;
using PotTrace.Storage;

namespace PotTrace.App.Tests;

[Collection("UI language")]
public sealed class RecordBrowserTests
{
    [Fact]
    public void ClosingMovieManagerReleasesTheFilteredAndOriginalListsWhileHostRemainsOpen()
        => OnSta("zh-CN", () =>
        {
            var host=new Grid();
            var rows=Visit(host);
            DrainAndCollect();
            Assert.All(rows, row=>Assert.False(row.IsAlive));
            GC.KeepAlive(host);

            [MethodImpl(MethodImplOptions.NoInlining)]
            static WeakReference[] Visit(Grid parent)
            {
                var movies=Enumerable.Range(0,5000).Select(i=>
                    new PrivacyMovie(i.ToString(),$"sample-{i}.mp4",1,12000,DateTime.Today)).ToArray();
                var factory=typeof(PrivacyWindow).GetMethod("ManagerContents",
                    System.Reflection.BindingFlags.Static | System.Reflection.BindingFlags.NonPublic)!;
                var panel=(FrameworkElement)factory.Invoke(null,[movies,new PrivacyLayout(),
                    (Action<PrivacyLayout,string?>)((_,_)=>{}),(Action<bool?>)(_=>{}),null])!;
                parent.Children.Add(panel);
                var grid=Find<DataGrid>(panel).Single();
                var size=new Size(1140,650);
                void Layout()
                {
                    parent.Measure(size);
                    parent.Arrange(new Rect(size));
                    parent.UpdateLayout();
                }
                Layout();
                Assert.Equal(5000,grid.Items.Count);
                var original=new WeakReference(grid.Items[0]);
                Find<TextBox>(panel).Single().Text="sample-4123.";
                Layout();
                var filtered=new WeakReference(Assert.Single(grid.Items.Cast<object>()));
                parent.Children.Clear();
                Layout();
                return [original,filtered,new(movies[4123])];
            }
        });

    [Fact]
    public void ManagerKeepsTheAppliedScopeAndSortAcrossSearchAndColumnChanges()
        => OnSta("zh-CN", () =>
        {
            PrivacyMovie[] movies = [
                new("b","Beta",1,3000,DateTime.Today.AddDays(-1)),
                new("a","Alpha",3,4000,DateTime.Today),
                new("z","Zephyr",2,5000,DateTime.Today.AddDays(-2))];
            string? chosen = null;
            var factory = typeof(PrivacyWindow).GetMethod("ManagerContents",
                System.Reflection.BindingFlags.Static | System.Reflection.BindingFlags.NonPublic)!;
            var panel = (FrameworkElement)factory.Invoke(null, [movies, new PrivacyLayout(),
                (Action<PrivacyLayout,string?>)((_,key) => chosen = key), (Action<bool?>)(_ => { }), null])!;
            var search = Find<TextBox>(panel).Single();
            var table = Find<DataGrid>(panel).Single();
            string[] Names() => table.Items.Cast<object>().Select(x => x.ToString()!).ToArray();
            Assert.Equal(["Alpha","Beta","Zephyr"], Names());
            var sort = Find<ComboBox>(panel).Single();
            sort.SelectedItem = UiLanguage.T("影片名称") + " ↓";
            search.Text = " A ";
            Assert.Equal(["Beta","Alpha"], Names());
            table.SelectedIndex = 0;
            Click(panel,"紧凑");
            Assert.Equal(29,table.RowHeight);
            Assert.Equal("Beta",table.SelectedItem?.ToString());
            search.Clear();
            Assert.Equal(["Zephyr","Beta","Alpha"], Names());
            Click(panel,"应用");
            Assert.Equal("b",chosen);
            Click(panel,"重置显示");
            Assert.Equal(["Alpha","Beta","Zephyr"], Names());
        });

    [Theory]
    [InlineData(false, "zh-CN", "Light")]
    [InlineData(true, "en-US", "Dark")]
    public void CheckboxScopeSurvivesPagingAndInspectionButNotConfirmedRefilter(bool owner, string language, string theme)
        => OnSta(language, () =>
        {
            var source = new Pages();
            Guid[] exported = [];
            using var browser = new RecordBrowser(source, owner, false, new(), () => { }, (kind, ids, _) =>
            {
                if (kind == RecordCommand.Export) exported = ids;
            });
            foreach (string name in new[] { theme, "Controls" })
                browser.Resources.MergedDictionaries.Add(new ResourceDictionary
                { Source = new Uri($"pack://application:,,,/PotTrace;component/Themes/{name}.xaml") });
            var table = Find<DataGrid>(browser).Single();
            Wait(() => table.Items.Count == 100);
            var size = new Size(818, 342);
            VisualTreeHelper.SetRootDpi(browser, new DpiScale(2, 2));
            browser.Measure(size);
            browser.Arrange(new Rect(size));
            browser.UpdateLayout();
            Assert.True(table.ActualHeight >= 100);
            var rows = Visual<DataGridRow>(table).ToArray();
            Assert.InRange(rows.Length, 1, 20);
            Assert.All(rows, row => Assert.NotEmpty(Visual<DataGridCell>(row)));
            Assert.Equal(owner, table.Columns.Any(c => Equals(c.Header, UiLanguage.T("可见范围"))));
            var boxes = Visual<CheckBox>(table).Take(3).ToArray();
            Assert.False(boxes[0].IsEnabled);
            Toggle(boxes[1]);
            Toggle(boxes[2]);
            browser.Measure(size);
            browser.Arrange(new Rect(size));
            browser.UpdateLayout();
            Assert.True(table.ActualHeight >= 100, $"Insufficient room for rows ({table.ActualHeight})");
            Click(browser, "下一页");
            Wait(() => table.Items.Count == 1);
            Click(browser, UiLanguage.F($"勾选本页 {1} 次"));
            Click(browser, UiLanguage.F($"仅看已选 {3}"));
            Wait(() => table.Items.Count == 3);
            Click(browser, "导出所选");
            Assert.Equal(new[] { source.Id(1), source.Id(2), source.Id(100) }.Order(), exported.Order());
            Click(browser, "返回全部");
            Wait(() => table.Items.Count == 1);
            var search = Find<TextBox>(browser).Single(t =>
                AutomationProperties.GetName(t) == UiLanguage.T("影片名称"));
            search.Text = "missing";
            Click(browser, "筛选 / 刷新");
            Click(browser, "取消");
            Assert.Null(browser.Filter.Search);
            search.Text = "missing";
            Click(browser, "筛选 / 刷新");
            Click(browser, "清空并筛选");
            Wait(() => table.Items.Count == 0 && table.IsEnabled);
            Assert.Equal("missing", browser.Filter.Search);
            Assert.DoesNotContain(Find<Button>(browser), b => Equals(b.Content, UiLanguage.T("导出所选")) && b.IsEnabled);
            browser.Dispose();
            Assert.Empty(search.Text);
            Assert.Null(browser.Content);
            Assert.Null(browser.Filter.Search);
        });

    [Fact]
    public void RefreshKeepsChecksAndMovieButtonLeavesSelectedOnlyViewDirectly()
        => OnSta("en-US", () =>
        {
            bool returned = false;
            using var browser = new RecordBrowser(new Pages(), false, false, new(Offset: 100),
                () => returned = true, (_, _, _) => { });
            var table = Find<DataGrid>(browser).Single();
            Wait(() => table.Items.Count == 1);
            Click(browser, UiLanguage.F($"勾选本页 {1} 次"));
            Click(browser, "筛选 / 刷新");
            Wait(() => table.IsEnabled);
            Click(browser, UiLanguage.F($"仅看已选 {1}"));
            Wait(() => table.IsEnabled);
            Click(browser, "按影片");
            Assert.True(returned);
        });

    [Fact]
    public void SourceAndDurationFilterChangesRetainMovieContextAndValidationRejectsReversedBounds()
        => OnSta("zh-CN", () =>
        {
            var collection = new RecordFolder(Guid.NewGuid(), "private-list", true, 1);
            var pages = new Pages(folders: [collection]);
            using var browser = new RecordBrowser(pages, true, false,
                new(MovieKey: "one", From: new(2026, 11, 16)), () => { }, (_, _, _) => { });
            var table = Find<DataGrid>(browser).Single();
            Wait(() => table.Items.Count == 100);
            TextBox Field(string key) => Find<TextBox>(browser).Single(box => AutomationProperties.GetName(box) == key);
            Field("文件来源").Text = "  cut.mp4  ";
            Click(browser, "更多筛选");
            Field("最少实播秒数").Text = "60";
            Field("实播不足秒数").Text = "15";
            Click(browser, "应用");
            Assert.Null(browser.Filter.MaxPlayedMs);
            Field("最少实播秒数").Text = "10";
            Find<ComboBox>(browser).Single(box => AutomationProperties.GetName(box) == "可见范围").SelectedIndex = 3;
            Click(browser, "应用");
            Wait(() => table.IsEnabled);
            var filter = browser.Filter;
            Assert.Equal("cut.mp4", filter.Source);
            Assert.Equal("one", filter.MovieKey);
            Assert.Equal(new DateOnly(2026, 11, 16), filter.From);
            Assert.Equal(10000L, filter.MinPlayedMs);
            Assert.Equal(15000L, filter.MaxPlayedMs);
            Assert.Equal(RecordVisibility.Automatic, filter.Visibility);
            Click(browser, "更多筛选");
            var secret = Field("最少实播秒数");
            var list = Assert.Single(Find<ComboBox>(browser), box => AutomationProperties.GetName(box) == "清单");
            var date = Assert.Single(Find<DatePicker>(browser), picker => picker.SelectedDate.HasValue);
            Assert.Contains(collection.Name, list.Items.Cast<string>());
            browser.Dispose();
            Assert.Empty(secret.Text);
            Assert.Empty(AutomationProperties.GetName(secret));
            Assert.Empty(list.Items);
            Assert.Null(date.SelectedDate);
        });

    [Fact]
    public async Task UndoRestoresOnlyChangedMembershipAndPairComparisonHasNoDefaultSelection()
    {
        var temp = Directory.CreateTempSubdirectory();
        try
        {
            var db = await Database.CreateAsync(Path.Combine(temp.FullName, "test.db"));
            var library = new RecordLibrary(db);
            string path = @"D:\samples\one.mp4";
            var source = MovieIdentity.SourceId(path, "v1");
            var instance = Guid.NewGuid();
            Guid[] ids = [Guid.NewGuid(), Guid.NewGuid()];
            using (var c = new SqliteConnection($"Data Source={db.Path};Pooling=False"))
            {
                c.Open();
                using var query = c.CreateCommand();
                query.CommandText = """
                    INSERT INTO MediaSource VALUES ($source, 'one', $path);
                    INSERT INTO LibraryGroup(GroupId,PrimaryId) VALUES ('one', $source);
                    INSERT INTO SourceGroup(SourceId,GroupId,OriginalName) VALUES ($source,'one','one.mp4');
                    """;
                query.Parameters.AddWithValue("$source", source.ToString());
                query.Parameters.AddWithValue("$path", path);
                query.ExecuteNonQuery();
                for (int i = 0; i < 2; i++)
                {
                    var time = DateTimeOffset.UnixEpoch.AddSeconds(i);
                    var session = new SessionRecord
                    {
                        SessionId = ids[i], SourceId = source, MovieKey = "one", SourcePath = path, InstanceId = instance,
                        StartedUtc = time, EndedUtc = time.AddSeconds(20), StayMs = 20000, PlayedMs = 12000,
                        IsValid = true, Interruptions = 0
                    };
                    query.Parameters.Clear();
                    query.CommandText = "INSERT INTO Session VALUES ($id, $source, 'one', '1970-01-01', $start, 1, 12000, $json)";
                    query.Parameters.AddWithValue("$id", ids[i].ToString());
                    query.Parameters.AddWithValue("$source", source.ToString());
                    query.Parameters.AddWithValue("$start", time.ToString("O"));
                    query.Parameters.AddWithValue("$json", JsonSerializer.Serialize(session));
                    query.ExecuteNonQuery();
                }
            }
            var tag = library.Edit(new(RecordAction.CreateTag, Name: "My tag")).Folder!.Value;
            library.Edit(new(RecordAction.Add, [ids[0]], tag));
            OnSta("zh-CN", () =>
            {
                Guid[] exported = [];
                using var browser = new RecordBrowser(library, false, false, new(Review: ReviewReason.Duplicate),
                    () => { }, (_, records, _) => exported = records);
                var table = Find<DataGrid>(browser).Single();
                Wait(() => table.Items.Count == 2);
                Click(browser, "勾选本页 2 次");
                Click(browser, "加标签");
                Wait(() => Find<Button>(browser).Any(b => Equals(b.Content, "全部添加") && b.IsEnabled));
                Click(browser, "全部添加");
                Wait(() => table.IsEnabled);
                Assert.Equal(2, library.Read(new(Tags: [tag])).Total);
                Click(browser, "撤销");
                Wait(() => table.IsEnabled);
                Assert.Equal(ids[0], Assert.Single(library.Select(new(Tags: [tag])).Ids));
                Click(browser, "清空选择");
                table.SelectedIndex = 0;
                Click(browser, "核对原因");
                Click(browser, "对照");
                Wait(() => Find<Button>(browser).Any(b => Equals(b.Content, "选择 B…")));
                Click(browser, "稍后处理");
                Assert.Empty(exported);
                Assert.DoesNotContain(Find<Button>(browser), b => Equals(b.Content, "导出所选") && b.IsEnabled);
                Click(browser, "核对原因");
                Click(browser, "对照");
                Wait(() => Find<Button>(browser).Any(b => Equals(b.Content, "选择 B…")));
                Click(browser, "选择 B…");
                Click(browser, "导出所选");
                Assert.Equal([ids[0]], exported);
            });
        }
        finally { SqliteConnection.ClearAllPools(); temp.Delete(true); }
    }

    [Fact]
    public void CancelledSelectAllNeverReplacesThePreviousScope()
        => OnSta("zh-CN", () =>
        {
            using var started = new ManualResetEventSlim();
            using var gate = new ManualResetEventSlim();
            using var complete = new ManualResetEventSlim();
            var source = new Pages(select: () =>
            {
                started.Set();
                gate.Wait(TimeSpan.FromSeconds(5));
                complete.Set();
                return new RecordScope([Guid.NewGuid()], 100);
            });
            Guid[] exported = [];
            using var browser = new RecordBrowser(source, true, false, new(Offset: 100), () => { },
                (_, ids, _) => exported = ids);
            var table = Find<DataGrid>(browser).Single();
            Wait(() => table.Items.Count == 1);
            Click(browser, "勾选本页 1 次");
            Click(browser, "选择全部 100 次");
            Wait(() => started.IsSet);
            Click(browser, "取消");
            gate.Set();
            Wait(() => complete.IsSet);
            Dispatcher.CurrentDispatcher.Invoke(() => { }, DispatcherPriority.ApplicationIdle);
            Click(browser, "导出所选");
            Assert.Equal([source.Id(100)], exported);
        });

    [Fact]
    public void FirstPageQueriesOnceOffDispatcherAndCanRetryAfterEarlyFailure()
        => OnSta("zh-CN", () =>
        {
            int reads=0;
            var ui=Dispatcher.CurrentDispatcher;
            bool onUi=false;
            var source=new Pages(()=>
            {
                onUi|=ui.CheckAccess();
                if(Interlocked.Increment(ref reads)==1)throw new System.IO.IOException();
            });
            using var browser=new RecordBrowser(source,true,false,new(Offset:100),()=>{},(_,_,_)=>{});
            var table=Find<DataGrid>(browser).Single();
            Wait(()=>Find<Button>(browser).Any(b=>Equals(b.Content,"暂时无法加载，重试")));
            Assert.Null(table.ItemsSource);
            Assert.Equal(1,reads);
            Click(browser,"暂时无法加载，重试");
            Wait(()=>table.Items.Count==1 && table.IsEnabled);
            Assert.False(onUi);
            Assert.Equal(2,reads);
        });

    [Fact]
    public void FirstReadLaysOutTheTableOnlyWhenItsRowsAreReady()
        => OnSta("zh-CN", () =>
        {
            using var gate = new ManualResetEventSlim();
            using var browser = new RecordBrowser(new Pages(() => gate.Wait(TimeSpan.FromSeconds(5))),
                true, false, new(), () => { }, (_, _, _) => { });
            var table = Find<DataGrid>(browser).Single();
            void Layout()
            {
                var size = new Size(1140,650);
                browser.Measure(size);
                browser.Arrange(new Rect(size));
                browser.UpdateLayout();
            }
            try
            {
                Layout();
                Assert.False(table.IsEnabled);
                Assert.Empty(Visual<System.Windows.Controls.Primitives.DataGridColumnHeader>(table));
            }
            finally { gate.Set(); }
            Wait(() => table.IsEnabled && table.Items.Count == 100);
            Layout();
            Assert.NotEmpty(Visual<DataGridRow>(table));
            Assert.NotEmpty(Visual<System.Windows.Controls.Primitives.DataGridColumnHeader>(table));
        });

    [Fact]
    public void DisposeClearsThePendingPageAndDoesNotReopenOnLateRead()
        => OnSta("zh-CN", () =>
        {
            using var gate = new ManualResetEventSlim();
            using var started = new ManualResetEventSlim();
            using var completed = new ManualResetEventSlim();
            using var browser = new RecordBrowser(new Pages(() =>
            {
                started.Set();
                gate.Wait(TimeSpan.FromSeconds(5));
                completed.Set();
            }), true, true, new(Search: "private"), () => { }, (_, _, _) => { });
            var table = Find<DataGrid>(browser).Single();
            Wait(() => started.IsSet);
            browser.Dispose();
            gate.Set();
            Wait(() => completed.IsSet);
            Dispatcher.CurrentDispatcher.Invoke(() => { }, DispatcherPriority.ApplicationIdle);
            Assert.Null(table.ItemsSource);
            Assert.Null(browser.Content);
            Assert.Null(browser.Filter.Search);
        });

    [Fact]
    public void ClosingOwnerMovieListReleasesFavoriteRows()
        => OnSta("zh-CN", () =>
        {
            var row = Visit();
            DrainAndCollect();
            Assert.False(row.IsAlive);

            [MethodImpl(MethodImplOptions.NoInlining)]
            static WeakReference Visit()
            {
                var table = new DataGrid { AutoGenerateColumns = false, IsReadOnly = true };
                var host = new Grid { Children = { table } };
                foreach (string name in new[] { "Dark", "Controls" })
                    host.Resources.MergedDictionaries.Add(new ResourceDictionary
                    { Source = new Uri($"pack://application:,,,/PotTrace;component/Themes/{name}.xaml") });
                var movies = new[] { new PrivacyMovie("id", "sample.mp4", 1, 12000, DateTime.Today) };
                var fill = typeof(PrivacyWindow).GetMethod("SetMovies",
                    System.Reflection.BindingFlags.Static | System.Reflection.BindingFlags.NonPublic)!;
                fill.Invoke(null, [table, movies, new PrivacyLayout(), null, new HashSet<string> { "id" }, (Action<string>)(_ => { })]);
                var size = new Size(820, 400);
                host.Measure(size);
                host.Arrange(new Rect(size));
                host.UpdateLayout();
                var star = Assert.Single(Visual<Button>(table), b => Equals(b.Content, "★"));
                Assert.Equal("取消收藏影片", AutomationProperties.GetName(star));
                return new WeakReference(table.Items[0]);
            }
        });

    [Fact]
    public void DisposedPagesReleaseTheirRowsAndViewsWhileTheHostStaysOpen()
        => OnSta("zh-CN", () =>
        {
            var host = new Grid();
            foreach (string name in new[] { "Dark", "Controls" })
                host.Resources.MergedDictionaries.Add(new ResourceDictionary
                { Source = new Uri($"pack://application:,,,/PotTrace;component/Themes/{name}.xaml") });
            var pages = Enumerable.Range(0, 4).Select(_ => Visit(host)).ToArray();
            DrainAndCollect();
            Assert.All(pages, page => Assert.False(page.View.IsAlive, "Disposed view survived"));
            Assert.All(pages, page => Assert.False(page.Selected.IsAlive, "Selected row survived"));
            Assert.All(pages, page => Assert.False(page.Last.IsAlive, "Off-screen row survived"));
            GC.KeepAlive(host);

            [MethodImpl(MethodImplOptions.NoInlining)]
            static (WeakReference View, WeakReference Selected, WeakReference Last) Visit(Grid host)
            {
                using var browser = new RecordBrowser(new Pages(), true, false, new(), () => { }, (_, _, _) => { });
                host.Children.Add(browser);
                var table = Find<DataGrid>(browser).Single();
                Wait(() => table.Items.Count == 100);
                var size = new Size(1140, 650);
                host.Measure(size);
                host.Arrange(new Rect(size));
                host.UpdateLayout();
                table.SelectedIndex = 1;
                var line = new WeakReference(table.SelectedItem);
                host.Children.Remove(browser);
                return (new WeakReference(browser), line, new WeakReference(table.Items[99]));
            }
        });

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public void PendingReadDoesNotKeepADisposedViewAlive(bool reload)
        => OnSta("zh-CN", () =>
        {
            using var started = new ManualResetEventSlim();
            using var gate = new ManualResetEventSlim();
            using var finished = new ManualResetEventSlim();
            int reads = 0;
            var source = new Pages(() =>
            {
                if (reload && Interlocked.Increment(ref reads) == 1) return;
                started.Set();
                gate.Wait(TimeSpan.FromSeconds(10));
                finished.Set();
            });
            try
            {
                var view = Visit(source, started, reload);
                DrainAndCollect();
                Assert.False(finished.IsSet);
                Assert.False(view.IsAlive);
            }
            finally
            {
                gate.Set();
                Wait(() => finished.IsSet);
            }

            [MethodImpl(MethodImplOptions.NoInlining)]
            static WeakReference Visit(Pages source, ManualResetEventSlim started, bool reload)
            {
                using var browser = new RecordBrowser(source, true, true, new(), () => { }, (_, _, _) => { });
                if (reload)
                {
                    var table = Find<DataGrid>(browser).Single();
                    Wait(() => table.Items.Count == 100);
                    browser.Reload();
                }
                Wait(() => started.IsSet);
                return new WeakReference(browser);
            }
        });

    [Theory]
    [InlineData("PrepareCollection")]
    [InlineData("ReviewMovie")]
    public void PendingMovieSelectionDoesNotKeepAClosedWorkspaceAlive(string operation)
        => OnSta("zh-CN", () =>
        {
            using var started = new ManualResetEventSlim();
            using var gate = new ManualResetEventSlim();
            using var finished = new ManualResetEventSlim();
            var source = new Pages(select: () =>
            {
                started.Set();
                gate.Wait(TimeSpan.FromSeconds(10));
                finished.Set();
                return new RecordScope([], 0);
            });
            try
            {
                var workspace = Visit(source, operation, started);
                DrainAndCollect();
                Assert.False(finished.IsSet);
                Assert.False(workspace.IsAlive);
            }
            finally
            {
                gate.Set();
                Wait(() => finished.IsSet);
            }

            [MethodImpl(MethodImplOptions.NoInlining)]
            static WeakReference Visit(Pages source, string operation, ManualResetEventSlim started)
            {
                const System.Reflection.BindingFlags flags = System.Reflection.BindingFlags.Instance |
                    System.Reflection.BindingFlags.NonPublic;
                var type = typeof(RecordBrowser).Assembly.GetType("PotTrace.App.Views.RecordWorkspace", true)!;
                using var workspace = (IDisposable)Activator.CreateInstance(type, flags, null,
                    [source, new RecordFilter(), (Action)(() => { }), (Func<Microsoft.Win32.CommonDialog, bool>)(_ => false),
                     null, null, null, false], null)!;
                type.GetMethod(operation, flags)!.Invoke(workspace, null);
                Wait(() => started.IsSet);
                return new WeakReference(workspace);
            }
        });

    private static void DrainAndCollect()
    {
        for (int i = 0; i < 3; i++)
        {
            Dispatcher.CurrentDispatcher.Invoke(() => { }, DispatcherPriority.ApplicationIdle);
            GC.Collect();
            GC.WaitForPendingFinalizers();
        }
    }

    [Theory]
    [InlineData("zh-CN", "历史版本未采集中断信息")]
    [InlineData("en-US", "The earlier version did not record interruption data.")]
    public void StateIsIndependentOfAccessAndInterruptionDetails(string language,string historical)
        => OnSta(language, () =>
        {
            var source=new Pages(count:4);
            var legacy=source.Row(1);
            var clean=source.Row(2);
            var affected=source.Row(3);
            source.Set(1,legacy with {Grant=new(legacy.Session.SessionId,"Shared")});
            source.Set(2,clean with {Session=clean.Session with {Interruptions=0}});
            source.Set(3,affected with {Grant=new(affected.Session.SessionId,"Automatic"), Automatic=true,
                Session=affected.Session with { Interruptions=2, LastInterruption="Suspended" },
                Reasons=[ReviewReason.Interrupted,ReviewReason.Short]});
            using var browser=new RecordBrowser(source,true,false,new(Review:ReviewReason.All),()=>{},(_,_,_)=>{});
            var grid=Find<DataGrid>(browser).Single();
            Wait(()=>grid.Items.Count==4);
            string Cell(int i,string property) => (string)grid.Items[i].GetType().GetProperty(property)!.GetValue(grid.Items[i])!;
            Assert.Equal(UiLanguage.T("进行中"),Cell(0,"State"));
            for(int i=1;i<=3;i++) Assert.Equal(UiLanguage.T("已结束"),Cell(i,"State"));
            Assert.Equal(UiLanguage.T("访客可见"),Cell(1,"Access"));
            Assert.Equal(UiLanguage.T("仅本人"),Cell(2,"Access"));
            Assert.Equal(UiLanguage.T("自动公开"),Cell(3,"Access"));
            Assert.Contains(UiLanguage.T("短时观看"),Cell(3,"Review"));
            Assert.Equal(historical,ViewModels.MainViewModel.QualityNotice(source.Row(1).Session));
            Assert.Equal(UiLanguage.T("未检测到中断"),ViewModels.MainViewModel.QualityNotice(source.Row(2).Session));
            var notice=ViewModels.MainViewModel.QualityNotice(source.Row(3).Session);
            Assert.Contains("2",notice);
            Assert.Contains(UiLanguage.T("系统挂起"),notice);
        });

    [Fact]
    public void RecyclingCellsSwitchesBothPlaybackAndCheckStateBySessionId()
        => OnSta("zh-CN", () =>
        {
            var source=new Pages(count:200);
            Guid[] exported=[];
            using var browser=new RecordBrowser(source,true,false,new(),()=>{},
                (action,ids,_)=>{ if(action==RecordCommand.Export)exported=ids; });
            var table=Find<DataGrid>(browser).Single();
            var size=new Size(1140,650);
            CheckBox[] Boxes()
            {
                Wait(()=>table.Items.Count==100 && table.IsEnabled);
                browser.Measure(size);
                browser.Arrange(new Rect(size));
                browser.UpdateLayout();
                return Visual<CheckBox>(table).Take(2).ToArray();
            }
            var page1=Boxes();
            Assert.False(page1[0].IsEnabled);
            Toggle(page1[1]);
            Click(browser,"下一页");
            var page2=Boxes();
            Assert.True(page2[0].IsEnabled);
            Assert.False(page2[1].IsChecked);
            Toggle(page2[0]);
            Click(browser,"上一页");
            var restored=Boxes();
            Assert.False(restored[0].IsEnabled);
            Assert.True(restored[1].IsChecked);
            Click(browser,"导出所选");
            Assert.Equal(new[] {source.Id(1),source.Id(100)}.Order(),exported.Order());
        });

    private static void Toggle(CheckBox check)
    {
        // ToggleButton.OnToggle preserves the cell binding when the user clicks.
        check.SetCurrentValue(CheckBox.IsCheckedProperty, !check.IsChecked);
        check.RaiseEvent(new RoutedEventArgs(CheckBox.ClickEvent));
    }

    private static void Click(DependencyObject root, string key)
    {
        var button = Assert.Single(Find<Button>(root), b => Equals(b.Content, UiLanguage.T(key)) && b.IsEnabled);
        button.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
    }

    private static IEnumerable<T> Find<T>(DependencyObject root)
    {
        if (root is T item) yield return item;
        foreach (var child in LogicalTreeHelper.GetChildren(root).OfType<DependencyObject>())
        foreach (var descendant in Find<T>(child)) yield return descendant;
    }

    private static IEnumerable<T> Visual<T>(DependencyObject root)
    {
        if (root is T item) yield return item;
        for (int i = 0; i < VisualTreeHelper.GetChildrenCount(root); i++)
        foreach (var child in Visual<T>(VisualTreeHelper.GetChild(root, i))) yield return child;
    }

    private static void Wait(Func<bool> condition)
    {
        var clock = System.Diagnostics.Stopwatch.StartNew();
        do
        {
            Dispatcher.CurrentDispatcher.Invoke(() => { }, DispatcherPriority.Background);
            if (condition()) return;
            Thread.Sleep(5);
        } while (clock.Elapsed < TimeSpan.FromSeconds(4));
        Assert.True(condition());
    }

    private static void OnSta(string language, Action test)
    {
        Exception? failure = null;
        var thread = new Thread(() =>
        {
            var previous = UiLanguage.Current.Code;
            try
            {
                SynchronizationContext.SetSynchronizationContext(new DispatcherSynchronizationContext());
                UiLanguage.SetLanguage(language);
                test();
            }
            catch (Exception error) { failure = error; }
            finally
            {
                UiLanguage.SetLanguage(previous);
                Dispatcher.CurrentDispatcher.InvokeShutdown();
            }
        });
        thread.SetApartmentState(ApartmentState.STA);
        thread.Start();
        Assert.True(thread.Join(TimeSpan.FromSeconds(20)));
        if (failure != null) ExceptionDispatchInfo.Capture(failure).Throw();
    }

    // A paged worker response. One active row and exactly one item on the second page.
    private sealed class Pages(Action? read = null, Func<RecordScope>? select = null, int count = 101,
        RecordFolder[]? folders = null) : IRecordLibrary
    {
        private readonly RecordRow[] rows = Enumerable.Range(0, count).Select(i =>
            new RecordRow(new SessionRecord
            {
                SessionId = Guid.NewGuid(), IsValid = true, PlayedMs = 12000,
                EndedUtc = i == 0 ? null : DateTimeOffset.UtcNow
            }, "one", "private", false, [], [], [], [])).ToArray();
        internal RecordRow Row(int index) => rows[index];
        internal void Set(int index,RecordRow value) => rows[index]=value;
        internal Guid Id(int position) => rows[position].Session.SessionId;
        public RecordPage Read(RecordFilter filter)
        {
            read?.Invoke();
            var matches = rows.Where(x => filter.Search != "missing" &&
                (filter.Selected == null || filter.Selected.Contains(x.Session.SessionId))).ToArray();
            return new(matches.Skip(filter.Offset).Take(100).ToArray(), matches.Length, 12000 * matches.Length,
                matches.Count(x => x.Session.EndedUtc != null), folders ?? []);
        }
        public RecordChange Edit(RecordEdit edit) => throw new NotSupportedException();
        public RecordScope Select(RecordFilter filter) => select?.Invoke() ?? throw new NotSupportedException();
    }
}
