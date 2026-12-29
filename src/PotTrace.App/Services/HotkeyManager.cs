using System.Runtime.InteropServices;
using System.Windows.Interop;
using System.Windows.Input;
using PotTrace.BeautyPreview;
using PotTrace.Storage;
using Shortcut=PotTrace.Storage.Shortcut;
using KeyEventArgs=System.Windows.Input.KeyEventArgs;
namespace PotTrace.App.Services;
public sealed class HotkeyManager:IDisposable
{
    private readonly HwndSource source;
    private readonly Action show;
    public bool Registered {get;private set;}
    public HotkeyManager(Action show)
    {
        this.show=show;source=new HwndSource(new HwndSourceParameters("PotTrace Hotkey"){ParentWindow=new IntPtr(-3),WindowStyle=0,Width=0,Height=0});source.AddHook(Hook);
    }
    private int id=1;
    private Shortcut current;

    public bool Register(int modifiers,int key,PrivacyShortcuts? privacy=null)
    {
        var value=new Shortcut(modifiers,key);
        if(!value.Valid() || (privacy ?? new()).Contains(value))return false;
        if(Registered && current==value)return true;
        // Acquire the replacement before releasing the old shortcut.
        int next=id==1 ? 2 : 1;
        if(!RegisterHotKey(source.Handle,next,(uint)modifiers|0x4000,(uint)key))return false;
        if(Registered)UnregisterHotKey(source.Handle,id);
        id=next;
        current=value;
        return Registered=true;
    }

    private IntPtr Hook(IntPtr hwnd,int msg,IntPtr w,IntPtr l,ref bool handled)
    {
        if(msg==0x0312 && Registered && w==id){handled=true;show();}
        return IntPtr.Zero;
    }

    public void Dispose()
    {
        if(Registered)UnregisterHotKey(source.Handle,id);
        source.Dispose();
    }

    public static (int Modifiers,int Key) Parse(string text,PrivacyShortcuts? privacy=null)
    {
        var binding=ParseChord(text);
        if((privacy ?? new()).Contains(binding))throw new ArgumentException(L.T("该快捷键不可用，请换一个。"));
        return (binding.Modifiers,binding.Key);
    }

    public static Shortcut ParseChord(string text)
    {
        var chord=StudioChord.ParseCommon(text);
        return new(chord.Modifiers,chord.Key);
    }

    public static int VirtualKey(KeyEventArgs e) => KeyInterop.VirtualKeyFromKey(e.Key==Key.System?e.SystemKey:e.Key);
    public static bool Matches(KeyEventArgs e,Shortcut value) =>
        VirtualKey(e)==value.Key && (int)Keyboard.Modifiers==value.Modifiers;

    public static bool Available(PrivacyShortcuts keys,PrivacyShortcuts prior)
    {
        foreach(var key in new[]{keys.Entry,keys.Lock,keys.Conceal})
        {
            if(prior.Contains(key))continue;
            if(!Available(key))return false;
        }
        return true;
    }

    internal static bool Available(Shortcut key) =>
        RegisterHotKey(0,0x5043,(uint)key.Modifiers|0x4000,(uint)key.Key) && UnregisterHotKey(0,0x5043);

    public static string Format(Shortcut chord) => Format(chord.Modifiers,chord.Key);
    public static string Format(int modifiers,int key)=>new StudioChord(modifiers,key).ToString();

    [DllImport("user32.dll",SetLastError=true)] private static extern bool RegisterHotKey(IntPtr hwnd,int id,uint modifiers,uint key);
    [DllImport("user32.dll")] private static extern bool UnregisterHotKey(IntPtr hwnd,int id);
}
