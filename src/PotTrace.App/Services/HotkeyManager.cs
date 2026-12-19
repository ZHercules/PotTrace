using System.Runtime.InteropServices;
using System.Windows.Interop;
using System.Windows.Input;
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
        var parts=text.ToUpperInvariant().Split('+',StringSplitOptions.TrimEntries);
        int modifiers=0;
        foreach(var part in parts.SkipLast(1))
        {
            int bit=part switch { "CTRL"=>2, "ALT"=>1, "SHIFT"=>4, "WIN"=>8, _=>0 };
            if(bit==0 || (modifiers&bit)!=0)throw new ArgumentException();
            modifiers|=bit;
        }
        string main=parts[^1];
        int key=main switch
        {
            [char c] when char.IsAsciiLetterOrDigit(c) => c,
            _ when main.StartsWith('F') && int.TryParse(main.AsSpan(1),out int n) &&
                n is >=1 and <=11 && main=="F"+n => 0x6f+n,
            _ => 0
        };
        var result=new Shortcut(modifiers,key);
        if(!result.Valid())throw new ArgumentException();
        return result;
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
    public static string Format(int modifiers,int key)=>string.Join('+',new[]{
        (modifiers&2)!=0?"Ctrl":null,(modifiers&1)!=0?"Alt":null,(modifiers&4)!=0?"Shift":null,
        (modifiers&8)!=0?"Win":null,key is >=0x30 and <=0x39 ? ((char)key).ToString() : ((System.Windows.Forms.Keys)key).ToString()
    }.Where(x=>x is not null));

    [DllImport("user32.dll",SetLastError=true)] private static extern bool RegisterHotKey(IntPtr hwnd,int id,uint modifiers,uint key);
    [DllImport("user32.dll")] private static extern bool UnregisterHotKey(IntPtr hwnd,int id);
}
