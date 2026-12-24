using System.Windows;
using System.Windows.Interop;
using System.Windows.Media;

namespace PotTrace.App.Views;

internal static class WindowSizing
{
    internal static System.Windows.Size HistorySize(double width, double height) => new(
        Math.Min(width, Math.Clamp(Math.Floor(width * .94), 1180, 1720)),
        Math.Min(height, Math.Clamp(Math.Floor(height * .96), 780, 1140)));

    internal static void Fit(Window window, bool history = false)
    {
        double minWidth = window.MinWidth, minHeight = window.MinHeight;
        void Apply(double width, double height, bool opening)
        {
            if (window.WindowState != WindowState.Normal) return;
            window.MinWidth = Math.Min(minWidth, width);
            window.MinHeight = Math.Min(minHeight, height);
            if (history && opening)
            {
                var size = HistorySize(width, height);
                window.Width = size.Width;
                window.Height = size.Height;
            }
            if (window.Width > width) window.Width = width;
            if (window.Height > height) window.Height = height;
        }
        void OnMonitor(bool opening)
        {
            var handle = new WindowInteropHelper(window).Handle;
            if (handle == IntPtr.Zero) return;
            var area = System.Windows.Forms.Screen.FromHandle(handle).WorkingArea;
            var dpi = VisualTreeHelper.GetDpi(window);
            Apply(area.Width / dpi.DpiScaleX, area.Height / dpi.DpiScaleY, opening);
        }
        var initial = SystemParameters.WorkArea;
        Apply(initial.Width, initial.Height, true);
        window.SourceInitialized += (_, _) => OnMonitor(true);
        // A DPI transition should fit a smaller desktop without undoing a manual resize.
        window.DpiChanged += (_, _) => window.Dispatcher.InvokeAsync(() => OnMonitor(false));
    }
}
