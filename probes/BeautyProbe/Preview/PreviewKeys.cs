using Microsoft.Win32;
using System.IO;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Threading;

namespace PotTrace.BeautyPreview;

// Keep the original WM_HOTKEY identifiers stable, even when the keys change.
internal enum PreviewAction { None, Restore, Undo, Redo, Panel = 'M', Toggle = 'B', Original = 'O' }

internal sealed class PreviewKeys
{
    public bool Active { get; private set; }
    public bool Holding { get; private set; }

    public static bool ShouldShow(bool visible, bool minimized) => !visible || minimized;

    public PreviewAction Update(bool active, bool chordDown, bool rebind = false)
    {
        Active = active;
        if (!Holding || (active && chordDown && !rebind)) return PreviewAction.None;
        Holding = false;
        return PreviewAction.Restore;
    }

    // A WM_HOTKEY already in the queue can refer to an earlier registration.
    public static PreviewAction Resolve(IReadOnlyDictionary<PreviewAction, StudioChord> registered, nint id, nint data)
    {
        var action = (PreviewAction)(int)id;
        if (!registered.TryGetValue(action, out var chord) ||
            (data & 0xffff) != chord.Modifiers || (data >> 16) != chord.Key) return PreviewAction.None;
        return action;
    }

    public PreviewAction Press(PreviewAction action)
    {
        if (!Active) return PreviewAction.None;
        if (action is PreviewAction.Panel or PreviewAction.Toggle) return action;
        if (action != PreviewAction.Original || Holding) return PreviewAction.None;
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
    private readonly StudioShortcutStore store;
    private StudioShortcuts shortcuts = StudioShortcuts.Defaults;
    private StudioChord statistics;
    private Dictionary<PreviewAction, StudioChord> registered = [];
    private readonly DispatcherTimer tick = new() { Interval = TimeSpan.FromMilliseconds(25) };
    private readonly ForegroundCallback focus;
    private readonly nint focusHook;
    private PreviewWindow? panel;
    private nint panelHandle;
    private readonly DispatcherTimer preferenceTimer = new() { Interval = TimeSpan.FromSeconds(1) };
    private bool locked, suspended, exiting;
    private (DateTime Settings, DateTime Shortcuts)? timestamps;

    private void ReadPreferences()
    {
        (DateTime Settings, DateTime Shortcuts) current;
        try { current = (File.GetLastWriteTimeUtc(player.SettingsPath), File.GetLastWriteTimeUtc(store.FilePath)); }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { return; }
        if (current == timestamps) return;
        var next = store.Load();
        var hotkey = store.Statistics();
        if (current.Settings != timestamps?.Settings && L.ReadPreference(player.SettingsPath) is { } preference)
        {
            var before = L.Current.Code;
            L.SetLanguage(preference);
            if (before != L.Current.Code) panel?.RefreshLanguage();
        }
        timestamps = current;
        if (next != shortcuts || hotkey != statistics)
        {
            shortcuts = next;
            statistics = hotkey;
            Update(rebind: true);
        }
        else ShowKeyStatus();
    }

    public PreviewSession(TestPlayer player, EventWaitHandle show)
    {
        this.player = player;
        this.show = show;
        store = new(player.SettingsPath, player.IsMpv);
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
        SystemEvents.SessionSwitch += SessionChanged;
        SystemEvents.PowerModeChanged += PowerChanged;
        preferenceTimer.Tick += (_, _) => ReadPreferences();
        preferenceTimer.Start();
        tick.Start();
        ReadPreferences();
        Update();
    }

    private void SessionChanged(object sender, SessionSwitchEventArgs e) => sink.Dispatcher.InvokeAsync(() =>
    {
        if (e.Reason == SessionSwitchReason.SessionLock) locked = true;
        if (e.Reason == SessionSwitchReason.SessionUnlock) locked = false;
        Update(rebind: true);
    }, DispatcherPriority.Send);

    private void PowerChanged(object sender, PowerModeChangedEventArgs e)
    {
        if (e.Mode == PowerModes.StatusChange) return;
        sink.Dispatcher.InvokeAsync(() =>
        {
            suspended = e.Mode == PowerModes.Suspend;
            Update(rebind: true);
        }, DispatcherPriority.Send);
    }

    private bool Foreground()
    {
        if (locked || suspended) return false;
        nint window = GetForegroundWindow();
        return window != 0 && (window == player.Main || (window == panelHandle && panel?.EditingShortcuts != true));
    }

    private bool Register(PreviewAction action, StudioChord chord) =>
        RegisterHotKey(sink.Handle, (int)action, NoRepeat | (uint)chord.Modifiers, (uint)chord.Key);

    private void Update(bool rebind = false)
    {
        if (exiting) return;
        bool active = Foreground();
        bool changed = active != keys.Active;
        bool held = active && keys.Holding &&
            registered.TryGetValue(PreviewAction.Original, out var original) && original.IsDown(key => GetAsyncKeyState(key) < 0);
        if (keys.Update(active, held, rebind) == PreviewAction.Restore)
            panel?.ShortcutCompare(false);
        if (!changed && !rebind) return;
        Release();
        if (active) registered = shortcuts.Register(statistics, Register);
        ShowKeyStatus();
    }

    private void ShowKeyStatus() => panel?.ShowKeyStatus(shortcuts, statistics,
        keys.Active ? shortcuts.Hint(registered, statistics) :
        panel.EditingShortcuts ? L.T("编辑时暂停 Studio 快捷键。保存或取消后恢复。") :
        L.T("切回播放器或面板后启用快捷键"));

    private void SaveShortcuts(StudioShortcuts next)
    {
        ReadPreferences();
        if (locked || suspended || exiting || GetForegroundWindow() != panelHandle)
            throw new ArgumentException(L.T("请返回 Studio 面板后保存。"));
        // Accessibility tools can invoke Save without moving keyboard focus.
        // Test candidate registrations before replacing any saved preferences.
        Release();
        registered = next.Register(statistics, Register);
        try
        {
            // Check only changed history shortcuts. Release immediately so
            // the player never delivers Undo/Redo through WM_HOTKEY.
            bool CheckLocal(PreviewAction action, StudioChord chord) =>
                Register(action, chord) && UnregisterHotKey(sink.Handle, (int)action);
            next.ValidateChange(shortcuts, statistics, registered, CheckLocal);
            store.Save(next);
            shortcuts = next;
        }
        finally { Update(rebind: true); }
    }

    private nint Receive(nint hwnd, int message, nint wp, nint lp, ref bool handled)
    {
        if (message != 0x312 || exiting) return 0;
        handled = true;
        if (!Foreground()) return 0;
        switch (keys.Press(PreviewKeys.Resolve(registered, wp, lp)))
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
        panel = new PreviewWindow(player, SaveShortcuts);
        panel.ShortcutFocusChanged += () => Update();
        ShowKeyStatus();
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
        ReadPreferences();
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
        foreach (var key in registered.Keys) UnregisterHotKey(sink.Handle, (int)key);
        registered.Clear();
    }

    public void Dispose()
    {
        exiting = true;
        tick.Stop();
        preferenceTimer.Stop();
        SystemEvents.SessionSwitch -= SessionChanged;
        SystemEvents.PowerModeChanged -= PowerChanged;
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
