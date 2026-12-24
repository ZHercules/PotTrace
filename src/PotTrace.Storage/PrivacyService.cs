using System.Security.Cryptography;
using PotTrace.Core;

namespace PotTrace.Storage;

// One service per exclusively held data directory. A handler must not expose
// the underlying connection, queue, signing material or owner to a view.
public sealed partial class PrivacyService
{
    private readonly object gate = new();
    private readonly string root;
    private PrivacyVault vault;
    private PrivacyPolicy policy;
    private readonly HashSet<PrivacyAccess> access = [];
    private Func<bool, bool, Func<long,byte[]>, long, long>? capture;
    private long captureRevision;
    private bool guestPaused;
    private volatile bool concealing;
    private readonly object concealGate = new();
    private Task? concealTask;
    private long lockVersion;
    internal long LockVersion => Interlocked.Read(ref lockVersion);
    internal bool ConcealPending { get => Volatile.Read(ref pending); private set => Volatile.Write(ref pending, value); }
    private bool pending;
    public bool Concealed => ConcealPending || concealing || vault?.Concealed == true;
    public event Action? Locked;
    public event Action? GuestChanged;
    public event Action<long>? ConcealRequested;

    private PrivacyService(string directory, PrivacyVault? vault)
    {
        root = directory;
        this.vault = vault!;
        guestPaused = vault?.UserPaused ?? true;
        policy = vault == null ? PrivacyPolicy.Default(true) : PrivacyPolicy.Decode(vault.Policy);
        if (vault!=null) LoadRestrictions();
    }

    public static PrivacyService Open(string directory)
    {
        var service = new PrivacyService(directory, PrivacyVault.Open(directory));
        service.RecoverPublication();
        return service;
    }
    public static PrivacyService Create(string directory, string password, string recoveryCode,
        Database legacy, string[] excluded, bool paused = false)
    {
        // Never enable capture until the user's legacy exclusions are signed.
        var initial = PrivacyPolicy.Default(true);
        var vault = PrivacyVault.Create(directory,password,recoveryCode,legacy,initial.Encode());
        var service = new PrivacyService(directory, vault);
        using var owner = service.Unlock(password);
        service.Commit(owner, new(new(),excluded), paused, [], []);
        return service;
    }

    public bool MouseEntry => policy.Options.MouseEntry;
    public PrivacyShortcuts Shortcuts => policy.Options.Shortcuts;
    public TimeSpan RetryAfter => vault?.RetryAfter ?? TimeSpan.Zero;
    public bool Paused => policy.Paused || guestPaused || Concealed;
    public bool CaptureStopped => policy.Stopped || guestPaused || captureRevision < 0 || Concealed;
    public void BindCapture(Func<bool,bool,Func<long,byte[]>,long,long> commit, bool keepPaused = false)
    {
        lock(gate)
        {
            capture = commit;
            guestPaused = keepPaused || NeedsRescue || vault.UserPaused;
            RefreshCapture(NeedsRescue ? 0 : vault.TakeCapture());
        }
    }

    // Only after the server has drained and stopped. Reserve a fresh revision
    // that this host will never accept. The next host consumes it before
    // listening, preserving observations queued while the player starts it.
    public void PrepareNextCapture()
    {
        lock(gate)
        {
            if (capture==null || NeedsRescue || current.Count!=0 || captureRevision<=0) return;
            long previous=captureRevision;
            captureRevision=-1;
            long ready=InstallCapture(0);
            if(ready>previous) vault.ReserveCapture(ready);
        }
    }

    private long InstallCapture(long prepared)
    {
        bool stopped = guestPaused || Concealed;
        return capture!(policy.Stopped || stopped, policy.Paused || stopped,
            r=>policy.NativePolicy(r,NeedsRescue ? VaultKeys.RandomKey() : vault.MatchingKey,stopped),prepared);
    }

    private void RefreshCapture(long prepared=0)
    {
        if (capture == null) return;
        captureRevision = -1;
        long next=InstallCapture(prepared);
        if (next <= 0) throw new InvalidOperationException("No capture permission");
        captureRevision=next;
    }

    public void Pause()
    {
        lock(gate)
        {
            guestPaused = true;
            if (!NeedsRescue) vault.Pause();
            RefreshCapture();
            StopAll();
        }
    }

    public void Conceal() => ConcealAsync().GetAwaiter().GetResult();

    // Invalidate owner leases and reject capture on the caller's thread.
    // A busy reader, a file picker or a delayed dispatcher cannot postpone it.
    public Task ConcealAsync()
    {
        long revision;
        Task completion;
        lock (concealGate)
        {
            if (concealTask is { IsCompleted: false }) return concealTask;
            ConcealPending = true;
            concealing = true;
            RevokeWorkers();
            revision = Interlocked.Read(ref captureRevision);
            CancelBackup();
            completion = concealTask = Task.Run(CompleteConcealment);
        }
        // Wake the players without waiting for the archive or the policy
        // writer. The durable stop is independent of this optional signal.
        if (revision > 0) ConcealRequested?.Invoke(revision);
        return completion;
    }

    private void CompleteConcealment()
    {
        lock(gate)
        {
            guestPaused=true;
            try
            {
                // Let workers shut down while the stop policy is persisted.
                // Lock still waits for their exit before acknowledging completion.
                foreach (var lease in access) lease.Worker?.Disconnect();
                try
                {
                    try { if (!NeedsRescue) vault.Pause(conceal:true); }
                    finally { RefreshCapture(); }
                }
                finally { StopAll(); }
                concealing=false;
            }
            finally
            {
                try { Lock(); }
                finally
                {
                    ConcealPending = false;
                    GuestChanged?.Invoke();
                }
            }
        }
    }

    public PrivacyAccess Unlock(string password)
    {
        var version = LockVersion;
        if (ConcealPending) throw new InvalidOperationException();
        lock(gate)
        {
            if (ConcealPending || version != LockVersion) throw new InvalidOperationException();
            if (NeedsRescue) throw new CryptographicException();
            var live = current.Values.Select(x=>x.Now.Session.SessionId).ToHashSet();
            var lease = isolated ? UnlockWorker(password, live) : UnlockLocal(password, live);
            if (!ConcealPending && version == LockVersion) return lease;
            Release(lease);
            throw new InvalidOperationException();
        }
    }

    internal PrivacyAccess UnlockLocal(string password, HashSet<Guid> live)
    {
        var owner = vault.Unlock(password);
        var lease = new PrivacyAccess(this, owner);
        access.Add(lease);
        try
        {
            var archive = new PrivacyArchive(owner.Database, policy.Revision);
            archive.Initialize();
            vault.Drain(owner,archive);
            archive.FinishInterrupted(live);
            Reconcile(lease,archive);
            return lease;
        }
        catch { Release(lease); throw; }
    }

    public void Lock()
    {
        RevokeWorkers();
        CancelBackup();
        lock(gate)
        {
            var active=access.ToArray();
            foreach (var lease in active) lease.Revoked=true;
            try { Locked?.Invoke(); }
            finally { foreach (var lease in active) Release(lease); }
        }
    }

    internal void Release(PrivacyAccess lease)
    {
        lock(gate) if (access.Remove(lease))
        {
            lease.Revoked = true;
            if (lease.Worker != null)
            {
                ownerWorkers.TryRemove(lease.Worker,out _);
                lease.Worker.Dispose();
            }
            else
            {
                try { lease.CloseCursors(); }
                finally { lease.Owner.Dispose(); }
            }
        }
    }

    public void Reset(string credential, bool recovery, string newPassword, string newRecovery)
    {
        lock(gate)
        {
            if (isolated || NeedsRescue)
            {
                ResetWorker(new(credential,recovery,newPassword,newRecovery));
                return;
            }
            vault.Reset(credential,recovery,newPassword,newRecovery);
            Lock();
            StopAll();
            policy = PrivacyPolicy.Decode(vault.Policy);
            RefreshCapture();
            GuestChanged?.Invoke();
        }
    }

    // Read only under Live's gate, including the final export rename.
    internal Guid? VisibleRevision => Concealed || policy.Options.Hidden || unavailable ? null : policy.Revision;

    public IReadOnlyList<PrivacyMovie> Guest()
    {
        if (Concealed) return [];
        lock(gate)
        {
            if (VisibleRevision == null) return [];
            try
            {
                var rows = PublicationLedger.Read(root,vault,policy.Revision);
                return Concealed ? [] : rows;
            }
            catch (Exception e) when (Recoverable(e))
            {
                unavailable=true;
                GuestChanged?.Invoke();
                return [];
            }
        }
    }

    // Only an authenticated owner may look past the temporary concealment.
    // Permanent hiding and the published field limits still apply.
    internal PrivacyMovie[] PreviewAfterResume(PrivacyAccess lease) => Live<PrivacyMovie[]>(lease, () =>
    {
        if (!Concealed || unavailable) throw new InvalidOperationException();
        return policy.Options.Hidden ? [] : PublicationLedger.Read(root, vault, policy.Revision);
    });

    internal void Restore(PrivacyAccess lease,string targetPassword,string path,string backupCredential,bool recovery)
    {
        Use(lease,archive=>
        {
            // Restore never transfers the source installation's authorizations.
            // Preserve the target's local restrictions and require explicit resume.
            var old = archive.Preferences();
            var restricted = old.Settings with { Hidden=true, Rules=[] };
            var next = PrivacyPolicy.Compile(restricted,true,old.Excluded,vault.MatchingKey);
            StopAll();
            vault.Drain(lease.Owner,archive);
            var previous = policy;
            vault.Restore(targetPassword,path,backupCredential,recovery,next.Encode());
            policy=next;
            Lock();
            try
            {
                RefreshCapture();
                using var owner=vault.Unlock(targetPassword);
                var restored = new PrivacyArchive(owner.Database,next.Revision);
                restored.Initialize();
                restored.Stage(new(restricted,old.Excluded),[]);
                PublicHistory.Replace(root,vault,next.Revision,[]);
                PublicHistory.Discard(root,previous.Revision);
            }
            finally { GuestChanged?.Invoke(); }
            return true;
        });
    }

    internal void CheckDestination(string path)
    {
        var relative=Path.GetRelativePath(root,path);
        if (!Path.IsPathRooted(relative) && !relative.StartsWith(".."+Path.DirectorySeparatorChar,StringComparison.Ordinal))
            throw new ArgumentException("Choose a location outside the active data directory.");
    }

    internal T Use<T>(PrivacyAccess lease, Func<PrivacyArchive,T> action, bool drain = false)
    {
        lock(gate)
        {
            if (lease.Revoked || !access.Contains(lease)) throw new ObjectDisposedException(nameof(PrivacyAccess));
            var archive = new PrivacyArchive(lease.Owner.Database,policy.Revision);
            if (drain) vault.Drain(lease.Owner,archive);
            var result = action(archive);
            RejectLateResponse(lease);
            return result;
        }
    }

    private static PrivacyMovie[] Preview(PrivacyArchive archive, ProtectedPreferences preferences, PrivacyHistory[] history,
        Dictionary<Guid,Authorization> state, IReadOnlySet<string>? affected = null)
    {
        if (preferences.Settings.Hidden && affected == null) return [];
        var sessions = history.ToDictionary(x=>x.Session.SessionId,x=>x.Session);
        var rows = new List<(SessionRecord,PrivacyGrant)>();
        foreach (var entry in state.Values)
            if (entry.Grant is {} grant)
            {
                var name = PublicHistory.Name(grant);
                if (affected != null && !affected.Contains(name)) continue;
                var fields = grant.Fields & preferences.GroupLimits.GetValueOrDefault(name, grant.Fields);
                rows.Add((sessions[grant.SessionId],grant with { Fields=fields }));
            }
        return PublicHistory.Summarize(archive.Project(rows));
    }

    private static PrivacyGrant Limit(PrivacyGrant grant, PrivacySettings settings)
    {
        PrivacyPolicy.CheckFields(grant.Alias,grant.Fields);
        return grant with { Fields=grant.Fields & settings.FieldLimit };
    }

    private static Dictionary<Guid,Authorization> Changes(PrivacyHistory[] rows, IReadOnlyList<PrivacyGrant> grants)
    {
        var result = grants.ToDictionary(x=>x.SessionId,x=>new Authorization(x,false,false));
        foreach (var row in rows)
        {
            var id = row.Session.SessionId;
            if (!result.TryGetValue(id, out var change))
            {
                if (row.ExplicitPrivate || row.Grant != null) result[id] = new(null,true,false);
            }
            else if (row.Automatic && row.Grant is {} old && change.Grant is {} next)
            {
                // Anonymous display names also depend on the public identity.
                if (old.PublicId!=next.PublicId || old.Alias!=next.Alias || (next.Fields & old.Fields)!=next.Fields)
                    throw new InvalidOperationException("Transfer to manual sharing first.");
                result[id] = change with { Automatic=true };
            }
        }
        return result;
    }

    internal void Revoke(PrivacyAccess lease,Guid sessionId) =>
        Use(lease,archive=>Withdraw(lease,archive,new HashSet<Guid> { sessionId },deleting:false),true);

    private void CheckSnapshot(PrivacyHistory[] history,SharingSnapshot? expected)
    {
        if (expected!=null && (expected.Hidden!=policy.Options.Hidden ||
            !history.Select(x=>x.Grant).OfType<PrivacyGrant>().ToHashSet().SetEquals(expected.Grants)))
            throw new InvalidOperationException("Sharing changed since this draft was opened");
    }

    internal PrivacyMovie[] Share(PrivacyAccess lease, bool hidden, IReadOnlyList<PrivacyGrant> grants, bool save,
        SharingSnapshot? expected=null) =>
        Use(lease, archive =>
        {
            var history = archive.AuthorizationHistory(grants.Select(g => g.SessionId));
            CheckSnapshot(history,expected);
            var state = Changes(history,grants.Select(g=>Limit(g,policy.Options)).ToArray());
            foreach (var row in history)
                if (state.GetValueOrDefault(row.Session.SessionId)?.Grant is {} next && next!=row.Grant &&
                    policy.HidesExisting(row.Session.SourcePath,vault.MatchingKey))
                    throw new InvalidOperationException("Directory does not allow sharing");
            var previous = GrantPreferences(archive);
            var preferences = WithLimits(previous with { Settings=previous.Settings with { Hidden=hidden } },history,state);
            var visible = Preview(archive,preferences,history,state);
            if (save)
                Commit(lease,preferences,policy.Paused,state,visible);
            return visible;
        },true);

    internal void Delete(PrivacyAccess lease,Guid sessionId)
    {
        Live(lease,()=>
        {
            var active=current.Values.FirstOrDefault(x=>x.Now.Session.SessionId==sessionId);
            if (active!=null)
            {
                if (!active.Now.Session.IsValid) throw new InvalidOperationException("Incomplete session");
                Restrict(active,Restriction.Deleted);
            }
            if (lease.Worker!=null) return Call<bool>(lease,Operation.Delete,sessionId);
            return DeleteArchived(lease,sessionId);
        });
    }

    private bool DeleteArchived(PrivacyAccess lease,Guid sessionId) =>
        Use(lease,archive=>
        {
            var history=archive.AuthorizationHistory([sessionId]);
            var record=history.Single(x=>x.Session.SessionId==sessionId);
            if(record.Session.EndedUtc==null) throw new InvalidOperationException("Playback has not ended");
            if (blocked.TryGetValue(record.Session.InstanceId,out var epoch) && epoch==record.Session.MediaEpoch)
            {
                vault.Restrict(record.Session.InstanceId,new(epoch,Restriction.Deleted));
                deleted[record.Session.InstanceId]=epoch;
            }
            // Withdraw first. A failed delete leaves the entry private.
            if(record.Grant!=null)
                WithdrawForDeletion(lease,archive,new HashSet<Guid> { sessionId });
            archive.Delete(record.Session);
            return true;
        },true);

    internal RuleImpact? Save(PrivacyAccess lease, PrivacySettings? options=null, string[]? exclusions=null, bool resume=false,
        PublishRule[]? review=null,SharingSnapshot? expected=null,PrivacyDirectory[]? reviewDirectories=null)
    {
        return Use<RuleImpact?>(lease, archive =>
        {
            var previous = GrantPreferences(archive);
            var settings = review!=null ? previous.Settings with { Rules=review }
                : reviewDirectories!=null ? previous.Settings with { Directories=reviewDirectories }
                : options ?? previous.Settings;
            bool activating = !previous.Settings.Active && settings.Active;
            bool pause = !resume && (policy.Paused || (previous.Settings.Active && !previous.Settings.Record && !settings.Active));
            var preferences = previous with { Settings=settings, Excluded=exclusions ?? previous.Excluded };
            var compiled = PrivacyPolicy.Compile(settings,pause,preferences.Excluded,vault.MatchingKey);
            var directoriesChanged=!previous.Settings.Directories.SequenceEqual(settings.Directories);
            var history = directoriesChanged ? archive.History() : archive.AuthorizationHistory();
            CheckSnapshot(history,expected);
            var changes = new Dictionary<Guid,Authorization>();
            var rulesChanged=directoriesChanged || !previous.Settings.Rules.SequenceEqual(settings.Rules);
            foreach (var row in history)
            {
                var session = row.Session;
                var id = session.SessionId;
                if (directoriesChanged && compiled.HidesExisting(session.SourcePath,vault.MatchingKey))
                {
                    changes[id] = new(null,true,false);
                    continue;
                }
                if (row.ExplicitPrivate) changes[id] = new(null,true,false);
                if (row.Grant is not {} grant) continue;
                if (row.Automatic && rulesChanged)
                {
                    var permit = compiled.RecheckAutomatic(session,policy,vault.MatchingKey);
                    // RecheckAutomatic verifies every original matching rule, including
                    // its alias. Only an anonymous rule may now carry a reviewed title.
                    if (permit == null || permit.Alias.Length!=0 && permit.Alias != grant.Alias)
                    {
                        changes[id] = new(null,true,false);
                        continue;
                    }
                    grant = grant with { Fields=grant.Fields & permit.Fields };
                }
                changes[id] = new(Limit(grant,settings),false,row.Automatic);
            }
            preferences = WithLimits(preferences,history,changes);
            if (review!=null || reviewDirectories!=null)
            {
                var before=history.Select(x=>x.Grant).OfType<PrivacyGrant>().ToArray();
                var after=changes.Values.Select(x=>x.Grant).OfType<PrivacyGrant>().ToArray();
                var groups=after.Where(g=>g.Alias.Length!=0).GroupBy(g=>g.Alias)
                    .Select(g=>new RuleGroup(g.Key,g.Count(),g.Aggregate(
                        preferences.GroupLimits.GetValueOrDefault(g.Key,settings.FieldLimit),(mask,x)=>mask & x.Fields))).ToArray();
                return new(before.Length-after.Length,
                    before.Count(g=>changes[g.SessionId].Grant is {} next && next.Fields!=g.Fields),
                    groups,new(previous.Settings.Hidden,before));
            }
            Commit(lease,preferences,pause,changes,Preview(archive,preferences,history,changes),resume);
            if (activating && !settings.AutoLockDisabled) Lock();
            return null;
        },true);
    }

    // Stage both views first. Until the signed pointer advances the previous
    // policy still selects its original database and private authorizations.
    private void Commit(PrivacyAccess lease, ProtectedPreferences preferences, bool pause,
        Dictionary<Guid,Authorization> changes, PrivacyMovie[] visible, bool resume=false)
    {
        ObjectDisposedException.ThrowIf(lease.Revoked,lease);
        var next = PrivacyPolicy.Compile(preferences.Settings,pause,preferences.Excluded,vault.MatchingKey)
            with { RequiresGroupLimits = preferences.GroupLimits.Count > 0 };
        var encoded = next.Encode();
        CheckBulkSpace(lease.Owner.Database.Path);
        var archive = new PrivacyArchive(lease.Owner.Database,next.Revision);
        try
        {
            archive.Stage(preferences, changes);
            PublicHistory.Replace(root,vault,next.Revision,visible);
            CheckBulkSpace(lease.Owner.Database.Path);
            // A lock can invalidate the lease even while staging owns the gate.
            ObjectDisposedException.ThrowIf(lease.Revoked,lease);
        }
        catch (Exception error) when (error is InsufficientSpaceException or ObjectDisposedException)
        {
            // The signed pointer is still on the prior revision.
            PublicHistory.Discard(root,next.Revision);
            new PrivacyArchive(lease.Owner.Database,policy.Revision).Cleanup();
            throw;
        }
        var previous = policy;
        vault.SetPolicy(lease.Owner,encoded);
        policy = next;
        unavailable = false;
        if(resume){vault.Resume(lease.Owner);guestPaused=false;concealing=false;}
        foreach (var other in access.Where(x=>x!=lease).ToArray()) Release(other);
        try
        {
            Reevaluate(previous);
            // Editing a display grant or an idle timeout must not cause a
            // fresh media epoch, a timing gap or reprocessing of queued data.
            if (resume || CaptureChanged(previous,next))
                RefreshCapture();
        }
        finally
        {
            GuestChanged?.Invoke();
            PublicHistory.Discard(root,previous.Revision);
        }
        archive.Cleanup();
    }
}

public sealed partial class PrivacyAccess : IDisposable
{
    private readonly PrivacyService service;
    internal VaultOwner Owner { get; } = null!;
    internal PrivacyWorker? Worker { get; }
    private volatile bool revoked;
    private readonly long version;
    internal Func<bool>? HostRevoked { get; set; }
    public bool Revoked
    {
        get => revoked || version != service.LockVersion || service.ConcealPending ||
            Worker is { Alive:false } || HostRevoked?.Invoke()==true;
        internal set { revoked=value; if(value) Worker?.Revoke(); }
    }
    internal PrivacyAccess(PrivacyService service, VaultOwner owner) { this.service=service; version=service.LockVersion; Owner=owner; }
    internal PrivacyAccess(PrivacyService service, PrivacyWorker worker) { this.service=service; version=service.LockVersion; Worker=worker; }

    private T Remote<T>(Operation op, object? value = null) => service.Call<T>(this,op,value);
    public PrivacySettings Settings => Worker == null ? service.Use(this,a=>a.Preferences().Settings)
        : Remote<PrivacySettings>(Operation.Settings);
    public string[] ExcludedDirectories => Worker == null ? service.Use(this,a=>a.Preferences().Excluded)
        : Remote<string[]>(Operation.Exclusions);
    public void SetExcludedDirectories(string[] paths)
    {
        if (Worker == null) service.Save(this,exclusions:paths);
        else Remote<bool>(Operation.SetExclusions,paths);
    }
    public void Resume()
    {
        if (Worker == null) service.Save(this,resume:true);
        else Remote<bool>(Operation.Resume);
    }
    public void Delete(Guid sessionId) => service.Delete(this,sessionId);
    private readonly object historyGate = new();
    private IEnumerator<ArchiveRow[]>? historyReader;

    internal void CloseCursors()
    {
        PendingGrants = null;
        movieReader?.Dispose();
        movieReader = null;
        try
        {
            editorReader?.Dispose();
            editorReader = null;
            historyReader?.Dispose();
        }
        finally { historyReader = null; CloseReader(); }
    }

    // The worker keeps one read snapshot. Release the service gate between
    // IPC pages so a lock can interrupt even a very large editor load.
    internal ArchiveRow[] ReadPage(HistoryRead request) => service.Use(this, archive =>
    {
        if (request == HistoryRead.Start)
        {
            if (historyReader != null) throw new InvalidOperationException();
            historyReader = archive.ReadHistory().Chunk(256).GetEnumerator();
        }
        if (request != HistoryRead.Close && historyReader?.MoveNext() == true) return historyReader.Current;
        historyReader?.Dispose();
        historyReader = null;
        return Array.Empty<ArchiveRow>();
    }, request == HistoryRead.Start);

    public IReadOnlyList<PrivacyHistory> History()
    {
        if (Worker == null) return service.Use(this,a=>a.History(),true);
        lock (historyGate)
        {
            var rows = new List<PrivacyHistory>();
            try
            {
                for (var op = HistoryRead.Start; ; op = HistoryRead.Next)
                {
                    var page = Remote<PrivacyHistory[]>(Operation.History, op);
                    if (page.Length == 0) return rows;
                    rows.AddRange(page);
                }
            }
            catch
            {
                if (!Revoked) Remote<PrivacyHistory[]>(Operation.History, HistoryRead.Close);
                throw;
            }
        }
    }
    public IReadOnlyList<PrivacyNow> Current() => service.Live(this,service.Snapshot);
    public void KeepPrivate(Guid instance, Guid sessionId) => service.Live(this,()=>service.Override(instance,sessionId,false));
    public void StopRecording(Guid instance, Guid sessionId) => service.Live(this,()=>service.Override(instance,sessionId,true));
    public IReadOnlyList<PrivacyMovie> Preview(bool hidden, IReadOnlyList<PrivacyGrant> grants) => Worker == null
        ? service.Share(this,hidden,grants,false) : Remote<PrivacyMovie[]>(Operation.Preview,new Sharing(hidden,grants.ToArray()));
    public IReadOnlyList<PrivacyMovie> PreviewAfterResume() => service.PreviewAfterResume(this);
    public void Revoke(Guid sessionId)
    {
        if (Worker==null) service.Revoke(this,sessionId);
        else Remote<bool>(Operation.Revoke,sessionId);
    }
    public void Share(bool hidden, IReadOnlyList<PrivacyGrant> grants,SharingSnapshot? expected=null)
    {
        if (Worker == null) service.Share(this,hidden,grants,true,expected);
        else Remote<bool>(Operation.Share,new Sharing(hidden,grants.ToArray(),expected));
    }
    public RuleImpact ReviewRules(PublishRule[] rules) => Worker==null
        ? service.Save(this,review:rules)! : Remote<RuleImpact>(Operation.ReviewRules,rules);
    public RuleImpact ReviewDirectories(PrivacyDirectory[] folders) => Worker==null
        ? service.Save(this,reviewDirectories:folders)! : Remote<RuleImpact>(Operation.ReviewDirectories,folders);
    public void Save(PrivacySettings settings, SharingSnapshot? expected=null)
    {
        if (Worker == null) service.Save(this,settings,expected:expected);
        else Remote<bool>(Operation.Save,new SettingsUpdate(settings,expected));
    }
    public void Restore(string targetPassword,string path,string backupCredential,bool recovery)
    {
        if (Worker == null) service.Restore(this,targetPassword,path,backupCredential,recovery);
        else Remote<bool>(Operation.Restore,new RestoreRequest(targetPassword,path,backupCredential,recovery));
    }
    public VaultRescue PendingRescue() => Worker == null ? service.PendingRescue(this) : Remote<VaultRescue>(Operation.Pending);
    public void QuarantineRescue()
    {
        if (Worker == null) service.QuarantineRescue(this);
        else Remote<bool>(Operation.Quarantine);
    }
    public void ConfirmRescue()
    {
        if (Worker == null) service.ConfirmRescue(this);
        else Remote<bool>(Operation.Confirm);
    }
    public void Export(string path) => ExportHistory(new(path,false,false,History().Select(h=>h.Session.SessionId).ToArray()));
    public void RevokeWindow()
    {
        // The visual tree must be cleared without blocking the dispatcher
        // on a connection that may still be completing its last transaction.
        Revoked=true;
        service.CancelBackup(this);
        if (service.ConcealPending) return; // CompleteConcealment owns disposal.
        if (Worker==null) Dispose();
        else _=Task.Run(Dispose);
    }
    public void Dispose()
    {
        Revoked = true;
        service.CancelBackup(this);
        service.Release(this);
    }
}
