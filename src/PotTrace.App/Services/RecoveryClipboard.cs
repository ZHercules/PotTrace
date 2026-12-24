using System.Runtime.InteropServices;

namespace PotTrace.App.Services;

internal static class RecoveryClipboard
{
    private const uint UnicodeText = 13;
    private const uint MoveableZeroed = 0x42;

    // Write the Windows history/sync exclusion first. Never fall back to an unmarked copy.
    internal static Action? Copy(nint owner, string code)
    {
        if (owner == 0 || code.Length == 0) return null;
        uint exclude = RegisterClipboardFormat("ExcludeClipboardContentFromMonitorProcessing");
        if (exclude == 0 || !OpenClipboard(owner)) return null;
        try
        {
            if (!EmptyClipboard() || !Put(exclude, "1") || !Put(UnicodeText, code)) return null;
            uint sequence = GetClipboardSequenceNumber();
            if (sequence == 0)
            {
                EmptyClipboard();
                return null;
            }
            return () => Clear(owner, sequence);
        }
        finally { CloseClipboard(); }
    }

    private static bool Put(uint format, string text)
    {
        nint memory = GlobalAlloc(MoveableZeroed, (nuint)((text.Length + 1) * sizeof(char)));
        if (memory == 0) return false;
        try
        {
            nint destination = GlobalLock(memory);
            if (destination == 0) return false;
            try
            {
                for (int i = 0; i < text.Length; i++)
                    Marshal.WriteInt16(destination, i * sizeof(char), (short)text[i]);
            }
            finally { GlobalUnlock(memory); }
            if (SetClipboardData(format, memory) == 0) return false;
            memory = 0; // Windows owns the allocation after SetClipboardData succeeds.
            return true;
        }
        finally { if (memory != 0) GlobalFree(memory); }
    }

    private static void Clear(nint owner, uint sequence)
    {
        if (!TryClear(owner, sequence)) _ = RetryClearAsync(owner, sequence);
    }

    private static async Task RetryClearAsync(nint owner, uint sequence)
    {
        for (int attempt = 0; attempt < 20; attempt++)
        {
            await Task.Delay(100).ConfigureAwait(false);
            if (TryClear(owner, sequence)) return;
        }
    }

    private static bool TryClear(nint owner, uint sequence)
    {
        // Compare and clear while holding the clipboard open. Never read the next copied item.
        if (!OpenClipboard(0)) return false;
        try
        {
            return GetClipboardSequenceNumber() != sequence || GetClipboardOwner() != owner || EmptyClipboard();
        }
        finally { CloseClipboard(); }
    }

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern uint RegisterClipboardFormat(string format);
    [DllImport("user32.dll")] private static extern bool OpenClipboard(nint window);
    [DllImport("user32.dll")] private static extern bool CloseClipboard();
    [DllImport("user32.dll")] private static extern bool EmptyClipboard();
    [DllImport("user32.dll")] private static extern nint SetClipboardData(uint format, nint memory);
    [DllImport("user32.dll")] private static extern uint GetClipboardSequenceNumber();
    [DllImport("user32.dll")] private static extern nint GetClipboardOwner();
    [DllImport("kernel32.dll")] private static extern nint GlobalAlloc(uint flags, nuint size);
    [DllImport("kernel32.dll")] private static extern nint GlobalLock(nint memory);
    [DllImport("kernel32.dll")] private static extern bool GlobalUnlock(nint memory);
    [DllImport("kernel32.dll")] private static extern nint GlobalFree(nint memory);
}
