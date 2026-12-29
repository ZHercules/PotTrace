using System.IO;
using System.IO.MemoryMappedFiles;

namespace PotTrace.BeautyPreview;

// Studio owns this per-installation preference. Playback never consults the
// statistics policy or the old setting for opening a second media stream.
internal sealed class PrerenderPreference(string root)
{
    private readonly string path = Path.Combine(root, "studio-prerender-v1.txt");

    public bool Load()
    {
        try
        {
            if (File.GetAttributes(path).HasFlag(FileAttributes.ReparsePoint)) return false;
            using var file = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read | FileShare.Delete);
            return file.Length == 1 && file.ReadByte() == '1';
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return false; }
    }

    public void Save(bool enabled)
    {
        Directory.CreateDirectory(root);
        var staging = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try
        {
            using (var file = new FileStream(staging, FileMode.CreateNew, FileAccess.Write, FileShare.None))
                file.WriteByte(enabled ? (byte)'1' : (byte)'0');
            File.Move(staging, path, true);
        }
        finally { File.Delete(staging); }
    }
}

// FaceChannel.h appends a read-only aggregate after the worker's receipt.
// A zero timestamp denotes an unavailable adapter or an update in progress.
internal readonly record struct RenderStatus(int Mode, int ReserveMs, int RenderedFrames, int AnalysisMs)
{
    internal const int Size = 32;
    internal static RenderStatus? Read(MemoryMappedViewAccessor view, long command, long now, long resumed = 0)
    {
        var tick = view.ReadInt64(8);
        if (command <= 0 || tick <= resumed || tick > now) return null;
        Thread.MemoryBarrier();
        if (view.ReadInt64(0) != command) return null;
        var status = new RenderStatus(view.ReadInt32(16), view.ReadInt32(20), view.ReadInt32(24), view.ReadInt32(28));
        Thread.MemoryBarrier();
        if (tick != view.ReadInt64(8)) return null;
        // Mode 4 is a presentation-format rejection, not a measurement.
        // It is valid only during PotReserve.h's 1.5 s retry delay.
        if (status.Mode == 4)
            return now - tick < 1500 && status is { ReserveMs: 0, RenderedFrames: 0, AnalysisMs: 0 } ? status : null;
        if (now - tick >= 150 || status.Mode is < 1 or > 3 ||
            status.ReserveMs < 0 || status.RenderedFrames < 0 || status.AnalysisMs < 0 ||
            (status.ReserveMs == 0 && status.RenderedFrames != 0) ||
            (status.Mode == 1 && (status.AnalysisMs == 0 || status.ReserveMs != 0))) return null;
        return status;
    }
}

internal readonly record struct PrerenderSample(RenderStatus? Status, int Views, int Missed);
internal enum PrerenderPhase { Inactive, Paused, Buffering, Ready, Analysis, Realtime, Slow, Unsupported }

internal sealed class PrerenderMonitor
{
    private PreviewCommand? active;
    private long started, window;
    private int views, missed, slowWindows;

    public void Reset() => active = null;

    public PrerenderPhase Observe(PreviewCommand command, bool paused, PrerenderSample sample, long now)
    {
        // Never carry a queue or deadline history across a pause, edit or recovery.
        if (paused) { Reset(); return PrerenderPhase.Paused; }
        if (sample.Status is { } status)
        {
            if (status.Mode == 4) { Reset(); return PrerenderPhase.Unsupported; }
            if (status.Mode == 1) { Reset(); return PrerenderPhase.Analysis; }
            if (status.RenderedFrames > 0) { Reset(); return PrerenderPhase.Ready; }
        }

        if (active != command || sample.Views < views || sample.Missed < missed)
        {
            active = command;
            started = window = now;
            views = sample.Views;
            missed = sample.Missed;
            slowWindows = 0;
        }
        // No reserve alone can mean a seek, a scene with no subject, or an
        // unavailable decoder feed. Only sustained missed deadlines imply load.
        if (now - window >= 500)
        {
            long frames = sample.Views - views, late = sample.Missed - missed;
            slowWindows = now - window <= 1000 && frames >= 4 && late >= 3 && late * 4 >= frames
                ? Math.Min(2, slowWindows + 1) : 0;
            window = now;
            views = sample.Views;
            missed = sample.Missed;
        }
        if (slowWindows == 2) return PrerenderPhase.Slow;
        return now - started < 2000 ? PrerenderPhase.Buffering : PrerenderPhase.Realtime;
    }
}
