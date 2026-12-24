using PotTrace.Storage;
using PotTrace.Core;
namespace PotTrace.App.ViewModels;
public sealed class MainViewModel
{
    private readonly Func<HistoryFilter,CancellationToken,Task<IReadOnlyList<MovieSummary>>> query;
    private long generation;
    public MainViewModel(Func<HistoryFilter,CancellationToken,Task<IReadOnlyList<MovieSummary>>> query,CaptureMode mode=CaptureMode.Simple){this.query=query;CaptureMode=mode;}
    public CaptureMode CaptureMode {get;}
    public bool DetailedView {get;set;}
    public IReadOnlyList<MovieSummary> Movies {get;private set;}=[];
    public async Task RefreshAsync(HistoryFilter filter,CancellationToken ct)
    {long request=Interlocked.Increment(ref generation);var result=await query(filter,ct);ct.ThrowIfCancellationRequested();if(request==generation)Movies=result;}
    public static string PlaybackStatus(SessionRecord session) =>
        L.T(session.EndedUtc.HasValue ? "已结束" : "进行中");

    public static string HistoryAccess(PrivacyGrant? grant, bool automatic, bool hidden) =>
        L.T(grant == null ? "仅本人" : hidden ? "已授权" : automatic ? "自动公开" : "访客可见");

    public static string QualityNotice(SessionRecord session)
    {
        if (session.Interruptions is >0 and var count)
        {
            string reason=session.LastInterruption switch
            {
                "Suspended"=>L.T("系统挂起"),
                "ObservationTimeout"=>L.T("采样超时"),
                "Rescue"=>L.T("离线救援"),
                "restore"=>L.T("从备份恢复"),
                "Interrupted"=>L.T("意外退出"),
                _=>L.T("采样缺口")
            };
            return L.F($"中断 {count} 次，最近原因为{reason}")+
                (session.Quality?.Truncated==true ? L.T("，仅标出最近 32 处") : "");
        }
        return session.Interruptions switch
        {
            null=>L.T("历史版本未采集中断信息"),
            0=>L.T("未检测到中断"),
            _=>L.T("检测到中断")
        };
    }
    public static string DetailNotice(SessionRecord session)
    {
        var quality=QualityNotice(session);
        var detail=session.Mode==CaptureMode.Simple?L.T("当时未采集明细"):L.T("仅显示实际播放超过 5 秒的连续片段；重复观看独立列出。连续变速不分段，变速事件及采样观测窗口保存在导出明细中。");
        return quality+" · "+detail;
    }
    public static string SessionStatus(SessionRecord session)=>session.IsValid?L.T("已计入"):L.F($"已停留 {session.StayMs/1000d:0.0} / 10 秒，尚未计入");
    public static IReadOnlyList<SessionRecord> VisibleSessions(HistorySnapshot snapshot,Guid? source,Guid? selected)
    {
        // The repository already orders the full snapshot from newest to oldest.
        var matching=snapshot.Sessions.Where(s=>source is null || s.SourceId==source);
        var page=matching.Take(1000).ToList();
        if(selected.HasValue && page.All(s=>s.SessionId!=selected) && matching.FirstOrDefault(s=>s.SessionId==selected) is {} older)
            page.Add(older);
        return page;
    }
}
