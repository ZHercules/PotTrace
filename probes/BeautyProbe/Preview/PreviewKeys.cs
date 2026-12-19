using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Threading;

namespace PotTrace.BeautyPreview;

internal enum PreviewAction { None, Panel, Toggle, Original, Restore }

internal sealed class PreviewKeys
{
    public bool Active { get; private set; }
    public bool Holding { get; private set; }

    public static uint Bind(char key, Func<uint, bool> register)
    {
        if (register(3)) return 3; // Control + Alt
        // Control + Alt + Shift + B is reserved for playback statistics.
        return key != 'B' && register(7) ? 7u : 0u;
    }

    public static string Caption(char key, uint modifiers) => modifiers switch
    {
        3 => $"Ctrl + Alt + {key}",
        7 => $"Ctrl + Alt + Shift + {key}",
        _ => L.T("已被占用")
    };

    public static bool ShouldShow(bool visible, bool minimized) => !visible || minimized;

    public PreviewAction Update(bool active, bool chordDown)
    {
        Active = active;
        if (!Holding || (active && chordDown)) return PreviewAction.None;
        Holding = false;
        return PreviewAction.Restore;
    }

    public PreviewAction Press(int key)
    {
        if (!Active) return PreviewAction.None;
        if (key == 'M') return PreviewAction.Panel;
        if (key == 'B') return PreviewAction.Toggle;
        if (key != 'O' || Holding) return PreviewAction.None;
        Holding = true;
        return PreviewAction.Original;
    }
}

// A message-only window keeps the three shortcuts available while the panel
// is closed. Registrations are released when the foreground window changes.
internal sealed class PreviewSession : IDisposable
{
    private const uint NoRepeat = 0x4000;
    private readonly TestPlayer player;
    private readonly EventWaitHandle show;
    private readonly PreviewKeys keys = new();
    private readonly HwndSource sink;
    private readonly Dictionary<int,uint> registered = [];
    private readonly DispatcherTimer tick = new() { Interval = TimeSpan.FromMilliseconds(25) };
    private readonly ForegroundCallback focus;
    private readonly nint focusHook;
    private PreviewWindow? panel;
    private nint panelHandle;
    private readonly DispatcherTimer languageTimer = new() { Interval = TimeSpan.FromSeconds(1) };

    private DateTime? settingsTimestamp;

    private void ReadLanguage()
    {
        DateTime timestamp;
        try { timestamp = System.IO.File.GetLastWriteTimeUtc(player.SettingsPath); }
        catch (Exception ex) when (ex is System.IO.IOException or UnauthorizedAccessException) { return; }
        if (timestamp == settingsTimestamp) return;
        if (L.ReadPreference(player.SettingsPath) is not { } preference) return;
        settingsTimestamp = timestamp;
        var before = L.Current.Code;
        L.SetLanguage(preference);
        if (before == L.Current.Code || panel == null) return;
        panel.RefreshLanguage();
        panel.ShowKeyStatus(KeyHint());
    }
    private bool exiting;

    public PreviewSession(TestPlayer player, EventWaitHandle show)
    {
        this.player = player;
        this.show = show;
        sink = new HwndSource(new HwndSourceParameters("PotTrace.PreviewKeys")
        {
            ParentWindow = new IntPtr(-3), WindowStyle = 0
        });
        sink.AddHook(Receive);
        focus = (_, _, _, _, _, _, _) => Update();
        focusHook = SetWinEventHook(3, 3, 0, focus, 0, 0, 0); // EVENT_SYSTEM_FOREGROUND
        tick.Tick += (_, _) =>
        {
            if (player.Exited)
            {
                exiting = true;
                tick.Stop();
                Release();
                if (panel == null) Application.Current.Shutdown();
                else panel.Close();
                return;
            }
            Update();
            if (show.WaitOne(0)) ShowPanel();
        };
        languageTimer.Tick += (_, _) => { if (panel?.IsVisible == true) ReadLanguage(); };
        languageTimer.Start();
        tick.Start();
        Update();
    }

    private bool Foreground()
    {
        nint window = GetForegroundWindow();
        return window != 0 && (window == player.Main || window == panelHandle);
    }

    private void Update()
    {
        if (exiting) return;
        bool active = Foreground();
        bool changed = active != keys.Active;
        bool held = active && keys.Holding && GetAsyncKeyState('O') < 0 &&
                    GetAsyncKeyState(0x11) < 0 && GetAsyncKeyState(0x12) < 0 &&
                    (registered.GetValueOrDefault('O') != 7 || GetAsyncKeyState(0x10) < 0);
        if (keys.Update(active, held) == PreviewAction.Restore)
            panel?.ShortcutCompare(false);
        if (!changed) return;
        if (!active) { Release(); return; }
        void Bind(char key)
        {
            uint modifiers = PreviewKeys.Bind(key, mask => RegisterHotKey(sink.Handle, key, NoRepeat | mask, key));
            if (modifiers != 0) registered.Add(key, modifiers);
        }
        Bind('M'); Bind('B'); Bind('O');
        panel?.ShowKeyStatus(KeyHint());
    }

    private string KeyHint()
    {
        if (!keys.Active) return L.T("切回播放器或面板后启用快捷键");
        string Key(char key) => PreviewKeys.Caption(key, registered.GetValueOrDefault(key));
        return L.F($"显示 / 隐藏面板　{Key('M')}\n开启 / 关闭美颜　{Key('B')}\n按住查看原画　　{Key('O')}");
    }

    private nint Receive(nint hwnd, int message, nint wp, nint lp, ref bool handled)
    {
        if (message != 0x312 || exiting || !registered.TryGetValue((int)wp, out var modifiers)) return 0;
        handled = true;
        if (!Foreground() || ((long)lp & 0xffff) != modifiers || ((long)lp >> 16) != (int)wp) return 0;
        switch (keys.Press((int)wp))
        {
            case PreviewAction.Panel:
                if (panel == null || PreviewKeys.ShouldShow(panel.IsVisible, panel.WindowState == WindowState.Minimized))
                    ShowPanel();
                else
                {
                    SetForegroundWindow(player.Main);
                    panel.Hide();
                }
                break;
            case PreviewAction.Toggle:
                if (CanUseStudio()) GetPanel().ToggleEffect();
                break;
            case PreviewAction.Original:
                panel?.ShortcutCompare(true);
                break;
        }
        return 0;
    }

    private PreviewWindow GetPanel()
    {
        if (panel != null) return panel;
        panel = new PreviewWindow(player);
        panel.ShowKeyStatus(KeyHint());
        panel.SourceInitialized += (sender, _) => panelHandle = new WindowInteropHelper((Window)sender!).Handle;
        panel.Closed += (_, _) =>
        {
            panel = null;
            panelHandle = 0;
            if (exiting) Application.Current.Shutdown();
        };
        return panel;
    }

    private Window? guidance;

    private bool CanUseStudio()
    {
        if (exiting) return false;
        ReadLanguage();
        if (player.RendererReady)
        {
            guidance?.Close();
            return true;
        }
        // A modal dialog blocks the timer that watches for player exit.
        // Keep this window in the listener's normal shutdown lifecycle.
        if (guidance == null)
        {
            var text = new TextBox
            {
                Text = player.Guidance, IsReadOnly = true, TextWrapping = TextWrapping.Wrap,
                Background = Brushes.Transparent, Foreground = Brushes.WhiteSmoke,
                BorderThickness = new Thickness(0), FontSize = 15, VerticalScrollBarVisibility = ScrollBarVisibility.Auto
            };
            var close = new Button
            {
                Content = L.T("关闭"), HorizontalAlignment = HorizontalAlignment.Right,
                Padding = new Thickness(20, 5, 20, 5), Margin = new Thickness(0, 16, 0, 0), IsDefault = true
            };
            var content = new DockPanel { Margin = new Thickness(22) };
            DockPanel.SetDock(close, Dock.Bottom);
            content.Children.Add(close);
            content.Children.Add(text);
            guidance = new Window
            {
                Title = "PotTrace Studio", Content = content, Width = 500,
                MaxWidth = SystemParameters.WorkArea.Width, MaxHeight = SystemParameters.WorkArea.Height,
                SizeToContent = SizeToContent.Height, WindowStartupLocation = WindowStartupLocation.CenterScreen,
                Background = new SolidColorBrush(Color.FromRgb(32, 33, 36))
            };
            close.Click += (_, _) => guidance?.Close();
            guidance.Closed += (_, _) => guidance = null;
            guidance.Show();
        }
        if (guidance.WindowState == WindowState.Minimized) guidance.WindowState = WindowState.Normal;
        guidance.Activate();
        return false;
    }

    public void ShowPanel()
    {
        if (!CanUseStudio()) return;
        var window = GetPanel();
        if (window.WindowState == WindowState.Minimized) window.WindowState = WindowState.Normal;
        window.Show();
        window.Activate();
    }

    private void Release()
    {
        foreach (var key in registered.Keys) UnregisterHotKey(sink.Handle, key);
        registered.Clear();
    }

    public void Dispose()
    {
        exiting = true;
        tick.Stop();
        languageTimer.Stop();
        if (focusHook != 0) UnhookWinEvent(focusHook);
        Release();
        sink.Dispose();
    }

    private delegate void ForegroundCallback(nint hook, uint type, nint hwnd, int obj, int child, uint thread, uint time);
    [DllImport("user32.dll")] private static extern nint SetWinEventHook(uint min, uint max, nint dll, ForegroundCallback callback, uint process, uint thread, uint flags);
    [DllImport("user32.dll")] private static extern bool UnhookWinEvent(nint hook);
    [DllImport("user32.dll")] private static extern nint GetForegroundWindow();
    [DllImport("user32.dll")] private static extern bool SetForegroundWindow(nint hwnd);
    [DllImport("user32.dll")] private static extern bool RegisterHotKey(nint hwnd, int id, uint modifiers, uint key);
    [DllImport("user32.dll")] private static extern bool UnregisterHotKey(nint hwnd, int id);
    [DllImport("user32.dll")] private static extern short GetAsyncKeyState(int key);
}
