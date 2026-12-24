namespace PotTrace.App.Views;

using PotTrace.Storage;

// A draft belongs to a single unlocked window. It never mutates a grant in
// the saved snapshot, including when a page is filtered or a preview is open.
public sealed class PrivacySelection
{
    private readonly Dictionary<Guid, PrivacyGrant> original;
    private readonly Dictionary<Guid, PrivacyGrant> selected;
    private readonly Func<PrivacyHistory,string> movieName;
    private readonly Dictionary<Guid,string> defaultTitles = [];
    private readonly bool initiallyHidden;
    private readonly VisibleFields limit;
    private bool hidden;
    public bool Hidden
    {
        get => hidden;
        set { if (value != hidden) Reviewed = false; hidden = value; }
    }
    public bool Reviewed { get; set; }
    public bool Anonymous { get; private set; }
    public VisibleFields Fields { get; private set; } = VisibleFields.Count | VisibleFields.Played;
    public int Count => selected.Count;
    public int Added => selected.Keys.Count(id => !original.ContainsKey(id));
    public int Removed => original.Keys.Count(id => !selected.ContainsKey(id));
    public bool RequiresPreview => !Reviewed && ((initiallyHidden && !Hidden) || Added > 1 ||
        selected.Values.Any(g => !original.ContainsKey(g.SessionId) && g.Alias.Length > 0) ||
        Removed > 1 || original.Values.Any(x => selected.TryGetValue(x.SessionId, out var current) && current != x));
    public bool Dirty => hidden != initiallyHidden || GrantsChanged;
    public bool GrantsChanged => original.Count != selected.Count ||
        original.Values.Any(x => !selected.TryGetValue(x.SessionId, out var current) || current != x);
    public PrivacyGrant[] Grants => selected.Values.ToArray();
    public SharingSnapshot Original => new(initiallyHidden, original.Values.ToArray());
    public PrivacyGrant? Get(Guid id) => selected.GetValueOrDefault(id);

    public PrivacySelection(IEnumerable<PrivacyHistory> rows, bool hidden,
        VisibleFields limit = VisibleFields.Summary | VisibleFields.Details, Func<PrivacyHistory,string>? movieName = null)
    {
        this.movieName = movieName ?? (item => System.IO.Path.GetFileNameWithoutExtension(item.Session.SourcePath));
        this.limit = AllowedFields(limit);
        Fields &= this.limit;
        original = rows.Select(x => x.Grant).OfType<PrivacyGrant>().ToDictionary(g => g.SessionId);
        selected = new(original);
        initiallyHidden = this.hidden = hidden;
    }

    public static bool CanBulk(PrivacyHistory row) =>
        row.Session.IsValid && row.Session.EndedUtc!=null && !row.ExplicitPrivate;

    public (int Count,bool? Checked) BulkState(IEnumerable<PrivacyHistory> rows)
    {
        int count=0, included=0;
        foreach (var row in rows.Where(CanBulk))
        {
            count++;
            if (selected.ContainsKey(row.Session.SessionId)) included++;
        }
        return (count, included==0 ? false : included==count ? true : null);
    }

    public void Set(PrivacyHistory item, bool include, bool bulk = false)
    {
        var session = item.Session;
        if (!session.IsValid || session.EndedUtc == null || (bulk && include && !CanBulk(item))) return;
        var id = session.SessionId;
        if (include == selected.ContainsKey(id)) return;
        Reviewed = false;
        if (!include)
        {
            selected.Remove(id);
            defaultTitles.Remove(id);
        }
        else if (original.TryGetValue(id, out var grant)) selected[id] = grant;
        else
        {
            var name = PrivacyGrant.TitleAlias(movieName(item));
            defaultTitles[id] = name;
            selected[id] = new(id, Anonymous ? "" : name, Fields);
        }
    }

    public void SetAnonymous(bool anonymous)
    {
        if (Anonymous == anonymous) return;
        Anonymous = anonymous;
        Reviewed = false;
        foreach (var (id,title) in defaultTitles)
            selected[id] = selected[id] with { Alias = anonymous ? "" : title };
    }

    public static VisibleFields AllowedFields(VisibleFields fields)
    {
        if (!fields.HasFlag(VisibleFields.Count | VisibleFields.Played)) fields &= ~VisibleFields.Details;
        return fields.HasFlag(VisibleFields.Summary | VisibleFields.Details) ? fields : fields & ~VisibleFields.Clock;
    }

    public void SetFields(VisibleFields fields)
    {
        Reviewed = false;
        fields = AllowedFields(fields & limit);
        Fields = fields;
        foreach (var id in selected.Keys.Where(id => !original.ContainsKey(id)).ToArray())
            selected[id] = selected[id] with { Fields = fields };
    }

    public void Edit(Guid id, string alias, VisibleFields fields)
    {
        if (!selected.TryGetValue(id, out var row)) return;
        alias = alias.Trim();
        // Confirming a blank name individually pins anonymity even when
        // the bulk default was already anonymous.
        if (alias.Length == 0 || row.Alias != alias) defaultTitles.Remove(id);
        selected[id] = row with { Alias = alias, Fields = AllowedFields(fields & limit) };
        Reviewed = false;
    }

    public bool StillCurrent(IEnumerable<PrivacyHistory> rows)
    {
        var grants = rows.Select(x => x.Grant).OfType<PrivacyGrant>().ToDictionary(g => g.SessionId);
        return grants.Count == original.Count && original.All(x => grants.GetValueOrDefault(x.Key) == x.Value);
    }
}
