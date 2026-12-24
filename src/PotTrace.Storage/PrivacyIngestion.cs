using PotTrace.Contracts;
using PotTrace.Core;
using System.Security.Cryptography;
using System.Text.Json;

namespace PotTrace.Storage;

public sealed partial class PrivacyService
{
    // Keep the existing JSON contract for older archives and offline
    // recovery. UTF-8 paths need no ASCII escape expansion inside the box.
    private static readonly JsonSerializerOptions InboxJson = new()
    {
        Encoder=System.Text.Encodings.Web.JavaScriptEncoder.Create(System.Text.Unicode.UnicodeRanges.All),
        DefaultIgnoreCondition=System.Text.Json.Serialization.JsonIgnoreCondition.WhenWritingNull
    };
    private sealed record LiveSession(PrivacyNow Now, PrivacyGrant? Permit, bool Private);
    private readonly SessionTracker tracker = new();
    private readonly Dictionary<Guid,LiveSession> current = [];
    private readonly Dictionary<Guid,Guid> blocked = [];
    private readonly System.Collections.Concurrent.ConcurrentDictionary<Guid,Guid> deleted = new();
    public bool AnyTimingBlock(Guid instance) => deleted.ContainsKey(instance);
    private readonly Dictionary<Guid,Guid> privateOpens = [];
    private readonly Dictionary<Guid,long> confirmed = [];
    private volatile bool spacePaused;
    public bool SpacePaused => spacePaused;
    private readonly Dictionary<Guid,Guid> interrupted = [];
    private readonly Dictionary<Guid,long> skippedThrough = [];
    public event Action<Guid,Guid>? StopRequested;
    public int RecordingCount { get { lock(gate) return current.Count; } }
    public Guid[]? RecordingInstances()
    {
        if (!Monitor.TryEnter(gate)) return null;
        try { return current.Values.Any(x=>x.Now.Waiting) ? null : current.Keys.ToArray(); }
        finally { Monitor.Exit(gate); }
    }

    internal PrivacyNow[] Snapshot() => current.Values.Select(x=>x.Now).ToArray();

    public long Apply(PlaybackEvent item, CaptureMode mode, Func<PlaybackEvent,PlaybackEvent>? resolve = null)
    {
        var check = EventValidator.Validate(item);
        if (!check.IsValid) throw new InvalidDataException("Invalid playback event");
        lock(gate)
        {
            var id = item.InstanceId;
            if (captureRevision < 0 || item.CaptureRevision != captureRevision) return item.Sequence;
            if (skippedThrough.GetValueOrDefault(id)>=item.Sequence) return 0;
            if (confirmed.TryGetValue(id,out long seq) && seq >= item.Sequence) return seq;
            if (NeedsRescue) return item.Sequence;
            if (item.Kind==PlaybackEventKind.InstanceExited && vault.Restrictions.ContainsKey(id))
                vault.Restrict(id,null);
            if (item.PrivacyLock && !policy.Options.AutoLockDisabled) Lock();
            if (CaptureStopped || item.PrivacyLock && item.MediaEpoch == null)
            {
                Close(id);
                if(item.PrivacyLock)confirmed[id]=item.Sequence;
                return item.Sequence;
            }
            if (!DiskSpace.CanRecordIn(vault.InboxFolder,spacePaused) ||
                !DiskSpace.CanRecord(VaultFiles.BindingPath(root),spacePaused))
            {
                spacePaused=true;
                CancelBackup();
                foreach (var (instance,live) in current)
                    interrupted[instance]=live.Now.Session.MediaEpoch;
                if (item.MediaEpoch is Guid skipped) interrupted[id]=skipped;
                StopAll();
                skippedThrough[id]=item.Sequence;
                return 0;
            }
            if (spacePaused) StopAll(); // Retry a failed close before accepting a fresh anchor.
            spacePaused=false;
            current.TryGetValue(id,out var previous);
            var closing = item.Kind is PlaybackEventKind.Stopped or PlaybackEventKind.Completed
                or PlaybackEventKind.MediaClosed or PlaybackEventKind.InstanceExited;
            if (item.MediaEpoch is not Guid epoch || epoch == Guid.Empty)
            {
                if (closing || item.Kind is PlaybackEventKind.Gap or PlaybackEventKind.Suspended) Close(id);
                return item.Sequence;
            }
            if (blocked.TryGetValue(id,out var suppressed) && suppressed == epoch) return item.Sequence;
            if (deleted.TryGetValue(id,out var removed) && removed == epoch) return item.Sequence;
            var same = previous?.Now.Session.MediaEpoch == epoch;
            if (!same && (closing || item.State is not (PlaybackState.Playing or PlaybackState.Paused))) return item.Sequence;
            if (vault.Restrictions.TryGetValue(id,out var oldRestriction) && oldRestriction.Epoch!=epoch)
                vault.Restrict(id,null);
            blocked.Remove(id);
            deleted.TryRemove(id,out _);
            if(privateOpens.GetValueOrDefault(id)!=epoch)privateOpens.Remove(id);
            var path = item.SourcePath ?? (same ? previous!.Now.Session.SourcePath : null);
            if (path == null || same && !string.Equals(path,previous!.Now.Session.SourcePath,StringComparison.OrdinalIgnoreCase))
            {
                Close(id);
                return item.Sequence;
            }
            if (interrupted.GetValueOrDefault(id)!=epoch) interrupted.Remove(id);
            var decision = same ? null : policy.Decide(path,vault.MatchingKey);
            if (decision?.Lock == true && !item.PrivacyLock && !policy.Options.AutoLockDisabled) Lock();
            if (decision?.Deny == true)
            {
                Close(id);
                blocked[id] = epoch;
                confirmed[id] = item.Sequence;
                return item.Sequence;
            }
            if (same && previous != null && (item.MonotonicMs < previous.Now.Latest.MonotonicMs ||
                previous.Now.Waiting || seq > 0 && item.Sequence != seq+1 ||
                item.Kind is PlaybackEventKind.Suspended or PlaybackEventKind.Gap))
                item = item with { Quality=ObservationQuality.Gap };
            // Resolve file identity only after the policy allows the new source.
            item = item with { SourcePath=path };
            if (resolve != null) item = resolve(item);
            if (CaptureStopped) return item.Sequence;
            tracker.SetNextCaptureMode(mode);
            var rollback = tracker.PrepareRollback(id);
            try
            {
                var update = tracker.Apply(item);
                if (CaptureStopped) { rollback(); return item.Sequence; }
                if (update.Sessions.Count != 0 && !CommitObservation(update,item,decision))
                {
                    rollback();
                    return item.Sequence;
                }
                confirmed[id] = item.Sequence;
                skippedThrough.Remove(id);
                return item.Sequence;
            }
            catch { rollback(); throw; }
        }
    }

    private bool CommitObservation(EngineUpdate update, PlaybackEvent? sample, PrivacyPolicy.Decision? decision)
    {
        var endings = new Dictionary<Guid,Authorization>();
        var publications = new List<(PrivacyMovie Row,VisibleFields Fields)>();
        LiveSession? open = null;
        foreach (var s in update.Sessions)
        {
            current.TryGetValue(s.InstanceId,out var old);
            bool same = old?.Now.Session.SessionId == s.SessionId;
            var grant = same ? old!.Permit : decision == null ? null : policy.Authorize(s,decision);
            bool explicitlyPrivate = same && old!.Private || privateOpens.GetValueOrDefault(s.InstanceId)==s.MediaEpoch;
            if(explicitlyPrivate || interrupted.GetValueOrDefault(s.InstanceId)==s.MediaEpoch)grant=null;
            if (sample?.Quality == ObservationQuality.Gap || s.Interruptions > 0) grant = null;
            if (s.EndedUtc != null)
            {
                bool normal = s.EndReason is "Stopped" or "Completed" or "MediaClosed" or "MediaChanged";
                if (s.IsValid && same && normal && grant != null && !explicitlyPrivate)
                {
                    endings[s.SessionId] = new(grant,false,true);
                    if (!policy.Options.Hidden) publications.Add((PublicHistory.Project(s,grant,update.Segments),grant.Fields));
                }
                else if (s.IsValid && explicitlyPrivate) endings[s.SessionId] = new(null,true,false);
            }
            else if (sample != null)
            {
                open = new(new(s.InstanceId,s,sample,update.Segments.Where(x=>x.SessionId == s.SessionId).ToArray(),
                    grant != null),grant,explicitlyPrivate);
            }
        }

        // The tracker snapshots cumulative rows. Only changed detail belongs
        // in the sealed increment. Simple mode never exports its positions.
        var increment = update with {
            Segments = update.Segments.Where(segment =>
            {
                var session = update.Sessions.First(x=>x.SessionId==segment.SessionId);
                if (!current.TryGetValue(session.InstanceId,out var old) ||
                    old.Now.Session.SessionId!=segment.SessionId || old.Now.Segments.Length==0) return true;
                // Finished segments never change. Only the last visible one
                // may have been extended or closed since the preceding sample.
                var last=old.Now.Segments[^1];
                return segment.Order>last.Order || segment.Order==last.Order && segment!=last;
            }).ToArray(),
            Timeline = update.Timeline.Where(t =>
            {
                var session = update.Sessions.First(x=>x.SessionId==t.SessionId);
                return !current.TryGetValue(session.InstanceId,out var old) ||
                    !old.Now.Session.IsValid || old.Now.Session.SessionId != t.SessionId ||
                    t.Sequence > old.Now.Latest.Sequence;
            }).ToArray()
        };
        var bytes = JsonSerializer.SerializeToUtf8Bytes(new SealedUpdate(Guid.NewGuid(),policy.Revision,increment,endings,sample?.ObservedAtUtc),InboxJson);
        try
        {
            // Concealment can revoke the sample during projection or serialization.
            // A disconnect only closes the last already-confirmed observation.
            if (sample!=null && CaptureStopped) return false;
            vault.Append(bytes,publications.Count switch
            {
                0 => null,
                1 => Guid.ParseExact(publications[0].Row.Key,"N"),
                _ => Guid.Empty
            });
        }
        finally { CryptographicOperations.ZeroMemory(bytes); }
        foreach (var s in update.Sessions) current.Remove(s.InstanceId);
        if (open != null) current[open.Now.Instance] = open;

        // A failed public write must not cause the sealed transaction to be
        // re-sent. The next owner rebuild uses the sealed grant exactly once.
        foreach (var (row,fields) in publications)
            Publish(row,fields);
        return true;
    }

    private void Close(Guid id)
    {
        if (!current.ContainsKey(id)) return;
        var rollback = tracker.PrepareRollback(id);
        try { CommitObservation(tracker.Disconnect(id),null,null); }
        catch { rollback(); throw; }
    }

    public bool WaitForReconnect(Guid id)
    {
        lock(gate)
        {
            if(!current.TryGetValue(id,out var live))return false;
            current[id]=live with { Permit=null,Now=live.Now with {Waiting=true,MayPublish=false} };
            return true;
        }
    }

    public void Disconnect(Guid id)
    {
        lock(gate)
        {
            Close(id);
        }
    }

    private void StopAll()
    {
        foreach (var id in current.Keys.ToArray()) Close(id);
    }

    private void Reevaluate(PrivacyPolicy previous)
    {
        var before=previous.Options;
        var after=policy.Options;
        // Compare compiled rules separately. Empty raw arrays may have
        // different identities after crossing the worker boundary.
        bool samePublishingPolicy=before with { IdleMinutes=after.IdleMinutes,AutoLockDisabled=after.AutoLockDisabled,
                MouseEntry=after.MouseEntry,Shortcuts=after.Shortcuts,
                Directories=after.Directories,Rules=after.Rules } == after
            && previous.Paused==policy.Paused && previous.Folders.SequenceEqual(policy.Folders)
            && previous.Excluded.SequenceEqual(policy.Excluded) && previous.Rules.SequenceEqual(policy.Rules);
        foreach (var (id,live) in current.ToArray())
        {
            var result = policy.Decide(live.Now.Session.SourcePath,vault.MatchingKey);
            if (result.Deny || guestPaused)
            {
                if (!policy.Stopped) blocked[id] = live.Now.Session.MediaEpoch;
                Close(id);
            }
            else if (!samePublishingPolicy) current[id] = live with { Permit=null,Now=live.Now with { MayPublish=false } };
        }
    }

    internal bool Override(Guid id, Guid sessionId, bool stop)
    {
        if (!current.TryGetValue(id,out var live) || live.Now.Session.SessionId != sessionId || live.Now.Waiting)
            throw new InvalidOperationException("Playback changed");
        Restrict(live,stop ? Restriction.Stopped : Restriction.Private);
        return true;
    }
}
