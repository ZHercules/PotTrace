using PotTrace.Core;
using PotTrace.Contracts;

namespace PotTrace.Storage;

[Flags]
public enum VisibleFields { None = 0, Count = 1, Played = 2, Date = 4, Details = 8, Summary = Count | Played | Date }
public sealed record PrivacyInterval(long StartMs,long EndMs,int Count);
public sealed record PrivacyPlayback(long PlayedMs,DateTime? Day,PrivacyInterval[] Heat);
public sealed record PrivacyMovie(string Key, string Name, int? Count, long? PlayedMs, DateTime? Last)
{
    public PrivacyPlayback[]? Details {get;init;}
}
public sealed record PrivacyGrant(Guid SessionId, string Alias, VisibleFields Fields = VisibleFields.Summary)
{
    public Guid PublicId { get; init; } = Guid.NewGuid();
}
public sealed record PrivacyHistory(SessionRecord Session, PrivacyGrant? Grant, bool ExplicitPrivate, bool Automatic);
public sealed record PrivacyDirectory(string Path, bool Recursive = true, bool Record = false,
    bool HideExisting = true, bool AllowPublish = false, bool Lock = true, bool Original = false, bool Exception = false);
public sealed record PublishRule(string Directory, string Alias, VisibleFields Fields = VisibleFields.Summary,
    bool Recursive = true, bool IncludePrivacy = false, CaptureMode? Mode = null, DayOfWeek? Day = null);
public sealed record PrivacySettings
{
    public VisibleFields FieldLimit { get; init; } = VisibleFields.Summary | VisibleFields.Details;
    public bool Active { get; init; }
    public bool Record { get; init; }
    public bool Hidden { get; init; } = true;
    public bool MouseEntry { get; init; } = true;
    public int IdleMinutes { get; init; } = 5;
    public bool Original { get; init; }
    public PrivacyDirectory[] Directories { get; init; } = [];
    public PublishRule[] Rules { get; init; } = [];
}
public sealed record PrivacyNow(Guid Instance, SessionRecord Session, PlaybackEvent Latest, SegmentRecord[] Segments, bool MayPublish)
{
    public bool Waiting { get;init; }
}
