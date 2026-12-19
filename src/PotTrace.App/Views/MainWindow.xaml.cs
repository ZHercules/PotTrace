using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Threading;
using PotTrace.App.Controls;
using PotTrace.App.Services;
using PotTrace.App.ViewModels;
using PotTrace.Core;
using PotTrace.Storage;
using MessageBox=System.Windows.MessageBox;
using CaptureMode=PotTrace.Core.CaptureMode;
namespace PotTrace.App.Views;
public partial class MainWindow:Window
{
    private readonly App host;
    private readonly HistoryRepository repository;
    private readonly MainViewModel vm;
    private readonly MovieLibrary library;
    private HistorySnapshot? details;
    private string? detailMovie;
    private Guid? sourceFilter;
    private CancellationTokenSource? detailRead;
    private string? requestedMovie;
    private bool preserveSelection;
    private bool libraryDialogOpen;
    private Border? listPanel;
    private Action? backFromPanel;
    private IInputElement? previousFocus;
    private Guid? currentSource;
    private string? currentName;
    private long currentNameRequest;
    private int page;
    private long detailGeneration;
    private bool loading;
    private bool refreshing;
    private bool refreshAgain;
    private HistoryFilter filter=new();
    private PrivacyLayout layout=new();
    public MainWindow(App host)
    {
        this.host=host;repository=new(host.Database);library=new(host.Database);vm=new((scope,ct)=>Task.Run(()=>repository.GetMoviesAsync(scope,ct),ct),host.Settings.Mode);InitializeComponent();
        WindowSizing.Fit(this);
        UpdateLanguageMenu();
        ShowProduct();
        PrivacyWindow.AttachEntry(this,ProductBadge,
            ()=>listPanel==null && !libraryDialogOpen && host.Privacy==null && Movies.ContextMenu?.IsOpen!=true,
            ()=>PrivacyWindow.Setup(this,host));
        PreviewKeyDown+=(_,e)=>
        {
            if(e.Key!=Key.Escape || backFromPanel==null || Keyboard.FocusedElement is System.Windows.Controls.ComboBox {IsDropDownOpen:true})return;
            e.Handled=true;
            backFromPanel();
        };
        Overview.SegmentSelected += ShowSegment;
        Overview.SetModes(host.Settings.CompactClock, host.Settings.CompactHeat);
        Overview.ModesChanged += async (clock,heat) => await Run(() => host.SaveChartModesAsync(clock,heat));
        Loaded+=async (_,_)=>await Run(RefreshAsync);
        var statusTimer=new DispatcherTimer(TimeSpan.FromSeconds(1),DispatcherPriority.Background,(_,_)=>UpdateStatus(),Dispatcher);statusTimer.Start();
        bool hadPlayer=false;
        var refreshTimer=new DispatcherTimer(TimeSpan.FromSeconds(5),DispatcherPriority.Background,async (_,_)=>{
            if(!IsVisible || refreshing || Overview.IsBuilding || listPanel!=null || libraryDialogOpen || Movies.SelectedItems.Count>1 || Movies.ContextMenu?.IsOpen==true)return;
            bool active=host.PlayerCount>0;
            if(active || hadPlayer)await Run(RefreshAsync);
            hadPlayer=active;
        },Dispatcher);refreshTimer.Start();
        IsVisibleChanged+=async (_,_)=>{if(IsLoaded && IsVisible)await Run(RefreshAsync);};
        Closed+=(_,_)=>{statusTimer.Stop();refreshTimer.Stop();detailRead?.Cancel();};
    }
    private async Task Run(Func<Task> operation)
    {try{await operation();}
    catch(InsufficientSpaceException){MessageBox.Show(this,L.T("磁盘空间不足，请释放空间后重试。"),L.T("操作未完成"),MessageBoxButton.OK,MessageBoxImage.Warning);}
    catch(Exception ex){MessageBox.Show(this,ex.Message,L.T("操作未完成"),MessageBoxButton.OK,MessageBoxImage.Warning);}}
    private async Task RefreshAsync()
    {
        if(refreshing){refreshAgain=true;return;}
        refreshing=true;
        try {
            do {refreshAgain=false;await RefreshOnceAsync();} while(refreshAgain);
        }finally{refreshing=false;}
    }

    private async Task RefreshOnceAsync()
    {
        var selected=requestedMovie ?? (Movies.SelectedItem as MovieRow)?.MovieKey;
        requestedMovie=null;
        filter=new(FromDate.SelectedDate is {} f?DateOnly.FromDateTime(f):null,ToDate.SelectedDate is {} t?DateOnly.FromDateTime(t):null,Search.Text.Trim() is {Length:>0} text?text:null,Offset:page*100,Limit:100)
            {Sort=layout.Sort,Descending=layout.Descending};
        var initialSelection=Movies.SelectedItem as MovieRow;
        await vm.RefreshAsync(filter,default);
        if(libraryDialogOpen || Movies.ContextMenu?.IsOpen==true)return;
        var keep=Movies.SelectedItems.Cast<MovieRow>().Select(x=>x.MovieKey).ToHashSet();
        if(!ReferenceEquals(initialSelection,Movies.SelectedItem))selected=(Movies.SelectedItem as MovieRow)?.MovieKey;
        preserveSelection=true;
        try
        {
            Movies.ItemsSource=vm.Movies.Select(x=>new MovieRow(x)).ToArray();
            Movies.SelectedItem=Movies.Items.Cast<MovieRow>().FirstOrDefault(x=>x.MovieKey==selected)??Movies.Items.Cast<MovieRow>().FirstOrDefault();
            if(keep.Count>1)foreach(var row in Movies.Items.Cast<MovieRow>().Where(x=>keep.Contains(x.MovieKey)))
                if(!Movies.SelectedItems.Contains(row))Movies.SelectedItems.Add(row);
        }
        finally {preserveSelection=false;}
        EmptyText.Visibility=vm.Movies.Count==0?Visibility.Visible:Visibility.Collapsed;
        SummaryText.Text=L.F($"本页 {vm.Movies.Count} 部 · {vm.Movies.Sum(x=>x.OpenCount)} 次");PageText.Text=L.F($"第 {page+1} 页");
        UpdateStatus(refreshName:true);
        await LoadSelectedMovieAsync();
    }
    private void UpdateStatus(bool refreshName=false)
    {
        if(host.Privacy!=null)return;
        PauseButton.Content=!host.Settings.Enabled?L.T("启用统计"):host.Settings.RecordingPaused?L.T("恢复统计"):L.T("暂停统计");
        StatusText.Text=L.F($"{(!host.Settings.Enabled?L.T("统计已关闭"):host.Settings.RecordingPaused?L.T("统计已暂停"):host.PlayerCount==0?(host.IsMpv?L.T("等待 mpv 连接"):L.T("等待 PotPlayer 连接")):host.Status)}  ·  {host.PlayerCount} 个播放器  ·  {(host.Settings.Mode==CaptureMode.Simple?L.T("精简"):L.T("详细"))}采集  ·  时长按实际播放时间累计");
        var latest=host.Latest;
        Guid? id=latest?.SourcePath is {} path ? MovieIdentity.SourceId(path,latest.SourceVersion) : null;
        if(currentSource!=id || (refreshName && id.HasValue))
        {
            if(currentSource!=id)currentName=null;
            currentSource=id;
            long request=++currentNameRequest;
            if(id is {} source)_=ResolveCurrentNameAsync(source,request);
        }
        if (host.IsMpv && host.PlayerCount==0) latest=null;
        CurrentText.Text=host.IsMpv && latest?.SourcePath is null
            ? L.T("请用随附的 mpv.exe 打开本地视频，播放统计将自动启动。")
            : latest?.SourcePath is {} file
                ? host.IsMpv
                    ? L.F($"当前：{currentName??Path.GetFileName(file)}  ·  {latest.State}  ·  mpv")
                    : L.F($"当前：{currentName??Path.GetFileName(file)}  ·  {latest.State}  ·  位置与倍速使用采样估算")
                : L.T("首次启用：PotPlayer → 选项 → 扩展功能 → 播放统计 → 勾选 PotTrace");
        CurrentText.ToolTip=latest?.SourcePath;
        var active=host.Writer.Activity.FirstOrDefault(x=>x.InstanceId==latest?.InstanceId && x.MediaEpoch==latest.MediaEpoch);if(active is not null)CurrentText.Text+="  ·  "+MainViewModel.SessionStatus(active);
    }
    private async Task ResolveCurrentNameAsync(Guid source,long request)
    {
        try
        {
            var name=await Task.Run(()=>library.GetDisplayNameAsync(source,default));
            if(request==currentNameRequest){currentName=name;UpdateStatus();}
        }
        catch(Microsoft.Data.Sqlite.SqliteException){ /* The original filename remains available during restore. */ }
    }
    private void SetDetailed(bool value){vm.DetailedView=value;DetailPanel.Visibility=value?Visibility.Visible:Visibility.Collapsed;MovieColumn.Width=new GridLength(value?4:1,GridUnitType.Star);DetailColumn.Width=new GridLength(value?6:0,GridUnitType.Star);}
    private async void ViewChanged(object sender,RoutedEventArgs e)
    {
        if(DetailPanel is null)return;
        SetDetailed(sender==DetailedChoice);
        await Run(LoadSelectedMovieAsync);
    }
    private async void RefreshClick(object sender,RoutedEventArgs e){page=0;await Run(RefreshAsync);}
    private async void SearchKey(object sender,System.Windows.Input.KeyEventArgs e){if(e.Key==Key.Enter){page=0;await Run(RefreshAsync);}}
    private async void PreviousClick(object sender,RoutedEventArgs e){page=Math.Max(0,page-1);await Run(RefreshAsync);}
    private async void NextClick(object sender,RoutedEventArgs e){if(vm.Movies.Count==100){page++;await Run(RefreshAsync);}}
    private async void MovieSelected(object sender,SelectionChangedEventArgs e)
    {
        if(!preserveSelection)await Run(LoadSelectedMovieAsync);
    }

    private async Task LoadSelectedMovieAsync()
    {
        long generation=++detailGeneration;
        detailRead?.Cancel();
        var movie=Movies.SelectedItem as MovieRow;
        if(movie?.MovieKey!=detailMovie || movie is null)
        {
            detailMovie=movie?.MovieKey;
            sourceFilter=null;
            ClearDetails();
        }
        if(movie is null || !vm.DetailedView)return;
        using var read=new CancellationTokenSource();
        detailRead=read;
        var scope=filter with {MovieKey=movie.MovieKey,Offset=0,SourceId=null};
        try
        {
            var snapshot=await Task.Run(()=>repository.GetSnapshotAsync(scope,read.Token),read.Token);
            if(generation!=detailGeneration)return;
            Guid? selectedSession=(Sessions.SelectedItem as SessionRow)?.Record.SessionId;
            details=snapshot;
            var choices=new List<SourceRow>{new(null,L.T("全部来源"))};
            choices.AddRange(snapshot.Sources.Select(x=>new SourceRow(x.SourceId,x.Path)));
            loading=true;
            try
            {
                Sources.ItemsSource=choices;
                Sources.SelectedItem=choices.FirstOrDefault(x=>x.Id==sourceFilter)??choices[0];
                sourceFilter=(Sources.SelectedItem as SourceRow)?.Id;
            }
            finally {loading=false;}
            ShowScope(selectedSession);
        }
        catch(OperationCanceledException) when(read.IsCancellationRequested) { }
        finally {if(ReferenceEquals(detailRead,read))detailRead=null;}
    }

    private void ClearDetails()
    {
        details=null;
        loading=true;
        try {Sources.ItemsSource=null;Sessions.ItemsSource=null;}
        finally {loading=false;}
        ClearSession();
        Overview.Clear();
    }

    private void ClearSession()
    {
        Segments.ItemsSource=null;Hotspots.ItemsSource=null;Notice.Text="";
        Timeline.SetSegments([]);Heat.SetHeat([]);
    }

    private void SourceChanged(object sender,SelectionChangedEventArgs e)
    {
        if(loading)return;
        sourceFilter=(Sources.SelectedItem as SourceRow)?.Id;
        Overview.Clear();
        ShowScope(null);
    }

    private void ShowScope(Guid? selectedSession)
    {
        if(details is null || Movies.SelectedItem is not MovieRow movie)return;
        var sessions=MainViewModel.VisibleSessions(details,sourceFilter,selectedSession).Select(x=>new SessionRow(x)).ToArray();
        loading=true;
        try
        {
            Sessions.ItemsSource=sessions;
            Sessions.SelectedItem=sessions.FirstOrDefault(x=>x.Record.SessionId==selectedSession)??sessions.FirstOrDefault();
        }
        finally {loading=false;}
        if(SessionTab.IsSelected)ShowSession();
        else Overview.SetSnapshot(details,movie.FileName,sourceFilter);
    }

    private void DetailTabChanged(object sender,SelectionChangedEventArgs e)
    {
        if(!ReferenceEquals(e.OriginalSource,sender) || details is null || Movies.SelectedItem is not MovieRow movie)return;
        if(SessionTab.IsSelected)ShowSession();
        else Overview.SetSnapshot(details,movie.FileName,sourceFilter);
    }

    private void SessionSelected(object sender,SelectionChangedEventArgs e)
    {
        if(!loading)ShowSession();
    }

    private void ShowSession()
    {
        if(details is null || Sessions.SelectedItem is not SessionRow row){ClearSession();return;}
        var segments=details.Segments.Where(x=>x.SessionId==row.Record.SessionId).OrderBy(x=>x.Order).ToArray();
        Notice.Text=MainViewModel.DetailNotice(row.Record)+L.F($"  短片段合计：{Duration(row.Record.ShortPlayedMs)}");
        Segments.ItemsSource=segments.Select(x=>new SegmentRow(x)).ToArray();Timeline.SetSegments(segments,row.Record.Quality);
        var heat=HeatmapBuilder.Build(details.Segments.Where(x=>x.SourceId==row.Record.SourceId));
        Heat.SetHeat(heat);
        Hotspots.ItemsSource=heat.Where(x=>x.Count>=2).OrderByDescending(x=>x.Count).ThenByDescending(x=>x.EndMs-x.StartMs).Select(x=>new HotspotRow(x)).ToArray();
    }

    private void ShowSegment(Guid sessionId,Guid segmentId)
    {
        if(details is null)return;
        DetailTabs.SelectedItem=SessionTab;
        ShowScope(sessionId);
        if(Sessions.SelectedItem is SessionRow row)Sessions.ScrollIntoView(row);
        var segment=Segments.Items.Cast<SegmentRow>().FirstOrDefault(x=>x.Record.SegmentId==segmentId);
        if(segment is not null){Segments.SelectedItem=segment;Segments.ScrollIntoView(segment);}
    }
    private void HotspotSelected(object sender,SelectionChangedEventArgs e)
    {
        if(Hotspots.SelectedItem is not HotspotRow hot)return;
        var match=Segments.Items.Cast<SegmentRow>().FirstOrDefault(x=>x.Record.StartMs<hot.Record.EndMs&&x.Record.EndMs>hot.Record.StartMs);
        if(match is not null){Segments.SelectedItem=match;Segments.ScrollIntoView(match);}
    }
    private void ZoomChanged(object sender,RoutedPropertyChangedEventArgs<double> e)=>ResizeTimeline();
    private void TimelineScrollChanged(object sender,ScrollChangedEventArgs e)
    {
        if(e.ViewportWidthChange!=0)ResizeTimeline();
    }
    private void ResizeTimeline()
    {
        if(Timeline is not null && TimelineViewport.ViewportWidth>0)
            Timeline.Width=TimelineViewport.ViewportWidth*Zoom.Value;
    }
    private async void PauseClick(object sender,RoutedEventArgs e)=>await Run(async ()=>{await host.SaveSettingsAsync(host.Settings with {Enabled=true,RecordingPaused=host.Settings.Enabled&&!host.Settings.RecordingPaused});UpdateStatus();});
    private void UpdateLanguageMenu()
    {
        Language = System.Windows.Markup.XmlLanguage.GetLanguage(L.Current.Code);
        if (host.IsMpv)
        {
            Title = L.T("PotTrace · 播放统计") + " · mpv";
            ComponentsMenu.Header = L.T("已安装组件");
        }
        var selected = host.Settings.Language is "zh-CN" or "en-US" ? host.Settings.Language : "auto";
        foreach (System.Windows.Controls.MenuItem item in LanguageMenu.Items)
            item.IsChecked = Equals(item.Tag, selected);
    }

    private async void LanguageClick(object sender, RoutedEventArgs e)
    {
        if (sender is not System.Windows.Controls.MenuItem { Tag: string preference }) return;
        await Run(async () =>
        {
            await host.SaveLanguageAsync(preference);
            UpdateLanguageMenu();
            await RefreshAsync();
        });
    }

    private void Panel(UIElement contents,double width,IInputElement focus,Action back)
    {
        if(listPanel!=null) Shell.Children.Remove(listPanel);
        else previousFocus=Keyboard.FocusedElement;
        HistoryPage.IsEnabled=false;
        backFromPanel=back;
        listPanel=PrivacyWindow.Shade(contents,width,focus);
        Shell.Children.Add(listPanel);
    }

    private void ClosePanel()
    {
        if(listPanel==null)return;
        Shell.Children.Remove(listPanel);
        listPanel=null;
        backFromPanel=null;
        HistoryPage.IsEnabled=true;
        if(previousFocus is UIElement { IsVisible:true } control)control.Focus();
        previousFocus=null;
        UpdateStatus();
    }

    private void ShowSettings(bool focusManager=false)
    {
        var settings=PrivacyWindow.SettingsContents(host,()=>_=Run(ManageListAsync),ClosePanel,focusManager,out var focus);
        Panel(settings,485,focus,ClosePanel);
    }

    private async Task ManageListAsync()
    {
        var source=listPanel;
        async Task<PrivacyMovie[]> Rows(PrivacyLayout choice)
        {
            var scope=filter with {Sort=choice.Sort,Descending=choice.Descending,Limit=5000,Offset=0};
            var rows=new List<PrivacyMovie>();
            do
            {
                var batch=await Task.Run(()=>repository.GetMoviesAsync(scope,default));
                if(!IsVisible || listPanel!=source)return [];
                rows.AddRange(batch.Select(x=>new PrivacyMovie(x.MovieKey,x.FileName,checked((int)x.OpenCount),
                    x.PlayedMs,x.LastOpened.LocalDateTime)));
                if(batch.Count<scope.Limit)break;
                scope=scope with {Offset=rows.Count};
            }while(true);
            return rows.ToArray();
        }
        var items=await Rows(layout);
        if(!IsVisible || listPanel!=source)return;
        async Task Apply(PrivacyLayout choice,string? key)
        {
            var sorted=await Rows(choice);
            if(!IsVisible || listPanel!=source)return;
            layout=choice;
            page=Math.Max(0,Array.FindIndex(sorted,x=>x.Key==key))/100;
            requestedMovie=key;
            Movies.RowHeight=layout.Compact?29:37;
            Movies.Columns[1].Visibility=layout.Count?Visibility.Visible:Visibility.Collapsed;
            Movies.Columns[2].Visibility=layout.Played?Visibility.Visible:Visibility.Collapsed;
            Movies.Columns[3].Visibility=layout.Last?Visibility.Visible:Visibility.Collapsed;
            ClosePanel();
            await RefreshAsync();
        }
        void Finish(bool? accepted)
        {
            if(accepted==false)ShowSettings(true);
            else if(accepted==null)ClosePanel();
        }
        var contents=PrivacyWindow.ManagerContents(items,layout,(choice,key)=>_=Run(()=>Apply(choice,key)),Finish,out var search);
        Panel(contents,690,search,()=>Finish(false));
        source=listPanel;
    }
    private void SettingsClick(object sender,RoutedEventArgs e)=>ShowSettings();
    private void CaptureClick(object sender,RoutedEventArgs e){new SettingsWindow(host){Owner=this}.ShowDialog();UpdateStatus();}
    private void RulesClick(object sender,RoutedEventArgs e)=>MessageBox.Show(this,L.T("当前影片停留严格超过 10 秒才计为一次打开；暂停只增加停留。\n累计时长为实际播放经过时间，重复观看重复累计。\n详细片段必须连续实际播放超过 5 秒，暂停、跳转、失联会截断；连续变速作为片段内事件记录。\n默认按完整文件名归并。可修改影片显示名称或管理来源；已验证的相同内容可汇总热度。\n采集模式从下一会话生效；旧精简记录没有明细。\n采样存在边界误差，不提供帧级精度。"),L.T("统计规则 · v1"));
    private async void ExportClick(object sender,RoutedEventArgs e)
    {
        await SaveExportAsync(filter);
    }

    private async void ExportMovieClick(object sender,RoutedEventArgs e)
    {
        if(SelectedScope() is {} scope)await SaveExportAsync(scope);
    }

    private async Task SaveExportAsync(HistoryFilter scope)
    {
        var dialog=new Microsoft.Win32.SaveFileDialog{Filter=L.T("JSON 明细|*.json|CSV 会话|*.csv"),FileName="PotTrace-history"};
        if(dialog.ShowDialog(this)!=true)return;
        var path=dialog.FileName;
        bool json=dialog.FilterIndex==1;
        await Run(()=>Task.Run(()=>ExportService.ExportAsync(repository,scope,path,json,default)));
    }

    private HistoryFilter? SelectedScope()=>Movies.SelectedItems.Count==1 && Movies.SelectedItem is MovieRow row
        ? filter with {MovieKey=row.MovieKey,SourceId=vm.DetailedView?sourceFilter:null,Offset=0}
        : null;
    private async void BackupClick(object sender,RoutedEventArgs e)
    {
        var dialog=new Microsoft.Win32.SaveFileDialog{Filter=L.T("SQLite 备份|*.db"),FileName=$"PotTrace-{DateTime.Now:yyyyMMdd}"};if(dialog.ShowDialog(this)==true)await Run(()=>new BackupService(host.Database,host.Writer).CreateAsync(dialog.FileName,default));
    }
    private async void RestoreClick(object sender,RoutedEventArgs e)
    {
        var dialog=new Microsoft.Win32.OpenFileDialog{Filter=L.T("SQLite 备份|*.db")};if(dialog.ShowDialog(this)!=true)return;
        if(MessageBox.Show(this,L.T("将用所选备份替换当前历史，并暂停统计。当前数据库会保留恢复前副本。继续？"),L.T("恢复备份"),MessageBoxButton.YesNo,MessageBoxImage.Warning)!=MessageBoxResult.Yes)return;
        await Run(async ()=>{await host.SaveSettingsAsync(host.Settings with{RecordingPaused=true});await new BackupService(host.Database,host.Writer).RestoreAsync(dialog.FileName,default);await host.Writer.SetCaptureEnabledAsync(false,default);await RefreshAsync();});
    }
    private async void DeleteClick(object sender,RoutedEventArgs e)
    {
        if(SelectedScope() is not {} scope || Movies.SelectedItem is not MovieRow movie)return;
        await Run(async ()=>
        {
            var sources=await library.GetSourcesAsync(scope,default);
            var message=L.F($"删除「{movie.FileName}」当前筛选中的 {sources.Count} 个来源、{sources.Sum(x=>x.OpenCount)} 次有效会话及明细？");
            if(MessageBox.Show(this,message,L.T("删除记录"),MessageBoxButton.YesNo,MessageBoxImage.Warning)!=MessageBoxResult.Yes)return;
            await new HistoryMaintenance(host.Database,host.Writer).DeleteAsync(scope,default);
            await RefreshAsync();
        });
    }
    public static string Duration(long ms){var t=TimeSpan.FromMilliseconds(ms);return $"{(int)t.TotalHours:00}:{t.Minutes:00}:{t.Seconds:00}";}
    private sealed record MovieRow(MovieSummary Record){public string MovieKey=>Record.MovieKey;public string FileName=>Record.FileName;public long OpenCount=>Record.OpenCount;public string Played=>Duration(Record.PlayedMs);public string Last=>Record.LastOpened.LocalDateTime.ToString("yyyy-MM-dd HH:mm");}
    private sealed record SessionRow(SessionRecord Record){public string Started=>Record.StartedUtc.LocalDateTime.ToString("yyyy-MM-dd HH:mm:ss");public string Played=>Duration(Record.PlayedMs);public string Mode=>Record.Mode==CaptureMode.Simple?L.T("精简"):L.T("详细");}
    private sealed record SourceRow(Guid? Id,string Path){public string Label=>Id is {} id?$"{Path} [{id.ToString()[..8]}]":Path;}
    private sealed record SegmentRow(SegmentRecord Record){public string WallStart=>Record.StartedUtc.LocalDateTime.ToString("MM-dd HH:mm:ss.fff");public string MediaRange=>$"{TimelineControl.Media(Record.StartMs)} — {TimelineControl.Media(Record.EndMs)}";public string Played=>L.F($"{Record.PlayedMs/1000d:0.000} 秒");public string Reason=>Record.EndReason;}
    private sealed record HotspotRow(HeatInterval Record){public string Range=>$"{TimelineControl.Media(Record.StartMs)} — {TimelineControl.Media(Record.EndMs)}";public int Count=>Record.Count;}
}
