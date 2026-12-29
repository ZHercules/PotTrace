using System.Diagnostics;
using System.IO.MemoryMappedFiles;
using System.Text.Json;
using PotTrace.BeautyPreview;

[Collection("Makeup panel")] // Face8 uses the test host's PID and start time.
public class MakeupTests
{
    private static readonly MakeupLayer Red = new(-60, 0xC52562, 0xE19F77, 3, 9, 40, 3);
    private static readonly Look Lips = new(0, 0, 0, true, Makeup: new(Lip: Red));

    [Fact]
    public void PaintAloneRequestsFaceAnalysisAndCompareAndDisableOverridePendingDrags()
    {
        var active = Lips.WithPrerender(true);
        Assert.True(active.Local);
        Assert.True(active.Prerender);
        Assert.False(active.Original);
        Assert.Equal((17L << 41) | 0x6565656565L, FacePreview.Pack(active, 17));
        Assert.Equal(0, FacePreview.SkinPacket(active));
        Assert.Equal(0, FacePreview.OverlayFlags(active));
        Assert.Equal(0x03020100, FacePreview.SkinPacket(active with { Light = new(1, 2, 3) }));
        var off = active with { Makeup = new(Lip: Red with { Amount = 0 }) };
        Assert.True(off.Original);
        Assert.False(off.Prerender);
        Assert.Equal(20L << 41, FacePreview.Pack(off, 20));
        Assert.Throws<ArgumentOutOfRangeException>(() => FacePreview.Pack(Lips with { Precise = false }, 2, true));
        Assert.Throws<InvalidOperationException>(() => (Lips with { Precise = false }).Shader("neutral"));

        var queue = new PreviewQueue();
        queue.Set(active);
        Assert.True(queue.Take(0, out _));
        var pending = queue.Command!;
        queue.Adjust(active with { Makeup = new(Lip: Red with { Amount = 77 }) }, 2, retainAnalysis: true);
        Assert.True(queue.RetainingAnalysis);
        queue.Set(new Look(0, 0, 0, true));
        Assert.True(pending.Cancelled);
        Assert.True(queue.Take(4, out var original, force: true));
        Assert.True(original!.Value.Original);
        Assert.Equal(default, original.Value.Makeup);
        queue.Set(active);
        Assert.True(queue.Take(8, out var restored, true));
        Assert.Equal(active, restored);
        queue.Adjust(Lips, 12);
        queue.Set(null);
        Assert.True(queue.Take(15, out var disabled, force: true));
        Assert.Null(disabled);
        Assert.False(queue.Take(1000, out _));
    }

    [Fact]
    public void ResetAndSliderZeroRetirePendingMakeupEvenWhenAnotherLayerStaysOn()
    {
        foreach (var (prerender, retain) in new[] { (false, false), (true, false), (true, true) })
        foreach (bool reset in new[] { false, true })
        {
            var queue = new PreviewQueue();
            var look = (Lips with { Makeup = Lips.Makeup with { Blush = new(55, 0xDD9966) } }).WithPrerender(prerender);
            queue.Set(look);
            Assert.True(queue.Take(0, out _));
            var pending = queue.Command!;
            var next = look with { Makeup = look.Makeup with { Lip = reset ? default : Red with { Amount = 0 } } };
            if (reset) queue.Set(next, retainAnalysis: retain);
            else queue.Adjust(next, 1, retainAnalysis: retain);
            // The dispatcher can still be waiting for the old Apply call.
            // Publication must be blocked before the next Take runs.
            Assert.True(pending.Cancelled);
            Assert.True(queue.Take(2, out var replacement));
            Assert.Equal(reset || retain ? next : next.WithPrerender(false), replacement);
            Assert.Equal(4, queue.Command!.Look.Makeup.Mask);
            Assert.False(queue.Command.Cancelled);
            if (prerender && !retain && !reset)
            {
                Assert.True(queue.Take(160, out var settled));
                Assert.Equal(next, settled);
            }
        }
    }

    [Fact]
    public void PublishedMakeupIsHandedOffWithoutShowingOriginalUntilCompareOrOff()
    {
        using var player = Process.GetCurrentProcess();
        string name = FormattableString.Invariant($@"Local\PotTrace.Face8.{player.Id}.{player.StartTime.ToFileTimeUtc()}");
        // Simulate just the worker handshake. Publish and withdraw use the
        // real control mappings, including both revision-guarded packets.
        using var preview = new FacePreview(player, 1, "", startWorker: _ =>
        {
            using var face = MemoryMappedFile.OpenExisting(name);
            using var channel = face.CreateViewAccessor(0, 128);
            using var paint = MemoryMappedFile.OpenExisting(name + ".Makeup1");
            using var header = paint.CreateViewAccessor(0, 32);
            var worker = Process.GetCurrentProcess();
            header.Write(16, worker.Id);
            header.Write(20, 1);
            channel.Write(60, worker.Id);
            channel.Write(44, 1);
            return worker;
        });
        using var memory = MemoryMappedFile.OpenExisting(name);
        using var view = memory.CreateViewAccessor(0, 16664);
        using var colors = MemoryMappedFile.OpenExisting(name + ".Makeup1");
        using var packets = colors.CreateViewAccessor(0, 256);
        foreach (var (prerender, retain) in new[] { (false, false), (true, false), (true, true) })
        foreach (bool reset in new[] { false, true })
        {
            var queue = new PreviewQueue();
            var both = (Lips with
            {
                Slim = 41, Light = new(10, -15, 20), Makeup = Lips.Makeup with { Blush = new(55, 0xDD9966) }
            }).WithPrerender(prerender);
            var remaining = both with { Makeup = both.Makeup with { Lip = default } };
            queue.Set(both);
            Assert.True(queue.Take(0, out _));
            var old = queue.Command!;
            Assert.True(old.Publish(preview));
            long visible = view.ReadInt64(32);
            Assert.NotEqual(0, visible);
            Assert.Equal(5, packets.ReadInt32(36));
            if (reset) queue.Set(remaining, retain);
            else queue.Adjust(remaining, 1, retain);
            Assert.True(old.Cancelled);
            Assert.False(old.Publish(preview));
            Assert.Equal(visible, view.ReadInt64(32));
            old.Cancel(); // A late cleanup must not withdraw the handoff.
            Assert.Equal(visible, view.ReadInt64(32));
            Assert.Equal(prerender && (reset || retain) ? 1L : 0L, view.ReadInt64(15904));
            Assert.Equal(5, packets.ReadInt32(36));
            Assert.True(queue.Take(2, out _));
            Assert.Equal(visible, view.ReadInt64(32));
            Assert.True(queue.Command!.Publish(preview));
            var updated = view.ReadInt64(32);
            Assert.NotEqual(visible, updated);
            Assert.Equal(142, (updated >> 24) & 255);
            Assert.Equal(FacePreview.SkinPacket(remaining), view.ReadInt32(15896));
            Assert.Equal(updated >> 41, packets.ReadInt32(32));
            Assert.Equal(4, packets.ReadInt32(36));
            Assert.Equal(visible >> 41, packets.ReadInt32(144));
            Assert.Equal(5, packets.ReadInt32(148));
            old.Cancel();
            Assert.Equal(updated, view.ReadInt64(32));

            // A second handoff can itself be interrupted before Take.
            queue.Set(remaining with { Makeup = default }, retain);
            Assert.Equal(updated, view.ReadInt64(32));
            queue.Set(reset ? new Look(0, 0, 0, true) : null);
            Assert.Equal(0, view.ReadInt64(32));
            Assert.Equal(0, view.ReadInt64(15904));
            Assert.Equal(0, packets.ReadInt32(32));
            Assert.Equal(0, packets.ReadInt32(144));
        }

        // Re-enabling prerender while a replacement is still queued cannot
        // resume an acknowledged frame that actually belongs to its predecessor.
        var rapid = new PreviewQueue();
        var starting = Lips with { Slim = 70 };
        var reduced = starting with { Makeup = default };
        rapid.Set(starting);
        Assert.True(rapid.Take(0, out _));
        Assert.True(rapid.Command!.Publish(preview));
        view.Write(84, view.ReadInt32(128));
        Assert.True(preview.Acknowledged);
        rapid.Set(reduced);
        var superseded = rapid.Command!;
        rapid.Set(reduced.WithPrerender(true));
        Assert.True(superseded.Cancelled);
        Assert.True(rapid.Take(1, out _));
        Assert.True(rapid.Command!.Publish(preview));
        superseded.Cancel();
        Assert.Equal(0, packets.ReadInt32(36));
        Assert.Equal(1, packets.ReadInt32(148));
        Assert.NotEqual(0, view.ReadInt64(32));
        Assert.Equal(1L, view.ReadInt64(15904));
        rapid.Set(null);
        Assert.Equal(0, view.ReadInt64(32));
    }

    [Fact]
    public void EachStyleAndFinishIsRepresentableButNoUnknownIdsOrFieldsAreAccepted()
    {
        int[] styles = [5, 5, 4, 4, 5, 3], finishes = [10, 10, 4, 5, 4, 2];
        for (int part = 0; part < 6; part++)
        {
            var options = MakeupOptions.Parts[part];
            Assert.Equal(styles[part], options.Styles.Length);
            Assert.Equal(finishes[part], options.Finishes.Length);
            for (byte style = 0; style < styles[part]; style++)
            for (byte finish = 0; finish < finishes[part]; finish++)
            foreach (int amount in new[] { -100, 0, 100 })
            foreach (byte strength in new byte[] { 0, 100 })
            {
                var layer = new MakeupLayer(amount, 0xFFFFFF, Style: style, Finish: finish, Strength: strength);
                var look = default(MakeupLook).With(part, layer);
                Assert.True(look.Valid);
                Assert.Equal(amount == 0 ? 0 : 1 << part, look.Mask);
                Assert.Equal(amount == 0 ? default : look, look.ActiveLayers());
            }
            var initial = MakeupLayer.Initial(part);
            foreach (var bad in new[]
            {
                initial with { Amount = -101 }, initial with { Amount = 101 }, initial with { Color = 0x1000000 },
                initial with { Second = uint.MaxValue }, initial with { Strength = 101 },
                initial with { Flags = part == 0 ? (byte)4 : (byte)1 },
                initial with { Style = (byte)styles[part] }, initial with { Finish = (byte)finishes[part] }
            })
                Assert.Throws<ArgumentOutOfRangeException>(() => FacePreview.Pack(Lips with { Makeup = Lips.Makeup.With(part, bad) }, 1));
        }
    }

    [Fact]
    public void OptionalMappingIsBoundToSessionAndOnlyTheControlPrefixIsTouched()
    {
        string name = @"Local\PotTrace.Face8." + Guid.NewGuid().ToString("N");
        var channel = MakeupChannel.TryCreate(name);
        Assert.NotNull(channel);
        using var memory = MemoryMappedFile.OpenExisting(name + ".Makeup1");
        using var view = memory.CreateViewAccessor();
        Assert.Equal(3145728L, view.Capacity);
        view.Write(256, 801);
        using (channel)
        {
            Assert.Null(MakeupChannel.TryCreate(name)); // Never take over a stale mapping.
            Assert.Equal(0x31554D50, view.ReadInt32(0));
            Assert.Equal(1, view.ReadInt32(4));
            Assert.Equal(256, view.ReadInt32(8));
            Assert.Equal(Environment.ProcessId, view.ReadInt32(12));
            Assert.Equal(0L, view.ReadInt64(24));
            Assert.False(channel.WorkerReady(19));
            view.Write(16, 19);
            Assert.True(channel.WorkerReady(19));
            Assert.False(channel.RendererReady(19));
            channel.Publish(Lips.Makeup, 1);
            view.Write(20, 1);
            Assert.True(channel.RendererReady(19));
            Assert.False(channel.RendererReady(20));
            Assert.True(channel.Active(1));
            view.Write(28, 1);
            Assert.True(channel.Skipped(1));
            Assert.False(channel.Skipped(2));
            Assert.True(channel.RendererReady(19));
            view.Write(24, 1);
            Assert.False(channel.WorkerReady(19));
            view.Write(24, 0);
            view.Write(4, 2);
            Assert.False(channel.WorkerReady(19));
            view.Write(4, 1);
            view.Write(8, 224);
            Assert.False(channel.WorkerReady(19));
            view.Write(8, 256);
            var sample = new byte[112];
            view.ReadArray(32, sample, 0, 112);
            Assert.Equal(new byte[]
            {
                1,0,0,0, 1,0,0,0, 0,0,0,0, 0,0,0,0,
                196,255,255,255, 0x62,0x25,0xC5,0, 0x77,0x9F,0xE1,0, 3,9,40,3
            }, sample[..32]);
            Assert.Equal(new byte[80], sample[32..]);
            var next = new MakeupLook(Foundation: new(100, 0xF1B365, Style: 4, Finish: 9, Strength: 100),
                Contour: new(-4, 1, Style: 2, Finish: 1));
            channel.Publish(next, 2);
            var prior = new byte[112];
            view.ReadArray(144, prior, 0, 112);
            Assert.Equal(sample, prior);
            Assert.Equal(2, view.ReadInt32(32));
            Assert.Equal(34, view.ReadInt32(36));
            Assert.Equal(100, view.ReadInt32(64));
            Assert.Equal(-4, view.ReadInt32(128));
            Assert.Throws<ArgumentOutOfRangeException>(() => channel.Publish(next, 0));
            Assert.Throws<ArgumentOutOfRangeException>(() => channel.Publish(new(Lip: Red with { Flags = 9 }), 3));
            channel.Publish(MakeupSettings.Initial.Layers, 3);
            Assert.Equal(3, view.ReadInt32(32));
            Assert.Equal(2, view.ReadInt32(144));
            Assert.Equal(34, view.ReadInt32(148));
            Zeroes(36, 108);
            channel.Withdraw();
            Assert.True(channel.RendererReady(19));
            Zeroes(32, 224);
        }
        Zeroes(0, 256);
        Assert.Equal(801, view.ReadInt32(256));
        void Zeroes(long offset, int size)
        {
            var bytes = new byte[size];
            view.ReadArray(offset, bytes, 0, size);
            Assert.Equal(new byte[size], bytes);
        }
    }

    [Fact]
    public async Task ConcurrentReaderAcceptsOnlyTheCurrentOrPriorCompletePacket()
    {
        string name = @"Local\PotTrace.Face8." + Guid.NewGuid().ToString("N");
        using var channel = MakeupChannel.TryCreate(name);
        Assert.NotNull(channel);
        using var memory = MemoryMappedFile.OpenExisting(name + ".Makeup1");
        using var reader = memory.CreateViewAccessor(0, 256, MemoryMappedFileAccess.Read);
        var left = Lips.Makeup;
        var right = new MakeupLook(Contour: new(99, 0xDCCBBA, Style: 2, Finish: 1));
        channel.Publish(left, 1);
        var buffer = new byte[108];
        var writer = Task.Run(() =>
        {
            for (int revision = 2; revision <= 4000; revision++)
                channel.Publish((revision & 1) == 0 ? right : left, revision);
        });
        do
        {
            Read(32);
            Read(144);
        } while (!writer.IsCompleted);
        await writer;
        Assert.Equal(4000, Read(32));
        Assert.Equal(3999, Read(144));

        int Read(int offset)
        {
            int before = reader.ReadInt32(offset);
            if (before <= 0) return 0;
            Thread.MemoryBarrier();
            reader.ReadArray(offset + 4, buffer, 0, buffer.Length);
            Thread.MemoryBarrier();
            if (before != reader.ReadInt32(offset)) return 0;
            var expected = (before & 1) == 0 ? right : left;
            Assert.Equal(expected.Mask, BitConverter.ToInt32(buffer, 0));
            Assert.Equal(expected.Lip.Amount, BitConverter.ToInt32(buffer, 12));
            Assert.Equal(expected.Lip.Color, BitConverter.ToUInt32(buffer, 16));
            Assert.Equal(expected.Contour.Amount, BitConverter.ToInt32(buffer, 92));
            Assert.Equal(expected.Contour.Finish, buffer[105]);
            return before;
        }
    }

    [Fact]
    public void ClassicValuesAndOtherEffectsSurviveMigrationPerPartAndCanBeRecovered()
    {
        var before = MakeupSettings.Initial with { Lipstick = -71, Blush = 55, Shadow = 33 };
        var body = new ShapeLook(29, 9, 41, 11, -32, 19, 11, Mouth: 45);
        var migrated = before.Set(0, Red).Set(1, new(44, 0xE9A17F));
        Assert.Equal(body with { Blush = 55, Shadow = 33 }, migrated.ApplyClassic(body, false));
        Assert.Equal(before.ApplyClassic(body, false), migrated.ApplyClassic(body, true));
        Assert.Equal(migrated.ApplyClassic(body, false), migrated.Layers.ExcludeDuplicates(before.ApplyClassic(body, false)));
        Assert.Equal(0, migrated.Set(0, Red with { Amount = 0 }).ApplyClassic(body, false).Lipstick);
        var reset = migrated.Reset(0);
        Assert.Equal(44, reset.Layers.Foundation.Amount);
        Assert.Equal(0, reset.Layers.Lip.Amount);
        Assert.Equal(0, reset.Lipstick);
        var edited = migrated.SetClassic(0, 87, false);
        Assert.Equal(87, edited.ApplyClassic(body, false).Lipstick);
        Assert.Equal(0, edited.Layers.Lip.Amount);
        Assert.Equal(44, edited.Layers.Foundation.Amount);
        Assert.Equal(body, MakeupSettings.Initial.ApplyClassic(body, false));
    }

    [Fact]
    public void DragIsOneUndoAndRedoStepAndAChangedBranchRetiresTheOldLook()
    {
        var history = new MakeupHistory();
        for (int i = 1; i <= 100; i++)
            history.Update(history.Current.Set(0, Red with { Amount = i }), dragging: true);
        history.Update(history.Current);
        history.Move(true);
        Assert.False(history.CanUndo);
        Assert.Equal(MakeupSettings.Initial, history.Current);
        history.Move(false);
        Assert.Equal(100, history.Current.Layers.Lip.Amount);
        history.Move(true);
        history.Update(MakeupSettings.Initial.Set(4, new(25, 0xFEFDFC)));
        Assert.False(history.CanRedo);
        Assert.Equal(16, history.Current.Layers.Mask);
    }

    [Fact]
    public void ExplicitSaveStoresOnlyVersionedRecipesAndProtectsUnknownFiles()
    {
        string root = Directory.CreateTempSubdirectory().FullName;
        try
        {
            var store = new MakeupStore(root);
            Assert.False(File.Exists(store.PathName));
            var look = (MakeupSettings.Initial with { Lipstick = 25 }).Set(0, Red).Set(4, new(55, 0xFBEBDA, Finish: 1));
            store.Save(look);
            Assert.Equal(look, store.Load());
            using var document = JsonDocument.Parse(File.ReadAllBytes(store.PathName));
            var recipe = document.RootElement;
            Assert.Equal(1, recipe.GetProperty("Version").GetInt32());
            Assert.Equal(["Version", "Settings"], Keys(recipe));
            var settings = recipe.GetProperty("Settings");
            Assert.Equal(["Layers", "Lipstick", "Blush", "Shadow", "Migrated"], Keys(settings));
            var layers = settings.GetProperty("Layers");
            Assert.Equal(["Lip", "Foundation", "Blush", "Eye", "Highlight", "Contour"], Keys(layers));
            foreach (var layer in layers.EnumerateObject())
                Assert.Equal(["Amount", "Color", "Second", "Style", "Finish", "Strength", "Flags"], Keys(layer.Value));
            store.Save(MakeupSettings.Initial);
            Assert.Equal(MakeupSettings.Initial, store.Load());
            Assert.Single(Directory.EnumerateFiles(root));
            foreach (var invalid in new[] {
                recipe.GetRawText().Replace("\"Version\":1", "\"Version\":2"),
                recipe.GetRawText().Replace("\"Amount\":-60", "\"Amount\":101"),
                recipe.GetRawText().Replace("\"Finish\":9", "\"Finish\":10") })
            {
                File.WriteAllText(store.PathName, invalid);
                Assert.Throws<InvalidDataException>(() => store.Load());
                Assert.Throws<InvalidDataException>(() => store.Save(look));
                Assert.Equal(invalid, File.ReadAllText(store.PathName));
            }
            File.WriteAllText(store.PathName, """{"Version":1,"Settings":{},"Track":18}""");
            Assert.Throws<JsonException>(() => store.Load());
        }
        finally { Directory.Delete(root, true); }

        static string[] Keys(JsonElement value) => value.EnumerateObject().Select(property => property.Name).ToArray();
    }
}
