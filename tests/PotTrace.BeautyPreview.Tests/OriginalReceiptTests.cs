using System.IO.MemoryMappedFiles;
using PotTrace.BeautyPreview;

public sealed class OriginalReceiptTests
{
    [Theory]
    [InlineData(-7, true, 0, true)]
    [InlineData(-6, true, 0, false)]
    [InlineData(7, true, 0, false)]
    [InlineData(0, true, 0, false)]
    [InlineData(-7, false, 0, false)]
    [InlineData(-7, true, -1, false)]
    public void WaitsForMatchingOriginalAndCompositor(int ack, bool same, int result, bool expected)
    {
        using var memory = MemoryMappedFile.CreateNew(null, 16456);
        using var view = memory.CreateViewAccessor();
        view.Write(32, 7L << 36 | 5);
        view.Write(8, 9L);
        view.Write(24, 25L);
        view.Write(128, 7);
        view.Write(15800, 1L);
        var bound = true;
        var requested = false;
        var flushed = false;
        var confirmed = OriginalReceipt.Wait(view, 7, 25, () => bound, () =>
        {
            requested = true;
            Assert.Equal(0, view.ReadInt64(32));
            Assert.Equal(0, view.ReadInt64(8));
            Assert.Equal(0, view.ReadInt64(15800));
            Assert.True(view.ReadInt32(84) < -(1<<27));
            bound = same;
            view.Write(84, ack);
        }, () => { flushed = true; return result; }, 2);
        Assert.True(requested);
        Assert.Equal(expected, confirmed);
        Assert.Equal(same && ack == -7, flushed);
    }

    [Fact]
    public void AStaleBindingDisablesImmediatelyWithoutRedrawingAnotherMovie()
    {
        using var memory = MemoryMappedFile.CreateNew(null, 16456);
        using var view = memory.CreateViewAccessor();
        view.Write(32, 7L << 36 | 5);
        view.Write(8, 9L);
        view.Write(24, 25L);
        view.Write(128, 7);
        view.Write(15800, 1L);
        Assert.False(OriginalReceipt.Wait(view, 7, 25, () => false,
            () => throw new InvalidOperationException(), () => throw new InvalidOperationException()));
        Assert.Equal(0, view.ReadInt64(32));
        Assert.Equal(0, view.ReadInt64(8));
        Assert.Equal(0, view.ReadInt64(15800));
        Assert.Equal(0, view.ReadInt32(84));
    }

    [Fact]
    public void TargetChangedDuringFlushNeverConfirmsAnUnrelatedFrame()
    {
        using var memory = MemoryMappedFile.CreateNew(null, 16456);
        using var view = memory.CreateViewAccessor();
        view.Write(24, 23L);
        view.Write(128, 7);
        var same = true;
        Assert.False(OriginalReceipt.Wait(view, 7, 23, () => same, () => view.Write(84,-7),
            () => { same = false; return 0; }));
    }
}
