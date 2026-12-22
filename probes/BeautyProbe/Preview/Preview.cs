using System.IO;
using System.Text;

namespace PotTrace.BeautyPreview;

internal readonly record struct ShapeLook(int SmallFace, int SmallHead, int Waist, int ThinLeg,
    int LegLength, int BodySmooth, int BodyWhite)
{
    public int[] Values => [SmallFace, SmallHead, Waist, ThinLeg, LegLength, BodySmooth, BodyWhite];
}

internal readonly record struct Look(int Smooth, int Lift, int Tone, bool Precise = false, int Slim = 0, int Eyes = 0,
    bool Mesh = false, Retouch? Edit = null, ShapeLook Shape = default)
{
    private static readonly string Kernel = Load();

    private static string Load()
    {
        using var reader = new StreamReader(typeof(Look).Assembly.GetManifestResourceStream("Beauty.hlsl")!);
        return reader.ReadToEnd();
    }

    public string Shader(string neutral)
    {
        if (Precise || Slim != 0 || Eyes != 0 || Mesh || Edit != null || Shape != default)
            throw new InvalidOperationException(L.T("精准模式需要独立的面部分区通道"));
        if (Smooth is < 0 or > 100 || Lift is < 0 or > 100 || Tone is < -50 or > 50)
            throw new ArgumentOutOfRangeException(nameof(Look));
        if (this == default) return neutral;
        return FormattableString.Invariant($"""
            // PotTraceBeauty=ps_3_0
            #define POTTRACE_EVR_PREVIEW 1
            static const float smoothing = {Smooth / 100.0:F2};
            static const float lift = {Lift / 100.0:F2};
            static const float warmth = {Tone / 50.0:F2};

            """) + Kernel;
    }
}

// Single writer on the dispatcher. An absent look removes the test shaders.
// A zero look keeps the pass loaded for momentary original comparison.
internal sealed class PreviewQueue
{
    private Look? desired, sent;
    private long due;

    public void Set(Look? value) => desired = value;

    public bool Take(long now, out Look? next, bool force = false, bool retry = false)
    {
        next = desired;
        bool replay = retry && desired.HasValue;
        if (!replay && (desired == sent || (!force && now < due))) return false;
        sent = desired;
        due = now + 200;
        return true;
    }
}

internal readonly record struct PreviewTarget(int Token, nint Surface)
{
    // The adapter clears bound when it withdraws permission, even if the
    // same signed movie token subsequently becomes visible again.
    public bool Matches(int active, int bound, nint surface) =>
        Token > 0 && bound == Token && Math.Abs((long)active) == Token && Surface == surface;
}

internal sealed class FrameUnavailableException(string message) : InvalidOperationException(message);

internal sealed class PreviewRecovery
{
    private long? since;
    private long next;
    public bool Active => since.HasValue;
    public long Deadline => since is {} start ? start + 1500 : long.MaxValue;
    public bool ShowProgress(long now) => now - since >= 500;
    public bool Due(long now) => Active && now >= next;
    public bool Expired(long now) => Active && now >= Deadline;
    public void Clear() => since = null;

    public void Wait(long now)
    {
        since ??= now;
        next = now + (now - since < 100 ? 50 : 100);
    }
}

internal static class Redraw
{
    public static void Batch(Action freeze, Action update, Action resume, Action repaint)
    {
        try
        {
            // A timeout does not prove that the other thread ignored the message.
            freeze();
            update();
        }
        finally
        {
            resume();
            repaint();
        }
    }
}

internal sealed class OwnedShader
{
    private readonly string path, neutral;
    private string last;

    public OwnedShader(string path, string neutral)
    {
        this.path = path;
        this.neutral = last = neutral;
    }

    public void Write(Look value) => Replace(value.Shader(neutral));
    public void Restore() => Replace(neutral);

    private void Replace(string next)
    {
        if (File.GetAttributes(path).HasFlag(FileAttributes.ReparsePoint) ||
            !File.ReadAllBytes(path).AsSpan().SequenceEqual(Encoding.ASCII.GetBytes(last)))
            throw new InvalidOperationException(L.T("测试着色器已被外部修改"));
        if (last == next) return;
        var temp = Path.Combine(Path.GetDirectoryName(path)!, Path.GetRandomFileName());
        using (var file = new FileStream(temp, FileMode.CreateNew, FileAccess.Write))
            file.Write(Encoding.ASCII.GetBytes(next));
        try
        {
            File.Replace(temp, path, null);
            last = next;
        }
        finally { File.Delete(temp); }
    }
}
