using System.Runtime.ExceptionServices;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Media;
using System.Windows.Threading;

namespace PotTrace.App.Tests;

public class ThemeTests
{
    private static ResourceDictionary Load(string name) => new()
    {
        Source = new Uri($"pack://application:,,,/PotTrace;component/Themes/{name}.xaml")
    };

    private static void Layout(FrameworkElement element)
    {
        element.Measure(new Size(800, 600));
        element.Arrange(new Rect(element.DesiredSize));
        element.UpdateLayout();
    }

    private static void CheckContrast(Brush foreground, Brush background)
    {
        static double Channel(double value) => value <= 0.04045
            ? value / 12.92 : Math.Pow((value + 0.055) / 1.055, 2.4);
        static double Luminance(Brush brush)
        {
            var c = Assert.IsType<SolidColorBrush>(brush).Color;
            Assert.Equal(255, c.A);
            return 0.2126 * Channel(c.R / 255d) + 0.7152 * Channel(c.G / 255d) + 0.0722 * Channel(c.B / 255d);
        }
        double a = Luminance(foreground), b = Luminance(background);
        Assert.True((Math.Max(a, b) + 0.05) / (Math.Min(a, b) + 0.05) >= 4.5,
            $"Low contrast between {foreground} and {background}");
    }

    [Theory]
    [InlineData("Dark")]
    [InlineData("Light")]
    public void PopupAndContextMenuUseThemeColors(string theme) => OnSta(() =>
    {
        var menu = new Menu();
        menu.Resources.MergedDictionaries.Add(Load(theme));
        menu.Resources.MergedDictionaries.Add(Load("Controls"));
        var file = new MenuItem { Header = "File" };
        file.Items.Add(new MenuItem { Header = "Export…" });
        menu.Items.Add(file);
        Layout(menu);
        var popup = Assert.IsType<Popup>(file.Template.FindName("PART_Popup", file));
        var surface = Assert.IsType<Border>(popup.Child);
        Assert.Same(menu.FindResource("PanelBrush"), surface.Background);
        CheckContrast(file.Foreground, surface.Background);

        var context = new ContextMenu();
        context.Resources.MergedDictionaries.Add(Load(theme));
        context.Resources.MergedDictionaries.Add(Load("Controls"));
        context.Style = (Style)context.FindResource(typeof(ContextMenu));
        Assert.Same(context.FindResource("PanelBrush"), context.Background);
        CheckContrast(context.Foreground, context.Background);
        foreach (var key in new[] { "HoverBrush", "SelectionBrush" })
            CheckContrast(context.Foreground, (Brush)context.FindResource(key));
    });

    [Theory]
    [InlineData("Dark")]
    [InlineData("Light")]
    public void DisabledCommandsAndSelectedOptionsRemainReadable(string theme) => OnSta(() =>
    {
        var row = new StackPanel();
        row.Resources.MergedDictionaries.Add(Load(theme));
        row.Resources.MergedDictionaries.Add(Load("Controls"));
        var command = new MenuItem { Header = "Rename", InputGestureText = "F2", IsEnabled = false };
        var option = new ComboBoxItem { Content = "English", IsSelected = true };
        row.Children.Add(command);
        row.Children.Add(option);
        Layout(row);
        var surface = (Brush)row.FindResource("PanelBrush");
        Assert.Same(row.FindResource("DisabledBrush"), command.Foreground);
        CheckContrast(command.Foreground, surface);
        var gesture = Assert.IsType<TextBlock>(command.Template.FindName("Gesture", command));
        Assert.Equal("F2", gesture.Text);
        CheckContrast(gesture.Foreground, surface);
        command.IsEnabled = true;
        Assert.Same(row.FindResource("TextBrush"), command.Foreground);
        Assert.Same(row.FindResource("SelectionBrush"), option.Background);
        CheckContrast(option.Foreground, option.Background);
    });

    [Theory]
    [InlineData("Dark")]
    [InlineData("Light")]
    public void DateEntryAndCalendarUseTheSamePalette(string theme) => OnSta(() =>
    {
        var picker = new DatePicker { SelectedDate = new DateTime(2026, 12, 18) };
        picker.Resources.MergedDictionaries.Add(Load(theme));
        picker.Resources.MergedDictionaries.Add(Load("Controls"));
        picker.Style = (Style)picker.FindResource(typeof(DatePicker));
        Layout(picker);
        var text = Assert.IsType<DatePickerTextBox>(picker.Template.FindName("PART_TextBox", picker));
        Assert.Same(picker.FindResource("PanelBrush"), text.Background);
        CheckContrast(text.Foreground, text.Background);
        Assert.False(string.IsNullOrEmpty(text.Text));
        var popup = Assert.IsType<Popup>(picker.Template.FindName("PART_Popup", picker));
        var calendar = Assert.IsType<Calendar>(popup.Child);
        calendar.Resources.MergedDictionaries.Add(Load(theme));
        Layout(calendar);
        Assert.NotNull(calendar.CalendarItemStyle);
        Assert.NotNull(calendar.CalendarDayButtonStyle);
        Assert.NotNull(calendar.CalendarButtonStyle);
        CheckContrast(calendar.Foreground, calendar.Background);
        CheckContrast((Brush)calendar.FindResource("MutedBrush"), calendar.Background);
        CheckContrast((Brush)calendar.FindResource("WindowBrush"), (Brush)calendar.FindResource("AccentBrush"));
        var item = Assert.IsType<CalendarItem>(calendar.Template.FindName("PART_CalendarItem", calendar));
        var days = Assert.IsType<Grid>(item.Template.FindName("PART_MonthView", item));
        Assert.Equal(42, days.Children.OfType<CalendarDayButton>().Count());
        var selected = Assert.Single(days.Children.OfType<CalendarDayButton>(), button => button.IsSelected);
        CheckContrast(selected.Foreground, selected.Background);
        var months = Assert.IsType<Grid>(item.Template.FindName("PART_YearView", item));
        Assert.Equal(12, months.Children.OfType<CalendarButton>().Count());
        foreach (var mode in new[] { CalendarMode.Month, CalendarMode.Year, CalendarMode.Decade, CalendarMode.Month })
        {
            calendar.DisplayMode = mode;
            Layout(calendar);
            Assert.Equal(mode == CalendarMode.Month ? Visibility.Visible : Visibility.Collapsed, days.Visibility);
            Assert.Equal(mode == CalendarMode.Month ? Visibility.Collapsed : Visibility.Visible, months.Visibility);
        }
    });

    private static void OnSta(Action action)
    {
        Exception? failure = null;
        var thread = new Thread(() =>
        {
            try { action(); }
            catch (Exception error) { failure = error; }
            finally { Dispatcher.CurrentDispatcher.InvokeShutdown(); }
        });
        thread.SetApartmentState(ApartmentState.STA);
        thread.Start();
        Assert.True(thread.Join(TimeSpan.FromSeconds(15)));
        if (failure != null) ExceptionDispatchInfo.Capture(failure).Throw();
    }
}
