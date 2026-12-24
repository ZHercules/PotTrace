namespace PotTrace.Storage;

internal sealed record BackupRequest(string Stage, Guid Job)
{
    internal string Signal => @"Local\PotTrace.BackupCancel." + Job.ToString("N");
}

public sealed partial class PrivacyService
{
    // A backup may be spending seconds inside a single native database call.
    // Its cancellation signal must never queue behind that call's service lock.
    private readonly object backupGate = new();
    private (PrivacyAccess Owner, CancellationTokenSource Stop)? backup;

    internal void CancelBackup(PrivacyAccess? owner = null)
    {
        lock (backupGate)
            if (backup is { } job && (owner == null || job.Owner == owner)) job.Stop.Cancel();
    }

    internal void PrepareBackup(PrivacyAccess lease, string stage, CancellationToken stop)
    {
        CheckDestination(stage);
        Use(lease, _ =>
        {
            vault.Backup(lease.Owner, stage, stop);
            return true;
        }, true);
    }

    internal void Backup(PrivacyAccess owner, string destination, Action<BackupRequest,CancellationToken> prepare)
    {
        destination = Path.GetFullPath(destination);
        CheckDestination(destination);
        CheckBulkSpace(destination);
        if (File.Exists(destination)) throw new IOException("Select an unused backup destination.");
        var job = Guid.NewGuid();
        var request = new BackupRequest(Path.Combine(Path.GetDirectoryName(destination)!, $"{job:N}.part"), job);
        if (!BulkOperation.Wait(0)) throw new InvalidOperationException("Another operation is running");
        using var cancel = new CancellationTokenSource();
        try
        {
            lock (backupGate)
            {
                ObjectDisposedException.ThrowIf(owner.Revoked, owner);
                backup = (owner, cancel);
            }
            prepare(request, cancel.Token);
            // The worker can only finish an encrypted staging file. Final
            // placement belongs to the host and requires the original lease.
            Live(owner, () =>
            {
                cancel.Token.ThrowIfCancellationRequested();
                CheckBulkSpace(destination);
                ObjectDisposedException.ThrowIf(owner.Revoked, owner);
                cancel.Token.ThrowIfCancellationRequested();
                File.Move(request.Stage, destination);
                return true;
            });
        }
        finally
        {
            lock (backupGate) backup = null;
            try { File.Delete(request.Stage); }
            finally { BulkOperation.Release(); }
        }
    }
}

public sealed partial class PrivacyAccess
{
    public void Backup(string destination) => service.Backup(this, destination, (request, stop) =>
    {
        if (Worker == null)
        {
            service.PrepareBackup(this, request.Stage, stop);
            return;
        }
        if (!OperatingSystem.IsWindows()) throw new PlatformNotSupportedException();
        using var signal = new EventWaitHandle(false, EventResetMode.ManualReset, request.Signal, out bool created);
        if (!created) throw new InvalidOperationException();
        using var registration = stop.Register(() => signal.Set());
        Remote<bool>(Operation.Backup, request);
    });

    internal void PrepareBackup(BackupRequest request)
    {
        if (!OperatingSystem.IsWindows()) throw new PlatformNotSupportedException();
        using var signal = EventWaitHandle.OpenExisting(request.Signal);
        using var cancel = new CancellationTokenSource();
        var wait = ThreadPool.RegisterWaitForSingleObject(signal, (_, _) =>
        {
            try { cancel.Cancel(); }
            catch (ObjectDisposedException) { }
        }, null, Timeout.Infinite, executeOnlyOnce: true);
        try
        {
            if (signal.WaitOne(0)) throw new OperationCanceledException();
            service.PrepareBackup(this, request.Stage, cancel.Token);
        }
        finally { wait.Unregister(null); }
    }
}
