namespace PotTrace.Core;
public enum CaptureMode { Simple, Detailed }
public sealed record ObservationBreak(string Reason,DateTimeOffset StartUtc,DateTimeOffset? EndUtc);
public sealed record ObservationSummary(int Version,Dictionary<string,int> Reasons,ObservationBreak[]? Breaks,bool Truncated);
public sealed record SessionRecord
{
    public Guid SessionId {get;init;}
    public Guid InstanceId {get;init;}
    public Guid MediaEpoch {get;init;}
    public Guid SourceId {get;init;}
    public string SourcePath {get;init;}="";
    public string MovieKey {get;init;}="";
    public DateTimeOffset StartedUtc {get;init;}
    public DateTimeOffset? EndedUtc {get;init;}
    public string TimeZoneId {get;init;}="UTC";
    public long StayMs {get;init;}
    public long PlayedMs {get;init;}
    public long ShortPlayedMs {get;init;}
    public bool IsValid {get;init;}
    public CaptureMode Mode {get;init;}
    public string? EndReason {get;init;}
    // null identifies sessions written before interruption tracking.
    public int? Interruptions {get;init;}
    public string? LastInterruption {get;init;}
    public ObservationSummary? Quality {get;init;}

    public SessionRecord Interrupted(string reason,DateTimeOffset? start=null,DateTimeOffset? end=null)
    {
        var reasons=Quality==null ? new Dictionary<string,int>() : new Dictionary<string,int>(Quality.Reasons);
        reasons[reason]=checked(reasons.GetValueOrDefault(reason)+1);
        var points=Quality?.Breaks;
        bool truncated=Quality?.Truncated==true;
        if (Mode==CaptureMode.Detailed && start is {} at)
        {
            points??=[];
            truncated|=points.Length>=32;
            points=[..points.TakeLast(31),new(reason,at,end>=at ? end : null)];
        }
        return this with { LastInterruption=reason, Interruptions=checked((Interruptions??0)+1),
            Quality=new(1,reasons,Mode==CaptureMode.Detailed ? points : null,truncated) };
    }

    internal SessionRecord EndInterruption(DateTimeOffset at)
    {
        if (Quality?.Breaks is not { Length:>0 } points || points[^1].EndUtc!=null || points[^1].StartUtc>at) return this;
        var completed=points.ToArray();
        completed[^1]=completed[^1] with { EndUtc=at };
        return this with { Quality=Quality with { Breaks=completed } };
    }
}
public sealed record SessionDayRecord(Guid SessionId,DateOnly Date,long StayMs,long PlayedMs,long ShortPlayedMs);
public sealed record SegmentRecord(Guid SegmentId,Guid SessionId,Guid SourceId,int Order,DateTimeOffset StartedUtc,DateTimeOffset EndedUtc,long StartMs,long EndMs,long PlayedMs,double? Rate,string EndReason)
{public bool RateIsEstimated {get;init;}}
public sealed record TimelineEventRecord(Guid SessionId,long Sequence,DateTimeOffset AtUtc,string Kind,long? PositionMs)
{public DateTimeOffset? RateWindowStartUtc {get;init;} public bool RateIsEstimated {get;init;}}
public sealed record HeatInterval(Guid SourceId,long StartMs,long EndMs,int Count);
public sealed record EngineUpdate(IReadOnlyList<SessionRecord> Sessions,IReadOnlyList<SessionDayRecord> Days,IReadOnlyList<SegmentRecord> Segments,IReadOnlyList<TimelineEventRecord> Timeline)
{
    public static EngineUpdate Empty {get;}=new([],[],[],[]);
}
