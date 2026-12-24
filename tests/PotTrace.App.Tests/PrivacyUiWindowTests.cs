using PotTrace.App.Views;
using PotTrace.App.Settings;
using PotTrace.Localization;
using PotTrace.Storage;
using PotTrace.Core;
using PotTrace.Contracts;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.ExceptionServices;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using CaptureMode = PotTrace.Core.CaptureMode;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Threading;
using Microsoft.Win32;

namespace PotTrace.App.Tests;

[Collection("UI language")]
public sealed class PrivacyUiWindowTests
{
    private const BindingFlags Private = BindingFlags.NonPublic | BindingFlags.Instance;
    private static IEnumerable<DependencyObject> Descendants(DependencyObject root)
    {
        yield return root;
        foreach (var child in LogicalTreeHelper.GetChildren(root).OfType<DependencyObject>())
        foreach (var node in Descendants(child)) yield return node;
    }

    // Skip Application startup, which would open the user's installation.
    private static App TestHost(PrivacyService? service)
    {
        var host = (App)RuntimeHelpers.GetUninitializedObject(typeof(App));
        typeof(App).GetProperty(nameof(App.Settings))!.SetValue(host, new CaptureSettings());
        typeof(App).GetProperty(nameof(App.Status))!.SetValue(host, "等待播放");
        typeof(App).GetProperty(nameof(App.Privacy))!.SetValue(host, service);
        return host;
    }

    private static void OnWizardThread(string language, Action run)
    {
        Exception? failure = null;
        var thread = new Thread(() =>
        {
            var previous = UiLanguage.Current.Code;
            try
            {
                UiLanguage.SetLanguage(language);
                run();
            }
            catch (Exception ex) { failure = ex; }
            finally
            {
                UiLanguage.SetLanguage(previous);
                Dispatcher.CurrentDispatcher.InvokeShutdown();
            }
        });
        thread.SetApartmentState(ApartmentState.STA);
        thread.Start();
        Assert.True(thread.Join(TimeSpan.FromSeconds(15)));
        if (failure != null) ExceptionDispatchInfo.Capture(failure).Throw();
    }

    [Fact]
    public void FirstSetupKeepsTheRecoveryPageWhenSwitchingApps() => OnWizardThread("zh-CN", () =>
    {
        var owner = new Window { Content = new Grid() };
        PrivacyWindow.Setup(owner, TestHost(null));
        var page = (UIElement)owner.Content;
        var fields = Descendants(page).OfType<PasswordBox>().ToArray();
        fields[0].Password = fields[1].Password = new string('a', 15);
        Assert.Single(Descendants(page).OfType<Button>(), b => b.IsDefault)
            .RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
        var code = Assert.Single(Descendants(page).OfType<TextBlock>(), t => t.FontFamily.Source == "Consolas");
        Assert.NotEmpty(code.Text);
        typeof(Window).GetMethod("OnDeactivated", Private)!.Invoke(owner, [EventArgs.Empty]);
        Assert.Same(page, owner.Content);
        Assert.NotEmpty(code.Text);
        Assert.Contains(Descendants(page).OfType<Button>(), b => b.Content as string == UiLanguage.T("一键复制"));
        owner.Close();
        Assert.Empty(code.Text);
    });

    [Theory]
    [InlineData("zh-CN", "新密码太短，至少需要 15 个字符。")]
    [InlineData("en-US", "The new password is too short. Use at least 15 characters.")]
    public void PasswordWizardExplainsTheFailingFieldAndAllowsCorrection(string language, string tooShort)
        => OnWizardThread(language, () =>
    {
        Func<string, Action?> noCopy = _ => throw new InvalidOperationException("Unexpected automatic copy");
        var type = typeof(PrivacyWindow).GetNestedType("CredentialForm", BindingFlags.NonPublic)!;
        UIElement page = null!;
        PasswordBox[] Start(bool reset = false, bool recovery = false)
        {
            var form = Activator.CreateInstance(type, new PrivacyShortcuts(), noCopy);
            Action<UIElement, IInputElement?> show = (contents, _) => page = contents;
            Action cancel = () => throw new InvalidOperationException();
            Func<string, string, string, Task> save = (_, _, _) => throw new InvalidOperationException();
            type.GetMethod("Start")!.Invoke(form, [reset, recovery, show, cancel, save]);
            return Descendants(page).OfType<PasswordBox>().ToArray();
        }
        void Next() => Assert.Single(Descendants(page).OfType<Button>(), b => b.IsDefault)
            .RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
        bool Shows(string message) => Descendants(page).OfType<TextBlock>().Any(b => b.Text == message);
        var fields = Start();
        var first = fields[0];
        var confirm = fields[1];
        first.Password = confirm.Password = new string('a', 14);
        Next();
        Assert.True(Shows(tooShort));
        first.Password = new string('a', 129);
        Assert.False(Shows(tooShort));
        confirm.Password = first.Password;
        Next();
        Assert.True(Shows(UiLanguage.T("新密码太长，最多可用 128 个字符。")));
        first.Password = new string('a', 14) + "é";
        confirm.Clear();
        Next();
        Assert.True(Shows(UiLanguage.T("请再次输入新密码。")));
        confirm.Password = first.Password + " ";
        Next();
        Assert.True(Shows(UiLanguage.T("两次输入的密码不一致，请重新确认。")));
        confirm.Password = new string('a', 14) + "e\u0301";
        Next();
        Assert.True(Shows(UiLanguage.T("请在电脑以外保存恢复码")));
        Assert.Contains(Descendants(page).OfType<Button>(), b => b.Content as string == UiLanguage.T("一键复制"));
        Assert.Empty(first.Password);
        Assert.Empty(confirm.Password);
        foreach (var recovery in new[] { false, true })
        {
            fields = Start(true, recovery);
            fields[1].Password = fields[2].Password = new string('密', 15);
            Next();
            Assert.True(Shows(UiLanguage.T(recovery ? "请输入当前离线恢复码。" : "请输入当前密码。")));
        }
    });

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public void ResetRequiresSuccessfulCopyAndPasswordBeforeResuming(bool expired) => OnWizardThread("zh-CN", () =>
    {
        var type = typeof(PrivacyWindow).GetNestedType("CredentialForm", BindingFlags.NonPublic)!;
        string? copied = null;
        bool busy = true, canceled = false;
        Func<string, Action?> copy = text =>
        {
            if (busy) return null;
            copied = text;
            return () => copied = null;
        };
        var form = Activator.CreateInstance(type, new PrivacyShortcuts(), copy)!;
        UIElement page = null!;
        Action<UIElement, IInputElement?> show = (contents, _) => page = contents;
        Action cancel = () => { canceled = true; type.GetMethod("Clear")!.Invoke(form, null); };
        Func<string, string, string, Task> save = (_, _, _) => throw new InvalidOperationException();
        type.GetMethod("Start")!.Invoke(form, [true, false, show, cancel, save]);
        bool Pause() => (bool)type.GetMethod("PauseAfterCopy")!.Invoke(form, null)!;
        void Click(string title) => Assert.Single(Descendants(page).OfType<Button>(), b => b.Content as string == title)
            .RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
        TextBlock Code() => Assert.Single(Descendants(page).OfType<TextBlock>(), t => t.FontFamily.Source == "Consolas");
        var fields = Descendants(page).OfType<PasswordBox>().ToArray();
        fields[0].Password = "old test password";
        fields[1].Password = fields[2].Password = "new test password";
        Click("下一步");
        Assert.Null(copied);
        Assert.False(Pause());
        Click("一键复制");
        Assert.False(Pause());
        busy = false;
        Click("一键复制");
        var original = Code();
        var saved = original.Text;
        Assert.True(copied == saved.Replace("    ", "-") && copied.Split('-').Length == 9);
        Assert.True(Pause());
        Assert.Empty(original.Text);
        if (expired) type.GetField("deadline", Private)!.SetValue(form, 0L);
        type.GetMethod("OnActivated")!.Invoke(form, null);
        if (expired) Assert.True(canceled);
        else
        {
            var verify = Assert.Single(Descendants(page).OfType<PasswordBox>());
            verify.Password = "wrong test password";
            Click("继续");
            Assert.Empty(verify.Password);
            Assert.DoesNotContain(Descendants(page).OfType<TextBlock>(), b => b.Text == saved);
            verify.Password = "new test password";
            Click("继续");
            Assert.True(saved == Code().Text);
            Assert.False(Pause());
            Assert.False(canceled);
        }
        Assert.Null(copied);
    });

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public async Task GuestShortcutLocksOtherWindowAndOnlyConcealmentClearsBothSearches(bool conceal)
    {
        using var sandbox = new ScratchDirectory();
        var binding = (AsyncLocal<string?>)typeof(PrivacyVault)
            .GetProperty("BindingDirectory", BindingFlags.Static | BindingFlags.NonPublic)!.GetValue(null)!;
        binding.Value = Path.Combine(sandbox.Path, "test-binding");
        const string password = "temporary test password";
        var legacy = await Database.CreateAsync(Path.Combine(sandbox.Path, "pottrace.db"));
        var service = PrivacyService.Create(sandbox.Path, password, PrivacyVault.NewRecoveryCode(), legacy, []);
        using var owner = service.Unlock(password);
        Exception? failure = null;
        var thread = new Thread(() =>
        {
            try
            {
                SynchronizationContext.SetSynchronizationContext(new DispatcherSynchronizationContext());
                var host = TestHost(service);
                var guest = new PrivacyWindow(host);
                var other = new PrivacyWindow(host);
                // Register both hidden windows without running the app or sending OS input.
                var windows = typeof(Application).GetProperty("WindowsInternal", Private)!.GetValue(host);
                TextBox Search(PrivacyWindow window) => Assert.Single(Descendants(window).OfType<TextBox>());
                foreach (var window in new[] { guest, other })
                {
                    typeof(WindowCollection).GetMethod("Add", Private)!.Invoke(windows, [window]);
                    Search(window).Text = "sample title";
                    Assert.Single(Descendants(window).OfType<Button>(), x => Equals(x.Content, UiLanguage.T("筛选 / 刷新")))
                        .RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                    Assert.Equal("sample title", Search(window).Text);
                }
                typeof(PrivacyWindow).GetField("access", Private)!.SetValue(other, owner);
                typeof(PrivacyWindow).GetMethod("OwnerHome", Private)!.Invoke(other, null);
                Assert.False(other.IsGuest);
                // Routed key events do not change the thread's physical modifier state.
                using var source = new HwndSource(new HwndSourceParameters("Shortcut test") { WindowStyle = 0 });
                var key = conceal ? Key.P : Key.L;
                typeof(PrivacyShortcuts).GetProperty(conceal ? "Conceal" : "Lock")!.SetValue(service.Shortcuts,
                    new Shortcut((int)Keyboard.Modifiers, KeyInterop.VirtualKeyFromKey(key)));
                var press = new KeyEventArgs(Keyboard.PrimaryDevice, source, 0, key) { RoutedEvent = Keyboard.PreviewKeyDownEvent };
                guest.RaiseEvent(press);
                Assert.True(press.Handled);
                Assert.True(other.IsGuest && owner.Revoked);
                Assert.Equal(conceal, service.Concealed);
                if (conceal)
                {
                    var timer = System.Diagnostics.Stopwatch.StartNew();
                    while ((!Descendants(guest).OfType<TextBox>().Any() || !Descendants(other).OfType<TextBox>().Any()) &&
                        timer.Elapsed < TimeSpan.FromSeconds(5))
                    {
                        guest.Dispatcher.Invoke(() => { }, DispatcherPriority.Background);
                        Thread.Sleep(5);
                    }
                }
                Assert.Equal(conceal ? "" : "sample title", Search(guest).Text);
                Assert.Equal(conceal ? "" : "sample title", Search(other).Text);
                other.Close();
                guest.Close();
            }
            catch (Exception ex) { failure = ex; }
            finally { Dispatcher.CurrentDispatcher.InvokeShutdown(); }
        });
        thread.SetApartmentState(ApartmentState.STA);
        thread.Start();
        Assert.True(thread.Join(TimeSpan.FromSeconds(15)));
        if (failure != null) ExceptionDispatchInfo.Capture(failure).Throw();
    }

    [Theory]
    [InlineData(PowerModes.Suspend, "Dark", "zh-CN")]
    [InlineData(PowerModes.Resume, "Light", "zh-CN")]
    [InlineData(PowerModes.Suspend, "Light", "en-US")]
    [InlineData(PowerModes.Resume, "Dark", "en-US")]
    public async Task ManagerIsGuestOnlyAndPowerTransitionRemovesOwnerAndVerificationContentOnSta(
        PowerModes transition, string theme, string language)
    {
        const string password = "temporary test password";
        using var sandbox = new ScratchDirectory();
        var binding = (AsyncLocal<string?>)typeof(PrivacyVault)
            .GetProperty("BindingDirectory", BindingFlags.Static | BindingFlags.NonPublic)!.GetValue(null)!;
        binding.Value = Path.Combine(sandbox.Path, "test-binding");
        var legacy = await Database.CreateAsync(Path.Combine(sandbox.Path, "pottrace.db"));
        var service = PrivacyService.Create(sandbox.Path, password, PrivacyVault.NewRecoveryCode(), legacy, []);
        Exception? failure = null;
        var thread = new Thread(() =>
        {
            var previous = UiLanguage.Current.Code;
            try
            {
                SynchronizationContext.SetSynchronizationContext(new DispatcherSynchronizationContext());
                UiLanguage.SetLanguage(language);
                var host = TestHost(service);
                var window = new PrivacyWindow(host);
                var root = (FrameworkElement)window.Content;
                window.Content = null;
                foreach (string name in new[] { theme, "Controls" })
                    root.Resources.MergedDictionaries.Add(new ResourceDictionary
                    { Source = new Uri($"pack://application:,,,/PotTrace;component/Themes/{name}.xaml") });
                void Layout()
                {
                    foreach (double scale in new[] { 1.0, 1.5, 2.0 })
                    {
                        VisualTreeHelper.SetRootDpi(root, new DpiScale(scale, scale));
                        var size = new Size(Math.Min(1180, 1920 / scale - 16), Math.Min(740, 1080 / scale - 80));
                        Assert.True(window.MinHeight <= size.Height + 32 && window.MinWidth <= size.Width + 16);
                        root.Measure(size);
                        root.Arrange(new Rect(size));
                        root.UpdateLayout();
                        Assert.Equal(scale, VisualTreeHelper.GetDpi(root).DpiScaleX);
                        foreach (var control in Descendants(root).OfType<Control>())
                        {
                            if (control is not (Button or CheckBox or TextBox or PasswordBox or ComboBox or DatePicker)
                                || control.Visibility != Visibility.Visible || control.ActualWidth == 0
                                || !root.IsAncestorOf(control)) continue;
                            var bounds = control.TransformToAncestor(root).TransformBounds(new Rect(control.RenderSize));
                            Assert.InRange(bounds.Left, -1, size.Width);
                            Assert.InRange(bounds.Right, 0, size.Width + 1);
                        }
                    }
                }
                void Invoke(string method, params object?[] arguments) =>
                    typeof(PrivacyWindow).GetMethod(method, Private)!.Invoke(window, arguments);
                void Power(PowerModes mode)
                {
                    Invoke("PowerChanged", null, new PowerModeChangedEventArgs(mode));
                    window.Dispatcher.Invoke(() => { }, DispatcherPriority.Background);
                }
                void CheckGuest()
                {
                    Layout();
                    Assert.True(window.IsGuest);
                    Assert.Empty(Descendants(root).OfType<PasswordBox>());
                    string[] blocked = ["隐私设置", "本人验证", "使用离线恢复码", "立即上锁", "本次播放", "统计预览",
                        "按次观看", "标签", "清单", "收藏影片", "整理", "调整可见范围", "待核对",
                        "恢复本机绑定", "核对恢复数据", "仅导入到本人历史", "隔离保留", "恢复后",
                        "窗口快捷键", "进入本人视图", "隐藏历史、暂停统计并上锁"];
                    foreach (var node in Descendants(root))
                    {
                        string? name = node switch
                        {
                            TextBlock text => text.Text,
                            Button button => button.Content as string,
                            MenuItem item => item.Header as string,
                            _ => null
                        };
                        Assert.DoesNotContain(name, blocked.Select(UiLanguage.T));
                    }
                }
                CheckGuest();
                Invoke("GuestSettings", false);
                CheckGuest();
                var manage=Assert.Single(Descendants(root).OfType<Button>(),x=>x.Content as string==UiLanguage.T("管理记录…"));
                manage.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                CheckGuest();
                var input = Assert.Single(Descendants(root).OfType<TextBox>(), x =>
                    System.Windows.Automation.AutomationProperties.GetName(x) == UiLanguage.T("查找影片名称"));
                input.Text = "test";
                CheckGuest();
                var back=Assert.Single(Descendants(root).OfType<Button>(),x=>x.Content as string=="←");
                back.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                CheckGuest();
                Assert.Single(Descendants(root).OfType<Button>(),x=>x.Content as string==UiLanguage.T("管理记录…"));
                Invoke("Dismiss", false);
                Invoke("Authenticate");
                Layout();
                var entry = Assert.Single(Descendants(root).OfType<PasswordBox>());
                entry.Password = "temporary input";
                Power(PowerModes.StatusChange);
                Assert.Equal("temporary input", entry.Password);
                Power(transition);
                Assert.Empty(entry.Password);
                CheckGuest();

                bool concealed = transition == PowerModes.Suspend;
                if (concealed)
                {
                    var instance = Guid.NewGuid();
                    var media = Guid.NewGuid();
                    var path = Path.Combine(sandbox.Path, "preview-only.mp4");
                    File.WriteAllBytes(path, []);
                    for (int i = 0; i < 3; i++)
                        service.Apply(new PlaybackEvent
                        {
                            InstanceId = instance, Sequence = i + 1, MediaEpoch = media, MonotonicMs = i * 12000,
                            ObservedAtUtc = DateTimeOffset.UnixEpoch.AddSeconds(i * 12),
                            Kind = i == 0 ? PlaybackEventKind.MediaOpened :
                                i == 1 ? PlaybackEventKind.Snapshot : PlaybackEventKind.Stopped,
                            SourcePath = path, PositionMs = i * 12000, Rate = 1, State = PlaybackState.Playing
                        }, CaptureMode.Detailed);
                    service.Conceal();
                    // Process the lock notification before simulating a new authentication.
                    window.Dispatcher.Invoke(() => { }, DispatcherPriority.Background);
                }
                using var owner = service.Unlock(password);
                var record = new PrivacyHistory(new SessionRecord
                {
                    SessionId = Guid.NewGuid(), SourcePath = @"D:\example\owner-only-sample.mp4",
                    IsValid = true, EndedUtc = DateTimeOffset.Now
                }, null, false, false);
                record = record with { Grant = new(record.Session.SessionId, "Sample") };
                typeof(PrivacyWindow).GetField("access", Private)!.SetValue(window, owner);
                if (concealed)
                {
                    var item = Assert.Single(owner.History());
                    var selection = new PrivacySelection([item], true) { Hidden = false };
                    selection.Set(item, true);
                    selection.Edit(item.Session.SessionId, "Approved", VisibleFields.Count);
                    window.Dispatcher.Invoke(() => Invoke("Preview", (Action)(() => { }), selection), DispatcherPriority.Normal);
                    var timer = System.Diagnostics.Stopwatch.StartNew();
                    while (!selection.Reviewed && timer.Elapsed < TimeSpan.FromSeconds(4))
                    {
                        window.Dispatcher.Invoke(() => { }, DispatcherPriority.Background);
                        Thread.Sleep(5);
                    }
                    Assert.True(selection.Reviewed);
                    void Switch(string key) => Assert.Single(Descendants(root).OfType<Button>(),
                        x => x.Content as string == UiLanguage.T(key)).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                    int Count() => Assert.Single(Descendants(root).OfType<DataGrid>()).Items.Count;
                    Layout();
                    Assert.Equal(1, Count());
                    Switch("当前生效");
                    Assert.Equal(0, Count());
                    Switch("恢复后");
                    Assert.Equal(1, Count());
                    Assert.True(service.Concealed && service.CaptureStopped);
                    Assert.Empty(service.Guest());
                }
                typeof(PrivacyWindow).GetField("settings",Private)!.SetValue(window,new PrivacySettings {
                    Hidden=false,
                    Rules=[new(record.Session.SourcePath,"Sample",FileSource:true,Day:DayOfWeek.Friday,ThroughDay:DayOfWeek.Monday)]
                });
                typeof(PrivacyWindow).GetField("history", Private)!.SetValue(window, new[] { record });
                Invoke("OwnerHome");
                Layout();
                Assert.False(window.IsGuest);
                var pending=typeof(PrivacyWindow).GetField("historyPending",Private)!;
                pending.SetValue(window,true);
                Invoke("SettingsPage",0,null);
                Layout();
                Assert.Contains(Descendants(root).OfType<Button>(),
                    x=>x.Content as string==UiLanguage.T("选择记录"));
                Invoke("SettingsPage",4,null);
                Layout();
                Assert.Contains(Descendants(root).OfType<TextBox>(),x=>x.Text=="Ctrl+Shift+P");
                Assert.True((bool)pending.GetValue(window)!);
                pending.SetValue(window,false);
                Invoke("SettingsPage", 1, record);
                Layout();
                var draftTable = Assert.Single(Descendants(root).OfType<DataGrid>());
                var line = Assert.Single(draftTable.Items.Cast<object>());
                Assert.Equal(UiLanguage.T(concealed ? "已加入清单" : "访客可见"),
                    line.GetType().GetProperty("State")!.GetValue(line));
                var search = Assert.Single(Descendants(root).OfType<TextBox>(), x => x.Text == "owner-only-sample");
                search.Text = "no match";
                search.Clear();
                foreach (int tab in new[] { 2, 3, 4, 0 })
                {
                    Invoke("SettingsPage", tab, null);
                    Layout();
                    foreach (var name in new[] { "隐私美颜", "保持原画", "强制原画", "撤销 Studio 提前分析授权" })
                    {
                        Assert.DoesNotContain(Descendants(root).OfType<ContentControl>(), x => x.Content as string == name);
                        Assert.DoesNotContain(Descendants(root).OfType<TextBlock>(), x => x.Text == name);
                    }
                    if(tab==4)
                    {
                        var key=Assert.Single(Descendants(root).OfType<TextBox>(),x=>x.Text=="Ctrl+Shift+P");
                        key.Text="Ctrl+Shift+U";
                        void Click(string name) => Assert.Single(Descendants(root).OfType<Button>(),
                            x=>x.Content as string==UiLanguage.T(name)).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                        Click("保存设置");
                        Assert.Contains(Descendants(root).OfType<TextBlock>(),
                            x=>x.Text==UiLanguage.T("快捷键重复或已被占用，请换一个组合。"));
                        key.Text="Ctrl+Shift+F9";
                        Invoke("SettingsPage",0,null);
                        Invoke("SettingsPage",4,null);
                        key=Assert.Single(Descendants(root).OfType<TextBox>(),x=>x.Text=="Ctrl+Shift+F9");
                        Click("恢复默认快捷键");
                        Assert.Equal("Ctrl+Shift+P",key.Text);
                        Assert.Equal(new PrivacyShortcuts(),service.Shortcuts);
                    }
                    if (tab==3)
                    {
                        var edit=Assert.Single(Descendants(root).OfType<Button>(),x=>x.Content as string==UiLanguage.T("编辑"));
                        edit.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                        Layout();
                        Assert.Equal(2,Descendants(root).OfType<DatePicker>().Count());
                        Invoke("Dismiss",false);
                    }
                }
                Invoke("OwnerHome");
                if (concealed)
                {
                    var key=Assert.Single(owner.Movies(new())).Key;
                    Invoke("ToggleFavorite",key);
                    WaitFor(()=>Has("撤销"));
                    Assert.Equal(key,Assert.Single(owner.Favorites()));
                    Act("撤销");
                    WaitFor(()=>!Has("撤销") && owner.Favorites().Length==0);
                    Assert.Empty(service.Guest());
                }
                pending.SetValue(window,true);
                Invoke("SettingsPage",1,null);
                Layout();
                Assert.True((bool)pending.GetValue(window)!);
                var settingsBrowser=Assert.Single(Descendants(root).OfType<RecordBrowser>());
                Invoke("OwnerHome");
                Assert.Null(settingsBrowser.Content);
                Assert.Single(Descendants(root).OfType<Button>(),x=>Equals(x.Content,UiLanguage.T("按次观看")))
                    .RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                var browser=Assert.Single(Descendants(root).OfType<RecordBrowser>());
                void WaitFor(Func<bool> condition)
                {
                    var waiting=System.Diagnostics.Stopwatch.StartNew();
                    while(!condition() && waiting.Elapsed<TimeSpan.FromSeconds(5))
                    {
                        window.Dispatcher.Invoke(()=>{},DispatcherPriority.Background);
                        Thread.Sleep(5);
                    }
                    Assert.True(condition());
                }
                bool Has(string label)=>Descendants(root).OfType<Button>().Any(b=>Equals(b.Content,UiLanguage.T(label)));
                void Act(string label)=>Assert.Single(Descendants(root).OfType<Button>(),b=>
                    b.IsEnabled && Equals(b.Content,UiLanguage.T(label))).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                ListBox? removalRows=null;
                if(concealed)
                {
                    WaitFor(()=>Has(UiLanguage.F($"勾选本页 {1} 次")));
                    Act(UiLanguage.F($"勾选本页 {1} 次"));
                    Act("调整可见范围");
                    var operation=Assert.Single(Descendants(root).OfType<ComboBox>(),b=>
                        System.Windows.Automation.AutomationProperties.GetName(b)==UiLanguage.T("调整可见范围"));
                    operation.SelectedIndex=1;
                    Act("预览访客变化");
                    WaitFor(()=>Has("返回修改"));
                    Layout();
                    Act("返回修改");
                    Act("取消");
                    Act("删除所选…");
                    WaitFor(()=>Has("展开核对所选记录"));
                    Act("展开核对所选记录");
                    WaitFor(()=>Descendants(root).OfType<ListBox>().Any(b=>b.Items.Count==1));
                    Layout();
                    removalRows=Assert.Single(Descendants(root).OfType<ListBox>());
                    Assert.Contains("preview-only.mp4",Assert.IsType<string>(removalRows.Items[0]));
                    Assert.Single(owner.History());
                    Assert.Empty(service.Guest());
                }
                Power(PowerModes.StatusChange);
                Assert.False(owner.Revoked);
                Power(transition);
                Assert.Null(browser.Content);
                if(removalRows!=null)Assert.Empty(removalRows.Items);
                Assert.Empty(Descendants(root).OfType<RecordBrowser>());
                Assert.True(owner.Revoked);
                CheckGuest();
                Assert.Null(typeof(PrivacyWindow).GetField("edits", Private)!.GetValue(window));
                Assert.DoesNotContain(Descendants(root).OfType<TextBox>(), x => x.Text.Contains("owner-only-sample"));
                window.Close();

                // Simulate a copied data folder without the originating binding.
                binding.Value=Path.Combine(sandbox.Path,"different-binding");
                service=PrivacyService.OpenHost(sandbox.Path);
                Assert.True(service.NeedsRescue && service.CaptureStopped);
                typeof(App).GetProperty(nameof(App.Privacy))!.SetValue(host,service);
                window=new PrivacyWindow(host);
                root=(FrameworkElement)window.Content;
                window.Content=null;
                CheckGuest();
                Invoke("GuestManager");
                CheckGuest();
                Invoke("Dismiss",false);
                Invoke("Authenticate");
                Layout();
                Assert.Contains(Descendants(root).OfType<TextBlock>(),x=>x.Text==UiLanguage.T("恢复本机绑定"));
                window.Lock();
                CheckGuest();
                window.Close();
            }
            catch (Exception ex) { failure = ex; }
            finally
            {
                UiLanguage.SetLanguage(previous);
                Dispatcher.CurrentDispatcher.InvokeShutdown();
            }
        });
        thread.SetApartmentState(ApartmentState.STA);
        thread.Start();
        Assert.True(thread.Join(TimeSpan.FromSeconds(15)));
        if (failure != null) ExceptionDispatchInfo.Capture(failure).Throw();
    }

    private sealed class ScratchDirectory : IDisposable
    {
        private readonly DirectoryInfo folder = Directory.CreateTempSubdirectory("PotTrace-ui-");
        public string Path => folder.FullName;
        public void Dispose() => folder.Delete(true);
    }
}
