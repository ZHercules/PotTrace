namespace PotTrace.App.Views;

using Microsoft.Win32;
using PotTrace.Storage;
using System.Text;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Threading;

public sealed partial class PrivacyWindow
{
    private static PasswordBox Password(string key, int maxLength = 256)
    {
        var field = new PasswordBox { MaxLength = maxLength, Margin = new Thickness(3), Padding = new Thickness(8), FontSize = 16 };
        AutomationProperties.SetName(field, L.T(key));
        field.SetResourceReference(BackgroundProperty, "PanelBrush");
        field.SetResourceReference(ForegroundProperty, "TextBrush");
        field.SetResourceReference(BorderBrushProperty, "BorderBrush");
        field.SetResourceReference(PasswordBox.CaretBrushProperty, "TextBrush");
        return field;
    }

    private void Authenticate()
    {
        if (!IsGuest || modal != null) return;
        if (service.NeedsRescue) { RescueEntry(); return; }
        authenticating = true;
        Activity();
        Shield(this, true);
        var field = Password("隐私密码");
        var error = Note("仅解锁当前统计窗口，不改变播放或记录方式。");
        var shown = Text("", 16);
        shown.Visibility = Visibility.Collapsed;
        var eye = Command("◉", () => { });
        AutomationProperties.SetName(eye, L.T("按住显示密码"));
        void Reveal(bool value)
        {
            shown.Text = value ? field.Password : "";
            shown.Visibility = value ? Visibility.Visible : Visibility.Collapsed;
            field.Visibility = value ? Visibility.Collapsed : Visibility.Visible;
        }
        eye.PreviewMouseLeftButtonDown += (_, _) => Reveal(true);
        eye.PreviewMouseLeftButtonUp += (_, _) => Reveal(false);
        eye.PreviewMouseMove += (_, e) =>
        {
            if (!new Rect(eye.RenderSize).Contains(e.GetPosition(eye))) Reveal(false);
        };
        eye.MouseLeave += (_, _) => Reveal(false);
        eye.LostMouseCapture += (_, _) => Reveal(false);
        eye.PreviewKeyDown += (_, e) => { if (e.Key == Key.Space) Reveal(true); };
        eye.PreviewKeyUp += (_, _) => Reveal(false);
        eye.LostKeyboardFocus += (_, _) => Reveal(false);
        bool canceled = false, busy = false, delayed = false;
        void Cancel()
        {
            authenticating = false;
            Dismiss();
            Shield(this, false);
        }
        var submit = Command("进入本人视图", () => { }, true);
        void UpdateDelay()
        {
            var wait = Math.Ceiling(service.RetryAfter.TotalSeconds);
            submit.IsEnabled = !busy && wait <= 0;
            if (wait > 0) error.Text = L.F($"无法解锁。请在 {wait} 秒后重试。");
            else if (delayed && !busy) error.Text = L.T("无法解锁");
            delayed = wait > 0;
        }
        async void Unlock()
        {
            if (busy || !submit.IsEnabled || canceled) return;
            busy = true;
            submit.IsEnabled = field.IsEnabled = false;
            var password = field.Password;
            field.Clear();
            Reveal(false);
            error.Text = L.T("正在验证…");
            try
            {
                var unlocked = await Task.Run(() => service.Unlock(password));
                if (unlocked.Revoked || canceled || !authenticating || !IsActive || WindowState == WindowState.Minimized)
                {
                    unlocked.Dispose();
                    if (!canceled) Cancel();
                    return;
                }
                access = unlocked;
                authenticating = false;
                Dismiss(false);
                Activity();
                ShowPage(Stack(SectionBar("本人视图", Lock), Note("正在加载…")));
                ReloadOwner(() =>
                {
                    OwnerHome();
                    if (unlocked.PendingRescue() is { } rescue && (rescue.PendingBatches > 0 || rescue.Quarantined))
                        ReviewRescue(unlocked, rescue);
                });
            }
            catch (Exception errorCause)
            {
                if (canceled) return;
                busy = false;
                field.IsEnabled = true;
                error.Text = L.T(errorCause is InsufficientSpaceException ?
                    "磁盘空间不足，请释放空间后重试。" : "无法解锁");
                UpdateDelay();
                field.Focus();
            }
        }
        void Recovery()
        {
            if (busy) return;
            Dismiss(false);
            authenticating = false;
            StartReset(true);
        }
        submit.Click += (_, _) => Unlock();
        field.PreviewKeyDown += (_, e) => { if (e.Key == Key.Enter) { e.Handled = true; if (!e.IsRepeat) Unlock(); } };
        Dialog(Stack(Bar(Text(L.T("本人验证"), 20, strong: true), Link("×", Cancel)),
            Gap(Heading("隐私密码"), 12, 3),
            Bar(new Grid { Children = { field, shown } }, eye), error,
            Gap(Bar(Link("使用离线恢复码", Recovery), Command("取消", Cancel), submit), 13)), 495, Cancel, field);
        var delay = new System.Windows.Threading.DispatcherTimer { Interval = TimeSpan.FromSeconds(1) };
        delay.Tick += (_, _) => UpdateDelay();
        delay.Start();
        UpdateDelay();
        clearAuth = () => { canceled = true; delay.Stop(); field.Clear(); Reveal(false); };
    }

    private static string? NormalizePassword(string value)
    {
        try { return value.Normalize(NormalizationForm.FormC); }
        catch (ArgumentException) { return null; }
    }

    private static string? NewPasswordError(string? normalized) => normalized?.EnumerateRunes().Count() switch
    {
        null => "新密码包含无效字符，请重新输入。",
        0 => "请输入新密码。",
        < 15 => "新密码太短，至少需要 15 个字符。",
        > 128 => "新密码太长，最多可用 128 个字符。",
        _ => null
    };

    public static bool ValidPassword(string password) => NewPasswordError(NormalizePassword(password)) == null;

    // This wizard is installed only after the independent entry gesture.
    // First-time setup stays visible when the user switches to an offline password manager.
    public static void Setup(Window owner, App app)
    {
        if (app.Privacy != null || owner.Content is not UIElement original || original is Grid { Tag: CredentialForm }) return;
        var form = CreateCredentialForm(new PrivacyShortcuts(), owner);
        var formHost = new Grid { Tag = form, Margin = new Thickness(17) };
        owner.Content = formHost;
        Shield(owner, true);
        void Leave(object? sender, EventArgs e)
        {
            owner.Closed -= Leave;
            owner.StateChanged -= StateChange;
            owner.IsVisibleChanged -= VisibilityChange;
            owner.PreviewKeyDown -= Escape;
            SystemEvents.SessionSwitch -= SessionChange;
            SystemEvents.PowerModeChanged -= Power;
            form.Clear();
            if (ReferenceEquals(owner.Content, formHost)) owner.Content = original;
            Shield(owner, false);
        }
        void SessionChange(object? sender, SessionSwitchEventArgs e) => owner.Dispatcher.InvokeAsync(() => Leave(sender, e));
        void Power(object? sender, PowerModeChangedEventArgs e)
        {
            if (e.Mode != PowerModes.StatusChange) owner.Dispatcher.InvokeAsync(() => Leave(sender, e));
        }
        void VisibilityChange(object sender, DependencyPropertyChangedEventArgs e) { if (!owner.IsVisible) Leave(sender, EventArgs.Empty); }
        void Escape(object sender, KeyEventArgs e)
        {
            if (e.Key != Key.Escape && !(e.Key == Key.L && Keyboard.Modifiers == (ModifierKeys.Control | ModifierKeys.Shift))) return;
            e.Handled = true;
            Leave(sender, e);
        }
        void StateChange(object? sender, EventArgs e)
        {
            if (owner.WindowState == WindowState.Minimized) Leave(sender, e);
        }
        owner.Closed += Leave;
        owner.StateChanged += StateChange;
        owner.IsVisibleChanged += VisibilityChange;
        owner.PreviewKeyDown += Escape;
        SystemEvents.SessionSwitch += SessionChange;
        SystemEvents.PowerModeChanged += Power;
        form.Start(false, false, (contents, focus) =>
        {
            formHost.Children.Clear();
            var column = Stack(contents);
            column.MaxWidth = 690;
            column.VerticalAlignment = VerticalAlignment.Center;
            formHost.Children.Add(Layout(Card(Scroll(column), 28),
                Bar(Row(Badge(), Text(L.T("保护观看历史"), 22, strong: true)), Command("←  返回", () => Leave(null, EventArgs.Empty)))));
            if (focus != null) column.Loaded += (_, _) => { if (column.IsVisible) Keyboard.Focus(focus); };
        }, () => Leave(null, EventArgs.Empty), (_, password, code) => app.EnablePrivacyAsync(password, code));
    }

    private CredentialForm? resetWizard;

    private void LeaveCredentialWindow()
    {
        LeaveShortcut();
        if (resetWizard?.PauseAfterCopy() != true)
        {
            if (authenticating || editor) AutoLock();
            return;
        }

        // Hide the form and apply the owner's lock policy. Resuming a pending
        // reset still requires the new password before the copy deadline.
        var clear = clearAuth;
        clearAuth = null;
        AutoLock();
        editor = true;
        clearAuth = clear;
        Shield(this, true);
    }

    private void StartReset(bool recovery)
    {
        editor = true;
        Shield(this, true);
        var form = resetWizard = CreateCredentialForm(service.Shortcuts, this);
        void Cancel()
        {
            editor = false;
            Dismiss();
            if (access == null) { Shield(this, false); GuestHome(); LoadGuest(); }
        }
        form.Start(true, recovery, (contents, focus) => Dialog(contents, 720, Cancel, focus), Cancel,
            async (old, password, code) =>
            {
                await Task.Run(() => service.Reset(old, recovery, password, code));
                LockAll();
            });
        clearAuth = () => { resetWizard = null; form.Clear(); };
    }

    private static CredentialForm CreateCredentialForm(PrivacyShortcuts shortcuts, Window owner) =>
        new(shortcuts, code => Services.RecoveryClipboard.Copy(new WindowInteropHelper(owner).Handle, code));

    private sealed class CredentialForm(PrivacyShortcuts shortcuts, Func<string, Action?> copyToClipboard)
    {
        private string password = "", credential = "", code = "";
        private bool ended;
        private readonly List<PasswordBox> fields = [];
        private TextBlock? displayed;

        private Action? clearClipboard, prompt;
        private DispatcherTimer? expiry;
        private long deadline;
        private bool paused;

        private void ClearFields()
        {
            if (displayed != null) displayed.Text = "";
            displayed = null;
            foreach (var field in fields) field.Clear();
            fields.Clear();
        }

        private void ForgetCopy()
        {
            expiry?.Stop();
            expiry = null;
            prompt = null;
            deadline = 0;
            clearClipboard?.Invoke();
            clearClipboard = null;
        }

        public bool PauseAfterCopy()
        {
            if (ended || paused || prompt == null || Environment.TickCount64 >= deadline) return false;
            paused = true;
            ClearFields();
            return true;
        }

        public void OnActivated()
        {
            if (paused && !ended) prompt?.Invoke();
        }

        public void Clear()
        {
            ended = true;
            password = credential = code = "";
            ForgetCopy();
            ClearFields();
        }

        public void Start(bool reset, bool recovery, Action<UIElement, IInputElement?> show,
            Action cancel, Func<string, string, string, Task> commit)
        {
            UIElement Steps(int index) => Gap(Row(
                index == 1 ? Accent("1   设置隐私密码") : Note("1   设置隐私密码"),
                index == 2 ? Accent("2   保存离线恢复码") : Note("2   保存离线恢复码"),
                index == 3 ? Accent("3   确认并启用") : Note("3   确认并启用")), bottom: 16);

            void First()
            {
                password = credential = code = "";
                ForgetCopy();
                ClearFields();
                var current = Password(recovery ? "当前离线恢复码" : "当前密码");
                var first = Password("新密码");
                var confirm = Password("确认密码");
                fields.AddRange([current, first, confirm]);
                var error = Accent("");
                foreach (var field in fields) field.PasswordChanged += (_, _) => error.Text = "";
                void Reject(PasswordBox field, string reason)
                {
                    error.Text = L.T(reason);
                    field.Focus();
                }
                void Next()
                {
                    if (ended) return;
                    if (reset && current.Password.Length == 0)
                    {
                        Reject(current, recovery ? "请输入当前离线恢复码。" : "请输入当前密码。");
                        return;
                    }
                    var candidate = NormalizePassword(first.Password);
                    if (NewPasswordError(candidate) is { } reason) { Reject(first, reason); return; }
                    var confirmation = confirm.Password;
                    if (confirmation.Length == 0) { Reject(confirm, "请再次输入新密码。"); return; }
                    if (candidate != NormalizePassword(confirmation))
                    {
                        Reject(confirm, "两次输入的密码不一致，请重新确认。");
                        return;
                    }
                    password = candidate!;
                    credential = current.Password;
                    ClearFields();
                    code = PrivacyVault.NewRecoveryCode();
                    Second();
                }
                var next = Command("下一步", Next, true);
                next.IsDefault = true;
                show(Stack(Steps(1), Heading(reset ? "重设密码和恢复码" : "保护观看历史"),
                    reset ? Stack(Note(recovery ? "当前离线恢复码" : "当前密码"), current) : null,
                    Note("新密码需为 15 至 128 个字符。"), first, Note("确认密码"), confirm, error,
                    Note(L.F($"请记住在统计主窗口按 {Services.HotkeyManager.Format(shortcuts.Entry)} 进入。")),
                    Bar(new Border(), Command("取消", cancel), next)), reset ? current : first);
            }

            void Resume()
            {
                if (Environment.TickCount64 >= deadline) { cancel(); return; }
                var check = Password("新密码");
                fields.Add(check);
                var error = Accent("");
                void Verify()
                {
                    if (ended || !paused) return;
                    if (Environment.TickCount64 >= deadline) { cancel(); return; }
                    var matches = password == NormalizePassword(check.Password);
                    check.Clear();
                    if (!matches)
                    {
                        error.Text = L.T("新密码不匹配，请重新输入。");
                        check.Focus();
                        return;
                    }
                    paused = false;
                    ForgetCopy();
                    ClearFields();
                    Second();
                }
                var resume = Command("继续", Verify, true);
                resume.IsDefault = true;
                show(Stack(Heading("请重新输入新密码"), check, error,
                    Bar(new Border(), Command("取消", cancel), resume)), check);
            }

            void Second()
            {
                var groups = code.Split('-');
                int first = Random.Shared.Next(0, groups.Length / 2);
                int second = Random.Shared.Next(groups.Length / 2, groups.Length);
                var one = Password("回填第一组", 8);
                var two = Password("回填第二组", 8);
                fields.AddRange([one, two]);
                one.Width = two.Width = 138;
                displayed = Text(string.Join("    ", groups), 19, "TextBrush", true);
                displayed.FontFamily = new System.Windows.Media.FontFamily("Consolas");
                var error = Accent("");
                var status = Note(reset
                    ? "复制后可切到其他应用，请在 60 秒内返回并重新输入新密码。"
                    : "切换应用时恢复码仍会显示，请留意周围环境。");
                var copy = Command("一键复制", () =>
                {
                    if (ended || paused || displayed == null) return;
                    var clear = copyToClipboard(code);
                    if (clear == null)
                    {
                        status.Text = L.T("复制失败，请重试或手动抄写。");
                        return;
                    }
                    ForgetCopy();
                    clearClipboard = clear;
                    if (reset) prompt = Resume;
                    deadline = Environment.TickCount64 + 60_000;
                    status.Text = L.T("已复制完整恢复码。请在 60 秒内粘贴，继续或退出时将尝试清除剪贴板。");
                    expiry = new DispatcherTimer { Interval = TimeSpan.FromSeconds(60) };
                    expiry.Tick += (_, _) =>
                    {
                        ForgetCopy();
                        if (paused) cancel();
                        else status.Text = L.T("复制已超时。如需粘贴，请重新复制。");
                    };
                    expiry.Start();
                });
                void Next()
                {
                    if (ended || paused || displayed == null) return;
                    if (!groups[first].Equals(one.Password.Trim(), StringComparison.OrdinalIgnoreCase) ||
                        !groups[second].Equals(two.Password.Trim(), StringComparison.OrdinalIgnoreCase))
                    {
                        error.Text = L.T("请核对恢复码分组。");
                        return;
                    }
                    ForgetCopy();
                    ClearFields();
                    Third();
                }
                var next = Command("下一步", Next, true);
                next.IsDefault = true;
                show(Stack(Steps(2), Bar(Heading("请在电脑以外保存恢复码"), copy),
                    Note("忘记密码时，使用这份恢复码重置。此页面只显示一次。"),
                    Gap(Card(displayed), 10, 5), status,
                    Row(Text(L.F($"回填第 {first + 1} 组")), one, Text(L.F($"第 {second + 1} 组")), two), error,
                    Hint(L.T("如果密码和恢复码都遗失，将无法读取原有私密记录。")),
                    Bar(Command("上一步", First), Command("取消", cancel), next)), one);
            }

            void Third()
            {
                var verified = Check("我已离线保管新恢复码，并了解上述风险。", false);
                var error = Accent("");
                bool busy = false;
                var submit = Command(reset ? "确认重设" : "确认并启用", () => { }, true);
                var previous = Command("重新设置密码", First);
                submit.IsEnabled = false;
                verified.Click += (_, _) => submit.IsEnabled = !busy && verified.IsChecked == true;
                submit.Click += async (_, _) =>
                {
                    if (busy || ended || verified.IsChecked != true) return;
                    busy = true;
                    submit.IsEnabled = previous.IsEnabled = verified.IsEnabled = false;
                    error.Text = L.T("正在保存…");
                    try
                    {
                        await commit(credential, password, code);
                        if (!ended) cancel();
                    }
                    catch
                    {
                        if (ended) return;
                        error.Text = L.T("操作未完成，请检查凭据和可用磁盘空间后重试。");
                        busy = false;
                        submit.IsEnabled = previous.IsEnabled = verified.IsEnabled = true;
                    }
                };
                show(Stack(Steps(3), Heading(reset ? "确认重设" : "确认并启用"),
                    Hint(L.T(reset ? "旧恢复码将失效。旧备份仍需备份时的凭据。"
                        : "本安装已有观看历史将迁入加密存储，默认全部隐藏。旧明文文件、备份与系统副本仍可能被读取。")),
                    Note(L.F($"完成后返回普通列表。请按 {Services.HotkeyManager.Format(shortcuts.Entry)} 并使用新密码进入。")),
                    verified, error, Bar(previous, Command("取消", cancel), submit)), verified);
            }
            First();
        }
    }
}
