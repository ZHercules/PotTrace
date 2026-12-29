using System.IO;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace PotTrace.BeautyPreview;

// The order of these lists defines the IDs in MakeupProtocol.h. Keep a single
// catalogue for the controls, the file reader and the shared memory validator.
internal sealed record MakeupOptions(string[] Styles, string[] Finishes, uint[] Palette)
{
    internal static readonly MakeupOptions[] Parts =
    [
        new(["透色", "饱和", "咬唇", "渐变", "晕染"],
            ["哑光", "雾面", "丝绒", "缎面", "奶油", "水光", "镜面", "珠光", "闪粉", "金属"],
            [0xB45362, 0xD52236, 0xC44373, 0xE26F57, 0x8B254B]),
        new(["自然裸妆", "匀肤底妆", "柔焦底妆", "高遮盖底妆", "红润修正"],
            ["自然肌", "哑光", "柔雾", "丝绒", "缎面", "水光肌", "奶油肌", "光泽肌", "玻璃肌", "珠光肌"],
            [0xF8DDCC, 0xEBC4A7, 0xC78E6C, 0x9D654A, 0x67402E]),
        new(["苹果肌", "日晒", "斜向提升", "眼下"], ["粉雾", "丝绒", "水润", "珠光"],
            [0xE78189, 0xE78C68, 0xD55966, 0xB75F78, 0xA04F43]),
        new(["全眼晕染", "内浅外深", "眼尾加深", "卧蚕提亮"], ["哑光", "缎面", "珠光", "闪粉", "金属"],
            [0x94635A, 0xC58477, 0xB78954, 0x725272, 0x574F61]),
        new(["鼻梁", "颧骨", "额头", "下巴", "内眼角"], ["柔光", "珠光", "水润", "镜面"],
            [0xFFEBDD, 0xFED9BE, 0xFFE6AB, 0xFEDEEC, 0xE1D8FC]),
        new(["鼻影", "颧骨阴影", "下颌阴影"], ["柔雾", "自然阴影"],
            [0x966958, 0xAE8070, 0x89594A, 0x704D44, 0x554039])
    ];

    internal static MakeupLayer LipPreset(int index)
    {
        var startingPoint = new MakeupLayer(60, Parts[0].Palette[index], 0xE26F57, Strength: 40);
        return index switch
        {
            0 => startingPoint with { Style = 2, Finish = 2 },
            1 => startingPoint with { Style = 1, Finish = 6 },
            2 => startingPoint with { Style = 0, Finish = 7 },
            _ => throw new ArgumentOutOfRangeException(nameof(index))
        };
    }
}

internal readonly record struct MakeupLayer(int Amount, uint Color, uint Second = 0,
    byte Style = 0, byte Finish = 0, byte Strength = 0, byte Flags = 0)
{
    internal bool Valid(int part) => Amount is >= -100 and <= 100 && (Color | Second) <= 0xffffff &&
        Strength <= 100 && Flags <= (part == 0 ? 3 : 0) &&
        Style < MakeupOptions.Parts[part].Styles.Length && Finish < MakeupOptions.Parts[part].Finishes.Length;

    internal static MakeupLayer Initial(int part) => part == 0
        ? MakeupOptions.LipPreset(0) with { Amount = 0 }
        : new(0, MakeupOptions.Parts[part].Palette[part == 1 ? 1 : 0], Strength: 40);
}

internal readonly record struct MakeupLook(MakeupLayer Lip = default, MakeupLayer Foundation = default,
    MakeupLayer Blush = default, MakeupLayer Eye = default, MakeupLayer Highlight = default, MakeupLayer Contour = default)
{
    internal MakeupLayer this[int part] => part switch
    {
        0 => Lip, 1 => Foundation, 2 => Blush, 3 => Eye, 4 => Highlight, 5 => Contour,
        _ => throw new ArgumentOutOfRangeException(nameof(part))
    };

    internal MakeupLook With(int part, MakeupLayer layer) => part switch
    {
        0 => this with { Lip = layer }, 1 => this with { Foundation = layer },
        2 => this with { Blush = layer }, 3 => this with { Eye = layer },
        4 => this with { Highlight = layer }, 5 => this with { Contour = layer },
        _ => throw new ArgumentOutOfRangeException(nameof(part))
    };

    internal bool Valid
    {
        get
        {
            for (int i = 0; i < 6; i++)
                if (!this[i].Valid(i)) return false;
            return true;
        }
    }

    internal int Mask => (Lip.Amount != 0 ? 1 : 0) | (Foundation.Amount != 0 ? 2 : 0) |
        (Blush.Amount != 0 ? 4 : 0) | (Eye.Amount != 0 ? 8 : 0) |
        (Highlight.Amount != 0 ? 16 : 0) | (Contour.Amount != 0 ? 32 : 0);

    // Preserve the user's dormant choices in the editor only. Zero-amount
    // layers never invalidate a reserve when changing a color or a finish.
    internal MakeupLook ActiveLayers()
    {
        var result = this;
        for (int i = 0; i < 6; i++)
            if (this[i].Amount == 0) result = result.With(i, default);
        return result;
    }

    internal ShapeLook ExcludeDuplicates(ShapeLook shape) => shape with
    {
        Lipstick = Lip.Amount == 0 ? shape.Lipstick : 0,
        Blush = Blush.Amount == 0 ? shape.Blush : 0,
        Shadow = Eye.Amount == 0 ? shape.Shadow : 0
    };
}

// Keep the signed classic values for a one-click return to the previous look.
// Once migrated, moving a layer through zero should not revive its old tint.
internal readonly record struct MakeupSettings(MakeupLook Layers, int Lipstick = 0, int Blush = 0,
    int Shadow = 0, int Migrated = 0)
{
    private const int ClassicMask = (1 << 0) | (1 << 2) | (1 << 3);
    internal static readonly MakeupSettings Initial = new(new(MakeupLayer.Initial(0), MakeupLayer.Initial(1),
        MakeupLayer.Initial(2), MakeupLayer.Initial(3), MakeupLayer.Initial(4), MakeupLayer.Initial(5)));

    internal bool Valid => Layers.Valid && Lipstick is >= -100 and <= 100 &&
        Blush is >= -100 and <= 100 && Shadow is >= -100 and <= 100 &&
        (Migrated & ~ClassicMask) == 0 && (Layers.Mask & ClassicMask & ~Migrated) == 0;

    internal MakeupSettings Set(int part, MakeupLayer layer) => this with
    {
        Layers = Layers.With(part, layer),
        Migrated = layer.Amount == 0 ? Migrated : Migrated | ((1 << part) & ClassicMask)
    };

    internal MakeupSettings SetClassic(int part, int amount, bool classicOnly)
    {
        var next = part switch
        {
            0 => this with { Lipstick = amount }, 2 => this with { Blush = amount }, 3 => this with { Shadow = amount },
            _ => throw new ArgumentOutOfRangeException(nameof(part))
        };
        return classicOnly ? next : next with
        {
            Layers = Layers.With(part, Layers[part] with { Amount = 0 }), Migrated = Migrated & ~(1 << part)
        };
    }

    internal MakeupSettings Reset(int part)
    {
        var next = Set(part, MakeupLayer.Initial(part));
        return part is 0 or 2 or 3 ? next.SetClassic(part, 0, false) : next;
    }

    internal ShapeLook ApplyClassic(ShapeLook shape, bool classicOnly)
    {
        int skip = classicOnly ? 0 : Migrated;
        return shape with
        {
            Lipstick = (skip & 1) == 0 ? Lipstick : 0,
            Blush = (skip & 4) == 0 ? Blush : 0,
            Shadow = (skip & 8) == 0 ? Shadow : 0
        };
    }
}

internal sealed class MakeupHistory
{
    private readonly List<MakeupSettings> steps = [MakeupSettings.Initial];
    private int index;
    public MakeupSettings Current { get; private set; } = MakeupSettings.Initial;
    public bool CanUndo => index > 0 || Current != steps[index];
    public bool CanRedo => index + 1 < steps.Count && Current == steps[index];

    public void Update(MakeupSettings settings, bool dragging = false)
    {
        Current = settings;
        if (dragging || settings == steps[index]) return;
        steps.RemoveRange(index + 1, steps.Count - index - 1);
        steps.Add(settings);
        if (steps.Count > 33) steps.RemoveAt(0);
        index = steps.Count - 1;
    }

    public void Move(bool undo)
    {
        Update(Current);
        index = Math.Clamp(index + (undo ? -1 : 1), 0, steps.Count - 1);
        Current = steps[index];
    }
}

// Serialize only the six editable recipes and the classic compatibility
// settings. No Look, edit history, player, media path or tracking fields.
internal sealed class MakeupStore(string root)
{
    internal string PathName { get; } = Path.Combine(root, "studio-makeup-v1.json");
    private sealed record Recipe(int Version, MakeupSettings Settings);
    private static readonly JsonSerializerOptions Options = new()
    {
        RespectRequiredConstructorParameters = true,
        UnmappedMemberHandling = JsonUnmappedMemberHandling.Disallow,
        AllowDuplicateProperties = false
    };

    public MakeupSettings Load()
    {
        if (File.GetAttributes(PathName).HasFlag(FileAttributes.ReparsePoint)) throw new InvalidDataException();
        using var file = new FileStream(PathName, FileMode.Open, FileAccess.Read, FileShare.Read | FileShare.Delete);
        if (file.Length > 8192) throw new InvalidDataException();
        var recipe = JsonSerializer.Deserialize<Recipe>(file, Options);
        return recipe is { Version: 1, Settings.Valid: true } ? recipe.Settings : throw new InvalidDataException();
    }

    public void Save(MakeupSettings settings)
    {
        if (!settings.Valid) throw new InvalidDataException();
        bool exists = File.Exists(PathName);
        if (exists) Load(); // Never overwrite an unknown version or malformed file.
        Directory.CreateDirectory(root);
        string temporary = PathName + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try
        {
            using (var file = new FileStream(temporary, FileMode.CreateNew, FileAccess.Write, FileShare.None))
                JsonSerializer.Serialize(file, new Recipe(1, settings), Options);
            File.Move(temporary, PathName, exists);
        }
        finally { File.Delete(temporary); }
    }
}
