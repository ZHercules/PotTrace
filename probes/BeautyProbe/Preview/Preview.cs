using System.IO;
using System.Text;

namespace PotTrace.BeautyPreview;

internal readonly record struct ShapeLook(int SmallFace, int SmallHead, int Waist, int ThinLeg,
    int LegLength, int BodySmooth, int BodyWhite)
{
    public int[] Values => [SmallFace, SmallHead, Waist, ThinLeg, LegLength, BodySmooth, BodyWhite];
}

internal readonly record struct Look(int Smooth, int Lift, int Tone, bool Precise = false, int Slim = 0, int Eyes = 0,
    bool Mesh = false, Retouch? Edit = null, ShapeLook Shape = default, bool BodyMesh = false)
{
    private static readonly string Kernel = Load();
    public static readonly Look Natural = new(20, 8, 0);
    public static readonly Look Clear = new(12, 18, 3);
    public static readonly Look Soft = new(35, 10, 5);

    private bool PrerenderRequested { get; init; }
    public bool Original => Edit?.Compare == true || (Smooth == 0 && Lift == 0 && Tone == 0 &&
        Slim == 0 && Eyes == 0 && Shape == default && !Mesh && !BodyMesh && Edit == null);

    // Mesh overlays and manual edits belong to the currently displayed frame.
    public bool Prerender => PrerenderRequested && Precise && !Original && !Mesh && !BodyMesh && Edit == null;
    public Look WithPrerender(bool enabled) => this with { PrerenderRequested = enabled && Precise };

    private static string Load()
    {
        using var reader = new StreamReader(typeof(Look).Assembly.GetManifestResourceStream("Beauty.hlsl")!);
        return reader.ReadToEnd();
    }

    public string Shader(string neutral)
    {
        if (Precise || Slim != 0 || Eyes != 0 || Mesh || BodyMesh || Edit != null || Shape != default)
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

// Cancel on the dispatcher without waiting for model startup or the native
// acknowledgement. Only publication of the short control packet is serialized.
internal sealed class PreviewCommand(Look look)
{
    private readonly object gate = new();
    private FacePreview? published;
    private volatile bool cancelled;
    public bool Cancelled => cancelled;
    public Look Look => look;

    public bool Publish(FacePreview preview)
    {
        lock (gate)
        {
            if (cancelled) return false;
            preview.Set(look);
            published = preview;
            return true;
        }
    }

    public void Cancel()
    {
        lock (gate)
        {
            cancelled = true;
            published?.Withdraw();
            published = null;
        }
    }
}

// Single writer on the dispatcher. An absent look removes the test shaders.
// A zero look keeps the pass loaded for momentary original comparison.
internal sealed class PreviewQueue
{
    private Look? desired, sent;
    private long due;

    public PreviewCommand? Command { get; private set; }

    public void Set(Look? value)
    {
        desired = value;
        if (Command is not {} command || value == sent) return;
        // Retire outstanding future frames and manual edits as soon as their
        // values change. Basic sliders still use the normal coalescing interval.
        if (value is not {} next || next.Original || next.Prerender || command.Look.Prerender ||
            next.Precise != command.Look.Precise || next.Edit != command.Look.Edit ||
            next.Mesh != command.Look.Mesh || next.BodyMesh != command.Look.BodyMesh)
            command.Cancel();
    }

    public bool Take(long now, out Look? next, bool force = false, bool retry = false)
    {
        next = desired;
        bool replay = retry && desired.HasValue;
        if (!replay && Command?.Cancelled != true && (desired == sent || (!force && now < due))) return false;
        Command?.Cancel();
        Command = next is {} look ? new PreviewCommand(look) : null;
        sent = desired;
        due = now + 200;
        return true;
    }
}

internal readonly record struct PreviewTarget(int Token, nint Surface)
{
    // The adapter clears the binding when a movie or surface changes.
    public bool Matches(int active, int bound, nint surface) =>
        Token > 0 && bound == Token && Math.Abs((long)active) == Token && Surface == surface;
}

// Only the PotPlayer bridge advertises its first callback batch (-1).
// Pending is never a usable token. The first confirmed film is 1 or -1.
internal readonly record struct InitialPlayback(nint Surface)
{
    public static bool CanWait(int active, int bound, int first) =>
        first == -1 && bound == 0 && active is -1 or 0 or 1;

    public bool Matches(int active, int bound, int first, nint surface) =>
        Surface != 0 && Surface == surface && CanWait(active, bound, first);
}

internal sealed class FrameUnavailableException(string message, bool initial = false, bool waitingForCallback = false)
    : InvalidOperationException(message)
{
    public bool Initial => initial;
    public bool WaitingForCallback => waitingForCallback;
}

internal sealed class PreviewRecovery
{
    private long? since;
    private long next;
    private bool initialPlayback;
    private long lastPlaying;
    public bool Active => since.HasValue;
    public long Deadline { get; private set; } = long.MaxValue;
    public bool ShowProgress(long now) => now - since >= 500;
    public bool Due(long now) => Active && now >= next;
    public bool Expired(long now) => Active && now >= Deadline;
    public void Clear()
    {
        since = null;
        Deadline = long.MaxValue;
    }

    public void Wait(long now, bool initial = false, bool waitingForCallback = false)
    {
        if (since is not {} start || initialPlayback != initial)
        {
            since = start = now;
            lastPlaying = now;
        }
        initialPlayback = initial;
        if (!initial) Deadline = start + 1500;
        else if (waitingForCallback)
        {
            lastPlaying = now;
            Deadline = start + 12000;
        }
        else
        {
            // A transient query timeout or minimize after 6 s must not
            // retroactively expire the request. Only a verified playing
            // child can refresh this grace. Unavailable polls cannot.
            Deadline = Math.Min(start + 12000, Math.Max(start + 6000, lastPlaying + 1500));
        }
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
