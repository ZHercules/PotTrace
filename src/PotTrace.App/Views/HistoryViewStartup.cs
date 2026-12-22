namespace PotTrace.App.Views;

using System.Windows.Controls;
using System.Windows.Threading;

// The first visual connects to WPF's compositor synchronously. Let WPF initialize
// shared control metadata and system templates during that wait. Never move a
// visual between dispatchers, start a message loop or access application data.
internal static class HistoryViewStartup
{
    private static int started;

    internal static void Begin()
    {
        if (Interlocked.Exchange(ref started, 1) != 0) return;
        var thread = new Thread(Prepare) { IsBackground = true, Name = "History controls" };
        thread.SetApartmentState(ApartmentState.STA);
        thread.UnsafeStart(); // Do not inherit the caller’s execution context.
    }

    private static void Prepare()
    {
        var dispatcher = Dispatcher.CurrentDispatcher;
        try
        {
            // Avoid resolving implicit application styles from this dispatcher.
            foreach (var control in new Control[]
            {
                new DataGrid(), new TextBox(), new Button(), new CheckBox(), new ScrollViewer(),
                new DataGridRow(), new DataGridCell(), new System.Windows.Controls.Primitives.DataGridColumnHeader()
            })
            {
                control.BeginInit();
                control.Style = null;
                control.EndInit();
            }
        }
        catch (Exception ex) when (ex is InvalidOperationException or System.Runtime.InteropServices.COMException)
        {
            // Optional initialization. The UI thread can load the system style itself.
        }
        finally { dispatcher.InvokeShutdown(); }
    }
}
