using System.IO.MemoryMappedFiles;
using System.Runtime.InteropServices;

namespace PotTrace.BeautyPreview;

// The player can still be displaying a submitted frame when settings are
// cleared. Only the panel's background task waits for the first successful
// unadjusted Present and then the compositor. No sleep in the video path.
internal static class OriginalReceipt
{
    [DllImport("dwmapi.dll", ExactSpelling = true)]
    internal static extern int DwmFlush();

    internal static bool Wait(MemoryMappedViewAccessor view, int revision, nint surface, Func<bool> bound,
        Action redraw, Func<int> flush, int timeout = 250)
    {
        view.Write(32, 0L);
        view.Write(15800, 0L);
        view.Write(8, 0L);
        bool Current() => view.ReadInt64(32) == 0 && view.ReadInt64(8) == 0 &&
            view.ReadInt64(24) == surface.ToInt64() && view.ReadInt32(128) == revision && bound();
        if (revision is <= 0 or >= (1 << 27) || surface == 0 || !Current()) return false;
        // Positive ack values belong to effect updates. A fresh negative
        // cookie separates concurrent Present callbacks and reopened panels.
        var cookie = -Random.Shared.Next((1 << 27) + 1, int.MaxValue);
        Thread.MemoryBarrier();
        view.Write(84, cookie);
        redraw();
        var deadline = Environment.TickCount64 + timeout;
        while (Current())
        {
            if (view.ReadInt32(84) == -revision)
                return flush() == 0 && Current() && view.ReadInt32(84) == -revision;
            if (Environment.TickCount64 >= deadline) break;
            Thread.Sleep(2);
        }
        return false;
    }
}
