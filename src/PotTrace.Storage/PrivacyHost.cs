using Microsoft.Data.Sqlite;
using System.Security.Cryptography;

namespace PotTrace.Storage;

public sealed partial class PrivacyService
{
    private bool isolated;
    private readonly System.Collections.Concurrent.ConcurrentDictionary<PrivacyWorker,byte> ownerWorkers=new();

    private void RevokeWorkers()
    {
        // Do not wait on the gate: another thread may own it while awaiting IPC.
        Interlocked.Increment(ref lockVersion);
        foreach(var worker in ownerWorkers) worker.Key.Revoke();
    }
    public bool NeedsRescue => vault == null;

    public static int RunWorker(string nonce) => PrivacyWorker.Serve(nonce);

    // The desktop host never opens the encrypted history or unwraps its keys.
    // Local sessions are used inside the authenticated worker and in unit tests.
    public static PrivacyService OpenHost(string directory)
    {
        directory = Path.GetFullPath(directory);
        var service = new PrivacyService(directory,PrivacyVault.CanRescue(directory) ? null : PrivacyVault.Open(directory))
            { isolated=true };
        if (!service.NeedsRescue) service.RecoverPublication();
        return service;
    }

    public static PrivacyService CreateHost(string directory, string password, string recovery,
        Database legacy, string[] excluded, bool paused)
    {
        if (!Path.GetFullPath(legacy.Path).Equals(Path.GetFullPath(Path.Combine(directory,"pottrace.db")),
            StringComparison.OrdinalIgnoreCase)) throw new InvalidDataException();
        legacy.WriteGate.Wait();
        try
        {
            using (var c=legacy.Open()) SqliteConnection.ClearPool(c);
            using var worker=new PrivacyWorker(directory);
            worker.Call<bool>(Operation.Create,new Migration(password,recovery,excluded,paused));
            legacy.Revoke();
            return OpenHost(directory);
        }
        finally { legacy.WriteGate.Release(); }
    }

    internal T Live<T>(PrivacyAccess lease, Func<T> action)
    {
        lock (gate)
        {
            ObjectDisposedException.ThrowIf(lease.Revoked || !access.Contains(lease),lease);
            var result = action();
            RejectLateResponse(lease);
            return result;
        }
    }

    // Lock and window revocation take effect while a reader owns the gate.
    // A completed mutation (e.g. restore) may itself have released the lease.
    private void RejectLateResponse(PrivacyAccess lease) =>
        ObjectDisposedException.ThrowIf(lease.Revoked && access.Contains(lease), lease);

    internal VaultRescue PendingRescue(PrivacyAccess lease) => Live(lease,()=>vault.PendingRescue(lease.Owner));
    internal void QuarantineRescue(PrivacyAccess lease) => Live(lease,()=>
    {
        vault.QuarantineRescue(lease.Owner);
        return true;
    });
    internal void ConfirmRescue(PrivacyAccess lease) => Live(lease,()=>
    {
        vault.ConfirmRescue(lease.Owner);
        return true;
    });

    private PrivacyAccess UnlockWorker(string password,HashSet<Guid> live)
    {
        var worker = new PrivacyWorker(root);
        try
        {
            try { worker.Call<bool>(Operation.Unlock,new Authentication(password,live.ToArray(),worker.PrepareRevocation())); }
            finally { Synchronize(null); }
            var lease = new PrivacyAccess(this,worker);
            ownerWorkers.TryAdd(worker,0);
            access.Add(lease);
            return lease;
        }
        catch { worker.Dispose(); throw; }
    }

    private void ResetWorker(Credentials credentials)
    {
        bool rescue = NeedsRescue;
        using var worker = new PrivacyWorker(root);
        try { worker.Call<bool>(rescue ? Operation.Rescue : Operation.Reset,credentials); }
        finally
        {
            if (!rescue || !PrivacyVault.CanRescue(root)) Synchronize(null);
        }
    }

    internal T Call<T>(PrivacyAccess lease,Operation operation,object? data)
        => Live(lease,()=>
        {
            var worker = lease.Worker ?? throw new InvalidOperationException();
            bool restore = operation == Operation.Restore;
            if (restore) StopAll();
            try { return worker.Call<T>(operation,data); }
            finally
            {
                if (restore || operation is Operation.Save or Operation.Share or Operation.Delete or Operation.Revoke
                    or Operation.ApplyGrants or Operation.DeleteReviewed or Operation.SetExclusions or Operation.Resume || !worker.Alive)
                    Synchronize(lease,reset:restore,resume:operation==Operation.Resume);
                if (!worker.Alive) Release(lease);
            }
        });

    private bool CaptureChanged(PrivacyPolicy previous,PrivacyPolicy next) =>
        captureRevision < 0 || previous.Stopped != next.Stopped || previous.Paused != next.Paused ||
        previous.Options.Active != next.Options.Active || previous.Options.Original != next.Options.Original ||
        !previous.Folders.SequenceEqual(next.Folders) || !previous.Excluded.SequenceEqual(next.Excluded);

    // Use only the durable, signed state. A worker can exit after switching
    // generations but before acknowledging the call. Never trust a cached grant.
    private void Synchronize(PrivacyAccess? requester,bool reset=false,bool resume=false)
    {
        var previous = policy;
        try
        {
            var nextVault = PrivacyVault.Open(root);
            reset |= NeedsRescue || vault.ActiveGeneration!=nextVault.ActiveGeneration;
            var next = PrivacyPolicy.Decode(nextVault.Policy);
            vault = nextVault;
            policy = next;
            LoadRestrictions();
            if (previous.Revision == next.Revision && !reset)
            {
                if (unavailable && requester==null)
                {
                    RecoverPublication();
                    if (!unavailable) GuestChanged?.Invoke();
                }
                return;
            }
            guestPaused = nextVault.UserPaused || guestPaused && !resume;
            if (resume && !nextVault.Concealed && !nextVault.UserPaused) concealing=false;
            if (reset || !previous.Options.Active && next.Options.Active) Lock();
            else foreach (var other in access.Where(x=>x!=requester).ToArray()) Release(other);
            if (reset) StopAll();
            else Reevaluate(previous);
            if (reset || resume || CaptureChanged(previous,next)) RefreshCapture();
            unavailable=false;
            GuestChanged?.Invoke();
        }
        catch
        {
            unavailable=true;
            guestPaused=true;
            captureRevision=-1;
            Lock();
            GuestChanged?.Invoke();
            throw;
        }
    }
}
