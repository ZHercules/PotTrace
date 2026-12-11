using System.Buffers;
using System.Diagnostics;
using System.IO;
using System.Security.Cryptography;
using PotTrace.Core;

namespace PotTrace.App.Services;

public sealed record SourceFileVersion(long Length, DateTime LastWriteUtc, bool MatchesHistory);

public static class SourceFingerprint
{
    private const int BlockSize = 256 * 1024;
    private const int BytesPerSecond = 32 * 1024 * 1024;

    public static SourceFileVersion? Inspect(string path, Guid sourceId)
    {
        try
        {
            var file = new FileInfo(path);
            if (!file.Exists) return null;
            long length = file.Length;
            DateTime written = file.LastWriteTimeUtc;
            Guid observedId = MovieIdentity.SourceId(path, $"{length}:{written.Ticks}");
            return new(length, written, observedId == sourceId);
        }
        catch (Exception error) when (IsFileError(error)) { return null; }
    }

    public static Task<string?> VerifyAsync(string path, Guid sourceId, CancellationToken ct, IProgress<long>? progress = null)
        => Task.Factory.StartNew(() => Verify(path, sourceId, ct, progress), ct,
            TaskCreationOptions.LongRunning, TaskScheduler.Default);

    private static string? Verify(string path, Guid sourceId, CancellationToken ct, IProgress<long>? progress)
    {
        // This worker has a private thread. Lowering its priority cannot affect collection or the thread pool.
        Thread.CurrentThread.Priority = ThreadPriority.BelowNormal;
        ct.ThrowIfCancellationRequested();
        var before = Inspect(path, sourceId);
        if (before is not { MatchesHistory: true }) return null;
        try
        {
            using var file = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read | FileShare.Delete,
                BlockSize, FileOptions.SequentialScan);
            if (file.Length != before.Length || Inspect(path, sourceId) != before) return null;
            using var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
            var timer = Stopwatch.StartNew();
            TimeSpan nextProgress = TimeSpan.Zero;
            long total = 0;
            byte[] buffer = ArrayPool<byte>.Shared.Rent(BlockSize);
            try
            {
                int count;
                while ((count = file.Read(buffer, 0, BlockSize)) != 0)
                {
                    ct.ThrowIfCancellationRequested();
                    hash.AppendData(buffer, 0, count);
                    total += count;
                    if (progress != null && timer.Elapsed >= nextProgress)
                    {
                        progress.Report(total);
                        nextProgress = timer.Elapsed + TimeSpan.FromMilliseconds(200);
                    }
                    TimeSpan delay = TimeSpan.FromSeconds((double)total / BytesPerSecond) - timer.Elapsed;
                    if (delay > TimeSpan.Zero && ct.WaitHandle.WaitOne(delay)) ct.ThrowIfCancellationRequested();
                }
            }
            finally { ArrayPool<byte>.Shared.Return(buffer); }
            ct.ThrowIfCancellationRequested();
            if (total != before.Length || Inspect(path, sourceId) != before) return null;
            return Convert.ToHexString(hash.GetHashAndReset());
        }
        catch (Exception error) when (IsFileError(error)) { return null; }
    }

    private static bool IsFileError(Exception error) =>
        error is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException;
}
