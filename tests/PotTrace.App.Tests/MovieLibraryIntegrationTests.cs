using Microsoft.Data.Sqlite;
using PotTrace.App.Services;
using PotTrace.App.ViewModels;
using PotTrace.Contracts;
using PotTrace.Core;
using PotTrace.Storage;

namespace PotTrace.App.Tests;

public class MovieLibraryIntegrationTests
{
    [Fact]
    public async Task VerifiedCopiesShareHeatAfterRestartAndDetachWithoutChangingFilesOrSessions()
    {
        var folder = Directory.CreateTempSubdirectory("pottrace-movie-library");
        try
        {
            string a = Path.Combine(folder.FullName, "first.mkv"), b = Path.Combine(folder.FullName, "other.mkv");
            byte[] bytes = [2, 4, 8, 16];
            await File.WriteAllBytesAsync(a, bytes);
            File.Copy(a, b);
            var db = await Database.CreateAsync(Path.Combine(folder.FullName, "sample.db"));
            var writer = new IngestionWriter(db, new SessionTracker(CaptureMode.Detailed, TimeZoneInfo.Utc));
            var resolver = new SourceResolver();
            for (int day = 0; day < 2; day++)
            {
                var id = Guid.NewGuid();
                var epoch = Guid.NewGuid();
                var dayStart = DateTimeOffset.UnixEpoch.AddDays(day);
                PlaybackEvent Event(long t, long seq, PlaybackEventKind kind) => resolver.Resolve(new()
                {
                    InstanceId = id, MediaEpoch = epoch, SourcePath = day == 0 ? a : b,
                    Sequence = seq, State = PlaybackState.Playing, Kind = kind,
                    ObservedAtUtc = dayStart.AddMilliseconds(t), MonotonicMs = t, PositionMs = t, Rate = 1
                });
                await writer.ApplyAsync(Event(0, 1, PlaybackEventKind.MediaOpened), default);
                await writer.ApplyAsync(Event(12000, 2, PlaybackEventKind.MediaClosed), default);
            }
            var library = new MovieLibrary(db);
            var sources = await library.GetSourcesAsync(new(), default);
            Assert.Equal(2, sources.Count);
            var hashes = new Dictionary<Guid, string>();
            foreach (var source in sources)
                hashes.Add(source.SourceId, Assert.IsType<string>(await SourceFingerprint.VerifyAsync(source.Path, source.SourceId, default)));
            var ids = sources.Select(s => s.SourceId).ToArray();
            await library.RenameAsync(sources[1].MovieKey, "旧名称", default);
            var key = await library.MergeAsync(ids, ids[0], "收藏", hashes, default);
            Assert.Equal(key, await library.MergeAsync(ids, ids[0], "收藏", hashes, default));

            var reopened = await Database.CreateAsync(db.Path);
            var snapshot = await new HistoryRepository(reopened).GetSnapshotAsync(new(MovieKey: key), default);
            var summary = ViewingSummaryModel.Build(snapshot.Sources, snapshot.Sessions, snapshot.Segments, snapshot.Timeline);
            Assert.Equal(2, summary.OpenCount);
            Assert.Equal(24000, summary.PlayedMs);
            Assert.Equal(2, summary.Rows.Count);
            Assert.Equal(2, Assert.Single(Assert.Single(summary.Groups).Heat).Count);
            var split = await new MovieLibrary(reopened).DetachAsync(ids[1], default);
            var original = await new HistoryRepository(reopened).GetSnapshotAsync(new(MovieKey: split), default);
            Assert.Equal("旧名称", Assert.Single(original.Sources).DisplayName);
            Assert.Contains(Assert.Single(original.Sessions), snapshot.Sessions);
            Assert.Contains(Assert.Single(original.Segments), snapshot.Segments);
            Assert.Equal(bytes, await File.ReadAllBytesAsync(a));
            Assert.Equal(bytes, await File.ReadAllBytesAsync(b));
        }
        finally { SqliteConnection.ClearAllPools(); folder.Delete(true); }
    }
}
