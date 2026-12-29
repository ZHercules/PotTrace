using System.Globalization;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;

namespace PotTrace.BeautyPreview;

public partial class MakeupColor : UserControl
{
    internal event Action<uint>? Changed;
    private uint selected;

    public MakeupColor()
    {
        InitializeComponent();
        Custom.Click += (_, _) => Apply();
        Hex.GotKeyboardFocus += (_, _) => Hex.SelectAll();
        Hex.PreviewKeyDown += (_, e) =>
        {
            if (e.Key == Key.Enter) Apply();
            else if (e.Key == Key.Escape) Select(selected);
            else return;
            e.Handled = true;
        };
    }

    internal void Configure(string label, uint[] colors)
    {
        Label.Text = label;
        AutomationProperties.SetName(Hex, label + " · #RRGGBB");
        AutomationProperties.SetName(Custom, L.T("应用输入的颜色") + " · " + label);
        Swatches.Children.Clear();
        foreach (uint rgb in colors)
        {
            var color = Color.FromRgb((byte)(rgb >> 16), (byte)(rgb >> 8), (byte)rgb);
            var radio = new RadioButton
            {
                Tag = rgb, ToolTip = $"#{rgb:X6}", Background = new SolidColorBrush(color),
                Foreground = color.R * 3 + color.G * 6 + color.B > 1440 ? Brushes.Black : Brushes.White
            };
            AutomationProperties.SetName(radio, $"{label} · #{rgb:X6}");
            radio.Checked += (_, _) => { if (selected != rgb) Changed?.Invoke(rgb); };
            Swatches.Children.Add(radio);
        }
    }

    internal void Select(uint color)
    {
        selected = color;
        bool preset = false;
        foreach (RadioButton radio in Swatches.Children)
        {
            radio.IsChecked = (uint)radio.Tag == color;
            preset |= radio.IsChecked == true;
        }
        Hex.Text = $"#{color:X6}";
        Chip.Background = new SolidColorBrush(Color.FromRgb((byte)(color >> 16), (byte)(color >> 8), (byte)color));
        Hex.BorderBrush = preset ? Brushes.SlateGray : Brushes.Turquoise;
        Error.Visibility = Visibility.Collapsed;
    }

    internal static bool Parse(string text, out uint color)
    {
        var value = text.Trim();
        if (value.StartsWith('#')) value = value[1..];
        color = 0;
        return value.Length == 6 && uint.TryParse(value, NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out color);
    }

    private void Apply()
    {
        if (Parse(Hex.Text, out var color)) Changed?.Invoke(color);
        else
        {
            Error.Visibility = Visibility.Visible;
            Hex.Focus();
            Hex.SelectAll();
        }
    }
}
