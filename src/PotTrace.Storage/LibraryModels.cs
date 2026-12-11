using PotTrace.Core;
namespace PotTrace.Storage;

public sealed record LibrarySource(Guid SourceId,string Path,string MovieKey,string DisplayName,long OpenCount,long PlayedMs,bool IsPrimary,string? Fingerprint);
public sealed record HistorySnapshot(IReadOnlyList<LibrarySource> Sources,IReadOnlyList<SessionRecord> Sessions,IReadOnlyList<SegmentRecord> Segments,IReadOnlyList<TimelineEventRecord> Timeline);
