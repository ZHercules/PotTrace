using PotTrace.App.Views;
using PotTrace.App.Settings;
using PotTrace.Localization;
using PotTrace.Storage;
using PotTrace.Core;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.ExceptionServices;
using System.Windows;
using System.Windows.Controls;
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

    [Theory]
    [InlineData(PowerModes.Suspend)]
    [InlineData(PowerModes.Resume)]
    public async Task ManagerIsGuestOnlyAndPowerTransitionRemovesOwnerAndVerificationContentOnSta(PowerModes transition)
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
            try
            {
                // Skip Application startup, which would open the user's installation.
                var host = (App)RuntimeHelpers.GetUninitializedObject(typeof(App));
                typeof(App).GetProperty(nameof(App.Settings))!.SetValue(host, new CaptureSettings());
                typeof(App).GetProperty(nameof(App.Status))!.SetValue(host, "等待播放");
                typeof(App).GetProperty(nameof(App.Privacy))!.SetValue(host, service);
                var window = new PrivacyWindow(host);
                var root = (FrameworkElement)window.Content;
                foreach (string name in new[] { "Dark", "Controls" })
                    window.Resources.MergedDictionaries.Add(new ResourceDictionary
                    { Source = new Uri($"pack://application:,,,/PotTrace;component/Themes/{name}.xaml") });
                void Layout()
                {
                    foreach (var size in new[] { new Size(860, 540), new Size(1180, 740) })
                    {
                        root.Measure(size);
                        root.Arrange(new Rect(size));
                        root.UpdateLayout();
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
                        "恢复本机绑定", "核对恢复数据", "仅导入到本人历史", "隔离保留"];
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

                using var owner = service.Unlock(password);
                var record = new PrivacyHistory(new SessionRecord
                {
                    SessionId = Guid.NewGuid(), SourcePath = @"D:\example\owner-only-sample.mp4",
                    IsValid = true, EndedUtc = DateTimeOffset.Now
                }, null, false, false);
                typeof(PrivacyWindow).GetField("access", Private)!.SetValue(window, owner);
                typeof(PrivacyWindow).GetField("settings",Private)!.SetValue(window,new PrivacySettings {
                    Rules=[new(record.Session.SourcePath,"Sample",FileSource:true,Day:DayOfWeek.Friday,ThroughDay:DayOfWeek.Monday)]
                });
                typeof(PrivacyWindow).GetField("history", Private)!.SetValue(window, new[] { record });
                Invoke("OwnerHome");
                Layout();
                Assert.False(window.IsGuest);
                Invoke("SettingsPage", 1, record);
                Layout();
                var search = Assert.Single(Descendants(root).OfType<TextBox>(), x => x.Text == "owner-only-sample");
                search.Text = "no match";
                search.Clear();
                foreach (int tab in new[] { 2, 3, 4, 0 })
                {
                    Invoke("SettingsPage", tab, null);
                    Layout();
                    if (tab==3)
                    {
                        var edit=Assert.Single(Descendants(root).OfType<Button>(),x=>x.Content as string==UiLanguage.T("编辑"));
                        edit.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                        Layout();
                        Assert.Equal(2,Descendants(root).OfType<DatePicker>().Count());
                        Invoke("Dismiss",false);
                    }
                }
                Power(PowerModes.StatusChange);
                Assert.False(owner.Revoked);
                Power(transition);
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
            finally { Dispatcher.CurrentDispatcher.InvokeShutdown(); }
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
