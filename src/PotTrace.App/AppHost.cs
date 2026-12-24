using System.IO;
using System.IO.Pipes;
using System.Windows;
using System.Windows.Threading;
using PotTrace.App.Hosting;
using PotTrace.App.Settings;
using PotTrace.Contracts;
using PotTrace.Core;
using PotTrace.Storage;
namespace PotTrace.App;
public partial class App
{
    private SingleInstanceCoordinator? instance;
    private NamedPipeServer? server;
    private readonly HostLifetimeCoordinator lifetime=new();
    private DispatcherTimer? timer;
    private Window? window;
    private System.Windows.Forms.NotifyIcon? tray;
    private string dataDirectory="";
#if POTTRACE_MPV
    public bool IsMpv => true;
#else
    public bool IsMpv => false;
#endif
    public string StudioId {get; private set;} = new DirectoryInfo(AppContext.BaseDirectory).Name;
    private string TrayText => L.T("PotTrace 播放统计") + (IsMpv ? " · mpv" : "");
    private bool stopping;
    private CapturePolicyStore? capturePolicy;
    private FileStream? directoryLease;
    private readonly SemaphoreSlim ingestionGate=new(1,1);
    private readonly ReconnectionWindow reconnect=new();
    private long nextPlayerCheck;
    private bool migrating;
    public PrivacyService? Privacy {get;private set;}
    private readonly SemaphoreSlim settingsGate=new(1,1);
    private readonly Services.SourceResolver sources=new();
    private Services.HotkeyManager? hotkey;
    internal bool StudioUses(Storage.Shortcut chord)
    {
        var store=new BeautyPreview.StudioShortcutStore(Path.Combine(dataDirectory,"settings.json"),IsMpv);
        return store.Load().ConflictsWithStatistics(new(chord.Modifiers,chord.Key),
            key=>Services.HotkeyManager.Available(new Storage.Shortcut(key.Modifiers,key.Key)));
    }
    private volatile Services.ConcealShortcut? shortcut;
    internal Services.ConcealShortcut ForegroundShortcut => shortcut ??= new(Dispatcher);
    public bool HotkeyRegistered=>hotkey?.Registered??false;
    public Database Database {get;private set;}=null!;
    public IngestionWriter Writer {get;private set;}=null!;
    public CaptureSettings Settings {get;private set;}=new();
    public SettingsStore SettingsStore {get;private set;}=null!;
    public PlaybackEvent? Latest {get;private set;}
    public string Status {get=>L.T(statusKey);private set=>statusKey=value;}
    private string statusKey="等待 PotPlayer 连接";
    public int PlayerCount=>lifetime.PlayerCount;
    public IReadOnlyList<Guid> ConnectedPlayers => lifetime?.ConnectedPlayers ?? [];
    protected override async void OnStartup(StartupEventArgs e)
    {
        if (e.Args is ["--privacy-worker", var nonce]) { Shutdown(PrivacyService.RunWorker(nonce)); return; }
        // Test the actual provider shipped with this host. A WPF-only test
        // misses a mismatched SQLite bootstrap assembly. Never touch history.
        if (e.Args is ["--check-runtime"] or ["--check-mpv", ..])
        {
            try
            {
                using var connection = new Microsoft.Data.Sqlite.SqliteConnection("Data Source=:memory:;Pooling=False");
                connection.Open();
                using var command = connection.CreateCommand();
                command.CommandText = "PRAGMA cipher_version";
                if (command.ExecuteScalar() is not string { Length: > 0 }) { Shutdown(20); return; }
            }
            catch (Exception) { Shutdown(20); return; }
            if (e.Args is ["--check-runtime"]) { Shutdown(0); return; }
        }
        if (e.Args is ["--check-history", var history])
        {
            // Exit 10 means the v1 migration succeeded on a snapshot only.
            try { Shutdown(await Storage.Database.CheckUpgradeAsync(history, default) == 2 ? 0 : 10); }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or
                InvalidDataException or Microsoft.Data.Sqlite.SqliteException) { Shutdown(21); }
            return;
        }
        if (e.Args is ["--check-mpv", ..])
        {
            Shutdown(IsMpv && e.Args is [_, var player, var product]
                ? await Hosting.MpvConnectionCheck.RunAsync(player, product) : 20);
            return;
        }
        base.OnStartup(e);
        if (e.Args is ["--setup-updates", var currentVersion, var registeredProduct,
                var registeredEdition, var locale, var variant, var channel])
        {
            L.SetLanguage(locale);
            ApplyTheme();
            new Views.UpdateWindow(currentVersion, registeredProduct, registeredEdition,
                IsMpv ? Services.ReleaseChecker.Portable : Services.ReleaseChecker.Public, variant, channel).ShowDialog();
            Shutdown();
            return;
        }
        if (IsMpv && e.Args is ["--mpv-updates", var version, var sku, var edition, var language])
        {
            L.SetLanguage(language);
            ApplyTheme();
            new Views.UpdateWindow(version, sku, edition, Services.ReleaseChecker.Portable).ShowDialog();
            Shutdown();
            return;
        }
        L.SetLanguage("auto");
        string Arg(string key,string fallback){int index=Array.IndexOf(e.Args,key);return index>=0&&index+1<e.Args.Length?e.Args[index+1]:fallback;}
        dataDirectory=IsMpv ? Path.GetFullPath(Path.Combine(AppContext.BaseDirectory,"..","Data")) :
            Path.GetFullPath(Arg("--data-dir",Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"PotTrace")));
        try
        {
            Directory.CreateDirectory(dataDirectory);
            if (IsMpv)
            {
                // Dedicated build. Never fall back to PotPlayer, even if the marker is missing.
                var id = Guid.ParseExact(File.ReadAllText(Path.Combine(AppContext.BaseDirectory,"mpv.id")).Trim(),"N");
                StudioId = $"mpv-{id:N}";
                Status = "等待 mpv 连接";
            }
            instance=new(IsMpv ? StudioId : Arg("--channel","main"));
            if(!instance.IsOwner)
            {
                if(!e.Args.Contains("--background"))
                {
                    using var pipe=new NamedPipeClientStream(".",instance.PipeName,PipeDirection.InOut,PipeOptions.Asynchronous);
                    using var ct=new CancellationTokenSource(3000);
                    await pipe.ConnectAsync(ct.Token);
                    await pipe.WriteAsync(FrameCodec.Encode(new(){Type="Control",Command=e.Args.Contains("--exit")?"Exit":"Show"}),ct.Token);
                    // The server checks the caller's live PID before reading the command
                    // and closes this one-shot connection after dispatch.
                    await FrameCodec.ReadAsync(pipe,ct.Token);
                }
                Shutdown();return;
            }
            if(e.Args.Contains("--exit")){Shutdown();return;}
            directoryLease = new FileStream(Path.Combine(dataDirectory,".pottrace.writer"), FileMode.OpenOrCreate,
                FileAccess.ReadWrite,FileShare.None,1,FileOptions.DeleteOnClose);
            PrivacyVault.RecoverRemoval(dataDirectory);
            var protectedHistory = PrivacyVault.Exists(dataDirectory);
            SettingsStore=new(Path.Combine(dataDirectory,"settings.json"));Settings=await SettingsStore.LoadAsync(default);
            if (IsMpv && !File.Exists(Path.Combine(dataDirectory,"settings.json")))
                Settings = new(CaptureMode.Detailed, HotKey: 0x50);
            L.SetLanguage(Settings.Language);
            var policyPath=Path.Combine(dataDirectory,"capture-policy.json");
            capturePolicy=CapturePolicyStore.ForBackend(policyPath,protectedHistory || IsMpv || e.Args.Contains("--collector"));
            if(!protectedHistory && capturePolicy is not null)
            {
                if(IsMpv && !File.Exists(policyPath))
                    await capturePolicy.UpdateAsync(Settings.Enabled, Settings.RecordingPaused, default);
                var policy=await capturePolicy.LoadAsync(default);
                Settings=Settings with {Enabled=policy.Enabled,RecordingPaused=policy.RecordingPaused};
            }
            ApplyTheme();
            if(protectedHistory)
            {
                Privacy=PrivacyService.OpenHost(dataDirectory);
                BindPrivacy(Settings.RecordingPaused || !Settings.Enabled);
            }
            else
            {
                Database=await Database.CreateAsync(Path.Combine(dataDirectory,"pottrace.db"));
                Writer=new(Database,new SessionTracker(Settings.Mode));Writer.SetNextCaptureMode(Settings.Mode);
                if(Settings.RecordingPaused||!Settings.Enabled)await Writer.SetCaptureEnabledAsync(false,default);
                else if(Writer.AwaitingPlayers)await CheckRestoredPlayersAsync();
            }
            server=new(instance.PipeName,lifetime,async (item,ct)=>
            {
                // Never hold an ingestion or vault lock while waiting for input.
                if (shortcut is {} keys && Privacy is { CaptureStopped:false })
                    await keys.BeforeCaptureAsync(item.MonotonicMs,ct);
                await ingestionGate.WaitAsync(ct);
                try
                {
                if(reconnect.IsWaiting(item.InstanceId))
                {
                    if(reconnect.Expired().Contains(item.InstanceId))await EndCaptureAsync(item.InstanceId,ct);
                    else if(item.MediaEpoch!=null)
                    {
                        reconnect.Forget(item.InstanceId);
                        item=item with {Quality=ObservationQuality.Gap};
                    }
                    else if(item.Kind==PlaybackEventKind.InstanceStarted && !item.PrivacyLock)return item.Sequence;
                }
                if(Privacy is {} privacy)
                {
                    return privacy.Apply(item,Settings.Mode,sources.Resolve);
                }
                if(migrating)throw new IOException("Capture unavailable");
                if((IsMpv && (!Settings.Enabled || Settings.RecordingPaused)) ||
                   (item.SourcePath is {} path&&ExclusionPolicy.IsExcluded(path,Settings.ExcludedDirectories??[])))
                {
                    await Writer.DisconnectAsync(item.InstanceId,ct);
                    var ignored=await Writer.ApplyAsync(item with {SourcePath=null,MediaEpoch=null,Kind=PlaybackEventKind.InstanceStarted,State=PlaybackState.Unknown},ct);
                    return ignored.CommittedSequence;
                }
                item=sources.Resolve(item);var result=await Writer.ApplyAsync(item,ct,server?.OwnerOf(item.InstanceId));
                if (Writer.SpacePaused)
                {
                    Latest=null;
                    Status="磁盘空间不足，统计已暂停";
                    return result.CommittedSequence;
                }
                Latest=item;
                Status=!Settings.Enabled?"统计已关闭":Settings.RecordingPaused?"统计已暂停":item.SourcePath is null?"已连接，等待当前影片回调":"正在采集";return result.CommittedSequence;
                }
                finally{ingestionGate.Release();}
            },async (id,ct)=>{
                await ingestionGate.WaitAsync(ct);
                try
                {
                    if(Latest?.InstanceId==id) Latest=null;
                    if(!stopping && !migrating &&
                        (Privacy?.WaitForReconnect(id) ?? Writer.ActiveInstances.Contains(id)))
                        reconnect.Freeze(id);
                    else await EndCaptureAsync(id,ct);
                }
                finally{ingestionGate.Release();}
            },command=>
            {Dispatcher.BeginInvoke(new Action(async ()=>{if(command=="Show")ShowHistory();else if(command=="Exit")await StopAsync(true);}));return Task.CompletedTask;});
            server.Error+=ex=>{Status=Privacy==null ? "采集连接异常，请查看诊断日志" : "采集连接异常";Log(ex);};server.Start();
            hotkey=new(ShowHistory);hotkey.Register(Settings.HotKeyModifiers,Settings.HotKey,Privacy?.Shortcuts);
            tray=new(){Icon=System.Drawing.SystemIcons.Application,Text=TrayText,Visible=true};
            var menu=new System.Windows.Forms.ContextMenuStrip();menu.Items.Add(L.T("播放统计"),null,(_,_)=>ShowHistory());
            menu.Items.Add(L.T("暂停 / 恢复统计"),null,async (_,_)=>
            {
                try{if(Privacy?.Paused!=true)await SaveSettingsAsync(Settings with {Enabled=true,RecordingPaused=Settings.Enabled&&!Settings.RecordingPaused});}
                catch(Exception ex){Log(ex);System.Windows.MessageBox.Show(L.T("统计开关未能保存，请重试。"),"PotTrace");}
            });
            menu.Items.Add(L.T("退出 PotTrace"),null,async (_,_)=>await StopAsync(true));tray.ContextMenuStrip=menu;tray.DoubleClick+=(_,_)=>ShowHistory();
            if(!e.Args.Contains("--background"))ShowHistory();
            timer=new DispatcherTimer(TimeSpan.FromMilliseconds(500),DispatcherPriority.Background,
                async (_,_)=>await CheckLifetimeAsync(),Dispatcher);timer.Start();
        }
        catch(Exception ex)
        {Log(ex);if(!e.Args.Contains("--background"))System.Windows.MessageBox.Show(L.T("PotTrace 启动失败。数据已保留。"),"PotTrace");Shutdown(1);}
    }
    private async Task EndCaptureAsync(Guid id,CancellationToken ct)
    {
        sources.Forget(id);
        if(Privacy is {} privacy)privacy.Disconnect(id);
        else if(!migrating)await Writer.DisconnectAsync(id,ct);
        reconnect.Forget(id);
    }

    private async Task CheckRestoredPlayersAsync()
    {
        nextPlayerCheck=Environment.TickCount64+15_000;
        await Writer.RecoverExitedAsync(PlayerLifetime.ConfirmedExit,default);
    }

    private async Task CheckLifetimeAsync()
    {
        if(stopping || migrating || !await ingestionGate.WaitAsync(0))return;
        bool exit;
        try
        {
            foreach(var id in reconnect.Expired())await EndCaptureAsync(id,default);
            if(Privacy==null && Writer.AwaitingPlayers && Environment.TickCount64>=nextPlayerCheck)
                await CheckRestoredPlayersAsync();
            exit=!reconnect.Pending && lifetime.ShouldExit;
        }
        catch(Exception e){Log(e);return;}
        finally{ingestionGate.Release();}
        if(exit)await StopAsync(false);
    }
    public async Task SaveLanguageAsync(string preference)
    {
        await settingsGate.WaitAsync();
        try
        {
            var updated = Settings with { Language = preference };
            await SettingsStore.SaveAsync(updated, default);
            Settings = updated;
            L.SetLanguage(preference);
            if (tray?.ContextMenuStrip is { } menu)
            {
                tray.Text = TrayText;
                menu.Items[0].Text = L.T("播放统计");
                menu.Items[1].Text = L.T("暂停 / 恢复统计");
                menu.Items[2].Text = L.T("退出 PotTrace");
            }
        }
        finally { settingsGate.Release(); }
    }

    public async Task SaveChartModesAsync(bool clock, bool heat)
    {
        await settingsGate.WaitAsync();
        try
        {
            var updated = Settings with { CompactClock = clock, CompactHeat = heat };
            await SettingsStore.SaveAsync(updated, default);
            Settings = updated;
        }
        finally { settingsGate.Release(); }
    }
    public async Task SaveSettingsAsync(CaptureSettings settings)
    {
        await settingsGate.WaitAsync();
        var prior=Settings;
        bool changed=settings.HotKey!=prior.HotKey || settings.HotKeyModifiers!=prior.HotKeyModifiers;
        try
        {
        if(changed && hotkey!=null && !hotkey.Register(settings.HotKeyModifiers,settings.HotKey,Privacy?.Shortcuts))
            throw new ArgumentException();
        if(Privacy is {} privacy)
        {
            if(!settings.Enabled || settings.RecordingPaused)
                await Task.Run(privacy.Pause);
            Settings=Settings with {Theme=settings.Theme,Mode=settings.Mode,HotKey=settings.HotKey,
                HotKeyModifiers=settings.HotKeyModifiers,RecordingPaused=privacy.Paused,ExcludedDirectories=null};
            await SettingsStore.SaveAsync(Settings,default);
            return;
        }
        settings = settings with { CompactClock = Settings.CompactClock, CompactHeat = Settings.CompactHeat, Language = Settings.Language };
        if(capturePolicy is not null)
        {
            await capturePolicy.UpdateAsync(settings.Enabled,settings.RecordingPaused,default);
        }
        await SettingsStore.SaveAsync(settings,default);Settings=settings;
        Writer.SetNextCaptureMode(settings.Mode);await Writer.SetCaptureEnabledAsync(!settings.RecordingPaused&&settings.Enabled,default);
        if(IsMpv && (settings.RecordingPaused || !settings.Enabled)) Latest=null;
        Status=!settings.Enabled?"统计已关闭":settings.RecordingPaused?"统计已暂停":"正在采集";
        }
        catch
        {
            if(changed)
            {
                Settings=Settings with { HotKey=prior.HotKey, HotKeyModifiers=prior.HotKeyModifiers };
                hotkey?.Register(prior.HotKeyModifiers,prior.HotKey,Privacy?.Shortcuts);
            }
            throw;
        }
        finally {settingsGate.Release();}
    }
    public void ShowHistory()
    {
        if(migrating)return;
        Views.HistoryViewStartup.Begin();
        if(Privacy!=null)
        {
            var windows=Windows.OfType<Views.PrivacyWindow>().ToArray();
            var history=windows.FirstOrDefault(w=>(!w.IsVisible || w.WindowState==WindowState.Minimized) && w.KeepUnlocked) ??
                windows.FirstOrDefault(w=>w.IsGuest && w.WindowState!=WindowState.Minimized);
            if(history==null)
            {
                history=new Views.PrivacyWindow(this);
                void UpdateVisibility() => lifetime.SetWindowVisible(Windows.OfType<Views.PrivacyWindow>()
                    .Any(w=>w!=history && w.IsVisible));
                history.Closing+=(_,e)=>
                {
                    if (stopping || !history.KeepUnlocked) return;
                    e.Cancel=true;
                    history.Hide();
                    UpdateVisibility();
                };
                history.Closed+=(_,_)=>UpdateVisibility();
            }
            lifetime.SetWindowVisible(true);
            history.Show();history.WindowState=WindowState.Normal;history.Activate();
            return;
        }
        if(window is null)
        {
            window=new Views.MainWindow(this);
            window.Closing+=(_,e)=>{if(!stopping&&Privacy==null){e.Cancel=true;window.Hide();lifetime.SetWindowVisible(false);}};
        }
        lifetime.SetWindowVisible(true);window.Show();window.WindowState=WindowState.Normal;window.Activate();
        ShowWindow(new System.Windows.Interop.WindowInteropHelper(window).Handle,5);
    }
    [System.Runtime.InteropServices.DllImport("user32.dll")]
    private static extern bool ShowWindow(IntPtr hwnd,int command);
    private async Task StopAsync(bool requested)
    {
        if(stopping || migrating)return;stopping=true;timer?.Stop();
        Privacy?.Lock();
        if(server is not null)
        {
            if(requested){using var ct=new CancellationTokenSource(1500);try{await server.RequestExitAsync(ct.Token);}catch(OperationCanceledException){ }}
            await server.DisposeAsync();
        }
        foreach(var id in reconnect.Instances)
            try{await EndCaptureAsync(id,default);}catch(Exception e){Log(e);}
        try { Privacy?.PrepareNextCapture(); }
        catch(Exception e) { Log(e); } // Next start issues a fresh revision.
        tray?.Dispose();Shutdown();
    }
    public void ApplyTheme()
    {
        Resources.MergedDictionaries.Clear();
        Resources.MergedDictionaries.Add(new ResourceDictionary{Source=new Uri($"Themes/{(Settings.Theme=="Light"?"Light":"Dark")}.xaml",UriKind.Relative)});
        Resources.MergedDictionaries.Add(new ResourceDictionary{Source=new Uri("Themes/Controls.xaml",UriKind.Relative)});
    }
    private readonly RuntimeDiagnostics diagnostics=new();
    private void Log(Exception ex)
    {
        if (!migrating && Privacy==null) diagnostics.Report(dataDirectory,ex);
    }
    protected override void OnExit(ExitEventArgs e){shortcut?.Dispose();hotkey?.Dispose();tray?.Dispose();directoryLease?.Dispose();instance?.Dispose();base.OnExit(e);}
}
