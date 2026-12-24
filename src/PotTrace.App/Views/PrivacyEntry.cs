namespace PotTrace.App.Views;

using Microsoft.Win32;
using Shortcut=PotTrace.Storage.Shortcut;
using PotTrace.App.Services;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;

// Use the timestamps of the two input events. A busy UI thread cannot turn a
// short click into a long press and no timer can open a prompt while held.
public sealed class PrivacyEntryGesture
{
    private int? pressed;
    private bool shortcut;

    public void Press(int timestamp) { Cancel(); pressed = timestamp; }
    public void ArmShortcut() { Cancel(); shortcut = true; }
    public void Cancel() { pressed = null; shortcut = false; }

    public bool Release(int timestamp)
    {
        var start = pressed;
        Cancel();
        return start.HasValue && unchecked((uint)(timestamp - start.Value)) >= 3000;
    }

    public bool ReleaseShortcut()
    {
        var result = shortcut;
        Cancel();
        return result;
    }
}

public sealed partial class PrivacyWindow
{
    public static IDisposable AttachEntry(Window host, FrameworkElement badge, Func<bool> enabled, Action invoke)
        => new EntryEvents(host, badge, enabled, () => true, invoke);

    private sealed class EntryEvents : IDisposable
    {
        private readonly Window host;
        private readonly FrameworkElement badge;
        private readonly Func<bool> enabled;
        private readonly Func<bool> useMouse;
        private readonly Action invoke;
        private readonly Func<Shortcut> entry;
        private readonly PrivacyEntryGesture gesture = new();

        internal EntryEvents(Window host, FrameworkElement badge, Func<bool> enabled, Func<bool> useMouse, Action invoke,
            Func<Shortcut>? entry = null)
        {
            this.entry=entry ?? (()=>new(6,'U'));
            this.host = host;
            this.badge = badge;
            this.enabled = enabled;
            this.useMouse = useMouse;
            this.invoke = invoke;
            host.PreviewKeyDown += KeyPressed;
            host.PreviewKeyUp += KeyReleased;
            host.Deactivated += Cancel;
            host.StateChanged += Cancel;
            host.Closed += Closed;
            badge.PreviewMouseLeftButtonDown += Press;
            badge.PreviewMouseLeftButtonUp += Release;
            badge.PreviewMouseMove += Move;
            badge.MouseLeave += Cancel;
            badge.LostMouseCapture += Cancel;
            badge.Unloaded += Cancel;
            SystemEvents.SessionSwitch += Switch;
            SystemEvents.PowerModeChanged += Power;
        }

        private bool Eligible() => host.IsActive && host.IsEnabled && host.IsVisible &&
            host.WindowState != WindowState.Minimized && enabled() &&
            (Mouse.Captured == null || Mouse.Captured == badge) &&
            Keyboard.FocusedElement is not (MenuItem or MenuBase or ComboBox { IsDropDownOpen: true });

        private bool CanUseKeyboard() => Eligible() && Keyboard.FocusedElement is not
            (PasswordBox or TextBoxBase or ComboBox { IsEditable: true });

        private void KeyPressed(object sender, KeyEventArgs e)
        {
            if (e.Key == Key.Escape) { Cancel(sender, e); return; }
            if (!HotkeyManager.Matches(e,entry()) || !CanUseKeyboard()) return;
            if (!e.IsRepeat) gesture.ArmShortcut();
            e.Handled = true;
        }

        private void KeyReleased(object sender, KeyEventArgs e)
        {
            if (HotkeyManager.VirtualKey(e)!=entry().Key || !gesture.ReleaseShortcut() || !CanUseKeyboard()) return;
            e.Handled = true;
            invoke();
        }

        private void Press(object sender, MouseButtonEventArgs e)
        {
            if (!badge.IsVisible || !Eligible() || !useMouse() || !badge.CaptureMouse()) return;
            gesture.Press(e.Timestamp);
            e.Handled = true;
        }

        private bool Inside(MouseEventArgs e) => new Rect(badge.RenderSize).Contains(e.GetPosition(badge));
        private void Move(object sender, MouseEventArgs e)
        {
            if (badge.IsMouseCaptured && !Inside(e)) Cancel(sender, e);
        }

        private void Release(object sender, MouseButtonEventArgs e)
        {
            if (!badge.IsMouseCaptured) return;
            var trigger = gesture.Release(e.Timestamp) && Inside(e) && Eligible() && useMouse();
            badge.ReleaseMouseCapture();
            e.Handled = true;
            if (trigger) invoke();
        }

        private void Cancel(object? sender, EventArgs e)
        {
            gesture.Cancel();
            if (badge.IsMouseCaptured) badge.ReleaseMouseCapture();
        }

        internal void Reset() => Cancel(this, EventArgs.Empty);

        private void Switch(object? sender, SessionSwitchEventArgs e) => host.Dispatcher.InvokeAsync(() => Cancel(sender, e));
        private void Power(object? sender, PowerModeChangedEventArgs e)
        {
            if (e.Mode != PowerModes.StatusChange) host.Dispatcher.InvokeAsync(() => Cancel(sender, e));
        }
        private void Closed(object? sender, EventArgs e) => Dispose();

        public void Dispose()
        {
            Cancel(this, EventArgs.Empty);
            host.PreviewKeyDown -= KeyPressed;
            host.PreviewKeyUp -= KeyReleased;
            host.Deactivated -= Cancel;
            host.StateChanged -= Cancel;
            host.Closed -= Closed;
            badge.PreviewMouseLeftButtonDown -= Press;
            badge.PreviewMouseLeftButtonUp -= Release;
            badge.PreviewMouseMove -= Move;
            badge.MouseLeave -= Cancel;
            badge.LostMouseCapture -= Cancel;
            badge.Unloaded -= Cancel;
            SystemEvents.SessionSwitch -= Switch;
            SystemEvents.PowerModeChanged -= Power;
        }
    }
}
