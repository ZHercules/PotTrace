using System.IO;
using System.Text.Json;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;

namespace PotTrace.BeautyPreview;

public partial class MakeupPanel : UserControl
{
    private MakeupHistory history = new();
    private MakeupStore? store;
    private Slider? dragging;
    private bool updating, available = true, supportsD3D11 = true;
    private string fallback = "";
    private int part;
    private MakeupLayer Layer => history.Current.Layers[part];
    private bool Bypass => !available || ClassicOnly.IsChecked == true;
    internal MakeupLook Paint => Bypass ? default : history.Current.Layers.ActiveLayers();
    internal ShapeLook ApplyClassic(ShapeLook shape) => history.Current.ApplyClassic(shape, Bypass);
    internal event Action<Slider?, bool>? Changed;

    public MakeupPanel()
    {
        InitializeComponent();
        foreach (var tab in new[] { LipTab, FoundationTab, LocalTab, BlushTab, EyeTab, HighlightTab, ContourTab })
            tab.Checked += (_, _) => RefreshLanguage();
        PrimaryColor.Changed += color => Change(Layer with { Color = color });
        SecondColor.Changed += color => Change(Layer with { Second = color });
        TwoColors.Checked += GradientChanged;
        TwoColors.Unchecked += GradientChanged;
        Horizontal.Checked += GradientChanged;
        Vertical.Checked += GradientChanged;
        VelvetLip.Click += (_, _) => Change(MakeupOptions.LipPreset(0));
        MirrorLip.Click += (_, _) => Change(MakeupOptions.LipPreset(1));
        PearlLip.Click += (_, _) => Change(MakeupOptions.LipPreset(2));
        ResetPart.Click += (_, _) => Commit(history.Current.Reset(part));
        Undo.Click += (_, _) => Move(true);
        Redo.Click += (_, _) => Move(false);
        SaveLook.Click += (_, _) => Recipe(true);
        LoadLook.Click += (_, _) => Recipe(false);
        ClassicOnly.Checked += ToggleClassic;
        ClassicOnly.Unchecked += ToggleClassic;
        Wire(Amount, value => history.Current.Set(part, Layer with { Amount = value }));
        Wire(Strength, value => history.Current.Set(part, Layer with { Strength = (byte)value }));
        Wire(Lipstick, value => history.Current.SetClassic(0, value, Bypass));
        Wire(Blush, value => history.Current.SetClassic(2, value, Bypass));
        Wire(Shadow, value => history.Current.SetClassic(3, value, Bypass));
        RefreshLanguage();
    }

    private void GradientChanged(object sender, RoutedEventArgs args)
    {
        if (updating) return;
        var flags = (TwoColors.IsChecked == true ? 1 : 0) | (Vertical.IsChecked == true ? 2 : 0);
        Change(Layer with { Flags = (byte)flags });
    }

    private void ToggleClassic(object sender, RoutedEventArgs args)
    {
        if (updating) return;
        FinishDrag();
        Classic.IsExpanded = Bypass;
        Refresh();
        Changed?.Invoke(null, true);
    }

    internal void Configure(string dataRoot, bool d3d11)
    {
        store = new(dataRoot);
        supportsD3D11 = d3d11;
        SetAvailability(d3d11);
    }

    // Return whether the current playback packet needs replacement. Classic
    // tints may reappear even when a migrated layer has already reached zero.
    internal bool SetAvailability(bool? supported)
    {
        if (!supported.HasValue || available == (supportsD3D11 && supported.Value)) return false;
        var paint = Paint;
        var classic = ApplyClassic(default);
        available = supportsD3D11 && supported.Value;
        fallback = available ? "" : supportsD3D11 ? "当前组件不支持分层美妆，已切换到经典美妆。" : "分层美妆需要 D3D11 和精准人像。";
        FallbackHint.Text = L.T(fallback);
        FallbackHint.Visibility = available ? Visibility.Collapsed : Visibility.Visible;
        ClassicOnly.Visibility = available ? Visibility.Visible : Visibility.Collapsed;
        Classic.IsExpanded = Bypass;
        Refresh();
        return paint != Paint || classic != ApplyClassic(default);
    }

    // The owner will submit the one combined beauty reset, preserving body controls.
    internal void ResetAll()
    {
        history = new();
        dragging = null;
        updating = true;
        ClassicOnly.IsChecked = false;
        RecipeStatus.Text = "";
        Refresh();
    }

    private void Wire(Slider slider, Func<int, MakeupSettings> next)
    {
        slider.ValueChanged += (_, _) =>
        {
            PreviewWindow.FillTrack(slider);
            if (updating) return;
            // Keyboard repeats and thumb moves share one history entry.
            if (dragging != slider) FinishDrag();
            dragging = slider;
            history.Update(next((int)slider.Value), dragging: true);
            Refresh();
            Changed?.Invoke(slider, false);
        };
        slider.AddHandler(Mouse.PreviewMouseUpEvent, new MouseButtonEventHandler((_, _) => FinishDrag()), true);
        slider.LostMouseCapture += (_, _) => FinishDrag();
        slider.LostKeyboardFocus += (_, _) => FinishDrag();
        slider.PreviewKeyUp += (_, _) => FinishDrag();
        slider.PreviewMouseDoubleClick += (_, e) => { e.Handled = true; slider.Value = 0; FinishDrag(); };
    }

    private void FinishDrag()
    {
        if (dragging is not { } slider) return;
        dragging = null;
        history.Update(history.Current);
        Changed?.Invoke(slider, true);
    }

    internal void Move(bool undo)
    {
        FinishDrag();
        if (undo ? !history.CanUndo : !history.CanRedo) return;
        history.Move(undo);
        Refresh();
        Changed?.Invoke(null, true);
    }

    private void Change(MakeupLayer layer) => Commit(history.Current.Set(part, layer));

    private void Commit(MakeupSettings settings)
    {
        FinishDrag();
        history.Update(settings);
        Refresh();
        Changed?.Invoke(null, true);
    }

    private void Recipe(bool save)
    {
        if (store == null || save && Bypass) return;
        try
        {
            if (save) store.Save(history.Current);
            else
            {
                var saved = store.Load();
                if (Bypass)
                {
                    Classic.IsExpanded = true;
                    Commit(history.Current with { Lipstick = saved.Lipstick, Blush = saved.Blush, Shadow = saved.Shadow });
                }
                else Commit(saved);
            }
            RecipeStatus.Text = L.T(save ? "组合已保存到本机。" : "已读取保存的组合。");
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or InvalidDataException or JsonException)
        {
            RecipeStatus.Text = L.T(save ? "组合未保存，请检查文件版本和写入权限。" : "无法读取组合，请先保存有效的组合。");
        }
    }

    internal void RefreshLanguage()
    {
        // Changing the inspected part is a view operation. It never submits a
        // slider edit or replaces choices in another part of the look.
        part = LipTab.IsChecked == true ? 0 : FoundationTab.IsChecked == true ? 1 :
            BlushTab.IsChecked == true ? 2 : EyeTab.IsChecked == true ? 3 : HighlightTab.IsChecked == true ? 4 : 5;
        var options = MakeupOptions.Parts[part];
        PrimaryColor.Configure(L.T(part == 1 ? "色调" : "颜色"), options.Palette);
        SecondColor.Configure(L.T("第二色"), MakeupOptions.Parts[0].Palette);
        AutomationProperties.SetName(Amount, L.T(part switch { 0 => "浓度", 1 => "覆盖度", _ => "强度" }));
        StyleLabel.Text = L.T(part switch { 0 => "涂抹", 1 => "底妆效果", _ => "位置" });
        Styles.Columns = options.Styles.Length;
        Choices(Styles, options.Styles, false);
        Choices(Finishes, options.Finishes, true);
        FallbackHint.Text = L.T(fallback);
        Refresh();
    }

    private void Choices(UniformGrid grid, string[] names, bool finish)
    {
        grid.Children.Clear();
        for (byte i = 0; i < names.Length; i++)
        {
            byte id = i;
            string name = L.T(names[i]);
            var content = new StackPanel();
            if (finish) content.Children.Add(new Image { Height = 18, Margin = new Thickness(1,0,1,2) });
            content.Children.Add(new TextBlock { Text = name, TextAlignment = TextAlignment.Center, TextWrapping = TextWrapping.Wrap });
            var choice = new RadioButton { Style = (Style)FindResource("Choice"), Content = content };
            AutomationProperties.SetName(choice, name);
            AutomationProperties.SetAutomationId(choice, (finish ? "Finish" : "Style") + i);
            choice.Checked += (_, _) =>
            {
                if (!updating) Change(finish ? Layer with { Finish = id } : Layer with { Style = id });
            };
            grid.Children.Add(choice);
        }
        sampleColor = null;
    }

    private uint? sampleColor;
    private void Refresh()
    {
        updating = true;
        try
        {
            Layers.Visibility = ClassicHint.Visibility = Bypass ? Visibility.Collapsed : Visibility.Visible;
            RecipeStatus.Text = "";
            var classic = ApplyClassic(default);
            Lipstick.Value = classic.Lipstick;
            Blush.Value = classic.Blush;
            Shadow.Value = classic.Shadow;
            var layer = Layer;
            Amount.Value = layer.Amount;
            Strength.Value = layer.Strength;
            if (dragging == null || sampleColor == null)
            {
                PrimaryColor.Select(layer.Color);
                SecondColor.Select(layer.Second);
            }
            Gradient.Visibility = part == 0 && layer.Style == 3 ? Visibility.Visible : Visibility.Collapsed;
            TwoColors.IsChecked = (layer.Flags & 1) != 0;
            Vertical.IsChecked = (layer.Flags & 2) != 0;
            Horizontal.IsChecked = Vertical.IsChecked != true;
            var options = MakeupOptions.Parts[part];
            ((RadioButton)Styles.Children[layer.Style]).IsChecked = true;
            ((RadioButton)Finishes.Children[layer.Finish]).IsChecked = true;
            StyleValue.Text = L.T(options.Styles[layer.Style]);
            FinishValue.Text = L.T(options.Finishes[layer.Finish]);
            if (sampleColor != layer.Color)
            {
                for (int i = 0; i < options.Finishes.Length; i++)
                {
                    var content = (StackPanel)((RadioButton)Finishes.Children[i]).Content;
                    ((Image)content.Children[0]).Source = MakeupSwatch.Render(layer.Color, options.Finishes[i]);
                }
                sampleColor = layer.Color;
            }
            Undo.IsEnabled = history.CanUndo;
            Redo.IsEnabled = history.CanRedo;
        }
        finally { updating = false; }
    }
}
