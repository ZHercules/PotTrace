namespace PotTrace.App.Views;

using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Data;
using System.Windows.Input;
using System.Windows.Media;

public sealed partial class PrivacyWindow
{
    internal static TextBlock Text(string text, int size = 14, string brush = "TextBrush", bool strong = false)
    {
        var block = new TextBlock
        {
            Text = text, FontSize = size, FontWeight = strong ? FontWeights.SemiBold : FontWeights.Normal,
            Margin = new Thickness(3, 5, 7, 5), VerticalAlignment = VerticalAlignment.Center,
            TextWrapping = TextWrapping.Wrap
        };
        block.SetResourceReference(TextBlock.ForegroundProperty, brush);
        return block;
    }

    internal static TextBlock Heading(string key) => Text(L.T(key), 16, strong: true);
    internal static TextBlock Note(string key) => Text(L.T(key), 13, "MutedBrush");
    internal static TextBlock Accent(string key) => Text(L.T(key), 15, "AccentBrush", true);

    internal static Button Command(string key, Action run, bool primary = false)
    {
        var button = new Button { Content = L.T(key), MinHeight = 33, Padding = new Thickness(12, 5, 12, 5) };
        if (primary)
        {
            button.SetResourceReference(BackgroundProperty, "AccentBrush");
            button.SetResourceReference(ForegroundProperty, "WindowBrush");
            button.SetResourceReference(BorderBrushProperty, "AccentBrush");
        }
        button.Click += (_, _) => run();
        return button;
    }

    internal static Button Link(string key, Action run)
    {
        var button = Command(key, run);
        button.BorderBrush = button.Background = Brushes.Transparent;
        button.SetResourceReference(ForegroundProperty, "AccentBrush");
        button.FontWeight = FontWeights.SemiBold;
        return button;
    }

    internal static Button Choice(string key, bool selected, Action run)
    {
        var button = Command(key, run);
        button.BorderBrush = Brushes.Transparent;
        button.SetResourceReference(BackgroundProperty, selected ? "SelectionBrush" : "PanelBrush");
        button.SetResourceReference(ForegroundProperty, selected ? "AccentBrush" : "TextBrush");
        if (selected) button.FontWeight = FontWeights.Bold;
        return button;
    }

    internal static TextBox Input(string key, string value = "", double width = double.NaN)
    {
        var field = new TextBox { Text = value, Width = width, MinHeight = 33, IsUndoEnabled = false };
        AutomationProperties.SetName(field, L.T(key));
        return field;
    }

    internal static ComboBox Options(string key, int selected, params string[] items)
    {
        var box = new ComboBox { ItemsSource = items.Select(L.T).ToArray(), SelectedIndex = selected, MinHeight = 32, MinWidth = 145 };
        AutomationProperties.SetName(box, L.T(key));
        return box;
    }

    internal static DatePicker Calendar(string key, DateTime? date = null)
    {
        var box = new DatePicker { Width = 148, SelectedDate = date, Margin = new Thickness(3), MinHeight = 32 };
        AutomationProperties.SetName(box, L.T(key));
        return box;
    }

    internal static CheckBox Check(string key, bool value, Action<bool>? onChange = null)
    {
        var box = new CheckBox { Content = L.T(key), IsChecked = value, Margin = new Thickness(5, 7, 9, 7) };
        if (onChange != null) box.Click += (_, _) => onChange(box.IsChecked == true);
        return box;
    }

    internal static DataGrid Table(string key)
    {
        var table = new DataGrid
        {
            AutoGenerateColumns = false, CanUserAddRows = false, IsReadOnly = true, RowHeight = 37,
            HeadersVisibility = DataGridHeadersVisibility.Column, SelectionMode = DataGridSelectionMode.Single,
            CanUserSortColumns = false, ClipboardCopyMode = DataGridClipboardCopyMode.None,
            Margin = new Thickness(2, 8, 2, 8)
        };
        AutomationProperties.SetName(table, L.T(key));
        return table;
    }

    internal static void UseRecordRows(DataGrid table)
    {
        // Few, fixed columns. Keep row recycling and native selection/keyboard
        // navigation, without creating row headers and detail presenters.
        table.EnableColumnVirtualization = false;
        table.SetResourceReference(DataGrid.RowStyleProperty, "RecordRow");
    }

    internal static void Column(DataGrid table, string label, string property, double width = 0,
        BindingMode mode = BindingMode.Default)
    {
        // The regular TableText style adds a tooltip with the entire value.
        // Avoid creating extra popup windows that could survive a lock.
        var style = new Style(typeof(TextBlock));
        style.Setters.Add(new Setter(VerticalAlignmentProperty, VerticalAlignment.Center));
        style.Setters.Add(new Setter(MarginProperty, new Thickness(9, 0, 4, 0)));
        style.Setters.Add(new Setter(TextBlock.TextTrimmingProperty, TextTrimming.CharacterEllipsis));
        table.Columns.Add(new DataGridTextColumn
        {
            Header = L.T(label), Binding = new Binding(property) { Mode = mode }, SortMemberPath = property,
            Width = width > 0 ? new DataGridLength(width) : new DataGridLength(1, DataGridLengthUnitType.Star),
            MinWidth = width > 0 ? 44 : 105, ElementStyle = style
        });
    }

    internal static Border Card(UIElement child, double padding = 16)
    {
        var panel = new Border { Child = child, Padding = new Thickness(padding) };
        panel.SetResourceReference(StyleProperty, "Surface");
        return panel;
    }

    private static Border Hint(string text)
    {
        var box = Card(Text(text, 13), 9);
        box.SetResourceReference(BackgroundProperty, "HoverBrush");
        box.BorderThickness = new Thickness(0);
        box.Margin = new Thickness(2, 10, 2, 10);
        return box;
    }

    private static ScrollViewer Scroll(UIElement contents) => new()
    {
        Content = contents, VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
        HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled, Padding = new Thickness(0, 0, 4, 0)
    };

    internal static WrapPanel Row(params UIElement?[] elements)
    {
        var row = new WrapPanel { VerticalAlignment = VerticalAlignment.Center };
        foreach (var element in elements) if (element != null) row.Children.Add(element);
        return row;
    }

    internal static StackPanel Stack(params UIElement?[] elements)
    {
        var panel = new StackPanel();
        foreach (var element in elements) if (element != null) panel.Children.Add(element);
        return panel;
    }

    internal static DockPanel Layout(UIElement body, UIElement? top = null, UIElement? bottom = null,
        UIElement? left = null, UIElement? right = null)
    {
        var panel = new DockPanel();
        void Add(UIElement? item, Dock dock)
        {
            if (item == null) return;
            DockPanel.SetDock(item, dock);
            panel.Children.Add(item);
        }
        Add(top, Dock.Top);
        Add(bottom, Dock.Bottom);
        Add(left, Dock.Left);
        Add(right, Dock.Right);
        panel.Children.Add(body);
        return panel;
    }

    private static DockPanel Bar(UIElement start, params UIElement?[] end)
        => Layout(start, right: Row(end));

    internal static FrameworkElement Gap(FrameworkElement content, int top = 0, int bottom = 0)
    {
        content.Margin = new Thickness(0, top, 0, bottom);
        return content;
    }

    internal static Border Shade(UIElement element, double width, IInputElement? focus)
    {
        var card = Card(Scroll(element), 23);
        card.MaxWidth = width;
        card.VerticalAlignment = VerticalAlignment.Center;
        card.Margin = new Thickness(16);
        var shade = new Border { Background = new SolidColorBrush(Color.FromArgb(64, 18, 24, 32)), Child = card };
        System.Windows.Documents.TextElement.SetFontSize(shade,14);
        KeyboardNavigation.SetTabNavigation(shade, KeyboardNavigationMode.Cycle);
        if (focus != null) shade.Loaded += (_, _) => { if (shade.IsVisible) Keyboard.Focus(focus); };
        return shade;
    }

    private static void StyleWindow(Window window)
    {
        window.Title = L.T("PotTrace · 播放统计");
        window.FontFamily = new FontFamily("Microsoft YaHei UI");
        window.FontSize = 14;
        window.SetResourceReference(BackgroundProperty, "WindowBrush");
        window.SetResourceReference(ForegroundProperty, "TextBrush");
        if (!SystemParameters.HighContrast) return;
        foreach (var key in new[] { "WindowBrush", "PanelBrush", "HoverBrush" })
            window.Resources[key] = SystemColors.WindowBrush;
        foreach (var key in new[] { "TextBrush", "MutedBrush", "BorderBrush", "AccentBrush" })
            window.Resources[key] = SystemColors.WindowTextBrush;
        window.Resources["SelectionBrush"] = SystemColors.ControlBrush;
    }

    private static string TimeText(long? ms) => ms is long value
        ? $"{value / 3600000:00}:{value / 60000 % 60:00}:{value / 1000 % 60:00}" : "—";
}
