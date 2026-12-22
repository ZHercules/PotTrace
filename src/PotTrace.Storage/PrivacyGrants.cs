using System.Security.Cryptography;
using System.Text.Json;

namespace PotTrace.Storage;

public enum GrantAction { Add, MakePrivate, Edit, Transfer, ReleaseLimit, AuthorizeOne }
public sealed record GrantRequest(Guid[] Ids, GrantAction Action, string? Alias=null,
    VisibleFields Fields=VisibleFields.Summary);

// Before and After describe only the affected public groups. While hidden or
// concealed these are owner-only previews of publication after resuming.
public sealed record GrantReview(Guid Token, int Changed, int Withdrawn, int NewlyPrivate, int Unchanged,
    int SkippedPrivate, int SkippedAutomatic, int SkippedIncomplete, PrivacyMovie[] Before, PrivacyMovie[] After,
    bool Hidden, int SkippedRestricted);

internal sealed record GrantDraft(Guid Token, Guid Revision, byte[] Stamp, Guid[] Ids, HashSet<string> Groups,
    Dictionary<Guid,Authorization> Edits, string? Release);

public sealed partial class PrivacyAccess
{
    internal GrantDraft? PendingGrants { get; set; }

    public GrantReview PreviewGrants(GrantRequest request) => Worker == null
        ? service.PreviewGrants(this,request) : Remote<GrantReview>(Operation.PreviewGrants,request);

    public void ApplyGrants(Guid token)
    {
        if (Worker == null) service.ApplyGrants(this,token);
        else Remote<bool>(Operation.ApplyGrants,token);
    }
}

public sealed partial class PrivacyService
{
    private ProtectedPreferences GrantPreferences(PrivacyArchive archive)
    {
        var preferences = archive.Preferences();
        if (policy.RequiresGroupLimits != (preferences.GroupLimits.Count > 0)) throw new InvalidDataException();
        return preferences;
    }

    private static Dictionary<Guid,Authorization> CurrentGrants(PrivacyHistory[] rows) =>
        rows.Where(x=>x.Grant!=null || x.ExplicitPrivate).ToDictionary(x=>x.Session.SessionId,
            x=>new Authorization(x.Grant,x.ExplicitPrivate,x.Automatic));

    // Preserve the previous effective intersection even when the strictest
    // grant moves or disappears. Store only additional restrictions. A group
    // whose remaining grants already enforce the limit needs no extra entry.
    private static ProtectedPreferences WithLimits(ProtectedPreferences preferences, PrivacyHistory[] history,
        Dictionary<Guid,Authorization> next, string? release = null)
    {
        static Dictionary<string,VisibleFields> Intersection(IEnumerable<PrivacyGrant?> grants)
        {
            var result = new Dictionary<string,VisibleFields>(StringComparer.Ordinal);
            foreach (var grant in grants.OfType<PrivacyGrant>())
            {
                var name = PublicHistory.Name(grant);
                result[name] = result.GetValueOrDefault(name, grant.Fields) & grant.Fields;
            }
            return result;
        }
        var before = Intersection(history.Select(x=>x.Grant));
        var after = Intersection(next.Values.Select(x=>x.Grant));
        var limits = new Dictionary<string,VisibleFields>(StringComparer.Ordinal);
        foreach (var (name,fields) in after)
        {
            if (name == release || !before.TryGetValue(name,out var prior)) continue;
            prior &= preferences.GroupLimits.GetValueOrDefault(name,prior);
            if ((fields & prior) != fields) limits[name] = fields & prior;
        }
        return preferences with { GroupLimits=limits };
    }

    private bool WithdrawForDeletion(PrivacyAccess lease, PrivacyArchive archive, IReadOnlySet<Guid> ids) =>
        Withdraw(lease,archive,ids,deleting:true);

    private bool Withdraw(PrivacyAccess lease, PrivacyArchive archive, IReadOnlySet<Guid> ids, bool deleting)
    {
        var history = archive.AuthorizationHistory(ids);
        var selected = history.Where(row=>ids.Contains(row.Session.SessionId)).ToArray();
        if (selected.Length!=ids.Count || selected.Any(x=>x.Session.EndedUtc==null))
            throw new InvalidOperationException("Playback changed");
        if (!selected.Any(x=>x.Grant!=null || !deleting && !x.ExplicitPrivate)) return false;
        var next = CurrentGrants(history);
        foreach (var row in selected)
            if (!deleting || row.Grant!=null) next[row.Session.SessionId] = new(null,true,false);
        var preferences = WithLimits(GrantPreferences(archive),history,next);
        Commit(lease,preferences,policy.Paused,next,Preview(archive,preferences,history,next));
        return true;
    }

    // Any automatic grant in either the old or new public group can change
    // the preview without rotating the policy. Also check source regrouping,
    // which leaves the original Session payload unchanged.
    private static byte[] GrantStamp(Database db, Guid[] ids, HashSet<string> groups, PrivacyHistory[] history)
    {
        using var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        using var c = db.Open();
        using var cmd = Database.Command(c,null,"""
            SELECT s.Payload,sg.GroupId,m.DisplayName FROM json_each($ids) j
            CROSS JOIN Session s ON s.Id=j.value
            JOIN SourceGroup sg ON sg.SourceId=s.SourceId JOIN LibraryMovie m ON m.GroupId=sg.GroupId
            WHERE s.Valid=1 ORDER BY j.key
            """,("$ids",JsonSerializer.Serialize(ids)));
        using var reader = cmd.ExecuteReader();
        while (reader.Read())
            hash.AppendData(JsonSerializer.SerializeToUtf8Bytes(new[] { reader.GetString(0),reader.GetString(1),reader.GetString(2) }));
        foreach (var row in history)
            if (row.Grant is {} grant && groups.Contains(PublicHistory.Name(grant)))
                hash.AppendData(JsonSerializer.SerializeToUtf8Bytes(row));
        return hash.GetHashAndReset();
    }

    internal GrantReview PreviewGrants(PrivacyAccess lease, GrantRequest request) => Use(lease, archive =>
    {
        lease.PendingGrants = null;
        var ids = request.Ids.Distinct().ToArray();
        if (!Enum.IsDefined(request.Action) || ids.Length==0 ||
            ids.Length!=1 && request.Action is GrantAction.Transfer or GrantAction.ReleaseLimit or GrantAction.AuthorizeOne)
            throw new ArgumentException("Invalid grant selection");
        var alias = request.Alias?.Trim();
        PrivacyPolicy.CheckFields(alias ?? "", request.Fields);
        var preferences = GrantPreferences(archive);
        var history = archive.AuthorizationHistory(ids);
        var selected = ids.ToHashSet();
        var before = CurrentGrants(history);
        var edits = new Dictionary<Guid,Authorization>();
        var groups = new HashSet<string>(StringComparer.Ordinal);
        string? release = null;
        int withdrawn=0, newlyPrivate=0, unchanged=0, denied=0, automatic=0, restricted=0, incomplete=ids.Length;
        foreach (var row in history)
        {
            var id = row.Session.SessionId;
            if (!selected.Contains(id) || row.Session.EndedUtc==null) continue;
            incomplete--;
            var grant = row.Grant;
            if (request.Action==GrantAction.MakePrivate)
            {
                if (row.ExplicitPrivate) { unchanged++; continue; }
                if (grant!=null) withdrawn++; else newlyPrivate++;
                edits[id] = new(null,true,false);
            }
            else if (request.Action==GrantAction.ReleaseLimit)
            {
                if (grant==null || !preferences.GroupLimits.ContainsKey(PublicHistory.Name(grant)))
                { unchanged++; continue; }
                release = PublicHistory.Name(grant);
            }
            else
            {
                bool add = request.Action is GrantAction.Add or GrantAction.AuthorizeOne;
                if (add != (grant==null) || request.Action==GrantAction.Transfer && !row.Automatic)
                { unchanged++; continue; }
                if (row.ExplicitPrivate && request.Action!=GrantAction.AuthorizeOne) { denied++; continue; }
                if (policy.HidesExisting(row.Session.SourcePath,vault.MatchingKey)) { restricted++; continue; }
                if (request.Action==GrantAction.Transfer)
                    edits[id] = new(grant,false,false);
                else
                {
                    if (row.Automatic && grant!=null && (alias!=null && alias!=grant.Alias ||
                        (request.Fields & grant.Fields)!=request.Fields)) { automatic++; continue; }
                    var updated = grant==null ? new PrivacyGrant(id,alias ?? "",request.Fields)
                        : grant with { Alias=alias ?? grant.Alias,Fields=request.Fields };
                    updated = Limit(updated,preferences.Settings);
                    if (grant==updated) { unchanged++; continue; }
                    edits[id] = new(updated,false,row.Automatic);
                    groups.Add(PublicHistory.Name(updated));
                }
            }
            if (grant!=null) groups.Add(PublicHistory.Name(grant));
        }
        var next = new Dictionary<Guid,Authorization>(before);
        foreach (var (id,entry) in edits) next[id] = entry;
        var updatedPreferences = WithLimits(preferences,history,next,release);
        var previous = Preview(archive,preferences,history,before,groups);
        var after = Preview(archive,updatedPreferences,history,next,groups);
        var token = Guid.NewGuid();
        lease.PendingGrants = new(token,policy.Revision,GrantStamp(lease.Owner.Database,ids,groups,history),
            ids,groups,edits,release);
        return new GrantReview(token,edits.Count+(release==null?0:1),withdrawn,newlyPrivate,unchanged,
            denied,automatic,incomplete,previous,after,preferences.Settings.Hidden,restricted);
    },true);

    internal void ApplyGrants(PrivacyAccess lease, Guid token) => Use(lease, archive =>
    {
        var draft = lease.PendingGrants;
        lease.PendingGrants = null;
        if (draft==null || draft.Token!=token || draft.Revision!=policy.Revision)
            throw new InvalidOperationException("Review sharing again");
        if (draft.Edits.Count==0 && draft.Release==null) return false;
        var history = archive.AuthorizationHistory(draft.Ids);
        if (!draft.Stamp.SequenceEqual(GrantStamp(lease.Owner.Database,draft.Ids,draft.Groups,history)))
            throw new InvalidOperationException("Sharing changed");
        var next = CurrentGrants(history);
        foreach (var (id,entry) in draft.Edits) next[id]=entry;
        var preferences = WithLimits(GrantPreferences(archive),history,next,draft.Release);
        Commit(lease,preferences,policy.Paused,next,Preview(archive,preferences,history,next));
        return true;
    },true);
}
