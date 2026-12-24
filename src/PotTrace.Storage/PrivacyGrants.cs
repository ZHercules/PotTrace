using System.Security.Cryptography;
using System.Text.Json;

namespace PotTrace.Storage;

public enum GrantAction { Add, MakePrivate, Edit, Transfer, ReleaseLimit, AuthorizeOne, UseMovieTitle }
public enum SyncScope { Selected, AllExisting, Hidden, AnonymousTitles }
public sealed record VisibilitySync(SyncScope Scope, VisibleFields? Fields = null);
// For new manual grants null selects each reviewed library title, "" explicitly
// requests anonymity. For Edit, null keeps the previous alias.
public sealed record GrantRequest(Guid[] Ids, GrantAction Action, string? Alias=null,
    VisibleFields Fields=VisibleFields.Summary);

// Before and After describe only the affected public groups. While hidden or
// concealed these are owner-only previews of publication after resuming.
public sealed record GrantReview(Guid Token, int Changed, int Withdrawn, int NewlyPrivate, int Unchanged,
    int SkippedPrivate, int SkippedAutomatic, int SkippedIncomplete, PrivacyMovie[] Before, PrivacyMovie[] After,
    bool Hidden, int SkippedRestricted);

internal sealed record GrantDraft(Guid Token, Guid Revision, byte[] Stamp, Guid[] Ids, HashSet<string> Groups,
    Dictionary<Guid,Authorization> Edits, string? Release, bool? Hidden=null,
    HashSet<string>? ReviewedGroups=null, bool EnableClock=false);

public sealed partial class PrivacyAccess
{
    internal GrantDraft? PendingGrants { get; set; }

    public GrantReview PreviewSync(VisibilitySync request) => Worker == null
        ? service.PreviewSync(this,request) : Remote<GrantReview>(Operation.PreviewSync,request);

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
        Dictionary<Guid,Authorization> next, string? release = null, HashSet<string>? reviewedGroups=null)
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
            if (name == release || reviewedGroups?.Contains(name)==true || !before.TryGetValue(name,out var prior)) continue;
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
    private static byte[] TargetStamp(Database db, Guid[] ids, Dictionary<Guid,string>? titles = null)
    {
        using var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        using var c = db.Open();
        using var cmd = Database.Command(c,null,"""
            SELECT s.Payload,sg.GroupId,m.DisplayName,s.Id FROM json_each($ids) j
            CROSS JOIN Session s ON s.Id=j.value
            JOIN SourceGroup sg ON sg.SourceId=s.SourceId JOIN LibraryMovie m ON m.GroupId=sg.GroupId
            WHERE s.Valid=1 ORDER BY j.key
            """,("$ids",JsonSerializer.Serialize(ids)));
        using var reader = cmd.ExecuteReader();
        while (reader.Read())
        {
            hash.AppendData(JsonSerializer.SerializeToUtf8Bytes(new[] { reader.GetString(0),reader.GetString(1),reader.GetString(2) }));
            if (titles != null) titles[reader.GetGuid(3)] = PrivacyGrant.TitleAlias(reader.GetString(2));
        }
        return hash.GetHashAndReset();
    }

    private static byte[] GrantStamp(byte[] targets, HashSet<string> groups, PrivacyHistory[] history)
    {
        using var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        hash.AppendData(targets);
        foreach (var row in history.Where(x=>x.Grant!=null).OrderBy(x=>x.Session.SessionId))
            if (row.Grant is {} grant && groups.Contains(PublicHistory.Name(grant)))
                hash.AppendData(JsonSerializer.SerializeToUtf8Bytes(row));
        return hash.GetHashAndReset();
    }

    internal GrantReview PreviewSync(PrivacyAccess lease, VisibilitySync request) => Use(lease, archive =>
    {
        lease.PendingGrants = null;
        if (!Enum.IsDefined(request.Scope)) throw new ArgumentException();
        if (request.Fields is {} mask) PrivacyPolicy.CheckFields("",mask);
        var preferences = GrantPreferences(archive);
        var hidden = request.Scope == SyncScope.Hidden ||
            request.Scope == SyncScope.AnonymousTitles && preferences.Settings.Hidden;
        // Build the selection inside the authenticated worker. Only ended
        // sessions present in this review can enter the resulting grant set.
        var all = request.Scope==SyncScope.AllExisting;
        var history = all ? archive.History() : archive.AuthorizationHistory();
        var ids = history.Where(r=>all ? r.Session.EndedUtc!=null && !r.ExplicitPrivate : r.Grant!=null)
            .Select(r=>r.Session.SessionId).ToArray();
        var titles = new Dictionary<Guid,string>();
        var targets = TargetStamp(lease.Owner.Database,ids,titles);
        var next = CurrentGrants(history);
        var edits = new Dictionary<Guid,Authorization>();
        var groups = new HashSet<string>(StringComparer.Ordinal);
        bool syncFields=request.Fields.HasValue && request.Scope is SyncScope.Selected or SyncScope.AllExisting;
        bool enableClock=syncFields && request.Fields!.Value.HasFlag(VisibleFields.Clock);
        // This is an explicit, reviewed clock opt-in. Other field limits remain in force.
        if (enableClock)
        {
            if (!preferences.Settings.FieldLimit.HasFlag(VisibleFields.Summary|VisibleFields.Details))
                throw new InvalidOperationException("Clock prerequisites are disabled");
            preferences=preferences with {Settings=preferences.Settings with {FieldLimit=VisibleFields.All}};
        }
        var manual = new HashSet<Guid>();
        int denied=0, restricted=0, unchanged=0;
        foreach (var row in history)
        {
            if (row.Grant is {} existing) groups.Add(PublicHistory.Name(existing));
            if (row.ExplicitPrivate) { denied++; continue; }
            if (row.Session.EndedUtc==null || request.Scope==SyncScope.Hidden) continue;
            var id = row.Session.SessionId;
            if (policy.HidesExisting(row.Session.SourcePath,vault.MatchingKey)) { restricted++; continue; }
            var prior = row.Grant;
            if (prior == null && request.Scope!=SyncScope.AllExisting) continue;
            var name = prior is { Alias.Length:>0 } ? prior.Alias : titles.GetValueOrDefault(id,"");
            var fields = request.Scope==SyncScope.AnonymousTitles ? prior!.Fields :
                request.Fields ?? prior?.Fields ?? (VisibleFields.Count | VisibleFields.Played);
            if (row.Automatic) fields &= prior!.Fields;
            else if (syncFields) manual.Add(id);
            var updated = Limit(prior==null ? new(id,name,fields) : prior with { Alias=name, Fields=fields },preferences.Settings);
            if (updated==prior) { unchanged++; continue; }
            groups.Add(PublicHistory.Name(updated));
            edits[id] = next[id] = new(updated,false,row.Automatic);
        }
        // Only relax a prior intersection when every remaining member has
        // received the owner's explicit field selection in this same review.
        var reviewed=next.Where(x=>x.Value.Grant!=null)
            .GroupBy(x=>PublicHistory.Name(x.Value.Grant!),StringComparer.Ordinal)
            .Where(g=>g.All(x=>manual.Contains(x.Key))).Select(g=>g.Key).ToHashSet(StringComparer.Ordinal);
        var updatedPreferences = WithLimits(preferences,history,next,reviewedGroups:reviewed);
        int released=reviewed.Count(name=>preferences.GroupLimits.ContainsKey(name));
        var before = Preview(archive,preferences,history,CurrentGrants(history),groups);
        var after = Preview(archive,updatedPreferences,history,next,groups);
        var token = Guid.NewGuid();
        lease.PendingGrants = new(token,policy.Revision,GrantStamp(targets,groups,history),ids,groups,edits,null,hidden,reviewed,enableClock);
        return new GrantReview(token,edits.Count+released,0,0,unchanged,denied,0,0,before,after,hidden,restricted);
    },true);

    internal GrantReview PreviewGrants(PrivacyAccess lease, GrantRequest request) => Use(lease, archive =>
    {
        lease.PendingGrants = null;
        var ids = request.Ids.Distinct().ToArray();
        if (!Enum.IsDefined(request.Action) || ids.Length==0 ||
            ids.Length!=1 && request.Action is GrantAction.Transfer or GrantAction.ReleaseLimit or GrantAction.AuthorizeOne)
            throw new ArgumentException("Invalid grant selection");
        var alias = request.Alias?.Trim();
        PrivacyPolicy.CheckFields(alias ?? "", request.Fields);
        bool byTitle = request.Action == GrantAction.UseMovieTitle ||
            alias == null && request.Action is GrantAction.Add or GrantAction.AuthorizeOne;
        Dictionary<Guid,string>? titles = byTitle ? new() : null;
        var targets = TargetStamp(lease.Owner.Database, ids, titles);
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
                else if (request.Action==GrantAction.UseMovieTitle)
                {
                    if (row.Automatic) { automatic++; continue; }
                    var title = titles!.GetValueOrDefault(id, "");
                    if (grant is not { Alias.Length: 0 } || title.Length == 0) { unchanged++; continue; }
                    var updated = Limit(grant with { Alias = title }, preferences.Settings);
                    edits[id] = new(updated, false, false);
                    groups.Add(PublicHistory.Name(updated));
                }
                else
                {
                    if (row.Automatic && grant!=null && (alias!=null && alias!=grant.Alias ||
                        (request.Fields & grant.Fields)!=request.Fields)) { automatic++; continue; }
                    var updated = grant==null ? new PrivacyGrant(id,alias ?? titles!.GetValueOrDefault(id,""),request.Fields)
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
        lease.PendingGrants = new(token,policy.Revision,GrantStamp(targets,groups,history),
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
        if (draft.Edits.Count==0 && draft.Release==null && draft.Hidden==null) return false;
        var history = archive.AuthorizationHistory(draft.Ids);
        if (draft.Hidden != null && history.Where(r=>r.Grant!=null).Select(r=>r.Session.SessionId).Except(draft.Ids).Any())
            throw new InvalidOperationException("Sharing changed");
        if (!draft.Stamp.SequenceEqual(GrantStamp(TargetStamp(lease.Owner.Database,draft.Ids),draft.Groups,history)))
            throw new InvalidOperationException("Sharing changed");
        var next = CurrentGrants(history);
        foreach (var (id,entry) in draft.Edits) next[id]=entry;
        var preferences = WithLimits(GrantPreferences(archive),history,next,draft.Release,draft.ReviewedGroups);
        if (draft.EnableClock) preferences=preferences with {Settings=preferences.Settings with {FieldLimit=VisibleFields.All}};
        if (draft.Hidden is bool hidden) preferences=preferences with {Settings=preferences.Settings with {Hidden=hidden}};
        Commit(lease,preferences,policy.Paused,next,Preview(archive,preferences,history,next));
        return true;
    },true);
}
