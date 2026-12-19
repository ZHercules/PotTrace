using PotTrace.Contracts;
using PotTrace.Core;
using System.Security.Cryptography;
using System.Text.Json;
using Microsoft.Data.Sqlite;

namespace PotTrace.Storage;

public sealed partial class PrivacyService
{
    private sealed record Live(PrivacyNow Now, PrivacyGrant? Permit, bool Private);
    private readonly SessionTracker tracker = new();
    private readonly Dictionary<Guid,Live> current = [];
    private readonly Dictionary<Guid,Guid> blocked = [];
    private readonly Dictionary<Guid,Guid> privateOpens = [];
    private readonly Dictionary<Guid,long> confirmed = [];
    public event Action<Guid,Guid>? StopRequested;
    public int RecordingCount { get { lock(gate) return current.Count; } }

    internal PrivacyNow[] Snapshot() => current.Values.Select(x=>x.Now).ToArray();

    public long Apply(PlaybackEvent item, CaptureMode mode, Func<PlaybackEvent,PlaybackEvent>? resolve = null)
    {
        var check = EventValidator.Validate(item);
        if (!check.IsValid) throw new InvalidDataException("Invalid playback event");
        lock(gate)
        {
            var id = item.InstanceId;
            if (captureRevision < 0 || item.CaptureRevision != captureRevision) return item.Sequence;
            if (confirmed.TryGetValue(id,out long seq) && seq >= item.Sequence) return seq;
            if (item.PrivacyLock) Lock();
            if (CaptureStopped || item.PrivacyLock && item.MediaEpoch == null)
            {
                Close(id);
                if(item.PrivacyLock)confirmed[id]=item.Sequence;
                return item.Sequence;
            }
            current.TryGetValue(id,out var previous);
            var closing = item.Kind is PlaybackEventKind.Stopped or PlaybackEventKind.Completed
                or PlaybackEventKind.MediaClosed or PlaybackEventKind.InstanceExited;
            if (item.MediaEpoch is not Guid epoch || epoch == Guid.Empty)
            {
                if (closing || item.Kind is PlaybackEventKind.Gap or PlaybackEventKind.Suspended) Close(id);
                return item.Sequence;
            }
            if (blocked.TryGetValue(id,out var suppressed) && suppressed == epoch) return item.Sequence;
            var same = previous?.Now.Session.MediaEpoch == epoch;
            if (!same && (closing || item.State is not (PlaybackState.Playing or PlaybackState.Paused))) return item.Sequence;
            blocked.Remove(id);
            if(privateOpens.GetValueOrDefault(id)!=epoch)privateOpens.Remove(id);
            var path = item.SourcePath ?? (same ? previous!.Now.Session.SourcePath : null);
            if (path == null || same && !string.Equals(path,previous!.Now.Session.SourcePath,StringComparison.OrdinalIgnoreCase))
            {
                Close(id);
                return item.Sequence;
            }
            var decision = same ? null : policy.Decide(path,vault.MatchingKey);
            if (decision?.Lock == true && !item.PrivacyLock) Lock();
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
            tracker.SetNextCaptureMode(mode);
            var before = tracker.ExportCheckpoint();
            try
            {
                var update = tracker.Apply(item);
                if (update.Sessions.Count != 0) CommitObservation(update,item,decision);
                confirmed[id] = item.Sequence;
                return item.Sequence;
            }
            catch { tracker.ImportCheckpoint(before); throw; }
        }
    }

    private void CommitObservation(EngineUpdate update, PlaybackEvent? sample, PrivacyPolicy.Decision? decision)
    {
        var endings = new Dictionary<Guid,Authorization>();
        var publications = new List<PrivacyMovie>();
        Live? open = null;
        foreach (var s in update.Sessions)
        {
            current.TryGetValue(s.InstanceId,out var old);
            bool same = old?.Now.Session.SessionId == s.SessionId;
            var grant = same ? old!.Permit : decision == null ? null : policy.Authorize(s,decision);
            bool explicitlyPrivate = same && old!.Private || privateOpens.GetValueOrDefault(s.InstanceId)==s.MediaEpoch;
            if(explicitlyPrivate)grant=null;
            if (sample?.Quality == ObservationQuality.Gap || s.Interruptions > 0) grant = null;
            if (s.EndedUtc != null)
            {
                bool normal = s.EndReason is "Stopped" or "Completed" or "MediaClosed" or "MediaChanged";
                if (s.IsValid && same && normal && grant != null && !explicitlyPrivate)
                {
                    endings[s.SessionId] = new(grant,false,true);
                    if (!policy.Options.Hidden) publications.Add(PublicHistory.Project(s,grant,update.Segments));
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
                return !current.TryGetValue(session.InstanceId,out var old) ||
                    !old.Now.Segments.Contains(segment);
            }).ToArray(),
            Timeline = update.Timeline.Where(t =>
            {
                var session = update.Sessions.First(x=>x.SessionId==t.SessionId);
                return !current.TryGetValue(session.InstanceId,out var old) ||
                    !old.Now.Session.IsValid || old.Now.Session.SessionId != t.SessionId ||
                    t.Sequence > old.Now.Latest.Sequence;
            }).ToArray()
        };
        var bytes = JsonSerializer.SerializeToUtf8Bytes(new SealedUpdate(Guid.NewGuid(),policy.Revision,increment,endings,sample?.ObservedAtUtc));
        try { vault.Append(bytes); }
        finally { CryptographicOperations.ZeroMemory(bytes); }
        foreach (var s in update.Sessions) current.Remove(s.InstanceId);
        if (open != null) current[open.Now.Instance] = open;

        // A failed public write must not cause the sealed transaction to be
        // re-sent. The next owner rebuild uses the sealed grant exactly once.
        foreach (var row in publications)
        {
            try { PublicHistory.Publish(root,vault,policy.Revision,row); }
            catch (Exception e) when (e is IOException or SqliteException or UnauthorizedAccessException or CryptographicException)
            { continue; }
            GuestChanged?.Invoke();
        }
    }

    private void Close(Guid id)
    {
        if (!current.ContainsKey(id)) return;
        var before = tracker.ExportCheckpoint();
        try { CommitObservation(tracker.Disconnect(id),null,null); }
        catch { tracker.ImportCheckpoint(before); throw; }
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

    private void Reevaluate()
    {
        foreach (var (id,live) in current.ToArray())
        {
            var result = policy.Decide(live.Now.Session.SourcePath,vault.MatchingKey);
            if (result.Deny || guestPaused)
            {
                if (!policy.Stopped) blocked[id] = live.Now.Session.MediaEpoch;
                Close(id);
            }
            else current[id] = live with { Permit=null,Now=live.Now with { MayPublish=false } };
        }
    }

    internal bool Override(Guid id, Guid sessionId, bool stop)
    {
        if (!current.TryGetValue(id,out var live) || live.Now.Session.SessionId != sessionId || live.Now.Waiting)
            throw new InvalidOperationException("Playback changed");
        privateOpens[id]=live.Now.Session.MediaEpoch;
        current[id] = live with { Private=true, Permit=null, Now=live.Now with { MayPublish=false } };
        if (stop)
        {
            blocked[id] = live.Now.Session.MediaEpoch;
            StopRequested?.Invoke(id,live.Now.Session.MediaEpoch);
            Close(id);
        }
        return true;
    }
}
