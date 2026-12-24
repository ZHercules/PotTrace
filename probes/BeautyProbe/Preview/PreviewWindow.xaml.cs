using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Windows;
using System.Windows.Input;
using System.Windows.Threading;

namespace PotTrace.BeautyPreview;

public partial class PreviewWindow : Window
{
    private readonly TestPlayer player;
    private readonly DispatcherTimer timer = new() { Interval = TimeSpan.FromMilliseconds(25) };
    private readonly PreviewQueue queue = new();
    private readonly PreviewRecovery recovery = new();
    private bool enabled, compare, keyCompare, busy, flush, closing, finished, prepare;
    private bool restoring;
    private long nextCheck;
    private string feedbackKey = "已连接播放器 · 效果关闭";

    private void ShowFeedback(string key)
    {
        feedbackKey = key;
        Feedback.Text = L.T(key);
    }

    [STAThread]
    public static void Main(string[] args)
    {
        L.SetLanguage("auto");
        bool mpv = args is ["--mpv", _, "--listen", _];
        bool installed = mpv || args is ["--studio", _, ..];
        bool listen = mpv || args is ["--test-copy" or "--studio", _, "--listen", _];
        try
        {
            if (!listen && args is not ["--test-copy" or "--studio", _]) throw new ArgumentException(L.T("未指定播放器"));
            using var show = new EventWaitHandle(false, EventResetMode.AutoReset,
                installed ? @"Local\PotTrace.Studio." + (mpv ? TestPlayer.MpvId() : new DirectoryInfo(AppContext.BaseDirectory).Name) :
                    @"Local\PotTrace.BeautyPreview.Show.22859", out var created);
            if (!created)
            {
                if (!listen) show.Set();
                return;
            }
            var player = mpv ? new TestPlayer(int.Parse(args[3]), args[1]) : new TestPlayer(args[1], listen ? int.Parse(args[3]) : null, installed);
            var app = new Application { ShutdownMode = ShutdownMode.OnExplicitShutdown };
            using var session = new PreviewSession(player, show);
            if (!listen) session.ShowPanel();
            app.Run();
        }
        catch (Exception ex)
        {
            if (!listen) MessageBox.Show(ex.Message, L.T("PotTrace · 无法连接播放器"));
        }
    }

    internal PreviewWindow(TestPlayer player, Action<StudioShortcuts> saveShortcuts)
    {
        this.player = player;
        InitializeComponent();
        Left = Math.Max(0, SystemParameters.WorkArea.Right - Width - 16);
        Top = SystemParameters.WorkArea.Top + 85;
        MaxHeight = Math.Max(320, SystemParameters.WorkArea.Bottom - Top - 12);
        if (player.Installed) ProductCaption.Text = "PotTrace Studio   /   " + (player.IsMpv ? "mpv · D3D11" : player.D3D11 ? "D3D11" : "EVR");
        BodyGroup.IsEnabled = player.SupportsBody;
        BodyMesh.Checked += (_, _) => Submit(true);
        BodyMesh.Unchecked += (_, _) => Submit(true);
        Original.IsEnabled = false;
        Precise.IsEnabled = player.SupportsFace;
        if (player.SupportsFace)
        {
            var preference = new PrerenderPreference(Path.GetDirectoryName(player.SettingsPath)!);
            PrerenderGroup.Visibility = Visibility.Visible;
            Prerender.IsChecked = preference.Load();
            Prerender.Checked += ChangePrerender;
            Prerender.Unchecked += ChangePrerender;
            void ChangePrerender(object sender, RoutedEventArgs args)
            {
                Submit(true);
                try
                {
                    preference.Save(Prerender.IsChecked == true);
                    PrerenderWarning.Visibility = Visibility.Collapsed;
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException)
                { PrerenderWarning.Visibility = Visibility.Visible; }
            }
        }
        RefreshLanguage();
        Precise.Checked += OnModeChanged;
        Precise.Unchecked += OnModeChanged;
        SetupShortcuts(saveShortcuts);
        SetupEditing();
        void OnModeChanged(object sender, RoutedEventArgs e)
        {
            bool precise = Precise.IsChecked == true;
            Mesh.Visibility = Shape.Visibility = precise ? Visibility.Visible : Visibility.Collapsed;
            if (!precise) { ClearEditing(); Mesh.IsChecked = false; BodyMesh.IsChecked = false; }
            SmoothLabel.Text = precise ? L.T("精准磨皮") : L.T("磨皮");
            prepare = !enabled;
            Submit(true);
        };
        Natural.Click += (_, _) => Preset(new(20, 8, 0));
        ClearLook.Click += (_, _) => Preset(new(12, 18, 3));
        SoftLook.Click += (_, _) => Preset(new(35, 10, 5));
        SwitchEffect.Click += (_, _) => ToggleEffect();
        ResetBody.Click += (_, _) =>
        {
            foreach (var item in new[] { SmallHead, Waist, ThinLeg, LegLength, BodySmooth, BodyWhite })
                item.Value = 0;
            Submit(true);
        };
        foreach (var slider in new[] { Smooth, Lift, Tone, Slim, Eyes, SmallFace, SmallHead,
                                       Waist, ThinLeg, LegLength, BodySmooth, BodyWhite })
        {
            slider.ValueChanged += (_, _) => Submit(false);
            slider.AddHandler(Mouse.PreviewMouseUpEvent, new MouseButtonEventHandler((_, _) => Submit(true)), true);
            slider.LostMouseCapture += (_, _) => Submit(true);
            slider.PreviewKeyUp += (_, _) => Submit(true);
        }
        Original.PreviewMouseLeftButtonDown += (_, _) => Compare(true);
        Original.PreviewMouseLeftButtonUp += (_, _) => Compare(false);
        Original.LostMouseCapture += (_, _) => Compare(false);
        Original.PreviewKeyDown += (_, e) => { if (e.Key == Key.Space) Compare(true); };
        Original.PreviewKeyUp += (_, e) => { if (e.Key == Key.Space) Compare(false); };
        Original.LostKeyboardFocus += (_, _) => Compare(false);
        Deactivated += (_, _) => Compare(false);
        Statistics.Click += (_, _) =>
        {
            try { Process.Start(new ProcessStartInfo(player.Statistics) { UseShellExecute = true }); }
            catch (Exception) { ShowFeedback("无法打开播放统计窗口"); }
        };
        Closing += OnClosing;
        timer.Tick += (_, _) =>
        {
            if (!busy && !closing && !recovery.Active) UpdateEditing();
            if (recovery.ShowProgress(Environment.TickCount64) && feedbackKey != "正在重新连接画面…")
                ShowFeedback("正在重新连接画面…");
            Pump();
        };
        timer.Start();
    }

    private void ShowPrerenderStatus()
    {
        if (!player.SupportsFace) return;
        PrerenderState.Text = restoring ? L.T("正在等待播放器重绘") :
            !enabled ? L.T("美颜已关闭") :
            compare || keyCompare ? L.T("原画对比") :
            Prerender.IsChecked != true ? L.T("当前帧 · 提前渲染已关闭") :
            !player.D3D11 ? L.T("当前帧 · 当前渲染器不支持提前渲染") :
            Precise.IsChecked != true ? L.T("当前帧 · 基础美颜无需提前渲染") :
            Mesh.IsChecked == true || BodyMesh.IsChecked == true || HasEdits || Syncing ? L.T("当前帧 · 网格和精修使用当前画面") :
            !busy && !recovery.Active && queue.Command?.Look.Prerender == true && player.Status is {} status
                ? status.Description() : L.T("当前帧 · 未检测到可用的提前画面");
    }

    internal void RefreshLanguage()
    {
        ShortcutError.Text = "";
        if (!enabled && feedbackKey.Length != 0) ShowFeedback(feedbackKey);
        if (player.Installed) Title = L.T("PotTrace Studio · 美颜与美体") + (player.IsMpv ? " · mpv" : "");
        if (!player.SupportsFace) Precise.Content = L.T("精准面部 · 未安装组件");
        if (!player.SupportsBody) BodyGroup.Header = L.T("美体 · 未安装模型");
        if (!player.SupportsPerson) PersonSync.Content = L.T("同一人物精修同步 · 未安装模型");
        SwitchEffect.Content = L.T(enabled ? "关闭美颜" :
            RetryInfo.Visibility == Visibility.Visible ? "重新连接" : "开启美颜");
        SmoothLabel.Text = Precise.IsChecked == true ? L.T("精准磨皮") : L.T("磨皮");
        ShowPrerenderStatus();
        ShowTools();
    }

    private StudioShortcuts shortcuts = StudioShortcuts.Defaults;
    private StudioChord statisticsShortcut;
    internal event Action? ShortcutFocusChanged;
    internal bool EditingShortcuts => ShortcutEditor.IsExpanded && ShortcutEditor.IsKeyboardFocusWithin;

    internal void ShowKeyStatus(StudioShortcuts value, StudioChord statistics, string hint)
    {
        shortcuts = value;
        statisticsShortcut = statistics;
        KeyHint.Text = hint;
        UndoEdit.ToolTip = value.Undo == statistics ? L.T("已被占用") : value.Undo.Caption;
        RedoEdit.ToolTip = value.Redo == statistics ? L.T("已被占用") : value.Redo.Caption;
    }

    private void SetupShortcuts(Action<StudioShortcuts> save)
    {
        void Fill(StudioShortcuts value)
        {
            PanelKey.Text = value.Panel.ToString();
            ToggleKey.Text = value.Toggle.ToString();
            OriginalKey.Text = value.Original.ToString();
            UndoKey.Text = value.Undo.ToString();
            RedoKey.Text = value.Redo.ToString();
            ShortcutError.Text = "";
        }
        void Apply()
        {
            try
            {
                save(StudioShortcuts.Parse(PanelKey.Text, ToggleKey.Text, OriginalKey.Text, UndoKey.Text, RedoKey.Text));
                ShortcutEditor.IsExpanded = false;
            }
            catch (ArgumentException error) { ShortcutError.Text = error.Message; }
            catch (Exception error) when (error is IOException or UnauthorizedAccessException)
            { ShortcutError.Text = L.T("快捷键未保存，请检查数据目录的写入权限。"); }
        }
        ShortcutEditor.Expanded += (_, _) =>
        {
            Fill(shortcuts);
            ShortcutFocusChanged?.Invoke();
            Dispatcher.InvokeAsync(() => ShortcutEditor.BringIntoView(), DispatcherPriority.Loaded);
        };
        ShortcutEditor.Collapsed += (_, _) => ShortcutFocusChanged?.Invoke();
        ShortcutEditor.IsKeyboardFocusWithinChanged += (_, _) => ShortcutFocusChanged?.Invoke();
        RestoreShortcuts.Click += (_, _) => Fill(StudioShortcuts.Defaults);
        CancelShortcuts.Click += (_, _) => ShortcutEditor.IsExpanded = false;
        SaveShortcuts.Click += (_, _) => Apply();
        ShortcutEditor.PreviewKeyDown += (_, e) =>
        {
            if (!ShortcutEditor.IsExpanded) return;
            if (e.Key == Key.Escape) ShortcutEditor.IsExpanded = false;
            else if (e.Key == Key.Enter && e.OriginalSource is System.Windows.Controls.TextBox) Apply();
            else return;
            e.Handled = true;
        };
    }

    internal void ToggleEffect()
    {
        if (closing || !SwitchEffect.IsEnabled) return;
        restoring = enabled && player.IsMpv;
        SetEnabled(!enabled);
        Submit(true);
        if (restoring) ShowFeedback("正在等待播放器重绘");
    }

    internal void ShortcutCompare(bool value)
    {
        if (closing || !enabled || keyCompare == value) return;
        keyCompare = value;
        Submit(true);
    }

    private void SetEnabled(bool value)
    {
        enabled = value;
        recovery.Clear();
        RetryInfo.IsExpanded = false;
        RetryInfo.Visibility = Visibility.Collapsed;
        RetryReason.Text = "";
        if (!enabled) ClearEditing();
        compare = keyCompare = false;
        Original.IsEnabled = value;
        SwitchEffect.Content = value ? L.T("关闭美颜") : L.T("开启美颜");
        ShowTools();
    }

    private void Preset(Look look)
    {
        Smooth.Value = look.Smooth;
        Lift.Value = look.Lift;
        Tone.Value = look.Tone;
        Submit(true);
    }

    private void Compare(bool value)
    {
        if (!enabled || compare == value) return;
        compare = value;
        Submit(true);
    }

    private void Submit(bool immediate)
    {
        if (closing) return;
        bool precise = Precise.IsChecked == true;
        var edit = precise ? EditSettings(compare || keyCompare) : null;
        var shape = precise ? new ShapeLook((int)SmallFace.Value, (int)SmallHead.Value, (int)Waist.Value,
            (int)ThinLeg.Value, (int)LegLength.Value, (int)BodySmooth.Value, (int)BodyWhite.Value) : default;
        queue.Set(!enabled ? null : (compare || keyCompare) ? new Look(0, 0, 0, precise, Edit: edit) :
            new Look((int)Smooth.Value, (int)Lift.Value, (int)Tone.Value, precise,
                precise ? (int)Slim.Value : 0, precise ? (int)Eyes.Value : 0, precise && Mesh.IsChecked == true, edit, shape,
                precise && player.SupportsBody && BodyMesh.IsChecked == true)
                .WithPrerender(player.D3D11 && Prerender.IsChecked == true));
        ShowPrerenderStatus();
        if (immediate) { flush = true; Pump(); }
    }

    // No queued work on the player thread. Only the newest UI value survives
    // while a previous render is in flight. File writes and WM_COMMAND stay serial.
    private async void Pump()
    {
        if (busy || closing) return;
        if (player.Exited) { Close(); return; }
        long now = Environment.TickCount64;
        if (recovery.Active && !recovery.Expired(now) && !recovery.Due(now)) return;
        bool update = queue.Take(now, out var next, flush, retry: recovery.Active);
        var command = queue.Command;
        flush = false;
        bool prime = prepare && !enabled;
        prepare = false;
        if (!prime && !update && (!enabled || now < nextCheck)) return;
        nextCheck = now + 250;
        busy = true;
        try
        {
            if (recovery.Expired(now)) throw new FrameUnavailableException(RetryReason.Text);
            if (prime)
            {
                Precise.IsEnabled = SwitchEffect.IsEnabled = false;
                var precise = Precise.IsChecked == true;
                ShowFeedback(precise ? "正在准备本地面部模型 · 保持原画" : "正在关闭面部处理");
                if (update) await Task.Run(() => player.Apply(null));
                if (precise) await Task.Run(player.PrepareFace);
                else await Task.Run(player.Reset);
                ShowFeedback(precise ? "本地模型已就绪 · 点击开启美颜" : "已连接播放器 · 效果关闭");
            }
            else
            {
                var deadline = recovery.Deadline;
                var transient = await Task.Run(() =>
                {
                    try
                    {
                        if (update) player.Apply(command, deadline);
                        else player.Check();
                        return null;
                    }
                    catch (FrameUnavailableException error)
                    {
                        if (!error.Initial && !player.Suspend()) throw;
                        return error;
                    }
                });
                if (command?.Cancelled == true) return;
                if (transient != null)
                {
                    if (!enabled || closing) return;
                    recovery.Wait(Environment.TickCount64, transient.Initial, transient.WaitingForCallback);
                    RetryReason.Text = transient.Message;
                    layer?.Pause();
                    return;
                }
                recovery.Clear();
                if (update) ShowFeedback(next == null ?
                    (player.OriginalConfirmed ? "已连接播放器 · 效果关闭" : "效果已关闭 · 未确认原画刷新") :
                    next == default(Look) ? "原画对比" : "实时预览 · 已发送最新参数");
            }
            if (player.FaceFeedback is { } feedback) Feedback.Text = feedback;
        }
        catch (Exception error)
        {
            SetEnabled(false);
            queue.Set(null);
            queue.Take(now, out _, true);
            if (error is FrameUnavailableException)
            {
                RetryReason.Text = error.Message;
                RetryInfo.Visibility = Visibility.Visible;
                SwitchEffect.Content = L.T("重新连接");
                ShowFeedback("暂时无法连接当前画面");
            }
            else
            {
                feedbackKey = "";
                Feedback.Text = L.T("已停止调节 · ") + error.Message;
            }
            try { await Task.Run(player.Reset); }
            catch (Exception) { ShowFeedback("恢复失败，请检查播放器和组件"); }
            // A target change leaves a hidden panel hidden until explicitly opened.
        }
        finally
        {
            if (update && next == null) restoring = false;
            if (prime) Precise.IsEnabled = SwitchEffect.IsEnabled = true;
            busy = false;
            ShowPrerenderStatus();
            if (closing) await Finish();
            else if (flush) Pump();
        }
    }

    private void OnClosing(object? sender, CancelEventArgs e)
    {
        if (finished) return;
        e.Cancel = true;
        if (closing) return;
        closing = true;
        timer.Stop();
        queue.Set(null);
        layer?.Close();
        IsEnabled = false;
        if (!busy) _ = Finish();
    }

    private async Task Finish()
    {
        try { await Task.Run(player.Reset); }
        catch (Exception) { ShowFeedback("恢复失败，请检查播放器和组件"); }
        finished = true;
        Close();
    }
}
