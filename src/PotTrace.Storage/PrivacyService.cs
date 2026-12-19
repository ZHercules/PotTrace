using System.Security.Cryptography;
using System.Text.Json;
using PotTrace.Core;

namespace PotTrace.Storage;

// One service per exclusively held data directory. A handler must not expose
// the underlying connection, queue, signing material or owner to a view.
public sealed partial class PrivacyService
{
    private readonly object gate = new();
    private readonly string root;
    private readonly PrivacyVault vault;
    private PrivacyPolicy policy;
    private readonly HashSet<PrivacyAccess> access = [];
    private Func<bool, bool, Func<long,byte[]>, long>? capture;
    private long captureRevision;
    private bool guestPaused;
    public event Action? Locked;
    public event Action? GuestChanged;

    private PrivacyService(string directory, PrivacyVault vault)
    {
        root = directory;
        this.vault = vault;
        guestPaused = vault.UserPaused;
        policy = PrivacyPolicy.Decode(vault.Policy);
    }

    public static PrivacyService Open(string directory) => new(directory, PrivacyVault.Open(directory));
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
    public TimeSpan RetryAfter => vault.RetryAfter;
    public bool Paused => policy.Paused || guestPaused;
    public bool CaptureStopped => policy.Stopped || guestPaused || captureRevision < 0;
    public void BindCapture(Func<bool,bool,Func<long,byte[]>,long> commit, bool keepPaused = false)
    {
        lock(gate)
        {
            capture = commit;
            guestPaused = keepPaused || vault.UserPaused;
            RefreshCapture();
        }
    }

    private void RefreshCapture()
    {
        if (capture == null) return;
        captureRevision = -1;
        captureRevision = capture(policy.Stopped || guestPaused, Paused, r=>policy.NativePolicy(r,vault.MatchingKey,guestPaused));
        if (captureRevision <= 0) throw new InvalidOperationException("No capture permission");
    }

    public void Pause()
    {
        lock(gate)
        {
            guestPaused = true;
            vault.Pause();
            RefreshCapture();
            StopAll();
        }
    }

    public PrivacyAccess Unlock(string password)
    {
        lock(gate)
        {
            var owner = vault.Unlock(password);
            try
            {
                var archive = new PrivacyArchive(owner.Database, policy.Revision);
                archive.Initialize();
                vault.Drain(owner,archive.Import);
                archive.FinishInterrupted(current.Values.Select(x=>x.Now.Session.SessionId).ToHashSet());
                var lease = new PrivacyAccess(this, owner);
                access.Add(lease);
                return lease;
            }
            catch { owner.Dispose(); throw; }
        }
    }

    public void Lock()
    {
        lock(gate)
        {
            foreach (var lease in access.ToArray()) Release(lease);
            Locked?.Invoke();
        }
    }

    internal void Release(PrivacyAccess lease)
    {
        lock(gate) if (access.Remove(lease)) { lease.Revoked = true; lease.Owner.Dispose(); }
    }

    public void Reset(string credential, bool recovery, string newPassword, string newRecovery)
    {
        lock(gate)
        {
            vault.Reset(credential,recovery,newPassword,newRecovery);
            Lock();
            StopAll();
            policy = PrivacyPolicy.Decode(vault.Policy);
            RefreshCapture();
            GuestChanged?.Invoke();
        }
    }

    public IReadOnlyList<PrivacyMovie> Guest()
    {
        lock(gate) return policy.Options.Hidden ? [] : PublicHistory.Read(root,vault,policy.Revision);
    }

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
            vault.Drain(lease.Owner,archive.Import);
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

    internal void Backup(PrivacyAccess lease,string destination)
    {
        CheckDestination(destination);
        Use(lease,_=>{vault.Backup(lease.Owner,destination);return true;},true);
    }

    internal T Use<T>(PrivacyAccess lease, Func<PrivacyArchive,T> action, bool drain = false)
    {
        lock(gate)
        {
            if (!access.Contains(lease)) throw new ObjectDisposedException(nameof(PrivacyAccess));
            var archive = new PrivacyArchive(lease.Owner.Database,policy.Revision);
            if (drain) vault.Drain(lease.Owner,archive.Import);
            return action(archive);
        }
    }

    private static PrivacyMovie[] Preview(PrivacyArchive archive,bool hidden, PrivacyHistory[] history, Dictionary<Guid,Authorization> state)
    {
        var sessions = history.ToDictionary(x=>x.Session.SessionId,x=>x.Session);
        var rows = new List<PrivacyMovie>();
        foreach (var entry in state.Values)
            if (entry.Grant is {} grant)
                rows.Add(PublicHistory.Project(sessions[grant.SessionId],grant,
                    !hidden && grant.Fields.HasFlag(VisibleFields.Details) ? archive.Segments(grant.SessionId) : []));
        return hidden ? [] : PublicHistory.Summarize(rows);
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
            else if (row.Grant == change.Grant && row.Automatic) result[id] = change with { Automatic=true };
        }
        return result;
    }

    internal PrivacyMovie[] Share(PrivacyAccess lease, bool hidden, IReadOnlyList<PrivacyGrant> grants, bool save) =>
        Use(lease, archive =>
        {
            var history = archive.History();
            var state = Changes(history,grants);
            var visible = Preview(archive,hidden,history,state);
            if (save)
            {
                var preferences = archive.Preferences();
                Commit(lease,preferences with { Settings=preferences.Settings with { Hidden=hidden } },policy.Paused,state,visible);
            }
            return visible;
        },true);

    internal void Delete(PrivacyAccess lease,Guid sessionId)
    {
        Use(lease,archive=>
        {
            var history=archive.History();
            var record=history.Single(x=>x.Session.SessionId==sessionId);
            if(record.Session.EndedUtc==null) throw new InvalidOperationException("Playback has not ended");
            // Withdraw first. A failed delete leaves the entry private.
            if(record.Grant!=null)
                Share(lease,policy.Options.Hidden,history.Where(x=>x.Session.SessionId!=sessionId)
                    .Select(x=>x.Grant).OfType<PrivacyGrant>().ToArray(),true);
            archive.Delete(record.Session);
            return true;
        },true);
    }

    internal void Save(PrivacyAccess lease, PrivacySettings? options=null, string[]? exclusions=null, bool resume=false)
    {
        Use(lease, archive =>
        {
            var previous = archive.Preferences();
            var settings = options ?? previous.Settings;
            bool activating = !previous.Settings.Active && settings.Active;
            bool pause = !resume && (policy.Paused || (previous.Settings.Active && !previous.Settings.Record && !settings.Active));
            var preferences = new ProtectedPreferences(settings, exclusions ?? previous.Excluded);
            var compiled = PrivacyPolicy.Compile(settings,pause,preferences.Excluded,vault.MatchingKey);
            var history = archive.History();
            var changes = new Dictionary<Guid,Authorization>();
            foreach (var row in history)
            {
                var session = row.Session;
                var id = session.SessionId;
                if (!previous.Settings.Directories.SequenceEqual(settings.Directories) &&
                    compiled.HidesExisting(session.SourcePath,vault.MatchingKey))
                {
                    changes[id] = new(null,true,false);
                    continue;
                }
                if (row.ExplicitPrivate) changes[id] = new(null,true,false);
                if (row.Grant is not {} grant) continue;
                if (row.Automatic && (!previous.Settings.Rules.SequenceEqual(settings.Rules) ||
                    !previous.Settings.Directories.SequenceEqual(settings.Directories)))
                {
                    var permit = compiled.Authorize(session, compiled.Decide(session.SourcePath,vault.MatchingKey));
                    if (permit == null || permit.Alias != grant.Alias)
                    {
                        changes[id] = new(null,true,false);
                        continue;
                    }
                    grant = grant with { Fields=grant.Fields & permit.Fields };
                }
                changes[id] = new(grant,false,row.Automatic);
            }
            Commit(lease,preferences,pause,changes,Preview(archive,settings.Hidden,history,changes),resume);
            if (activating) Lock();
            return true;
        },true);
    }

    // Stage both views first. Until the signed pointer advances the previous
    // policy still selects its original database and private authorizations.
    private void Commit(PrivacyAccess lease, ProtectedPreferences preferences, bool pause,
        Dictionary<Guid,Authorization> changes, PrivacyMovie[] visible, bool resume=false)
    {
        var next = PrivacyPolicy.Compile(preferences.Settings,pause,preferences.Excluded,vault.MatchingKey);
        var archive = new PrivacyArchive(lease.Owner.Database,next.Revision);
        archive.Stage(preferences, changes);
        PublicHistory.Replace(root,vault,next.Revision,visible);
        var previous = policy;
        vault.SetPolicy(lease.Owner,next.Encode());
        policy = next;
        if(resume){vault.Resume(lease.Owner);guestPaused=false;}
        foreach (var other in access.Where(x=>x!=lease).ToArray()) Release(other);
        try
        {
            Reevaluate();
            // Editing a display grant or an idle timeout must not cause a
            // fresh media epoch, a timing gap or reprocessing of queued data.
            if (resume || captureRevision < 0 || previous.Stopped != next.Stopped ||
                previous.Paused != next.Paused || previous.Options.Active != next.Options.Active ||
                previous.Options.Original != next.Options.Original ||
                !previous.Folders.SequenceEqual(next.Folders) ||
                !previous.Excluded.SequenceEqual(next.Excluded))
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

public sealed class PrivacyAccess : IDisposable
{
    private readonly PrivacyService service;
    internal VaultOwner Owner { get; }
    public bool Revoked { get; internal set; }
    internal PrivacyAccess(PrivacyService service, VaultOwner owner) { this.service=service; Owner=owner; }
    public PrivacySettings Settings => service.Use(this,a=>a.Preferences().Settings);
    public string[] ExcludedDirectories => service.Use(this,a=>a.Preferences().Excluded);
    public void SetExcludedDirectories(string[] paths) => service.Save(this, exclusions:paths);
    public void Resume() => service.Save(this,resume:true);
    public void Delete(Guid sessionId) => service.Delete(this,sessionId);
    public IReadOnlyList<PrivacyHistory> History() => service.Use(this,a=>a.History(),true);
    public IReadOnlyList<PrivacyNow> Current() => service.Use(this,_=>service.Snapshot());
    public void KeepPrivate(Guid instance, Guid sessionId) => service.Use(this,_=>service.Override(instance,sessionId,false));
    public void StopRecording(Guid instance, Guid sessionId) => service.Use(this,_=>service.Override(instance,sessionId,true));
    public IReadOnlyList<PrivacyMovie> Preview(bool hidden, IReadOnlyList<PrivacyGrant> grants) => service.Share(this,hidden,grants,false);
    public void Share(bool hidden, IReadOnlyList<PrivacyGrant> grants) => service.Share(this,hidden,grants,true);
    public void Save(PrivacySettings settings) => service.Save(this,settings);
    public void Backup(string destination) => service.Backup(this,destination);
    public void Restore(string targetPassword,string path,string backupCredential,bool recovery)
        => service.Restore(this,targetPassword,path,backupCredential,recovery);

    public void Export(string path)
    {
        var full = Path.GetFullPath(path);
        service.CheckDestination(full);
        var temp = full + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try
        {
            var rows = History();
            using (var output = new FileStream(temp,FileMode.CreateNew,FileAccess.Write,FileShare.None))
            using (var json = new Utf8JsonWriter(output))
            {
                json.WriteStartArray();
                foreach (var row in rows)
                {
                    service.Use(this,_=>true);
                    JsonSerializer.Serialize(json,row.Session);
                }
                json.WriteEndArray();
            }
            service.Use(this,_=>{File.Move(temp, full, true);return true;});
        }
        finally { if(File.Exists(temp)) File.Delete(temp); }
    }
    public void Dispose() => service.Release(this);
}
