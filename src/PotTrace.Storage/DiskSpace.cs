using System.Runtime.InteropServices;
using Microsoft.Data.Sqlite;

namespace PotTrace.Storage;

public sealed class InsufficientSpaceException() : IOException("Not enough free space to protect recording.");

// Bytes available to this user on the actual volume, including mounted
// folders and shares. A failed quota query must not imply unlimited space.
internal static class DiskSpace
{
    internal const long MiB = 1024 * 1024;
    internal static readonly AsyncLocal<Func<string,long>?> Probe = new();

    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, ExactSpelling=true)]
    private static extern bool GetDiskFreeSpaceExW(string directory, out ulong available,
        IntPtr total, IntPtr free);

    private static long Available(string file) => AvailableIn(Path.GetDirectoryName(Path.GetFullPath(file))!);

    private static long AvailableIn(string folder)
    {
        if (Probe.Value is {} probe) return probe(folder);
        try
        {
            if (OperatingSystem.IsWindows())
                return GetDiskFreeSpaceExW(Path.EndsInDirectorySeparator(folder) ? folder :
                    folder + Path.DirectorySeparatorChar, out ulong bytes, IntPtr.Zero, IntPtr.Zero)
                    ? (long)Math.Min(bytes, long.MaxValue) : 0;
            return new DriveInfo(Path.GetPathRoot(folder)!).AvailableFreeSpace;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return 0; }
    }

    // Enter at 32 MiB, leave at 64 MiB. Close transactions are permitted
    // inside the reserve, but a new sample is never credited across a gap.
    internal static bool CanRecord(string file, bool paused) =>
        Available(file) >= (paused ? 64 : 32) * MiB;

    internal static bool CanRecordIn(string folder, bool paused) =>
        AvailableIn(folder) >= (paused ? 64 : 32) * MiB;

    internal static void Require(string file, long bytes = 0)
    {
        if (bytes < 0 || Available(file) - 128 * MiB < bytes) throw new InsufficientSpaceException();
    }

    internal static long Size(SqliteConnection c)
    {
        using var cmd = Database.Command(c, null, "SELECT page_count * page_size FROM pragma_page_count, pragma_page_size");
        return Convert.ToInt64(cmd.ExecuteScalar());
    }
}
