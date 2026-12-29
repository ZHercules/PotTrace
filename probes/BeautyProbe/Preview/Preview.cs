using System.IO;
using System.Text;

namespace PotTrace.BeautyPreview;

internal readonly record struct ShapeLook(int SmallFace, int SmallHead, int Waist, int ThinLeg,
    int LegLength, int BodySmooth, int BodyWhite,
    int Narrow = 0, int Jaw = 0, int Cheek = 0, int ShortFace = 0, int VFace = 0, int Chin = 0,
    int Nose = 0, int Mouth = 0, int Brows = 0, int Ears = 0, int Lipstick = 0, int Blush = 0, int Shadow = 0,
    int SlimBody = 0, int ThinArm = 0, int Neck = 0, int Shoulders = 0, int Bust = 0, int Hips = 0,
    int CenterX = 0, int CenterY = 0, int Radius = 0, int PushX = 0, int PushY = 0, int Expand = 0)
{
    // Wire order matches ShapeSettings in Body.h. The skin and lighting word follows this array.
    public int[] Values => [SmallFace, SmallHead, Waist, ThinLeg, LegLength, BodySmooth, BodyWhite,
        Narrow, Jaw, Cheek, ShortFace, VFace, Chin, Nose, Mouth, Brows, Ears, Lipstick, Blush, Shadow,
        SlimBody, ThinArm, Neck, Shoulders, Bust, Hips, CenterX, CenterY, Radius, PushX, PushY, Expand];
    public bool Manual => PushX != 0 || PushY != 0 || Expand != 0;
}

internal readonly record struct PortraitLight(int Fill, int Temperature, int Diffusion)
{
    public bool Valid => Fill is >= -100 and <= 100 && Temperature is >= -100 and <= 100 &&
                         Diffusion is >= -100 and <= 100;
}

internal readonly record struct Look(int Smooth, int Lift, int Tone, bool Precise = false, int Slim = 0, int Eyes = 0,
    bool Mesh = false, Retouch? Edit = null, ShapeLook Shape = default, bool BodyMesh = false, bool BrushGuide = false,
    PortraitLight Light = default, MakeupLook Makeup = default)
{
    private static readonly string Kernel = Load();
    public static readonly Look Natural = new(20, 8, 0);
    public static readonly Look Clear = new(12, 18, 3);
    public static readonly Look Soft = new(35, 10, 5);
    public static readonly Look CoolPortrait = new(76, 18, 0, true, Light: new(79, -95, 22));
    public static readonly Look WarmPortrait = new(66, 17, 5, true, Light: new(58, 0, 18));
    public static readonly Look StudioPortrait = new(92, 34, -8, true, Light: new(48, -14, 67));

    private bool PrerenderRequested { get; init; }
    public bool Local => Smooth != 0 || Lift != 0 || Tone != 0 || Slim != 0 || Eyes != 0 ||
        Shape != default || Mesh || BodyMesh || Edit != null || Makeup.Mask != 0;
    public bool Original => Edit?.Compare == true || (!Local && Light == default);
    public bool RemovesMakeupFrom(Look previous) => (previous.Makeup.Mask & ~Makeup.Mask) != 0 ||
        previous.Shape.Lipstick != 0 && Shape.Lipstick == 0 ||
        previous.Shape.Blush != 0 && Shape.Blush == 0 ||
        previous.Shape.Shadow != 0 && Shape.Shadow == 0;

    // Mesh overlays and manual edits belong to the currently displayed frame.
    public bool Prerender => PrerenderRequested && Precise && Local && !Original && !Mesh && !BodyMesh && !Shape.Manual && Edit == null;
    public Look WithPrerender(bool enabled) => this with { PrerenderRequested = enabled && Precise };

    private static string Load()
    {
        using var reader = new StreamReader(typeof(Look).Assembly.GetManifestResourceStream("Beauty.hlsl")!);
        return reader.ReadToEnd();
    }

    public string Shader(string neutral)
    {
        if (Precise || Slim != 0 || Eyes != 0 || Mesh || BodyMesh || BrushGuide || Edit != null || Shape != default ||
            Light != default || Makeup != default)
            throw new InvalidOperationException(L.T("精准模式需要独立的面部分区通道"));
        if (Smooth is < -100 or > 100 || Lift is < -100 or > 100 || Tone is < -100 or > 100)
            throw new ArgumentOutOfRangeException(nameof(Look));
        if (this == default) return neutral;
        return FormattableString.Invariant($"""
            // PotTraceBeauty=ps_3_0
            #define POTTRACE_EVR_PREVIEW 1
            static const float smoothing = {Smooth / 100.0:F2};
            static const float lift = {Lift / 100.0:F2};
            static const float warmth = {Tone / 100.0:F2};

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
    private bool resume, committed;
    public bool Cancelled => cancelled;
    public Look Look => look;

    public void BeginAdjustment()
    {
        lock (gate) published?.SetPrerender(false);
    }

    public bool Publish(FacePreview preview)
    {
        // Let an in-flight Present finish with its frozen controls. Wait on
        // the panel worker only, outside the gate so off/compare still win.
        if (!cancelled) preview.WaitForFrame();
        lock (gate)
        {
            if (cancelled) return false;
            // A confirmed final value can start filling the queue without
            // invalidating the same live frame or waiting for another ack.
            if (resume && published == preview && preview.Acknowledged) preview.SetPrerender(true);
            else preview.Set(look);
            published = preview;
            committed = true;
            return true;
        }
    }

    // Only the next command can withdraw the currently visible packet.
    // Cancelling its predecessor must not create a zero-command frame.
    public PreviewCommand Replace(Look next)
    {
        lock (gate)
        {
            cancelled = true;
            var replacement = new PreviewCommand(next)
            {
                published = published,
                // An inherited packet may still show an earlier look if
                // this command was itself replaced before publication.
                resume = committed && next.Prerender && look == next.WithPrerender(false)
            };
            published = null;
            return replacement;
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
    private long due, settleAt;
    private bool handoff;

    public PreviewCommand? Command { get; private set; }
    public bool Adjusting => settleAt != 0;

    public bool RetainingAnalysis { get; private set; }

    private PreviewCommand Handoff(PreviewCommand current, Look replacement)
    {
        // Block the old Apply immediately. The replacement owns the visible
        // packet even if compare/off arrives before the next dispatcher tick.
        handoff = true;
        return Command = current.Replace(replacement);
    }

    public void Adjust(Look? value, long now, bool retainAnalysis = false)
    {
        if (value == desired) return;
        if (value is not { Original: false } next || Command is not { Cancelled: false } current ||
            current.Look.Precise != next.Precise || current.Look.Edit != next.Edit ||
            current.Look.Mesh != next.Mesh || current.Look.BodyMesh != next.BodyMesh)
        {
            Set(value);
            return;
        }

        // Only PotPlayer's automatic D3D11 path can recompose a verified
        // observation. Other renderers still switch to live for a gesture.
        bool keep = retainAnalysis && next.Prerender && current.Look.Prerender;
        if (next.RemovesMakeupFrom(current.Look)) current = Handoff(current, next);
        if (!Adjusting || RetainingAnalysis != keep)
        {
            if (!keep)
            {
                current.BeginAdjustment();
                sent = sent?.WithPrerender(false);
            }
            RetainingAnalysis = keep;
            due = now;
        }
        desired = next;
        settleAt = now + 150;
    }

    public void Set(Look? value, bool retainAnalysis = false)
    {
        settleAt = 0;
        RetainingAnalysis = false;
        desired = value;
        if (Command is not {} command || value == sent) return;
        if (value is { Original: false } remaining && remaining.Precise == command.Look.Precise &&
            remaining.Edit == command.Look.Edit && (handoff || remaining.RemovesMakeupFrom(command.Look)))
        {
            Handoff(command, remaining);
            return;
        }
        // A preset or group reset can leave another effect active.
        // Replace the packet atomically just like a retained slider edit.
        // Original, compare, manual edits and disabling pre-render opt out.
        if (retainAnalysis && command.Look.Prerender && value is { Prerender: true }) return;
        // A mesh toggle changes only the overlay. Keep the in-flight frame
        // valid until Take hands the packet to its replacement. Compare, off
        // and edits still withdraw the packet immediately.
        if (value is { Precise: true, Original: false, Edit: null } overlay &&
            (command.Look with { Mesh = overlay.Mesh, BodyMesh = overlay.BodyMesh }) == overlay)
            return;
        // Retire outstanding future frames and manual edits as soon as their
        // values change. Basic sliders still use the normal coalescing interval.
        if (value is not {} next || next.Original || next.Prerender || command.Look.Prerender ||
            next.Precise != command.Look.Precise || next.Edit != command.Look.Edit ||
            next.Mesh != command.Look.Mesh || next.BodyMesh != command.Look.BodyMesh)
            command.Cancel();
    }

    public bool Take(long now, out Look? next, bool force = false, bool retry = false, bool holding = false)
    {
        if (Adjusting && holding) settleAt = now + 150;
        else if (now >= settleAt) settleAt = 0;
        if (!Adjusting) RetainingAnalysis = false;
        next = Adjusting && !RetainingAnalysis ? desired?.WithPrerender(false) : desired;
        bool replay = retry && desired.HasValue;
        if (!replay && !handoff && Command?.Cancelled != true && (next == sent || (!force && now < due))) return false;
        if (!replay && next is {} replacement && Command is { Cancelled: false } current)
        {
            if (!handoff || current.Look != replacement) Command = current.Replace(replacement);
        }
        else
        {
            Command?.Cancel();
            Command = next is {} look ? new PreviewCommand(look) : null;
        }
        handoff = false;
        sent = next;
        due = now + (Adjusting ? 25 : 200);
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
