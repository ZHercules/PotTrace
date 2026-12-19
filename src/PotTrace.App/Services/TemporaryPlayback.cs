using System.Globalization;
using System.IO;
using System.IO.MemoryMappedFiles;

namespace PotTrace.App.Services;

// Only anonymous state reaches this page. Neither the watching-event protocol
// nor any history object participates in this subscription.
public sealed class TemporaryPlayback : IDisposable
{
    private static string Name(Guid player) => @"Local\PotTrace.Timing." + player.ToString("D").ToUpperInvariant();
    private readonly MemoryMappedViewAccessor offer;
    private readonly MemoryMappedFile subscription;
    private readonly MemoryMappedViewAccessor samples;
    private readonly long token;
    private long lastReceived = Environment.TickCount64;
    private ulong previous;
    private bool disposed;
    public long ElapsedMs { get; private set; }
    public long PlayingMs { get; private set; }
    public long PausedMs { get; private set; }

    private TemporaryPlayback(MemoryMappedViewAccessor offer, MemoryMappedFile subscription, long token)
    {
        this.offer = offer;
        this.subscription = subscription;
        samples = subscription.CreateViewAccessor();
        this.token = token;
        samples.Write(0, 1L);
    }

    private static MemoryMappedViewAccessor OpenOffer(Guid player)
    {
        using var file = MemoryMappedFile.OpenExisting(Name(player), MemoryMappedFileRights.Read);
        return file.CreateViewAccessor(0, 8, MemoryMappedFileAccess.Read);
    }

    public static long Offer(Guid player)
    {
        try
        {
            using var view = OpenOffer(player);
            return view.ReadInt64(0);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or ArgumentException) { return 0; }
    }

    // Bind the exact offer shown to the owner. A delayed click must not
    // subscribe to another file, policy or connection.
    public static TemporaryPlayback? Start(Guid player, long token)
    {
        if (token == 0) return null;
        MemoryMappedViewAccessor? offer = null;
        MemoryMappedFile? subscription = null;
        try
        {
            offer = OpenOffer(player);
            if (offer.ReadInt64(0) != token) return null;
            var name = Name(player) + "." + token.ToString(CultureInfo.InvariantCulture);
            subscription = MemoryMappedFile.CreateNew(name, 16);
            var timer = new TemporaryPlayback(offer, subscription, token);
            offer = null;
            subscription = null;
            return timer;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or ArgumentException) { return null; }
        finally { offer?.Dispose(); subscription?.Dispose(); }
    }

    // See TemporaryTiming.h. Polling is faster than the producer. A repeated
    // observation adds nothing. Never bridge a missed sample or a state change.
    public bool Poll()
    {
        if (disposed) return false;
        var sample = samples.ReadUInt64(8);
        var now = Environment.TickCount64;
        if (offer.ReadInt64(0) != token || now - lastReceived > 750)
        {
            Dispose();
            return false;
        }
        if (sample == previous) return true;
        const ulong mask = (1UL << 46) - 1;
        var delta = (long)((sample >> 2) & mask) - (long)((previous >> 2) & mask);
        var state = sample & 3;
        if (state == 0 || (previous != 0 && delta <= 0))
        {
            Dispose();
            return false;
        }
        if (previous != 0)
        {
            ElapsedMs += delta;
            if (delta <= 250 && (ushort)(sample >> 48) == (ushort)((previous >> 48) + 1) && state == (previous & 3))
            {
                if (state == 2) PlayingMs += delta;
                if (state == 3) PausedMs += delta;
            }
        }
        previous = sample;
        lastReceived = now;
        return true;
    }

    public void Dispose()
    {
        if (disposed) return;
        disposed = true;
        samples.Write(0, 0L);
        samples.Write(8, 0L);
        samples.Dispose();
        subscription.Dispose();
        offer.Dispose();
        previous = 0;
        ElapsedMs = PlayingMs = PausedMs = 0;
    }
}
