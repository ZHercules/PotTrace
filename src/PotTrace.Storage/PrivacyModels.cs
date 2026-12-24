using PotTrace.Core;
using PotTrace.Contracts;

namespace PotTrace.Storage;

[Flags]
public enum VisibleFields { None = 0, Count = 1, Played = 2, Date = 4, Details = 8, Clock = 16, Summary = Count | Played | Date, All = Summary | Details | Clock }
public sealed record PrivacyInterval(long StartMs,long EndMs,int Count);
public sealed record PrivacyClock(DateOnly Day,long StartMs,long EndMs,long? MediaStartMs,long? MediaEndMs);
public sealed record PrivacyPlayback(long PlayedMs,DateTime? Day,PrivacyInterval[] Heat)
{
    // Keep the signed representation of existing authorizations byte-for-byte unchanged.
    [System.Text.Json.Serialization.JsonIgnore(Condition=System.Text.Json.Serialization.JsonIgnoreCondition.WhenWritingNull)]
    public PrivacyClock[]? Clock { get; init; }
}
public sealed record PrivacyMovie(string Key, string Name, int? Count, long? PlayedMs, DateTime? Last)
{
    public PrivacyPlayback[]? Details {get;init;}
    public bool HasAnonymousName() => Key.Length == 32 && Name.StartsWith("· ", StringComparison.Ordinal) &&
        Name == PublicHistory.AnonymousName(Key);
}
public sealed record PrivacyGrant(Guid SessionId, string Alias, VisibleFields Fields = VisibleFields.Summary)
{
    public Guid PublicId { get; init; } = Guid.NewGuid();

    // Publish only a snapshot of an allowed display name. Never substitute a source path
    // or truncate two distinct titles into a single public group.
    public static string TitleAlias(string? title)
    {
        var name = title?.Trim() ?? "";
        return PrivacyPolicy.ValidAlias(name) ? name : "";
    }
}
public sealed record PrivacyHistory(SessionRecord Session, PrivacyGrant? Grant, bool ExplicitPrivate, bool Automatic);
public sealed record SharingSnapshot(bool Hidden, PrivacyGrant[] Grants);
public sealed record RuleGroup(string Alias, int Count, VisibleFields Fields);
public sealed record RuleImpact(int Withdrawn, int Narrowed, RuleGroup[] Groups, SharingSnapshot Expected);
public sealed record PrivacyDirectory(string Path, bool Recursive = true, bool Record = false,
    bool HideExisting = true, bool AllowPublish = false, bool Lock = true, bool Exception = false);
public sealed record PublishRule(string Directory, string Alias, VisibleFields Fields = VisibleFields.Summary,
    bool Recursive = true, bool IncludePrivacy = false, CaptureMode? Mode = null, DayOfWeek? Day = null,
    bool Enabled = true, bool FileSource = false, DateOnly? From = null, DateOnly? To = null, DayOfWeek? ThroughDay = null)
{
    public bool Matches(CaptureMode mode, DateTime opened)
    {
        var date=DateOnly.FromDateTime(opened);
        if (!Enabled || Mode!=null && Mode!=mode || date<From || date>To) return false;
        if (Day is not {} first) return ThroughDay==null;
        var last=ThroughDay ?? first;
        var day=opened.DayOfWeek;
        return first<=last ? first<=day && day<=last : day>=first || day<=last;
    }
}
// Windows virtual-key and modifier values. Stored in the owner's signed
// preferences so the locked app can use them without exposing them in settings.json.
public readonly record struct Shortcut(int Modifiers, int Key)
{
    public bool Valid() => Modifiers is >=1 and <=15 &&
        Key is >=0x30 and <=0x39 or >=0x41 and <=0x5a or >=0x70 and <=0x7a &&
        (Modifiers,Key) is not ((1,0x73) or (8,'L'));
}

public sealed record PrivacyShortcuts
{
    public Shortcut Entry { get; init; } = new(6, 'U');
    public Shortcut Lock { get; init; } = new(6, 'L');
    public Shortcut Conceal { get; init; } = new(6, 'P');
    public bool Contains(Shortcut key) => key==Entry || key==Lock || key==Conceal;
    public bool ValidWith(Shortcut? show=null) =>
        Entry.Valid() && Lock.Valid() && Conceal.Valid() &&
        Entry!=Lock && Entry!=Conceal && Lock!=Conceal && (show==null || !Contains(show.Value));
}

public sealed record PrivacySettings
{
    public const int NeverIdleLock = 0;
    public PrivacyShortcuts Shortcuts { get; init; } = new();
    public VisibleFields FieldLimit { get; init; } = VisibleFields.Summary | VisibleFields.Details;
    public bool Active { get; init; }
    public bool Record { get; init; }
    public bool Hidden { get; init; } = true;
    public bool MouseEntry { get; init; } = true;
    public int IdleMinutes { get; init; } = 5;
    public bool AutoLockDisabled { get; init; }
    public PrivacyDirectory[] Directories { get; init; } = [];
    public PublishRule[] Rules { get; init; } = [];
}
public sealed record PrivacyNow(Guid Instance, SessionRecord Session, PlaybackEvent Latest, SegmentRecord[] Segments, bool MayPublish)
{
    public bool Waiting { get;init; }
}
