namespace PotTrace.App.Views;

using Microsoft.Win32;
using PotTrace.Core;
using PotTrace.Storage;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Data;
using System.Windows.Input;
using static PrivacyWindow;

// Only the ordinary window and an authenticated owner can construct this surface.
// The owner path never takes a reference to an unencrypted repository.
internal sealed partial class RecordWorkspace : Grid, IDisposable
{
    private readonly IRecordLibrary library;
    private readonly PrivacyAccess? owner;
    private readonly HistoryMaintenance? plain;
    private readonly HistoryRepository? repository;
    private readonly Func<CommonDialog,bool> pick;
    private readonly RecordBrowser browser;
    private readonly FrameworkElement body;
    private readonly TextBlock message=Text("",13,"AccentBrush");
    private readonly bool concealed;
    private readonly VisibleFields limit;
    private readonly CancellationTokenSource lifetime=new();
    private Border? overlay;
    private Action? cancel;
    private CancellationTokenSource? pending;
    private int version;
    private bool disposed;

    internal RecordWorkspace(IRecordLibrary library,RecordFilter initial,Action back,Func<CommonDialog,bool> pick,
        HistoryMaintenance? plain=null, HistoryRepository? repository=null, PrivacySettings? settings=null,
        bool concealed=false)
    {
        this.library=library;
        owner=library as PrivacyAccess;
        this.plain=plain;
        this.repository=repository;
        this.pick=pick;
        this.concealed=concealed;
        limit=settings?.FieldLimit??VisibleFields.None;
        message.Visibility=Visibility.Collapsed;
        browser=new RecordBrowser(library,owner!=null,concealed || settings?.Hidden==true,initial,back,Execute);
        body=Layout(browser,bottom:message);
        Children.Add(body);
    }

    internal void Back()
    {
        if(overlay!=null) cancel?.Invoke();
        else browser.Back();
    }

    public void Dispose()
    {
        if(disposed)return;
        disposed=true;
        pending?.Cancel();
        lifetime.Cancel();
        lifetime.Dispose();
        if(overlay!=null)RecordBrowser.ClearPrivateContent(overlay);
        CloseOverlay();
        browser.Dispose();
        Children.Clear();
    }

    private bool Active(int stamp)=>!disposed && owner?.Revoked!=true && version==stamp;

    private void Overlay(UIElement content,IInputElement? focus=null,Action? escape=null,double width=670)
    {
        CloseOverlay();
        cancel=escape??CloseOverlay;
        body.IsEnabled=false;
        overlay=Shade(content,width,focus);
        Children.Add(overlay);
    }

    private void CloseOverlay()
    {
        version++;
        if(overlay!=null)Children.Remove(overlay);
        overlay=null;
        body.IsEnabled=true;
        cancel=null;
    }

    private void Done(string text,bool changed=false)
    {
        CloseOverlay();
        if(changed) {browser.ClearSelection();browser.Reload();}
        message.Text=L.T(text);
        message.Visibility=Visibility.Visible;
    }

    private async void Work<T>(Func<CancellationToken,T> action,Action<T> complete,bool writing=false,Action? retry=null,
        string? failure=null)
    {
        if(disposed || owner?.Revoked==true || pending!=null)return;
        using var token=pending=CancellationTokenSource.CreateLinkedTokenSource(lifetime.Token);
        var stop=writing?null:Command("取消",token.Cancel);
        Overlay(Stack(Heading(writing?"正在保存…":"正在核对…"),stop),stop,()=>{if(!writing)token.Cancel();},420);
        var stamp=version;
        try
        {
            T result;
            try
            {
                var task=RecordTask.Start(action,token.Token,token.Token);
                result=await RecordTask.WaitAsync(task,lifetime.Token);
            }
            finally { pending=null; }
            if(!Active(stamp))return;
            if(token.IsCancellationRequested && !writing)CloseOverlay();
            else complete(result);
        }
        catch(OperationCanceledException){if(Active(stamp))CloseOverlay();}
        catch(InsufficientSpaceException) when(failure==null){if(Active(stamp))Done("磁盘空间不足，请释放空间后重试。");}
        catch(Exception)
        {
            if(Active(stamp))
            {
                var error=failure??"操作未完成，记录可能已变化。请重新核对。";
                if(retry==null)Done(error);
                else
                {
                    var back=Command("取消",CloseOverlay);
                    Overlay(Stack(Note(error),Row(back,Command("重新核对所选记录",retry))),back);
                }
                browser.Reload();
            }
        }
    }

    private void Execute(RecordCommand command,Guid[] ids,RecordRow? row)
    {
        if(disposed || overlay!=null || owner?.Revoked==true)return;
        message.Visibility=Visibility.Collapsed;
        ids=ids.Distinct().ToArray();
        switch(command)
        {
            case RecordCommand.Details when row!=null: Details(row);break;
            case RecordCommand.Delete when row is {Session.EndedUtc:null} && ids.Length<=1 &&
                (ids.Length==0 || ids[0]==row.Session.SessionId): StopAndDelete(row.Session);break;
            case RecordCommand.Delete when ids.Length>0: Review(ids);break;
            case RecordCommand.Export when ids.Length>0: Export(ids);break;
            case RecordCommand.Visibility when ids.Length>0 && owner!=null: Grants(ids);break;
        }
    }

    private void Details(RecordRow row)
    {
        var s=row.Session;
        void Show(UIElement details)
        {
            var close=Command("关闭",CloseOverlay);
            var opened=Opened(s);
            var end=s.EndedUtc is {} at?RecordBrowser.Local(s,at):(DateTime?)null;
            Overlay(Stack(Heading("会话详情"),Text(row.Name,17,strong:true),Text(s.SourcePath),
                Row(Text(opened.ToString("yyyy-MM-dd HH:mm:ss")),end.HasValue?
                    Text("→ "+end.Value.ToString("yyyy-MM-dd HH:mm:ss")):Note("进行中"),
                    end.HasValue && end.Value.Date!=opened.Date?Accent("跨日"):null),
                Row(Note("实际播放"),Text(MainWindow.Duration(s.PlayedMs)),Note("停留"),Text(MainWindow.Duration(s.StayMs))),
                Text(ViewModels.MainViewModel.QualityNotice(s)),details,close),close,width:844);
        }
        if(s.Mode==PotTrace.Core.CaptureMode.Simple){ Show(Note("精简记录未保存片段。"));return; }
        Work(ct=>owner?.Details(s.SessionId)??new PrivacySessionDetails(
            repository!.GetSegmentsAsync(s.SessionId,ct).GetAwaiter().GetResult().ToArray(),
            repository.GetTimelineAsync(s.SessionId,ct).GetAwaiter().GetResult().ToArray()),
            details=>Show(RenderDetails(s,details)));
    }

    private void Export(Guid[] ids)
    {
        var format=Options("导出格式",0,"JSON","CSV");
        var consent=Check("我确认将这些记录导出为不受密码保护的明文。",false);
        var back=Command("取消",CloseOverlay);
        void Choose()
        {
            var csv=format.SelectedIndex==1;
            var dialog=new SaveFileDialog{Filter=csv?"CSV|*.csv":"JSON|*.json",FileName="PotTrace",AddToRecent=false};
            var stamp=version;
            if(!pick(dialog) || !Active(stamp))return;
            string path=dialog.FileName;
            bool english=L.Current.Code=="en-US";
            Work(ct=>
            {
                if(owner!=null)owner.ExportHistory(new(path,csv,english,ids),ct);
                else repository!.ExportRecords(ids,path,csv,english,ct);
                return true;
            },_=>Done("导出完成"));
        }
        var accept=Command("选择保存位置",Choose,true);
        accept.IsEnabled=owner==null;
        consent.Click+=(_,_)=>accept.IsEnabled=consent.IsChecked==true;
        Overlay(Stack(Heading("导出所选观看"),Text(L.F($"共 {ids.Length} 次观看，包含原始文件路径。")),
            Note("标签、清单和核对状态不会导出。"),format,owner!=null?consent:null,Row(back,accept)),back);
    }

    private void SelectMovie(Action<RecordScope> complete)
    {
        var filter=browser.Filter;
        var source=library;
        Work(_=>source.Select(filter),complete);
    }

    internal void PrepareCollection()
    {
        SelectMovie(scope=>
        {
            if(scope.Ids.Length==0) { Done("没有可加入清单的已结束记录。");return; }
            Done("已选中筛选内的已结束观看。核对后点击「加入清单」。");
            browser.ReviewCollection(scope);
        });
    }

    internal void ReviewMovie()
    {
        SelectMovie(selection=>
        {
            if(selection.Ids.Length>0)Review(selection.Ids);
            else Done("没有可批量删除的已结束记录。");
        });
    }

    internal void StopAndDelete(SessionRecord s)
    {
        const string failure="未执行停记或删除。请重新核对。";
        void Retry()=>Work(_=>library.Read(new(Selected:[s.SessionId])).Rows.Single(),row=>
        {
            if(row.Session.EndedUtc==null)StopAndDelete(row.Session);
            else Review([s.SessionId]);
        });
        void Ask(RecordRemoval prepared)
        {
            var back=Command("取消",CloseOverlay);
            void Commit()=>Work(ct=>
            {
                if(owner!=null)return owner.DeletePlaying(s.InstanceId,s.MediaEpoch,prepared);
                plain!.DeleteReviewedAsync(prepared,ct).GetAwaiter().GetResult();
                return RemovalResult.Deleted;
            },result=>Done(result==RemovalResult.StoppedOnly?"本次已停记，未能删除记录。请重新核对。":"本次已停记并删除。",true),
                true,Retry,failure);
            Overlay(Stack(Heading("停止本次记录并删除？"),Text(s.SourcePath),
                Text(Opened(s).ToString("yyyy-MM-dd HH:mm:ss")),
                Note("包括确认前本次播放新增的记录。重新打开影片后才会再次记录。"),
                Row(back,Command("停止本次记录并删除",Commit))),back);
        }
        Work(_=>owner?.ReviewPlaying(s.InstanceId,s.MediaEpoch,s.SessionId)??plain!.Review([s.SessionId],true),
            Ask,retry:Retry,failure:failure);
    }

    internal void Review(Guid[] ids)
    {
        if(ids.Length==0){ CloseOverlay();return; }
        var filter=browser.Filter;
        Work(ct=>
        {
            var review=owner?.ReviewDelete(ids,filter)??plain!.Review(ids,filter:filter);
            ct.ThrowIfCancellationRequested();
            var impact=review.Grants>0?owner!.PreviewGrants(new(ids,GrantAction.MakePrivate)):null;
            var pair=review.Duplicates.FirstOrDefault();
            var rows=pair==null?null:library.Read(new(Selected:pair)).Rows;
            return (review,impact,rows);
        },result=>
        {
            if(result.rows is {Length:2} pair) { ResolvePair(ids,pair);return; }
            ConfirmDelete(result.review,result.review.Summary!,result.impact);
        });
    }

    private static string Description(RecordRow row) =>
        $"{row.Name}   {Opened(row.Session):yyyy-MM-dd HH:mm:ss}   {MainWindow.Duration(row.Session.PlayedMs)}\n{row.Session.SourcePath}";

    private void ResolvePair(Guid[] ids, RecordRow[] pair)
    {
        var back=Command("取消",CloseOverlay);
        void Resolve(int index)=>Review(ids.Where(id=>!pair.Any(p=>p.Session.SessionId==id) ||
            index>=0 && id==pair[index].Session.SessionId).ToArray());
        Overlay(Stack(Heading("两条疑似重复记录均已选中"),Note("请保留至少一条，再核对最终名单。"),
            Text("A   "+Description(pair[0])),Text("B   "+Description(pair[1])),
            Row(back,Command("只删 A",()=>Resolve(0)),Command("只删 B",()=>Resolve(1)),
                Command("两条都不删",()=>Resolve(-1)))),back);
    }

    private void ConfirmDelete(RecordRemoval review,RemovalSummary summary,GrantReview? impact)
    {
        var back=Command("取消",CloseOverlay);
        int count=review.Ids.Length;
        var details=new ContentControl();
        void Expand(int offset)
        {
            var stamp=version;
            async Task Fetch()
            {
                try
                {
                    var filter=new RecordFilter(Selected:review.Ids,Offset:offset);
                    var task=RecordTask.Start(library.Read,filter,lifetime.Token);
                    var rows=await RecordTask.WaitAsync(task,lifetime.Token);
                    if(!Active(stamp))return;
                    var names=new ListCollectionView(rows.Rows.Select(Description).ToArray());
                    details.Content=Stack(new ListBox{ItemsSource=names,MaxHeight=182},
                        Row(offset>0?Command("上一页",()=>Expand(offset-100)):null,
                            offset+100<count?Command("下一页",()=>Expand(offset+100)):null));
                }
                catch { if(Active(stamp))details.Content=Note("暂时无法加载，重试"); }
            }
            details.Content=Note("正在加载…");
            _=Fetch();
        }
        void Commit()=>Work(ct=>owner!=null?owner.DeleteReviewed(review):
            plain!.DeleteReviewedAsync(review,ct).GetAwaiter().GetResult()==count?RemovalResult.Deleted:throw new InvalidOperationException(),
            result=>Done(result==RemovalResult.WithdrawnOnly?"授权已收回，历史尚未删除，请重新核对。":"已删除所选观看。",true),true,()=>Review(review.Ids));
        var items=Stack(Text(L.F($"永久删除 {count} 次观看？"),20,strong:true),
            Text(L.F($"{review.Movies} 部影片 · {review.Sources} 个来源 · 实播 {MainWindow.Duration(review.PlayedMs)}")),
            Text(L.F($"当前筛选（已结束）  {summary.Total} → {summary.After} 次 · {MainWindow.Duration(summary.PlayedMs)} → {MainWindow.Duration(summary.AfterMs)}")),
            summary.Matched<count?Note(L.F($"其中 {count-summary.Matched} 次已不在当前筛选内。")):null,
            Note("进行中的观看不会被批量删除。"),
            Link("展开核对所选记录",()=>Expand(0)),details,
            review.Tagged>0?Text(L.F($"移除 {review.Tagged} 次观看的标签关联")):null);
        foreach(var (name,times) in review.Collections)items.Children.Add(Text(L.F($"从「{name}」移除 {times} 次")));
        if(impact!=null)
        {
            items.Children.Add(Text(L.F($"收回 {review.Grants} 次授权")));
            items.Children.Add(Impact(impact));
        }
        items.Children.Add(Note("将永久删除记录、片段、事件及整理关联。保留影片文件和已有备份，无法撤销。"));
        items.Children.Add(Row(back,Command(L.F($"永久删除 {count} 次"),Commit)));
        Overlay(items,back);
    }
}
