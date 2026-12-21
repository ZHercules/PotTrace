using System.Diagnostics;
using System.Text.Json;
using Microsoft.Data.Sqlite;
using PotTrace.Core;

[assembly: System.Runtime.CompilerServices.InternalsVisibleTo("RecordPageProbe")]

namespace PotTrace.Storage.Tests;

// Opt in via PotTrace.Storage.Tests.exe --history-scale. No installation path,
// existing database, or real credential is accepted by this entry point.
internal static class HistoryScaleProbe
{
    private const string Password = "synthetic volume benchmark";
    private const int Sessions = 100_000, Movies = 5_000;
    private static Guid Key(int id) => new(id, 0, 0, new byte[8]);

    public static async Task<int> Run(bool contention = false)
    {
        var folder = Directory.CreateTempSubdirectory("PotTrace-scale-");
        try
        {
            var root = Path.Combine(folder.FullName, "synthetic");
            PrivacyVault.BindingDirectory.Value = Path.Combine(folder.FullName, "bindings");
            await Seed(root);
            var service = PrivacyService.OpenHost(root);
            if (contention)
            {
                await Contention(service, Path.Combine(folder.FullName, "interrupted.json"));
                return 0;
            }
            using var owner = service.Unlock(Password);
            var movies = owner.Movies(new());
            Assert.Equal(Movies, movies.Length);
            Assert.Equal(Sessions, movies.Sum(x => x.Count));
            Assert.Equal(Sessions * 100_000L, movies.Sum(x => x.PlayedMs));
            var detail = new HistoryFilter(MovieKey: movies[0].Key, Limit: 100);
            Measure("summary + sessions", () =>
            {
                Assert.Equal(Movies, owner.Movies(new()).Length);
                Assert.Equal(Sessions / Movies, owner.MovieSessions(detail).Length);
            });
            Measure("date + search", () => Assert.Equal(Movies,
                owner.Movies(new(OpenedFrom: new(2024,2,1), Search: ".mp4")).Length));
            Measure("save", () => owner.Save(owner.Settings with { MouseEntry = !owner.Settings.MouseEntry }));
            Measure("records first page", () =>
            {
                var page=owner.Read(new());
                Assert.Equal((Sessions,Sessions,100),(page.Total,page.Eligible,page.Rows.Length));
            });
            Measure("records next page", () =>
                Assert.Equal(100,owner.Read(new(Offset:100)).Rows.Length));
            Measure("records date + movie + source", () =>
                Assert.Equal(100,owner.Read(new(From:new(2024,2,1),Search:"sample-",Source:"合成影片")).Rows.Length));
            Measure("records select all", () =>
                Assert.Equal(Sessions,owner.Select(new()).Ids.Length));
            var selection = owner.SelectExport(new());
            Assert.Equal(Sessions, selection.SessionIds.Length);
            Assert.Equal(Sessions, selection.PrivateCount);
            Assert.Equal(Movies, selection.Paths.Length);
            var path = Path.Combine(folder.FullName, "test.json");
            var request = new PrivacyExport(path, false, true, selection.SessionIds);
            using var cancel = new CancellationTokenSource();
            var task = Task.Run(() => owner.ExportHistory(request, cancel.Token));
            await Task.Delay(100);
            var watch = Stopwatch.StartNew();
            cancel.Cancel();
            await Assert.ThrowsAnyAsync<OperationCanceledException>(() => task);
            Console.WriteLine($"cancel {watch.Elapsed.TotalMilliseconds:F1} ms");
            Assert.False(File.Exists(path));
            using (var connection = PrivacyService.Open(root).Unlock(Password))
            using (var db = connection.Owner.Database.Open())
            using (var checkpoint = Database.Command(db, null, "PRAGMA wal_checkpoint(TRUNCATE)"))
                Assert.Equal(0L, checkpoint.ExecuteScalar());

            using var host = Process.GetCurrentProcess();
            using var worker = Process.GetProcessById(owner.Worker!.Id);
            long Used()
            {
                host.Refresh();
                worker.Refresh();
                return host.PrivateMemorySize64 + worker.PrivateMemorySize64;
            }
            long initial = Used(), peak = initial;
            watch.Restart();
            var export = Task.Run(() => owner.ExportHistory(request));
            while (!export.IsCompleted)
            {
                peak = Math.Max(peak, Used());
                await Task.Delay(30);
            }
            await export;
            Console.WriteLine($"JSON {watch.Elapsed.TotalSeconds:F2} s, extra {(peak-initial)/1048576.0:F1} MiB");
            VerifyJson(path);
            return 0;
        }
        finally
        {
            SqliteConnection.ClearAllPools();
            folder.Delete(true);
        }
    }

    // Opt-in storage benchmark. The worker and export are real. The capture
    // callback only records when the host has requested a stopped policy.
    private static async Task Contention(PrivacyService service, string path)
    {
        var request = new PrivacyExport(path, false, true, Enumerable.Range(1, Sessions).Select(Key).ToArray());
        var clock = new Stopwatch();
        var editor = new double[30];
        var stop = new double[30];
        var locked = new double[30];
        long revision = 0;
        double stoppedAt = -1;
        service.BindCapture((stopped, paused, _, _) =>
        {
            if (stopped && paused) stoppedAt = clock.Elapsed.TotalMilliseconds;
            return ++revision;
        });
        for (int i = 0; i < editor.Length; i++)
        {
            using var owner = service.Unlock(Password);
            if (service.Concealed) owner.Resume();
            using var worker = Process.GetProcessById(owner.Worker!.Id);
            var export = Task.Run(() => owner.ExportHistory(request));
            await Task.Delay(50);
            clock.Restart();
            var snapshot = owner.EditorSnapshot();
            editor[i] = clock.Elapsed.TotalMilliseconds;
            Assert.Equal(Sessions, snapshot.Rows.Count);
            Assert.Equal(Movies, snapshot.Sources.Count);
            Assert.Equal(Sessions * 100_000L, snapshot.Sources.Values.Sum(x => x.PlayedMs));
            Assert.False(export.IsCompleted);
            stoppedAt = -1;
            clock.Restart();
            var completion = service.ConcealAsync();
            Assert.True(owner.Revoked && service.Concealed && service.CaptureStopped);
            await completion;
            locked[i] = clock.Elapsed.TotalMilliseconds;
            stop[i] = stoppedAt;
            Assert.InRange(stop[i], 0, locked[i]);
            Assert.True(worker.HasExited);
            await Assert.ThrowsAsync<ObjectDisposedException>(() => export);
            Assert.False(File.Exists(path));
            Assert.Empty(service.Guest());
        }
        foreach (var (label, times) in new[] { ("editor", editor), ("stop request", stop), ("lock", locked) })
        {
            Array.Sort(times);
            Console.WriteLine($"{label} n={times.Length} p95={times[28]:F1} ms max={times[^1]:F1} ms");
        }
    }

    private static void Measure(string label, Action run)
    {
        double[] times = new double[30];
        for (int i = 0; i < times.Length; i++)
        {
            var clock = Stopwatch.StartNew();
            run();
            times[i] = clock.Elapsed.TotalMilliseconds;
        }
        double first=times[0];
        Array.Sort(times);
        Console.WriteLine($"{label} n={times.Length} first={first:F1} ms median={(times[14]+times[15])/2:F1} ms p95={times[28]:F1} ms max={times[^1]:F1} ms");
    }

    private static void VerifyJson(string path)
    {
        using var input = File.OpenRead(path);
        var buffer = new byte[1024 * 1024];
        var state = new JsonReaderState();
        var counts = new Dictionary<string, int>();
        string section = "";
        int remaining = 0;
        while (true)
        {
            int read = input.Read(buffer.AsSpan(remaining));
            var reader = new Utf8JsonReader(buffer.AsSpan(0, remaining + read), read == 0, state);
            while (reader.Read())
            {
                if (reader.CurrentDepth == 1 && reader.TokenType == JsonTokenType.PropertyName)
                    section = reader.GetString()!;
                if (reader.CurrentDepth == 1 && reader.TokenType == JsonTokenType.StartArray) counts.Add(section, 0);
                if (reader.CurrentDepth == 2 && reader.TokenType == JsonTokenType.StartObject) counts[section]++;
            }
            if (read == 0) break;
            state = reader.CurrentState;
            int consumed = (int)reader.BytesConsumed;
            remaining += read - consumed;
            buffer.AsSpan(consumed, remaining).CopyTo(buffer);
        }
        Assert.Equal(Movies, counts["Sources"]);
        Assert.Equal(Sessions, counts["Sessions"]);
        Assert.Equal(Sessions * 10, counts["Segments"]);
        Assert.Equal(0, counts["Timeline"]);
        Console.WriteLine("Verified all four JSON sections.");
    }

    internal static async Task SeedPages(string folder)
    {
        await Seed(Path.Combine(folder, "protected"));
        var ordinary = await Database.CreateAsync(Path.Combine(folder, "ordinary.db"));
        using var c = ordinary.Open();
        Fill(c);
    }

    internal static void UseTemporaryBindings(string folder) =>
        PrivacyVault.BindingDirectory.Value = Path.Combine(folder, "bindings");

    internal static PrivacyAccess OpenPages(string folder) =>
        PrivacyService.OpenHost(Path.Combine(folder, "protected")).Unlock(Password);

    private static async Task Seed(string root)
    {
        var legacy = await Database.CreateAsync(Path.Combine(root, "pottrace.db"));
        var service = PrivacyService.Create(root, Password, PrivacyVault.NewRecoveryCode(), legacy, []);
        using var owner = service.Unlock(Password);
        owner.Save(owner.Settings with { Hidden = false });
        using var c = owner.Owner.Database.Open();
        Fill(c);
    }

    private static void Fill(SqliteConnection c)
    {
        var instance = Guid.NewGuid();
        for (int batch = 0; batch < Sessions; batch += 10_000)
        {
            using var tx = c.BeginTransaction();
            for (int i = batch; i < batch + 10_000; i++)
            {
                int movie = i % Movies;
                var id = Key(i + 1);
                var source = Key(movie + 1);
                var start = DateTimeOffset.UnixEpoch.AddYears(54).AddMinutes(i * 2);
                var name = $"sample-{movie}.mp4";
                var record = new SessionRecord
                {
                    SessionId = id, SourceId = source, InstanceId = instance, MediaEpoch = Guid.NewGuid(),
                    SourcePath = @"D:\synthetic\private-marker-9a38\合成影片\包含中文和空格的示例文件夹\" + name,
                    MovieKey = name, StartedUtc = start, EndedUtc = start.AddSeconds(100), TimeZoneId = "UTC",
                    StayMs = 100000, PlayedMs = 100000, IsValid = true, Mode = CaptureMode.Detailed,
                    EndReason = "MediaClosed", Interruptions = 0
                };
                var segments = Enumerable.Range(0, 10).Select(j => new SegmentRecord(
                    Key(i * 10 + j + 1), id, source, j, start.AddSeconds(j * 10), start.AddSeconds((j + 1) * 10),
                    j * 10000, (j + 1) * 10000, 10000, 1, "Seeked")).ToArray();
                IngestionWriter.Persist(c, tx, new([record],
                    [new(id, DateOnly.FromDateTime(start.Date), 100000, 100000, 0)], segments, []));
            }
            tx.Commit();
            Console.WriteLine($"Seeded {batch + 10_000} sessions");
        }
    }
}
