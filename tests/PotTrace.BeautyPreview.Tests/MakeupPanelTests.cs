using System.Runtime.ExceptionServices;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Media;
using PotTrace.BeautyPreview;
using PotTrace.Localization;

[CollectionDefinition("Makeup panel", DisableParallelization = true)]
public sealed class MakeupPanelCollection;

[Collection("Makeup panel")]
public class MakeupPanelTests
{
    [Fact]
    public void TabsOnlyInspectLayersAndKeyboardSelectionsChangeOneFieldAtATime() => Sta(() =>
    {
        var panel = new MakeupPanel();
        var changes = new List<bool>();
        panel.Changed += (_, immediate) => changes.Add(immediate);
        Assert.Equal(default, panel.Paint);
        panel.Amount.Value = 40;
        panel.Amount.Value = 60;
        Release(panel.Amount);
        Assert.Equal([false, false, true], changes.ToArray());
        Assert.Equal(MakeupOptions.LipPreset(0), panel.Paint.Lip);
        Click(panel.Undo);
        Assert.Equal(default, panel.Paint);
        Assert.False(panel.Undo.IsEnabled);
        Click(panel.Redo);
        Assert.Equal(60, panel.Amount.Value);
        ((RadioButton)panel.Styles.Children[3]).IsChecked = true;
        Assert.Equal(Visibility.Visible, panel.Gradient.Visibility);
        panel.TwoColors.IsChecked = true;
        panel.Vertical.IsChecked = true;
        panel.PrimaryColor.Hex.Text = "#BADC0D";
        Click(panel.PrimaryColor.Custom);
        panel.SecondColor.Hex.Text = "0066dd";
        Click(panel.SecondColor.Custom);
        ((RadioButton)panel.Finishes.Children[8]).IsChecked = true;
        panel.Strength.Value = 0;
        Release(panel.Strength);
        Assert.Equal(new MakeupLayer(60, 0xBADC0D, 0x0066DD, 3, 8, 0, 3), panel.Paint.Lip);
        var lip = panel.Paint;
        panel.PrimaryColor.Hex.Text = "bad!";
        Click(panel.PrimaryColor.Custom);
        Assert.Equal(Visibility.Visible, panel.PrimaryColor.Error.Visibility);
        Assert.Equal(lip, panel.Paint);
        changes.Clear();
        panel.FoundationTab.IsChecked = true;
        panel.LocalTab.IsChecked = true;
        panel.EyeTab.IsChecked = true;
        panel.HighlightTab.IsChecked = true;
        panel.ContourTab.IsChecked = true;
        Assert.Empty(changes);
        Assert.Equal(lip, panel.Paint);
        foreach (var tab in new[] { panel.BlushTab, panel.EyeTab, panel.HighlightTab, panel.ContourTab, panel.FoundationTab })
        {
            tab.IsChecked = true;
            panel.Amount.Value = -33;
            Release(panel.Amount);
        }
        Assert.Equal(63, panel.Paint.Mask);
        panel.LipTab.IsChecked = true;
        Assert.Equal(60, panel.Amount.Value);
        Assert.Equal(0, panel.Strength.Value);
        Assert.Equal(lip.Lip, panel.Paint.Lip);
        Click(panel.ResetPart);
        Assert.Equal(62, panel.Paint.Mask);
        panel.ResetAll();
        Assert.Equal(default, panel.Paint);
        Assert.False(panel.Undo.IsEnabled);
    });

    [Fact]
    public void ClassicSwitchAndUnsupportedRendererKeepCompatibleSlidersLive() => Sta(() =>
    {
        var panel = new MakeupPanel();
        panel.Lipstick.Value = -70;
        Release(panel.Lipstick);
        panel.Blush.Value = 19;
        Release(panel.Blush);
        Click(panel.MirrorLip);
        Assert.Equal(MakeupOptions.LipPreset(1), panel.Paint.Lip);
        Assert.Equal(0, panel.Lipstick.Value);
        Assert.Equal(19, panel.Blush.Value);
        panel.ClassicOnly.IsChecked = true;
        Assert.Equal(default, panel.Paint);
        Assert.Equal(-70, panel.Lipstick.Value);
        Assert.Equal(Visibility.Collapsed, panel.Layers.Visibility);
        panel.ClassicOnly.IsChecked = false;
        Assert.Equal(MakeupOptions.LipPreset(1), panel.Paint.Lip);
        Assert.Equal(19, panel.ApplyClassic(default).Blush);
        Assert.True(panel.SetAvailability(false));
        Assert.Equal(default, panel.Paint);
        Assert.Equal(-70, panel.ApplyClassic(default).Lipstick);
        Assert.True(panel.Classic.IsExpanded);
        Assert.Equal(Visibility.Visible, panel.FallbackHint.Visibility);
        Assert.False(panel.SetAvailability(null));
        Assert.True(panel.SetAvailability(true));
        Assert.Equal(Visibility.Visible, panel.Layers.Visibility);
        Assert.Equal(Visibility.Collapsed, panel.FallbackHint.Visibility);
        Assert.Equal(MakeupOptions.LipPreset(1), panel.Paint.Lip);
        Assert.Equal(0, panel.ApplyClassic(default).Lipstick);
        var evr = new MakeupPanel();
        evr.Configure(".", false);
        Assert.False(evr.SetAvailability(true));
        Assert.Equal(Visibility.Collapsed, evr.Layers.Visibility);
        Assert.Equal(Visibility.Collapsed, evr.ClassicOnly.Visibility);
        Assert.True(evr.Classic.IsExpanded);
    });

    [Fact]
    public void NewSessionRechecksClassicSnapshotEvenWhenMigratedLayerReadsZero() => Sta(() =>
    {
        var panel = new MakeupPanel();
        panel.Lipstick.Value = -46;
        Release(panel.Lipstick);
        Click(panel.MirrorLip);
        panel.Amount.Value = 0;
        Release(panel.Amount);
        Assert.Equal(default, panel.Paint);
        Assert.Equal(0, panel.ApplyClassic(default).Lipstick);
        Assert.True(panel.SetAvailability(false));
        Assert.Equal(-46, panel.ApplyClassic(default).Lipstick);
        Assert.False(panel.SetAvailability(false));
        Assert.False(panel.SetAvailability(null));
        Assert.Equal(Visibility.Collapsed, panel.Layers.Visibility);
        Assert.True(panel.SetAvailability(true));
        Assert.Equal(0, panel.ApplyClassic(default).Lipstick);
        Assert.Equal(Visibility.Visible, panel.Layers.Visibility);
        Assert.False(panel.SetAvailability(true));
        panel.ClassicOnly.IsChecked = true;
        Assert.False(panel.SetAvailability(false));
        Assert.False(panel.SetAvailability(true));
        Assert.Equal(-46, panel.ApplyClassic(default).Lipstick);
        Assert.Equal(Visibility.Collapsed, panel.Layers.Visibility);
    });

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public void IncompatibleWorkerAndEvrCanLoadOnlyTheSavedClassicSnapshot(bool d3d11) => Sta(() =>
    {
        string root = Directory.CreateTempSubdirectory().FullName;
        try
        {
            var saved = MakeupSettings.Initial with { Lipstick = -57, Blush = 72, Shadow = 39 };
            var store = new MakeupStore(root);
            store.Save(saved.Set(0, MakeupOptions.LipPreset(0)).Set(1, new(46, 0xEFC198)));
            var panel = new MakeupPanel();
            panel.Configure(root, d3d11);
            if (d3d11)
            {
                Click(panel.PearlLip);
                Assert.True(panel.SetAvailability(false));
            }
            var size = new Size(376, 800);
            panel.Measure(size);
            panel.Arrange(new Rect(size));
            panel.UpdateLayout();
            Assert.True(panel.LoadLook.ActualWidth > 0);
            Assert.Equal(0, panel.SaveLook.ActualWidth);
            var changes = new List<bool>();
            panel.Changed += (_, immediate) => changes.Add(immediate);
            Click(panel.LoadLook);
            Assert.True(Assert.Single(changes));
            Assert.Equal(default, panel.Paint);
            Assert.Equal(saved.ApplyClassic(default, true), panel.ApplyClassic(default));
            Assert.True(panel.Classic.IsExpanded);
            if (d3d11)
            {
                Assert.True(panel.SetAvailability(true));
                Assert.Equal(MakeupOptions.LipPreset(2), panel.Paint.Lip);
                Assert.Equal(0, panel.Paint.Foundation.Amount);
            }
            Assert.Equal(46, store.Load().Layers.Foundation.Amount);
        }
        finally { Directory.Delete(root, true); }
    });

    [Theory]
    [InlineData("zh-CN")]
    [InlineData("en-US")]
    public void ScrollableLayoutAndAllChoicesHaveAccessibleNamesAtSupportedDpi(string language) => Sta(() =>
    {
        UiLanguage.SetLanguage(language);
        foreach (double scale in new[] { 1.0, 1.5, 2.0 })
        {
            var panel = new MakeupPanel();
            var view = new ScrollViewer
            {
                FontFamily = new FontFamily("Microsoft YaHei UI"), UseLayoutRounding = true,
                Content = panel, VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
                HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled
            };
            VisualTreeHelper.SetRootDpi(view, new DpiScale(scale, scale));
            RadioButton[] tabs = [panel.LipTab, panel.FoundationTab, panel.LocalTab, panel.EyeTab, panel.HighlightTab, panel.ContourTab];
            for (int i = 0; i < tabs.Length; i++)
            {
                tabs[i].IsChecked = true;
                if (i == 0)
                {
                    ((RadioButton)panel.Styles.Children[3]).IsChecked = true;
                    panel.TwoColors.IsChecked = true;
                }
                var size = new Size(382, 278);
                view.Measure(size);
                view.Arrange(new Rect(size));
                view.UpdateLayout();
                Assert.Equal(scale, VisualTreeHelper.GetDpi(view).DpiScaleX);
                Assert.True(view.ScrollableHeight > 0);
                Assert.Equal(0, view.ScrollableWidth);
                Assert.Equal(4, panel.Finishes.Columns);
                var options = MakeupOptions.Parts[i];
                Assert.Equal(options.Styles.Length, panel.Styles.Children.Count);
                Assert.Equal(options.Finishes.Length, panel.Finishes.Children.Count);
                Assert.Equal(5, panel.PrimaryColor.Swatches.Children.Count);
                var choices = panel.Styles.Children.Cast<RadioButton>().Concat(panel.Finishes.Children.Cast<RadioButton>())
                    .Concat(panel.PrimaryColor.Swatches.Children.Cast<RadioButton>()).ToList();
                foreach (var item in choices)
                {
                    var label = AutomationProperties.GetName(item);
                    Assert.False(string.IsNullOrWhiteSpace(label));
                    if (language == "en-US") Assert.DoesNotMatch("[一-龥]", label);
                    Assert.True(item.Focusable);
                    Assert.True(item.ActualWidth >= 26);
                    Assert.True(item.ActualHeight >= 27);
                }
                Assert.False(string.IsNullOrWhiteSpace(AutomationProperties.GetName(panel.Strength)));
                Assert.False(string.IsNullOrWhiteSpace(AutomationProperties.GetName(panel.Amount)));
                if (language == "en-US" && i == 0) Assert.Equal("Soft Matte", AutomationProperties.GetName(panel.Finishes.Children[1]));
            }
        }
    });

    private static void Click(Button button) => button.RaiseEvent(new RoutedEventArgs(ButtonBase.ClickEvent));
    private static void Release(Slider slider) => slider.RaiseEvent(new MouseButtonEventArgs(Mouse.PrimaryDevice,
        Environment.TickCount, MouseButton.Left) { RoutedEvent = Mouse.PreviewMouseUpEvent });

    private static void Sta(Action run)
    {
        Exception? failure = null;
        var thread = new Thread(() =>
        {
            string previous = UiLanguage.Current.Code;
            try { run(); }
            catch (Exception error) { failure = error; }
            finally { UiLanguage.SetLanguage(previous); }
        });
        thread.SetApartmentState(ApartmentState.STA);
        thread.Start();
        Assert.True(thread.Join(TimeSpan.FromSeconds(20)));
        if (failure != null) ExceptionDispatchInfo.Capture(failure).Throw();
    }
}
