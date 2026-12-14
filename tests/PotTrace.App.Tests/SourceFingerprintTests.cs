using System.Security.Cryptography;
using PotTrace.App.Services;
using PotTrace.Core;

namespace PotTrace.App.Tests;

public sealed class SourceFingerprintTests : IDisposable
{
    private readonly string directory = Directory.CreateTempSubdirectory("PotTrace-verify-").FullName;

    [Fact]
    public async Task IdenticalCopiesAtDifferentPathsProduceTheFullFileSha256()
    {
        byte[] bytes = new byte[1024 * 1024 + 17];
        Random.Shared.NextBytes(bytes);
        string first = Write("first.mkv", bytes);
        string second = Write("renamed.mkv", bytes);
        string expected = Convert.ToHexString(SHA256.HashData(bytes));
        Assert.Equal(expected, await SourceFingerprint.VerifyAsync(first, CurrentId(first), default));
        Assert.Equal(expected, await SourceFingerprint.VerifyAsync(second, CurrentId(second), default));
        bytes[bytes.Length / 2] ^= 1;
        string third = Write("other.mkv", bytes);
        string changed = Convert.ToHexString(SHA256.HashData(bytes));
        Assert.NotEqual(expected, changed);
        Assert.Equal(changed, await SourceFingerprint.VerifyAsync(third, CurrentId(third), default));
    }

    [Fact]
    public async Task MissingUnknownAndReplacedHistoricalVersionsCannotQualify()
    {
        string path = Write("movie.mkv", [1]);
        Guid id = CurrentId(path);
        Assert.Null(await SourceFingerprint.VerifyAsync(path, MovieIdentity.SourceId(path), default));
        Assert.Null(await SourceFingerprint.VerifyAsync(path, MovieIdentity.SourceId(path, "unknown:epoch"), default));
        File.WriteAllBytes(path, [1, 2]);
        Assert.Null(await SourceFingerprint.VerifyAsync(path, id, default));
        File.Delete(path);
        Assert.Null(await SourceFingerprint.VerifyAsync(path, id, default));
    }

    [Fact]
    public async Task VersionChangeDuringReadDiscardsTheCompletedDigest()
    {
        string path = Write("movie.mkv", new byte[2 * 1024 * 1024]);
        DateTime changed = File.GetLastWriteTimeUtc(path).AddDays(-1);
        var progress = new OnFirstRead(() => File.SetLastWriteTimeUtc(path, changed));
        Assert.Null(await SourceFingerprint.VerifyAsync(path, CurrentId(path), default, progress));
        Assert.Equal(changed, File.GetLastWriteTimeUtc(path));
    }

    [Fact]
    public async Task CancellationDuringReadPublishesNoDigest()
    {
        string path = Write("movie.mkv", new byte[2 * 1024 * 1024]);
        using var cancel = new CancellationTokenSource();
        var progress = new OnFirstRead(cancel.Cancel);
        await Assert.ThrowsAnyAsync<OperationCanceledException>(
            () => SourceFingerprint.VerifyAsync(path, CurrentId(path), cancel.Token, progress));
    }

    private string Write(string filename, byte[] contents)
    {
        string path = Path.Combine(directory, filename);
        File.WriteAllBytes(path, contents);
        return path;
    }

    private static Guid CurrentId(string path)
    {
        var file = new FileInfo(path);
        return MovieIdentity.SourceId(path, $"{file.Length}:{file.LastWriteTimeUtc.Ticks}");
    }

    private sealed class OnFirstRead(Action action) : IProgress<long>
    {
        private bool invoked;
        public void Report(long value)
        {
            if (invoked) return;
            invoked = true;
            action();
        }
    }

    public void Dispose() => Directory.Delete(directory, true);
}
