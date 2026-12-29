using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Threading;

namespace PotTrace.BeautyPreview;

public partial class PreviewWindow : Window
{
    private readonly TestPlayer player;
    private readonly DispatcherTimer timer = new() { Interval = TimeSpan.FromMilliseconds(25) };
    private readonly PreviewQueue queue = new();
    private Slider? activeSlider;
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
        Makeup.Configure(Path.GetDirectoryName(player.SettingsPath)!, player.D3D11);
        Makeup.Changed += (slider, immediate) =>
        {
            activeSlider = slider;
            Submit(immediate, slider: slider != null);
        };
        var area = SystemParameters.WorkArea;
        MaxWidth = area.Width;
        MaxHeight = area.Height;
        Left = Math.Max(area.Left, area.Right - Width - 16);
        Top = area.Top + Math.Clamp(area.Height - Height - 12, 0, 85);
        if (player.Installed) ProductCaption.Text = "PotTrace Studio   /   " + (player.IsMpv ? "mpv · D3D11" : player.D3D11 ? "D3D11" : "EVR");
        foreach (var tab in new[] { BeautyPage, BodyGroup, SettingsPage, SkinTab, ShapeTab, FeaturesTab,
                                    MakeupTab, RetouchTab, BodySkinTab, FigureTab, BrushPanel })
            tab.Checked += (_, _) => SelectPage();
        PanelRoot.SizeChanged += (_, _) => UpdateSpacing();
        SelectPage();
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
            if (!precise)
            {
                ClearEditing();
                Mesh.IsChecked = BodyMesh.IsChecked = false;
                if (BodyGroup.IsChecked == true) BeautyPage.IsChecked = true;
                SkinTab.IsChecked = true;
            }
            SelectPage();
            ShowSkinHint();
            prepare = !enabled;
            Submit(true);
        };
        Slider[] skin = [Smooth, Lift, Tone, SceneFill, SceneTemperature, SceneDiffusion];
        foreach (var (button, look) in new[] { (Natural, Look.Natural), (ClearLook, Look.Clear), (SoftLook, Look.Soft),
            (CoolPortrait, Look.CoolPortrait), (WarmPortrait, Look.WarmPortrait), (StudioPortrait, Look.StudioPortrait) })
        {
            button.Click += (_, _) => Preset(look);
            void Highlight()
            {
                if (Smooth.Value == look.Smooth && Lift.Value == look.Lift && Tone.Value == look.Tone &&
                    SceneFill.Value == look.Light.Fill && SceneTemperature.Value == look.Light.Temperature &&
                    SceneDiffusion.Value == look.Light.Diffusion)
                    button.Style = (Style)FindResource("ActiveButton");
                else button.ClearValue(StyleProperty);
            }
            foreach (var slider in skin) slider.ValueChanged += (_, _) => Highlight();
            Highlight();
        }
        SwitchEffect.Click += (_, _) => ToggleEffect();
        Slider[] face = [.. skin, SmallFace, Slim, Narrow, Jaw, Cheek, ShortFace, VFace,
                         Chin, Eyes, Nose, Mouth, Brows, Ears];
        Slider[] brush = [CenterX, CenterY, BrushRadius, PushX, PushY, Expand];
        Slider[] body = [BodySmooth, BodyWhite, SmallHead, SlimBody, Waist, ThinLeg, ThinArm,
                         LegLength, Neck, Shoulders, Bust, Hips, .. brush];
        void Reset(Slider[] group)
        {
            foreach (var slider in group) slider.Value = 0;
            Submit(true);
        }
        ResetFace.Click += (_, _) => { Makeup.ResetAll(); ClearEditing(); Reset(face); };
        ResetBody.Click += (_, _) => Reset(body);
        ResetBrush.Click += (_, _) => Reset(brush);
        foreach (var slider in face.Concat(body).Append(Power).Append(Radius))
        {
            FillTrack(slider);
            slider.ValueChanged += (_, _) => FillTrack(slider);
            if (slider.Minimum < 0)
                slider.PreviewMouseDoubleClick += (_, e) => { e.Handled = true; slider.Value = 0; Submit(true); };
        }
        foreach (var slider in face.Concat(body))
        {
            slider.ValueChanged += (_, _) =>
            {
                activeSlider = slider;
                Submit(false, slider: true);
            };
            slider.AddHandler(Mouse.PreviewMouseUpEvent, new MouseButtonEventHandler((_, _) => Submit(true, slider: true)), true);
            slider.LostMouseCapture += (_, _) => Submit(true, slider: true);
            slider.PreviewKeyUp += (_, _) => Submit(true, slider: true);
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

    internal static void FillTrack(Slider slider)
    {
        // Signed effects fill outwards from zero. Radius starts at its minimum.
        slider.SelectionStart = Math.Min(Math.Max(0, slider.Minimum), slider.Value);
        slider.SelectionEnd = Math.Max(0, slider.Value);
    }

    private bool ShowBrush => BodyGroup.IsChecked == true && BrushPanel.IsChecked == true;

    private void SelectPage()
    {
        bool precise = Precise.IsChecked == true;
        bool settings = SettingsPage.IsChecked == true;
        bool body = BodyGroup.IsChecked == true;
        bool retouch = BeautyPage.IsChecked == true && RetouchTab.IsChecked == true;
        BodyGroup.IsEnabled = precise && player.SupportsBody;
        ShowBodyHint();
        Mesh.Visibility = precise && !settings && !body ? Visibility.Visible : Visibility.Collapsed;
        BodyMesh.Visibility = body ? Visibility.Visible : Visibility.Collapsed;
        Adjustments.Margin = new Thickness(0, settings ? 12 : 0, 0, 0);
        Categories.Visibility = ModeBar.Visibility = settings ? Visibility.Collapsed : Visibility.Visible;
        UpdateSpacing();
        ToolsScroll.ScrollToTop();
        // Stop capturing clicks in the video when leaving the retouch tools.
        // Applied strokes, slider values and the selected subpage stay intact.
        if (!retouch) EditMode.IsChecked = false;
        if (BodyMesh.IsChecked == true) Submit(true);
    }

    private void UpdateSpacing()
    {
        bool compact = PanelRoot.ActualHeight is > 0 and < 535;
        ProductCaption.Visibility = compact ? Visibility.Collapsed : Visibility.Visible;
        SliderHint.Visibility = compact || SettingsPage.IsChecked == true ||
            (BeautyPage.IsChecked == true && RetouchTab.IsChecked == true)
            ? Visibility.Collapsed : Visibility.Visible;
    }

    private void ShowBodyHint() => BodyGroup.ToolTip = BodyGroup.IsEnabled ? null :
        L.T(player.SupportsBody ? "开启精准人像后可调节美体" : "美体 · 未安装模型");

    private bool SupportsLighting => player.D3D11 && Precise.IsChecked == true;

    private void ShowSkinHint()
    {
        PortraitPresets.Visibility = SupportsLighting ? Visibility.Visible : Visibility.Collapsed;
        SkinHint.Text = !player.SupportsFace ? L.T("基础模式按肤色处理。安装精准面部组件后可使用更多调节。") :
            Precise.IsChecked != true ? L.T("基础模式按肤色处理。开启精准人像可调节脸型、五官和美体。") :
            player.SupportsBody ? L.T("作用于脸部与全身可见皮肤。负向磨皮增强纹理，负向美白加深肤色。") :
            L.T("当前仅识别面部皮肤，未安装人体模型。");
    }

    private readonly PrerenderMonitor prerenderMonitor = new();

    private void ShowPrerenderStatus()
    {
        if (!player.SupportsFace) return;
        var phase = PrerenderPhase.Inactive;
        string message;
        if (restoring) message = L.T("正在等待播放器重绘");
        else if (!enabled) message = L.T("美颜已关闭");
        else if (compare || keyCompare) message = L.T("原画对比");
        else if (Prerender.IsChecked != true) message = L.T("当前帧 · 提前渲染已关闭");
        else if (!player.D3D11)
        {
            phase = PrerenderPhase.Unsupported;
            message = L.T("当前帧 · 当前渲染器不支持提前渲染");
        }
        else if (Precise.IsChecked != true) message = L.T("当前帧 · 基础美颜无需提前渲染");
        else if (Mesh.IsChecked == true || BodyMesh.IsChecked == true || HasEdits || Syncing ||
                 PushX.Value != 0 || PushY.Value != 0 || Expand.Value != 0)
            message = L.T("当前帧 · 网格和精修使用当前画面");
        else if (recovery.Active) message = L.T("正在重新连接画面…");
        else if (queue.Adjusting) message = player.Paused ? L.T("播放已暂停 · 正在处理当前画面") :
            queue.RetainingAnalysis ? L.T("实时调节中 · 正在按新参数处理画面") : L.T("实时调节中 · 停止调节后恢复提前渲染");
        else if (busy || queue.Command is not { Cancelled: false } command)
        {
            prerenderMonitor.Reset();
            phase = PrerenderPhase.Buffering;
            message = L.T("正在建立提前画面缓冲");
        }
        else if (!command.Look.Prerender)
            message = L.T("调节美颜或美体参数后开始提前渲染");
        else
        {
            var sample = player.Prerender;
            phase = prerenderMonitor.Observe(command, player.Paused, sample, Environment.TickCount64);
            var status = sample.Status.GetValueOrDefault();
            message = phase switch
            {
                PrerenderPhase.Ready => L.F($"提前渲染中 · 已储备 {status.ReserveMs} ms") + "\n" +
                    L.F($"已渲染 {status.RenderedFrames} 帧 · 人物分析 {status.AnalysisMs} ms"),
                PrerenderPhase.Analysis => L.F($"仅提前分析 · 分析范围 {status.AnalysisMs} ms"),
                PrerenderPhase.Paused => L.T("播放已暂停 · 正在处理当前画面"),
                PrerenderPhase.Slow => L.T("提前渲染性能不足 · 已切换实时处理"),
                PrerenderPhase.Unsupported => L.T("当前画面尺寸或格式不支持提前渲染"),
                PrerenderPhase.Realtime => L.T("实时处理中 · 等待可用的提前画面"),
                _ => L.T("正在建立提前画面缓冲")
            };
        }
        if (phase is PrerenderPhase.Inactive or PrerenderPhase.Unsupported) prerenderMonitor.Reset();
        PrerenderState.Text = message;
        PrerenderDot.Fill = (System.Windows.Media.Brush)FindResource(phase switch
        {
            PrerenderPhase.Ready => "PrerenderReady",
            PrerenderPhase.Analysis => "Accent",
            PrerenderPhase.Buffering => "PrerenderWaiting",
            PrerenderPhase.Slow => "PrerenderSlow",
            PrerenderPhase.Unsupported => "PrerenderUnsupported",
            _ => "Subtle"
        });
    }

    internal void RefreshLanguage()
    {
        Makeup.RefreshLanguage();
        ShortcutError.Text = "";
        if (!enabled && feedbackKey.Length != 0) ShowFeedback(feedbackKey);
        if (player.Installed) Title = L.T("PotTrace Studio · 美颜与美体") + (player.IsMpv ? " · mpv" : "");
        if (!player.SupportsFace) Precise.Content = L.T("精准面部 · 未安装组件");
        ShowBodyHint();
        if (!player.SupportsPerson) PersonSync.Content = L.T("同一人物精修同步 · 未安装模型");
        SwitchEffect.Content = L.T(enabled ? "关闭美颜" :
            RetryInfo.Visibility == Visibility.Visible ? "重新连接" : "开启美颜");
        ShowSkinHint();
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
        Makeup.Undo.ToolTip = UndoEdit.ToolTip;
        Makeup.Redo.ToolTip = RedoEdit.ToolTip;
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
        StatusDot.Fill = (System.Windows.Media.Brush)FindResource(value ? "Accent" : "Subtle");
        SwitchEffect.Content = value ? L.T("关闭美颜") : L.T("开启美颜");
        ShowTools();
    }

    private void Preset(Look look)
    {
        Smooth.Value = look.Smooth;
        Lift.Value = look.Lift;
        Tone.Value = look.Tone;
        SceneFill.Value = look.Light.Fill;
        SceneTemperature.Value = look.Light.Temperature;
        SceneDiffusion.Value = look.Light.Diffusion;
        Submit(true);
    }

    private void Compare(bool value)
    {
        if (!enabled || compare == value) return;
        compare = value;
        Submit(true);
    }

    private void Submit(bool immediate, bool slider = false)
    {
        if (closing) return;
        bool precise = Precise.IsChecked == true;
        var edit = precise ? EditSettings(compare || keyCompare) : null;
        var shape = precise ? new ShapeLook((int)SmallFace.Value, (int)SmallHead.Value, (int)Waist.Value,
            (int)ThinLeg.Value, (int)LegLength.Value, (int)BodySmooth.Value, (int)BodyWhite.Value,
            (int)Narrow.Value, (int)Jaw.Value, (int)Cheek.Value, (int)ShortFace.Value, (int)VFace.Value, (int)Chin.Value,
            (int)Nose.Value, (int)Mouth.Value, (int)Brows.Value, (int)Ears.Value,
            0, 0, 0,
            (int)SlimBody.Value, (int)ThinArm.Value, (int)Neck.Value, (int)Shoulders.Value, (int)Bust.Value, (int)Hips.Value,
            (int)CenterX.Value, (int)CenterY.Value, (int)BrushRadius.Value, (int)PushX.Value, (int)PushY.Value, (int)Expand.Value) : default;
        bool bodyMesh = precise && player.SupportsBody && BodyMesh.IsChecked == true;
        if (precise) shape = Makeup.ApplyClassic(shape);
        bool guide = bodyMesh && ShowBrush;
        if (!shape.Manual && !guide) shape = shape with { CenterX = 0, CenterY = 0, Radius = 0 };
        Look? look = !enabled ? null : (compare || keyCompare) ? new Look(0, 0, 0, precise, Edit: edit) :
            new Look((int)Smooth.Value, (int)Lift.Value, (int)Tone.Value, precise,
                precise ? (int)Slim.Value : 0, precise ? (int)Eyes.Value : 0, precise && Mesh.IsChecked == true, edit, shape,
                bodyMesh, guide, SupportsLighting ? new PortraitLight((int)SceneFill.Value,
                    (int)SceneTemperature.Value, (int)SceneDiffusion.Value) : default,
                precise && player.D3D11 ? Makeup.Paint : default)
                .WithPrerender(player.D3D11 && Prerender.IsChecked == true);
        bool retainAnalysis = player.D3D11 && !player.IsMpv;
        if (slider) queue.Adjust(look, Environment.TickCount64, retainAnalysis);
        else queue.Set(look, retainAnalysis);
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
        bool update = queue.Take(now, out var next, flush, retry: recovery.Active,
            holding: activeSlider?.IsMouseCaptureWithin == true);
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
            if (Makeup.SetAvailability(player.SupportsMakeup)) Submit(true);
            if (player.FaceFeedback is { } feedback) Feedback.Text = feedback;
        }
        catch (MakeupUnavailableException)
        {
            if (closing || command?.Cancelled == true) return;
            Makeup.SetAvailability(false);
            Submit(true);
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
