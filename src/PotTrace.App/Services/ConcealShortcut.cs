using System.Runtime.InteropServices;
using System.Windows.Interop;
using System.Windows.Threading;
using Shortcut=PotTrace.Storage.Shortcut;

namespace PotTrace.App.Services;

// Only the foreground protected statistics window owns the chord. Processing
// WM_HOTKEY must not depend on WPF layout, history reads or the ingestion lock.
internal sealed class ConcealShortcut : IDisposable
{
    private sealed record Target(nint Window, Shortcut Key, Action Trigger);
    private volatile Target? active, registered;
    private volatile Dispatcher? worker;
    private DispatcherTimer? focusTimer;
    private volatile bool disposed;
    private readonly Dispatcher ui;
    private const int Id=0x5054, Hotkey=0x0312, NoRepeat=0x4000;

    internal ConcealShortcut(Dispatcher ui)
    {
        this.ui=ui;
        var thread=new Thread(Listen) { IsBackground=true, Name="PotTrace shortcut" };
        thread.SetApartmentState(ApartmentState.STA);
        thread.Start();
    }

    internal void Activate(nint window, Shortcut key, Action trigger)
    {
        if(window==0 || disposed || active is {} prior && prior.Window==window && prior.Key==key)return;
        active=new(window,key,trigger);
        worker?.InvokeAsync(Update,DispatcherPriority.Send);
    }

    internal void Leave(nint window)
    {
        if(active?.Window!=window)return;
        active=null;
        worker?.InvokeAsync(Update,DispatcherPriority.Send);
    }

    private void Listen()
    {
        var dispatcher=Dispatcher.CurrentDispatcher;
        ComponentDispatcher.ThreadFilterMessage+=Message;
        // An unresponsive window may deliver Deactivated late. Recheck
        // foreground ownership independently, including when a dialog opens.
        focusTimer=new DispatcherTimer(DispatcherPriority.Normal,dispatcher) { Interval=TimeSpan.FromMilliseconds(30) };
        focusTimer.Tick+=(_,_)=>Update();
        try
        {
            worker=dispatcher;
            if(disposed)return;
            Update();
            Dispatcher.Run();
        }
        finally
        {
            focusTimer.Stop();
            ComponentDispatcher.ThreadFilterMessage-=Message;
            Release();
            worker=null;
        }
    }

    private Target? attempted;
    private long retryAfter;
    private void Update()
    {
        var target=active;
        focusTimer!.IsEnabled=target!=null;
        if(target!=null && GetForegroundWindow()!=target.Window)target=null;
        // A foreground handoff can race with the previous application
        // unregistering its chord. Keep the in-window path available and
        // retry only while this same protected window still has focus.
        if(ReferenceEquals(target,attempted) &&
            (target==null || registered!=null || Environment.TickCount64<retryAfter))return;
        Release();
        attempted=target;
        if(target==null)return;
        if(RegisterHotKey(0,Id,(uint)(target.Key.Modifiers|NoRepeat),(uint)target.Key.Key))
            registered=target;
        else retryAfter=Environment.TickCount64+250;
    }
    private void Release()
    {
        if(registered!=null)UnregisterHotKey(0,Id);
        registered=null;
    }

    private void Message(ref MSG message,ref bool handled)
    {
        if(message.message!=Hotkey || message.wParam!=Id || message.hwnd!=0)return;
        handled=true;
        var target=registered;
        if(target==null || !ReferenceEquals(target,active) || GetForegroundWindow()!=target.Window ||
           (int)(message.lParam>>16)!=target.Key.Key || ((int)message.lParam&15)!=target.Key.Modifiers)return;
        target.Trigger();
    }

    internal async Task BeforeCaptureAsync(long observed, CancellationToken ct)
    {
        // Let Windows deliver an in-flight chord before accepting fresh data.
        // Base the settling interval on the original player tick, not on the
        // number of queued samples. Older batches pass without a fixed delay.
        var target=active;
        if(target==null)return;
        long age=Environment.TickCount64-observed;
        const int settleMs=32;
        if(age<settleMs)await Task.Delay(settleMs-(int)Math.Max(0,age),ct).ConfigureAwait(false);
        // Drain input ahead of the write. If registration was unavailable,
        // PreviewKeyDown and this checkpoint run on the same UI dispatcher.
        var queue=ReferenceEquals(registered,target) && worker is {} dispatcher ? dispatcher : ui;
        await queue.InvokeAsync(static ()=>{},DispatcherPriority.Background,ct).Task.ConfigureAwait(false);
    }

    public void Dispose()
    {
        disposed=true;
        active=null;
        worker?.BeginInvokeShutdown(DispatcherPriority.Send);
    }

    [DllImport("user32.dll")] private static extern nint GetForegroundWindow();
    [DllImport("user32.dll")] private static extern bool RegisterHotKey(nint window,int id,uint modifiers,uint key);
    [DllImport("user32.dll")] private static extern bool UnregisterHotKey(nint window,int id);
}
