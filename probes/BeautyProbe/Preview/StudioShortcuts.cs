using System.IO;
using System.Text.Json;

namespace PotTrace.BeautyPreview;

// Keep the original WM_HOTKEY identifiers stable, even when the keys change.
internal enum PreviewAction { None, Restore, Undo, Redo, Panel = 'M', Toggle = 'B', Original = 'O' }

// The Win32 MOD_* flags are also the WPF ModifierKeys values.
internal readonly record struct StudioChord(int Modifiers, int Key)
{
    public static StudioChord Parse(string? text)
    {
        var chord = ParseCommon(text);
        // Only Studio reserves the legacy statistics shortcut.
        if (chord is (7, 'B')) throw new ArgumentException(L.T("该快捷键不可用，请换一个。"));
        return chord;
    }

    internal static StudioChord ParseCommon(string? text)
    {
        static ArgumentException Invalid() => new(L.T("请用 Ctrl、Alt、Shift 或 Win 搭配 A–Z、0–9 或 F1–F11，例如 Ctrl+Alt+M。"));
        if (string.IsNullOrWhiteSpace(text)) throw Invalid();
        var parts = text.ToUpperInvariant().Split('+', StringSplitOptions.TrimEntries);
        if (parts.Length < 2) throw Invalid();
        int modifiers = 0;
        foreach (var part in parts.SkipLast(1))
        {
            int flag = part switch { "CTRL" => 2, "ALT" => 1, "SHIFT" => 4, "WIN" => 8, _ => throw Invalid() };
            if ((modifiers & flag) != 0) throw Invalid();
            modifiers |= flag;
        }
        int key = parts[^1] switch
        {
            [>= 'A' and <= 'Z' or >= '0' and <= '9'] => parts[^1][0],
            ['F', >= '1' and <= '9'] => 0x70 + parts[^1][1] - '1',
            "F10" => 0x79,
            "F11" => 0x7a,
            _ => throw Invalid()
        };
        if ((modifiers, key) is (1, 0x73) or (8, 'L'))
            throw new ArgumentException(L.T("该快捷键不可用，请换一个。"));
        return new(modifiers, key);
    }

    public bool IsDown(Func<int, bool> down) => down(Key) &&
        ((Modifiers & 1) == 0 || down(0x12)) &&
        ((Modifiers & 2) == 0 || down(0x11)) &&
        ((Modifiers & 4) == 0 || down(0x10)) &&
        ((Modifiers & 8) == 0 || down(0x5b) || down(0x5c));

    public override string ToString() =>
        ((Modifiers & 2) != 0 ? "Ctrl+" : "") + ((Modifiers & 1) != 0 ? "Alt+" : "") +
        ((Modifiers & 4) != 0 ? "Shift+" : "") + ((Modifiers & 8) != 0 ? "Win+" : "") +
        (Key >= 0x70 ? $"F{Key - 0x70 + 1}" : ((char)Key).ToString());

    public string Caption => ToString().Replace("+", " + ");
}

internal sealed record StudioShortcuts(StudioChord Panel, StudioChord Toggle, StudioChord Original,
    StudioChord Undo, StudioChord Redo)
{
    public static StudioShortcuts Defaults { get; } = new(new(3, 'M'), new(3, 'B'), new(3, 'O'), new(2, 'Z'), new(2, 'Y'));

    public static StudioShortcuts Parse(string? panel, string? toggle, string? original, string? undo, string? redo)
    {
        var keys = new StudioShortcuts(StudioChord.Parse(panel), StudioChord.Parse(toggle), StudioChord.Parse(original),
            StudioChord.Parse(undo), StudioChord.Parse(redo));
        var seen = new HashSet<StudioChord>();
        foreach (var chord in keys.All)
            if (!seen.Add(chord)) throw new ArgumentException(L.F($"快捷键 {chord} 重复，请为每项设置不同的组合。"));
        return keys;
    }

    private StudioChord[] All => [Panel, Toggle, Original, Undo, Redo];

    // The global shortcut is saved while Studio is in the background and
    // has released its keys. Account for the fallback it will need on return.
    public bool ConflictsWithStatistics(StudioChord candidate, Func<StudioChord, bool> available)
    {
        if (All.Contains(candidate)) return true;
        if (candidate.Modifiers != 7) return false;
        var primary = candidate with { Modifiers = 3 };
        return ((primary == Panel && Panel == Defaults.Panel) ||
                (primary == Original && Original == Defaults.Original)) && !available(primary);
    }

    public void ValidateChange(StudioShortcuts previous, StudioChord statistics,
        IReadOnlyDictionary<PreviewAction, StudioChord> active, Func<PreviewAction, StudioChord, bool> checkLocal)
    {
        if (All.Contains(statistics))
            throw new ArgumentException(L.F($"{statistics} 已用于播放统计，请换一个快捷键。"));
        // An unchanged, busy binding should not prevent editing another action.
        void Check(PreviewAction action, StudioChord key, StudioChord old)
        {
            if (key == old) return;
            bool available = action is PreviewAction.Undo or PreviewAction.Redo
                ? checkLocal(action, key) : active.ContainsKey(action);
            if (!available) throw new ArgumentException(L.F($"{key} 已被占用，请换一个快捷键。"));
        }
        Check(PreviewAction.Panel, Panel, previous.Panel);
        Check(PreviewAction.Toggle, Toggle, previous.Toggle);
        Check(PreviewAction.Original, Original, previous.Original);
        Check(PreviewAction.Undo, Undo, previous.Undo);
        Check(PreviewAction.Redo, Redo, previous.Redo);
    }

    public PreviewAction EditAction(int modifiers, int key)
    {
        var chord = new StudioChord(modifiers, key);
        return chord == Undo ? PreviewAction.Undo : chord == Redo ? PreviewAction.Redo : PreviewAction.None;
    }

    public Dictionary<PreviewAction, StudioChord> Register(StudioChord statistics, Func<PreviewAction, StudioChord, bool> register)
    {
        var active = new Dictionary<PreviewAction, StudioChord>();
        void Bind(PreviewAction action, StudioChord chord, bool allowShift)
        {
            if (chord != statistics && register(action, chord)) active.Add(action, chord);
            else if (allowShift)
            {
                var alternate = chord with { Modifiers = 7 };
                if (alternate != statistics && !All.Contains(alternate) && register(action, alternate))
                    active.Add(action, alternate);
            }
        }
        Bind(PreviewAction.Panel, Panel, Panel == Defaults.Panel);
        Bind(PreviewAction.Toggle, Toggle, false);
        Bind(PreviewAction.Original, Original, Original == Defaults.Original);
        return active;
    }

    public string Hint(IReadOnlyDictionary<PreviewAction, StudioChord> active, StudioChord statistics)
    {
        string Key(PreviewAction action) => active.TryGetValue(action, out var key) ? key.Caption : L.T("已被占用");
        string Local(StudioChord key) => key == statistics ? L.T("已被占用") : key.Caption;
        return L.F($"显示 / 隐藏面板　{Key(PreviewAction.Panel)}\n开启 / 关闭美颜　{Key(PreviewAction.Toggle)}\n按住查看原画　　{Key(PreviewAction.Original)}") +
            "\n" + L.F($"面板内撤销　{Local(Undo)}\n面板内重做　{Local(Redo)}");
    }
}

// The statistics process owns settings.json. Studio writes only this sibling file.
internal sealed class StudioShortcutStore(string settingsPath, bool mpv)
{
    public string FilePath { get; } = Path.Combine(Path.GetDirectoryName(settingsPath)!, "studio-shortcuts.json");

    private static FileStream Open(string path) =>
        new(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);

    public StudioChord Statistics()
    {
        var fallback = new StudioChord(3, mpv ? 'P' : 'H');
        try
        {
            using var stream = Open(settingsPath);
            using var json = JsonDocument.Parse(stream);
            var value = json.RootElement;
            return new(value.TryGetProperty("HotKeyModifiers", out var modifiers) ? modifiers.GetInt32() : fallback.Modifiers,
                value.TryGetProperty("HotKey", out var key) ? key.GetInt32() : fallback.Key);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or JsonException or InvalidOperationException or FormatException)
        { return fallback; }
    }

    public StudioShortcuts Load()
    {
        try
        {
            using var stream = Open(FilePath);
            var values = JsonSerializer.Deserialize<Dictionary<string, string>>(stream);
            if (values != null)
                return StudioShortcuts.Parse(values.GetValueOrDefault("Panel"), values.GetValueOrDefault("Toggle"),
                    values.GetValueOrDefault("Original"), values.GetValueOrDefault("Undo"), values.GetValueOrDefault("Redo"));
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or JsonException or ArgumentException) { }
        return StudioShortcuts.Defaults;
    }

    public void Save(StudioShortcuts keys)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(FilePath)!);
        string temporary = FilePath + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try
        {
            using (var file = new FileStream(temporary, FileMode.CreateNew, FileAccess.Write, FileShare.None))
            {
                JsonSerializer.Serialize(file, new
                {
                    Panel = keys.Panel.ToString(), Toggle = keys.Toggle.ToString(), Original = keys.Original.ToString(),
                    Undo = keys.Undo.ToString(), Redo = keys.Redo.ToString()
                });
                file.Flush(true);
            }
            File.Move(temporary, FilePath, true);
        }
        finally { File.Delete(temporary); }
    }
}
