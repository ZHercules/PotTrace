using System.Globalization;
using System.IO;
using System.IO.MemoryMappedFiles;
using PotTrace.App.Services;

namespace PotTrace.App.Tests;

public sealed class TemporaryPlaybackTests
{
    private static string Name(Guid instance) => @"Local\PotTrace.Timing." + instance.ToString("D").ToUpperInvariant();

    [Fact]
    public void AnonymousTimingRequiresAnExplicitCurrentOfferAndDiscardsStaleData()
    {
        var instance = Guid.NewGuid();
        const long token = -1737;
        var name = Name(instance);
        var request = name + "." + token.ToString(CultureInfo.InvariantCulture);
        Assert.Equal(0, TemporaryPlayback.Offer(instance));
        Assert.Null(TemporaryPlayback.Start(instance, token));
        using var file = MemoryMappedFile.CreateNew(name, 8);
        using var offer = file.CreateViewAccessor();
        offer.Write(0, token);
        Assert.Equal(token, TemporaryPlayback.Offer(instance));
        Assert.Null(TemporaryPlayback.Start(instance, token + 1));
        Assert.Throws<FileNotFoundException>(() => MemoryMappedFile.OpenExisting(request));
        using var timer = TemporaryPlayback.Start(instance, token);
        Assert.NotNull(timer);
        Assert.Null(TemporaryPlayback.Start(instance, token));
        using var response = MemoryMappedFile.OpenExisting(request);
        using var state = response.CreateViewAccessor();
        Assert.Equal(1, state.ReadInt64(0));
        Assert.Equal(0, state.ReadInt64(8));
        void Observe(int sequence, int ms, int status)
        {
            state.Write(8, ((long)sequence << 48) | ((long)ms << 2) | (uint)status);
            Assert.True(timer.Poll());
        }
        Observe(1, 30000, 2);
        Assert.Equal(0, timer.ElapsedMs);
        Observe(2, 30100, 2);
        Observe(2, 30100, 2);
        Observe(3, 30200, 1);
        Observe(4, 30300, 1);
        Observe(5, 30400, 3);
        Observe(6, 30500, 3);
        Observe(8, 30700, 3);
        Observe(9, 31200, 3);
        Assert.Equal(1200, timer.ElapsedMs);
        Assert.Equal(100, timer.PlayingMs);
        Assert.Equal(100, timer.PausedMs);
        offer.Write(0, token + 1);
        Assert.False(timer.Poll());
        Assert.Equal(0, state.ReadInt64(0));
        Assert.Equal(0, state.ReadInt64(8));
        Assert.Equal(0, timer.ElapsedMs + timer.PlayingMs + timer.PausedMs);
        Assert.Null(TemporaryPlayback.Start(instance, token));
        offer.Write(0, token);
        Assert.False(timer.Poll());
    }

    [Fact]
    public void ExplicitStopDestroysSubscriptionAndReopeningStartsAtZero()
    {
        var instance = Guid.NewGuid();
        var name = Name(instance);
        using var file = MemoryMappedFile.CreateNew(name, 8);
        using var offer = file.CreateViewAccessor();
        offer.Write(0, 39L);
        using (var first = TemporaryPlayback.Start(instance, 39))
            Assert.NotNull(first);
        Assert.Throws<FileNotFoundException>(() => MemoryMappedFile.OpenExisting(name + ".39"));
        using var next = TemporaryPlayback.Start(instance, 39);
        Assert.NotNull(next);
        Assert.Equal(0, next.ElapsedMs);
        Assert.True(next.Poll());
    }
}
