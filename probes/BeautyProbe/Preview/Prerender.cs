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
    internal static RenderStatus? Read(MemoryMappedViewAccessor view, long command, long now)
    {
        var tick = view.ReadInt64(8);
        // Expire measurements after 150 ms so a stalled producer cannot
        // leave a previous reserve on screen.
        if (command <= 0 || tick <= 0 || tick > now || now - tick >= 150) return null;
        Thread.MemoryBarrier();
        if (view.ReadInt64(0) != command) return null;
        var status = new RenderStatus(view.ReadInt32(16), view.ReadInt32(20), view.ReadInt32(24), view.ReadInt32(28));
        Thread.MemoryBarrier();
        if (tick != view.ReadInt64(8) || status.Mode is < 1 or > 3 ||
            status.ReserveMs < 0 || status.RenderedFrames < 0 || status.AnalysisMs < 0 ||
            (status.ReserveMs == 0 && status.RenderedFrames != 0) ||
            (status.Mode == 1 && (status.AnalysisMs == 0 || status.ReserveMs != 0))) return null;
        return status;
    }

    public string Description()
    {
        if (Mode == 1) return L.F($"仅提前分析 · 分析范围 {AnalysisMs} ms");
        string mode = RenderedFrames == 0 ? L.T("暂无可用成片") :
            Mode == 2 ? L.T("提前渲染中 · 使用播放器已有缓冲") : L.T("提前渲染中 · 同步起播");
        return mode + "\n" + L.F($"连续储备 {ReserveMs} ms · 已渲染 {RenderedFrames} 帧 · 分析范围 {AnalysisMs} ms");
    }
}
