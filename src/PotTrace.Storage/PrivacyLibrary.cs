using PotTrace.Core;

namespace PotTrace.Storage;

public sealed record PrivacySessionDetails(SegmentRecord[] Segments, TimelineEventRecord[] Timeline);

public sealed partial class PrivacyAccess
{
    // Resolve every request against the current lease. A view never gets a
    // database, repository or library reference that it could retain on lock.
    private MovieLibrary Library => new(Owner.Database);

    public PrivacyMovie[] Movies(HistoryFilter filter) => Worker != null ? Remote<OwnerMovieRows>(Operation.Movies, filter).Rows
        : service.Use(this, archive => archive.Movies(filter), true);

    public PrivacyHistory[] MovieSessions(HistoryFilter filter)
    {
        ArgumentException.ThrowIfNullOrEmpty(filter.MovieKey);
        return Worker != null ? Remote<PrivacyHistory[]>(Operation.MovieSessions, filter)
            : service.Use(this, archive => archive.History(movie: filter with { Limit = Math.Min(200, filter.Limit) }), true);
    }

    public LibrarySource[] Sources() => Worker != null ? Remote<LibrarySource[]>(Operation.Sources) : service.Use(this, _ =>
        Library.GetSourcesAsync(new(), default).GetAwaiter().GetResult().ToArray(), true);

    public void Rename(string key, string? name) => _ = Worker != null ? Remote<bool>(Operation.Rename,new RenameRequest(key,name)) : service.Use(this, _ =>
    {
        Library.RenameAsync(key, name, default).GetAwaiter().GetResult();
        return true;
    });

    public MovieFavoritePreview PreviewFavorites(Guid[] sources) => Worker != null
        ? Remote<MovieFavoritePreview>(Operation.PreviewFavorites,sources)
        : service.Use(this,_=>Library.PreviewFavorites(sources),true);

    public string Merge(Guid[] sources, Guid primary, string name, bool? favorite=null, string? expected=null) =>
        Worker != null ? Remote<string>(Operation.Merge,new MergeRequest(sources,primary,name,favorite,expected)) : service.Use(this, _ =>
    {
        // Changing display membership does not invalidate a previously
        // verified fingerprint. Never re-open private media for this edit.
        var ids = sources.ToHashSet();
        var selected = Library.GetSourcesAsync(new(), default).GetAwaiter().GetResult()
            .Where(s => ids.Contains(s.SourceId)).ToArray();
        if (selected.Length != ids.Count) throw new InvalidOperationException("Selection changed");
        var fingerprints = selected.Where(s => s.Fingerprint != null)
            .ToDictionary(s => s.SourceId, s => s.Fingerprint!);
        return Library.MergeAsync(sources, primary, name, fingerprints, default, favorite, expected).GetAwaiter().GetResult();
    }, true);

    public string Detach(Guid source, bool? favorite=null, string? expected=null) =>
        Worker != null ? Remote<string>(Operation.Detach,new DetachRequest(source,favorite,expected)) : service.Use(this, _ =>
        Library.DetachAsync(source, default, favorite, expected).GetAwaiter().GetResult());

    public void SetPrimary(string key, Guid source) => _ = Worker != null ? Remote<bool>(Operation.Primary,new PrimaryRequest(key,source)) : service.Use(this, _ =>
    {
        Library.SetPrimaryAsync(key, source, default).GetAwaiter().GetResult();
        return true;
    });

    public PrivacySessionDetails Details(Guid sessionId) => Worker != null ? Remote<PrivacySessionDetails>(Operation.Details,sessionId) : service.Use(this, archive =>
    {
        using var c = Owner.Database.Open();
        using var cmd = Database.Command(c, null, "SELECT 1 FROM Session WHERE Valid=1 AND Id=$id",
            ("$id", sessionId.ToString()));
        if (cmd.ExecuteScalar() == null) throw new InvalidOperationException("Session no longer available");
        var timeline = new HistoryRepository(Owner.Database).GetTimelineAsync(sessionId, default).GetAwaiter().GetResult();
        return new PrivacySessionDetails(archive.Segments(sessionId).ToArray(), timeline.ToArray());
    }, true);

}
