namespace PotTrace.App.Views;

using Microsoft.Win32;
using PotTrace.Storage;
using PotTrace.App.Services;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Threading;
using System.Runtime.InteropServices;

public sealed partial class PrivacyWindow : Window
{
    private readonly App app;
    private readonly PrivacyService service;
    private readonly Grid shell = new();
    private readonly ContentControl page = new();
    private readonly DispatcherTimer clock;
    private ListState guestList = new();
    private ListState ownerList = new() { Details = true };
    private PrivacyAccess? access;
    private PrivacySettings settings = new();
    private IReadOnlyList<PrivacyHistory> history = [];
    private PrivacyMovie[] summaries = [];
    private bool historyPending, sourcesPending;
    private Dictionary<Guid, LibrarySource> sources = [];
    private IReadOnlyList<PrivacyMovie> guest = [];
    private bool guestFailed;
    private bool authenticating;
    private bool editor;
    private long generation;
    private long guestLoad;
    private long guestRevision;
    private Action? invalidatePreview;
    private Action? clearOwnerDetail;
    private long lastInput = Environment.TickCount64;
    private Action? back;
    private Action? cancelModal;
    private Action? refreshStatus;
    private Action? refreshNow;
    private Action? clearAuth;
    private Action? refreshManager;
    private EntryEvents? entry;
    private IInputElement? focusBeforeModal;
    private Border? modal;
    private TextBlock? feedback;
    private ContextMenu? activeMenu;
    private bool closed;
    private bool pickingFile;

    public bool IsGuest => access == null && !authenticating && !editor;
    internal bool KeepUnlocked => settings.AutoLockDisabled && access is { Revoked: false } &&
        !authenticating && !closed;

    public PrivacyWindow(App app)
    {
        this.app = app;
        service = app.Privacy ?? throw new InvalidOperationException();
        StyleWindow(this);
        Width = 1180; Height = 780; MinWidth = 860; MinHeight = 460;
        WindowSizing.Fit(this, history: true);
        WindowStartupLocation = WindowStartupLocation.CenterScreen;
        page.Margin = new Thickness(17, 10, 17, 12);
        page.HorizontalContentAlignment = HorizontalAlignment.Stretch;
        page.VerticalContentAlignment = VerticalAlignment.Stretch;
        shell.Children.Add(page);
        Content = shell;
        clock = new DispatcherTimer(TimeSpan.FromSeconds(1), DispatcherPriority.Normal, Tick, Dispatcher);
        service.Locked += AllLocked;
        service.GuestChanged += GuestChanged;
        SystemEvents.SessionSwitch += SessionChanged;
        SystemEvents.PowerModeChanged += PowerChanged;
        PreviewKeyDown += KeyDownInWindow;
        PreviewMouseDown += (_, _) => Activity();
        PreviewMouseWheel += (_, _) => Activity();
        Activated += (_, _) => { UpdateShortcut(); resetWizard?.OnActivated(); };
        Deactivated += (_, _) => LeaveCredentialWindow();
        StateChanged += (_, _) => { if (WindowState == WindowState.Minimized) AutoLock(); };
        IsVisibleChanged += (_, _) =>
        {
            if (IsVisible)
            {
                clock.Start();
                if (IsGuest) LoadGuest();
            }
            else { clock.Stop(); AutoLock(); }
        };
        Closed += (_, _) =>
        {
            closed = true;
            LeaveShortcut();
            clock.Stop();
            service.Locked -= AllLocked;
            service.GuestChanged -= GuestChanged;
            SystemEvents.SessionSwitch -= SessionChanged;
            SystemEvents.PowerModeChanged -= PowerChanged;
            Lock();
        };
        GuestHome();
    }

    private void Activity() => lastInput = Environment.TickCount64;
    private void Tick(object? sender, EventArgs e)
    {
        if (access?.Revoked == true) { Lock(); return; }
        var elapsed = Environment.TickCount64 - lastInput;
        if ((authenticating && elapsed >= 30000) ||
            (!IsGuest && !KeepUnlocked && settings.IdleMinutes != PrivacySettings.NeverIdleLock &&
                elapsed >= settings.IdleMinutes * 60000L))
        {
            Lock();
            return;
        }
        refreshStatus?.Invoke();
        refreshNow?.Invoke();
        if (IsGuest && modal == null && titleLanguage != L.Current.Code) GuestHome();
    }

    private nint shortcutWindow;
    private void UpdateShortcut()
    {
        if (!IsActive || closed)return;
        shortcutWindow=new WindowInteropHelper(this).Handle;
        app.ForegroundShortcut.Activate(shortcutWindow,service.Shortcuts.Conceal,() =>
        {
            var completion=service.ConcealAsync();
            Dispatcher.InvokeAsync(()=>ClearForConcealment(completion),DispatcherPriority.Send);
        });
    }

    private void LeaveShortcut()
    {
        if(shortcutWindow!=0)app.ForegroundShortcut.Leave(shortcutWindow);
        shortcutWindow=0;
    }

    private void KeyDownInWindow(object sender, KeyEventArgs e)
    {
        Activity();
        if (HotkeyManager.Matches(e,service.Shortcuts.Conceal))
        {
            e.Handled = true;
            if (!e.IsRepeat) ConcealAll();
        }
        else if (HotkeyManager.Matches(e,service.Shortcuts.Lock))
        {
            e.Handled = true;
            if (!e.IsRepeat) LockAll();
        }
        else if (e.Key == Key.Escape && (cancelModal ?? back) is { } close &&
                 Keyboard.FocusedElement is not ComboBox { IsDropDownOpen: true } && activeMenu?.IsOpen != true)
        {
            e.Handled = true;
            close();
        }
    }

    private void AutoLock()
    {
        if (!KeepUnlocked) { Lock(); return; }
        // A verified owner may stay signed in. Never leave a password or
        // recovery form on screen across a lock, suspend or window switch.
        if (editor)
        {
            editor = false;
            Dismiss(false);
        }
    }
    private void SessionChanged(object? sender, SessionSwitchEventArgs e)
        => Dispatcher.InvokeAsync(AutoLock, DispatcherPriority.Send);
    private void PowerChanged(object? sender, PowerModeChangedEventArgs e)
    {
        // A battery level or AC adapter change is not a sleep transition.
        if (e.Mode != PowerModes.StatusChange) Dispatcher.InvokeAsync(AutoLock, DispatcherPriority.Send);
    }
    private void AllLocked()
    {
        if (Dispatcher.CheckAccess()) Lock();
        else Dispatcher.InvokeAsync(Lock, DispatcherPriority.Send);
    }
    private void LockAll()
    {
        foreach (var window in app.Windows.OfType<PrivacyWindow>().ToArray()) window.Lock();
        _=Task.Run(service.Lock);
    }

    private void ConcealAll() => ClearForConcealment(service.ConcealAsync());

    private async void ClearForConcealment(Task completion)
    {
        // Clear all visible copies before waiting on the worker or disk.
        var windows=app.Windows.OfType<PrivacyWindow>().ToArray();
        foreach(var window in windows)
        {
            // Preserve display preferences only. A guest filter can contain a movie title.
            window.guestList = new() { Layout = window.guestList.Layout, Details = window.guestList.Details,
                ListShare = window.guestList.ListShare };
            window.Lock();
            window.guestLoad++;
            window.guest=[];
            window.page.Content=null;
            window.shell.Visibility=Visibility.Hidden;
        }
        bool failed=false;
        try { await completion; }
        catch { failed=true; }
        finally
        {
            foreach(var window in windows.Where(w=>!w.closed))
            {
                window.shell.Visibility=Visibility.Visible;
                window.GuestHome();
                if (failed) window.Notify("统计开关未能保存，请重试。");
                else window.LoadGuest();
            }
        }
    }

    // Turn off taskbar and switcher previews while private content is on screen.
    [DllImport("user32.dll")]
    private static extern bool SetWindowDisplayAffinity(IntPtr hwnd, uint affinity);
    [DllImport("user32.dll")]
    private static extern IntPtr GetWindow(IntPtr hwnd, uint command);
    [DllImport("user32.dll")]
    private static extern bool PostMessage(IntPtr hwnd, uint message, IntPtr wParam, IntPtr lParam);

    private bool Pick(CommonDialog dialog)
    {
        var session = access;
        if (session == null || session.Revoked) return false;
        pickingFile = true;
        try { return dialog.ShowDialog(this) == true && access == session && !session.Revoked; }
        catch (Exception ex) when (ex is System.ComponentModel.Win32Exception or COMException or InvalidOperationException)
        { Notify("操作未完成"); return false; }
        finally { pickingFile = false; }
    }
    private static void Shield(Window window, bool on)
    {
        var hwnd = new WindowInteropHelper(window).Handle;
        if (hwnd != IntPtr.Zero) SetWindowDisplayAffinity(hwnd, on ? 0x11u : 0u);
    }

    public void Lock()
    {
        EndTemporaryTiming();
        exportCancellation?.Cancel();
        entry?.Reset();
        if (IsGuest && modal == null && !closed) return;
        generation++;
        shell.Visibility = Visibility.Hidden;
        if (pickingFile)
        {
            var owner = new WindowInteropHelper(this).Handle;
            var popup = GetWindow(owner, 6); // GW_ENABLEDPOPUP
            if (popup != IntPtr.Zero && popup != owner && GetWindow(popup, 4) == owner)
                PostMessage(popup, 0x10, IntPtr.Zero, IntPtr.Zero); // WM_CLOSE on our own file picker
        }
        favoriteNotice?.Clear();
        favoriteNotice=null;
        records?.Dispose();
        records=null;
        clearOwnerDetail?.Invoke();
        clearOwnerDetail=null;
        stars.Clear();
        page.Content = null;
        if (activeMenu != null) activeMenu.IsOpen = false;
        activeMenu = null;
        entry?.Dispose();
        entry = null;
        var session = access;
        access = null;
        Dismiss(false);
        editor = authenticating = false;
        if (IsKeyboardFocusWithin) Keyboard.ClearFocus();
        FocusManager.SetFocusedElement(this, null);
        settings = new();
        history = [];
        summaries = [];
        historyPending = sourcesPending = false;
        sources.Clear();
        ownerList = new() { Details = true };
        edits = null;
        invalidatePreview = refreshNow = refreshStatus = back = null;
        feedback = null;
        session?.RevokeWindow();
        if (closed) return;
        guest = [];
        if (!IsVisible) GuestHome();
        shell.Visibility = Visibility.Visible;
        Shield(this, false);
        if (IsVisible) LoadGuest();
    }

    private void GuestChanged()
    {
        Interlocked.Increment(ref guestRevision);
        Dispatcher.InvokeAsync(() =>
        {
            if (closed) return;
            UpdateShortcut();
            if (access?.Revoked == true) { Lock(); return; }
            invalidatePreview?.Invoke();
            if (access == null)
            {
                guest = [];
                // A withdrawal must not leave an old grid, including the
                // manager's independent copy, readable during the next load.
                if (refreshManager != null) Dismiss(false);
                if (!editor) page.Content = null;
                LoadGuest();
            }
        }, DispatcherPriority.Send);
    }

    private async void LoadGuest()
    {
        var id = ++guestLoad;
        IReadOnlyList<PrivacyMovie> rows;
        bool failed;
        try { rows = await Task.Run(service.Guest); failed = false; }
        catch { rows = []; failed = true; }
        if (id != guestLoad || access != null || closed || editor) return;
        if (page.Content == null || !guest.SequenceEqual(rows) || guestFailed != failed)
        {
            guest = rows;
            guestFailed = failed;
            GuestHome();
            refreshManager?.Invoke();
        }
    }

    private void ShowPage(UIElement body, Action? goBack = null, FrameworkElement? badge = null)
    {
        EndTemporaryTiming();
        favoriteNotice?.Clear();
        favoriteNotice=null;
        records?.Dispose();
        records=null;
        generation++;
        entry?.Dispose();
        entry = null;
        titleLanguage = L.Current.Code;
        Title = L.T("PotTrace · 播放统计");
        back = goBack;
        invalidatePreview = refreshNow = refreshStatus = null;
        feedback = Text("", 13, "AccentBrush", true);
        feedback.Visibility = Visibility.Collapsed;
        page.Content = Layout(body, bottom: feedback);
        if (badge != null || access != null)
            entry = new EntryEvents(this, badge ?? page, () => modal == null && !editor && activeMenu?.IsOpen != true,
                () => badge != null && service.MouseEntry, () => { if (access == null) Authenticate(); else if (records!=null) ReloadOwner(); else ReturnHome(); },
                () => service.Shortcuts.Entry);
    }
    private string titleLanguage = "";

    private void Notify(string key)
    {
        if (feedback == null) return;
        feedback.Text = L.T(key);
        feedback.Visibility = Visibility.Visible;
    }

    private void Dialog(UIElement contents, double width, Action? cancel = null, IInputElement? focus = null)
    {
        if (modal == null) focusBeforeModal = Keyboard.FocusedElement;
        else shell.Children.Remove(modal);
        refreshManager = null;
        cancelModal = cancel ?? (() => Dismiss());
        page.IsEnabled = false;
        modal = Shade(contents, width, focus);
        shell.Children.Add(modal);
    }

    private void Dismiss(bool restore = true)
    {
        cancelModal = refreshManager = null;
        clearAuth?.Invoke();
        clearAuth = null;
        if (modal != null) shell.Children.Remove(modal);
        modal = null;
        page.IsEnabled = true;
        if (restore && focusBeforeModal is UIElement { IsVisible: true } target) target.Focus();
        focusBeforeModal = null;
    }

    private void Confirm(string heading, string message, string accept, Action confirm, string cancel = "取消")
    {
        var cancelButton = Command(cancel, () => Dismiss());
        Dialog(Stack(Heading(heading), Gap(Text(message), 12, 15),
            Bar(new Border(), cancelButton, Command(accept, () => { Dismiss(false); confirm(); }, true))),
            510, focus: cancelButton);
    }

    private Button LockButton()
    {
        var button = Command("立即上锁", LockAll, true);
        System.Windows.Automation.AutomationProperties.SetName(button, L.T("立即上锁所有统计窗口"));
        return button;
    }

    private static TextBlock Badge() => Text("PotTrace", 17, "AccentBrush", true);

    private FrameworkElement SectionBar(string title, Action goBack, params UIElement?[] extras)
        => Gap(Bar(Row(Badge(), Text(L.T(title), 22, strong: true)), Row(extras),
            Command("←  返回", goBack), LockButton()), bottom: 14);

    private async Task OwnerAction(Action<PrivacyAccess> work, Action success, Action? failed=null)
    {
        if (access is not { } current) return;
        var id = generation;
        try
        {
            await Task.Run(() => work(current));
            if (id == generation && access == current && !current.Revoked) success();
        }
        catch (InsufficientSpaceException)
        {
            if (id == generation && access == current && !current.Revoked) { failed?.Invoke(); Notify("磁盘空间不足，请释放空间后重试。"); }
        }
        catch
        {
            if (id == generation && access == current && !current.Revoked) { failed?.Invoke(); Notify("操作未完成，记录可能已变化。请重新核对。"); }
        }
    }

    private HistoryFilter OwnerFilter() => new(
        ownerList.From is { } from ? DateOnly.FromDateTime(from) : null,
        ownerList.To is { } to ? DateOnly.FromDateTime(to) : null, ownerList.Search);

    // Library edits only need source membership. The visibility and rules
    // editor additionally needs every existing grant and explicit denial.
    private bool LoadForEditing(Action next, bool library = false)
    {
        if (!(library ? sourcesPending : historyPending)) return false;
        ShowPage(Stack(SectionBar("本人视图", Lock), Note("正在加载…")));
        ReloadOwner(() =>
        {
            if (library) OwnerHome();
            next();
        }, full: !library, library: library);
        return true;
    }

    private async void ReloadOwner(Action? after = null, bool full = false, bool library = false)
    {
        EndTemporaryTiming();
        if (access is not { } current) return;
        var id = ++generation;
        try
        {
            var filter = OwnerFilter();
            var existing = summaries;
            var snapshot = await Task.Run(() =>
            {
                var options = current.Settings;
                var movies = full || library ? existing : current.Movies(filter);
                var data = full ? current.EditorSnapshot() :
                    (Rows: (IReadOnlyList<PrivacyHistory>)[], Sources: library ?
                        current.Sources().ToDictionary(x => x.SourceId) : []);
                var favorites = full || library ? null : current.Favorites();
                return (Settings: options, Movies: movies, History: data.Rows, data.Sources, Favorites: favorites);
            });
            if (access != current || generation != id || current.Revoked) return;
            settings = snapshot.Settings;
            summaries = snapshot.Movies;
            if (snapshot.Favorites != null) stars = snapshot.Favorites.ToHashSet();
            historyPending = !full;
            sourcesPending = !(full || library);
            history = snapshot.History;
            sources = snapshot.Sources;
            (after ?? OwnerHome)();
        }
        catch
        {
            if (access != current || generation != id || current.Revoked) return;
            ShowPage(Stack(SectionBar("本人视图", Lock), Command("暂时无法加载，重试", () => ReloadOwner())));
        }
    }
}
