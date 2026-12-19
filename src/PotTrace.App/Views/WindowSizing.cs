using System.Windows;
using System.Windows.Interop;
using System.Windows.Media;

namespace PotTrace.App.Views;

internal static class WindowSizing
{
    internal static void Fit(Window window)
    {
        double minWidth = window.MinWidth, minHeight = window.MinHeight;
        void Apply(double width, double height)
        {
            if (window.WindowState != WindowState.Normal) return;
            window.MinWidth = Math.Min(minWidth, width);
            window.MinHeight = Math.Min(minHeight, height);
            if (window.Width > width) window.Width = width;
            if (window.Height > height) window.Height = height;
        }
        void OnMonitor()
        {
            var handle = new WindowInteropHelper(window).Handle;
            if (handle == IntPtr.Zero) return;
            var area = System.Windows.Forms.Screen.FromHandle(handle).WorkingArea;
            var dpi = VisualTreeHelper.GetDpi(window);
            Apply(area.Width / dpi.DpiScaleX, area.Height / dpi.DpiScaleY);
        }
        var initial = SystemParameters.WorkArea;
        Apply(initial.Width, initial.Height);
        window.SourceInitialized += (_, _) => OnMonitor();
        window.DpiChanged += (_, _) => window.Dispatcher.InvokeAsync(OnMonitor);
    }
}
