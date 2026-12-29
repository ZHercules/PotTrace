using System.Buffers.Binary;
using System.IO;
using System.IO.MemoryMappedFiles;

namespace PotTrace.BeautyPreview;

internal sealed class MakeupUnavailableException : InvalidOperationException;

// This view deliberately stops before the worker's frozen job and texture data.
// Face8 owns the command and the lifetime of both sets of control snapshots.
internal sealed class MakeupChannel : IDisposable
{
    private const int Magic = 0x31554D50, Controls = 256, Current = 32, Prior = 144, Packet = 112;
    private readonly MemoryMappedFile memory;
    private readonly MemoryMappedViewAccessor view;
    private readonly byte[] body = new byte[Packet - 4];

    private MakeupChannel(string name)
    {
        memory = MemoryMappedFile.CreateNew(name + ".Makeup1", 3 * 1024 * 1024);
        try
        {
            view = memory.CreateViewAccessor(0, Controls);
            view.Write(4, 1);
            view.Write(8, Controls);
            view.Write(12, Environment.ProcessId);
            Thread.MemoryBarrier();
            view.Write(0, Magic);
        }
        catch { memory.Dispose(); throw; }
    }

    public static MakeupChannel? TryCreate(string faceName)
    {
        try { return new(faceName); }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException) { return null; }
    }

    public bool WorkerReady(int pid) => pid > 0 && view.ReadInt32(0) == Magic &&
        view.ReadInt32(4) == 1 && view.ReadInt32(8) == Controls && view.ReadInt32(12) == Environment.ProcessId &&
        view.ReadInt32(16) == pid && view.ReadInt32(24) == 0;
    public bool Skipped(int revision) => revision > 0 && view.ReadInt32(28) == revision;
    public bool Active(int revision) => revision > 0 && view.ReadInt32(Current) == revision &&
        view.ReadInt32(Current + 4) != 0;

    public bool RendererReady(int pid) => WorkerReady(pid) && view.ReadInt32(20) == 1;

    public void Publish(MakeupLook look, int revision)
    {
        if (!look.Valid || revision is <= 0 or >= (1 << 22))
            throw new ArgumentOutOfRangeException(nameof(look));
        int previous = view.ReadInt32(Current);
        if (previous > 0)
        {
            view.ReadArray(Current + 4, body, 0, body.Length);
            Write(Prior, previous);
        }
        Array.Clear(body);
        BinaryPrimitives.WriteInt32LittleEndian(body, look.Mask);
        for (int i = 0; i < 6; i++)
        {
            var layer = look[i];
            if (layer.Amount == 0) continue;
            var bytes = body.AsSpan(12 + i * 16, 16);
            BinaryPrimitives.WriteInt32LittleEndian(bytes, layer.Amount);
            BinaryPrimitives.WriteUInt32LittleEndian(bytes[4..], layer.Color);
            BinaryPrimitives.WriteUInt32LittleEndian(bytes[8..], layer.Second);
            bytes[12] = layer.Style;
            bytes[13] = layer.Finish;
            bytes[14] = layer.Strength;
            bytes[15] = layer.Flags;
        }
        Write(Current, revision);

        void Write(int offset, int id)
        {
            view.Write(offset, -revision);
            Thread.MemoryBarrier();
            view.WriteArray(offset + 4, body, 0, body.Length);
            Thread.MemoryBarrier();
            view.Write(offset, id);
        }
    }

    public void Withdraw()
    {
        view.Write(28, 0);
        view.Write(Current, 0);
        view.Write(Prior, 0);
        Thread.MemoryBarrier();
        Array.Clear(body);
        view.WriteArray(Current + 4, body, 0, body.Length);
        view.WriteArray(Prior + 4, body, 0, body.Length);
    }

    public void Dispose()
    {
        view.Write(0, 0);
        Withdraw();
        view.WriteArray(0, body, 0, Current);
        view.Dispose();
        memory.Dispose();
    }
}
