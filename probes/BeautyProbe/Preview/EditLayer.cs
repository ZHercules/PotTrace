using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;

namespace PotTrace.BeautyPreview;

// Only the translucent face ellipses receive pointer input. All other
// pixels of the layered window stay fully transparent to the player.
internal sealed class EditLayer : Window
{
    private sealed class Handles : FrameworkElement
    {
        public HitFrame? Frame;
        public Pick? Hover;
        public Point Pointer;
        public float Radius;
        public int Target;
        private readonly Brush hit = new SolidColorBrush(Color.FromArgb(1, 0, 0, 0));
        private readonly Pen ring = new(Brushes.White, 1.4);
        private readonly Pen edge = new(Brushes.Black, 2.5);
        protected override void OnRender(DrawingContext dc)
        {
            if (Frame is not { } f) return;
            for (int i = 0; i < f.Tracks.Length; i++)
            {
                if (Target > 0 && f.Tracks[i] != Target) continue;
                Point At(int index) => f.Vertex(i, index, ActualWidth, ActualHeight);
                var mid = At(1);
                double radius = Math.Max((At(10) - At(152)).Length, (At(234) - At(454)).Length) * .65;
                dc.DrawEllipse(hit, null, mid, radius, radius);
            }
            if (Hover is not { } p) return;
            var size = p.Axis.Length * Radius;
            dc.DrawEllipse(null, edge, p.Center, size, size);
            dc.DrawEllipse(null, ring, p.Center, size, size);
            dc.DrawLine(ring, p.Center, Pointer);
            dc.DrawEllipse(Brushes.Gold, edge, p.Center, 4, 4);
        }
    }

    private readonly Handles handles = new();
    private readonly nint hwnd, main, panel;
    private nint foreground;
    private Pick? drag;
    private Point start;
    private Tool tool;
    private float strength;
    private (int X, int Y, int W, int H) placement;
    public event Action<int, Stroke?, bool>? Change;
    public bool Dragging => drag.HasValue;

    public EditLayer(nint player, Window parent)
    {
        Title = L.T("PotTrace · 网格交互");
        main = player;
        panel = new WindowInteropHelper(parent).Handle;
        WindowStyle = WindowStyle.None;
        ResizeMode = ResizeMode.NoResize;
        AllowsTransparency = true;
        Background = Brushes.Transparent;
        ShowActivated = ShowInTaskbar = false;
        Topmost = true;
        Cursor = Cursors.Cross;
        Content = handles;
        Width = Height = 1;
        var helper = new WindowInteropHelper(this) { Owner = player };
        hwnd = helper.EnsureHandle();
        HwndSource.FromHwnd(hwnd)!.AddHook(NoActivate);
        MouseMove += (_, e) => Move(e.GetPosition(handles), false);
        MouseLeftButtonDown += (_, e) =>
        {
            start = e.GetPosition(handles);
            if (Nearest(start) is not { } pick || !handles.CaptureMouse()) return;
            drag = pick;
            Move(start, false);
            e.Handled = true;
        };
        MouseLeftButtonUp += (_, e) =>
        {
            if (!Dragging) return;
            Move(e.GetPosition(handles), true);
            drag = null;
            handles.ReleaseMouseCapture();
            handles.Hover = null;
            handles.InvalidateVisual();
        };
        MouseRightButtonDown += (_, _) => Cancel();
        LostMouseCapture += (_, _) => Cancel();
        MouseLeave += (_, _) => { if (!Dragging) { handles.Hover = null; handles.InvalidateVisual(); } };
    }

    private static nint NoActivate(nint hwnd, int msg, nint wp, nint lp, ref bool handled)
    {
        if (msg != 0x21) return 0;
        handled = true;
        return 3; // MA_NOACTIVATE
    }

    private Pick? Nearest(Point p) => handles.Frame is { } frame
        ? Pick.Nearest(frame, p, handles.ActualWidth, handles.ActualHeight, handles.Target) : null;

    private void Move(Point p, bool commit)
    {
        handles.Pointer = p;
        handles.Hover = drag ?? Nearest(p);
        handles.InvalidateVisual();
        if (drag is not { } pick) return;
        var delta = p - start;
        bool tap = tool is Tool.Move or Tool.Correct && delta.Length < 1;
        Change?.Invoke(pick.Track, tap || strength == 0 ? null : pick.Drag(tool, delta, handles.Radius, strength), commit);
    }

    public void Cancel()
    {
        var old = drag;
        drag = null;
        if (old.HasValue) Change?.Invoke(old.Value.Track, null, true);
        handles.ReleaseMouseCapture();
        handles.Hover = null;
        handles.InvalidateVisual();
    }

    public void Pause()
    {
        if (Dragging) Cancel();
        handles.Frame = null;
        handles.Hover = null;
        if (IsVisible) Hide();
    }

    public void Update(HitFrame frame, int target, Tool selected, float radius, float power)
    {
        nint fg = GetForegroundWindow();
        var pos = new Location();
        if ((fg != main && fg != panel) || (frame.Surface != main && !IsChild(main, frame.Surface)) || !IsWindowVisible(main) ||
            IsIconic(main) || !GetClientRect(frame.Surface, out var bounds) || !ClientToScreen(frame.Surface, ref pos)
            || frame.XY.Length == 0 || frame.XY.Any(x => !float.IsFinite(x) || x < -.5f || x > 1.5f))
        {
            Pause();
            return;
        }
        if (drag is { } d && !frame.Tracks.Contains(d.Track)) Cancel();
        var next = (pos.X, pos.Y, bounds.Right, bounds.Bottom);
        if (frame.Right > frame.Left && frame.Bottom > frame.Top)
            next = (pos.X + frame.Left, pos.Y + frame.Top, frame.Right - frame.Left, frame.Bottom - frame.Top);
        if (next.Item3 <= 0 || next.Item4 <= 0 || next.Item3 > 16384 || next.Item4 > 16384) { Pause(); return; }
        if (!IsVisible || placement != next || foreground != fg)
        {
            if (Dragging) Cancel();
            placement = next;
            foreground = fg;
            if (!IsVisible) Show();
            SetWindowPos(hwnd, fg == panel ? panel : -1, placement.X, placement.Y, placement.W, placement.H, 0x10);
        }
        if (!Dragging)
        {
            handles.Radius = radius;
            tool = selected;
            strength = power;
        }
        handles.Frame = frame;
        handles.Target = target;
        if (!Dragging && handles.IsMouseOver) handles.Hover = Nearest(Mouse.GetPosition(handles));
        handles.InvalidateVisual();
    }

    [StructLayout(LayoutKind.Sequential)] private struct Location { public int X, Y; }
    [StructLayout(LayoutKind.Sequential)] private struct Rect { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] private static extern nint GetForegroundWindow();
    [DllImport("user32.dll")] private static extern bool IsWindowVisible(nint h);
    [DllImport("user32.dll")] private static extern bool IsIconic(nint h);
    [DllImport("user32.dll")] private static extern bool IsChild(nint parent, nint child);
    [DllImport("user32.dll")] private static extern bool ClientToScreen(nint h, ref Location point);
    [DllImport("user32.dll")] private static extern bool GetClientRect(nint h, out Rect rect);
    [DllImport("user32.dll")] private static extern bool SetWindowPos(nint h, nint after, int x, int y, int w, int height, uint flags);
}
