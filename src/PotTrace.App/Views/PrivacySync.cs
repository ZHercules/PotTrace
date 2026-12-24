namespace PotTrace.App.Views;

using PotTrace.Storage;
using System.Windows;

public sealed partial class PrivacyWindow
{
    private void SyncOptions(Edits draft,bool hidden,bool all)
    {
        var scope = Options("可见范围",hidden ? 2 : all ? 1 : 0,"只展示所选历史","全部已有历史","全部隐藏");
        var mask = PrivacySelection.AllowedFields((draft.Loaded?.Fields ?? (VisibleFields.Count|VisibleFields.Played))
            & settings.FieldLimit);
        mask &= ~VisibleFields.Clock;
        var fields = Fields(mask,x=>mask=x,settings.FieldLimit|VisibleFields.Clock);
        void Update() => fields.IsEnabled = scope.SelectedIndex != 2;
        scope.SelectionChanged += (_,_)=>Update();
        Update();
        var cancel = Command("取消",()=>Dismiss());
        Dialog(Stack(Heading("一键同步可见设置"),scope,fields,
            Note("勾选次数、累计播放、最近日期及会话和热度后，可选现实时间轴。确认同步后会开放具体观看时刻并更新访客字段上限。"),
            Note("按所选范围同步已有记录的展示字段和片名。保留自定义别名，自动公开的字段只能收窄。"),
            Note("全部隐藏只隐藏清单。明确私密、目录受限、未结束和未来的观看不会新增公开。"),
            Row(cancel,Command("预览访客变化",()=>
            {
                Dismiss(false);
                ReviewSync(draft,new((SyncScope)scope.SelectedIndex,mask));
            },true))),600,focus:cancel);
    }

    private async void ReviewSync(Edits draft,VisibilitySync request)
    {
        if (access is not { Revoked:false } current) return;
        if (draft.Loaded?.GrantsChanged==true || request.Scope==SyncScope.AnonymousTitles && draft.Loaded?.Dirty==true)
        {
            Notify("请先保存或取消可见范围的修改。");
            return;
        }
        var title = request.Scope switch
        {
            SyncScope.AnonymousTitles=>"恢复旧记录片名",
            SyncScope.Hidden=>"全部隐藏",
            SyncScope.AllExisting=>"全部已有历史",
            _=>"只展示所选历史"
        };
        void Return() => SettingsPage(0);
        ShowPage(Stack(SectionBar(title,Return),Note("正在加载…")),Return);
        var id=generation;
        var revision=Interlocked.Read(ref guestRevision);
        bool Valid() => current==access && !current.Revoked && edits==draft;
        try
        {
            var result=await Task.Run(()=>current.PreviewSync(request));
            if (!Valid() || generation!=id) return;
            bool titles = request.Scope==SyncScope.AnonymousTitles;
            bool pending = true;
            void Expired() { Return(); Notify("记录已变化，请重新核对。"); }
            void Save()
            {
                if (!Valid()) return;
                if (revision!=Interlocked.Read(ref guestRevision)) { Expired(); return; }
                ShowPage(Stack(Heading(title),Note("正在保存…")));
                _ = OwnerAction(a=>a.ApplyGrants(result.Token),()=>ReloadOwner(()=>
                {
                    draft.Loaded=null;
                    draft.Options=draft.Options with {Hidden=settings.Hidden,FieldLimit=settings.FieldLimit};
                    Return();
                    Notify("可见范围已更新");
                }),Return);
            }
            var state=new ListState();
            void Draw()
            {
                if (!Valid()) return;
                if (revision!=Interlocked.Read(ref guestRevision)) { Expired(); return; }
                var rows=pending ? result.After : result.Before;
                bool hidden=pending ? result.Hidden : settings.Hidden;
                if (!titles && hidden) rows=[];
                var confirm=Command("确认保存",Save,true);
                confirm.IsEnabled=pending && (result.Changed>0 || result.Hidden!=settings.Hidden);
                var top=Stack(SectionBar(title,Return,
                    Choice("更改前",!pending,()=>{pending=false;state=new();Draw();}),
                    Choice("保存后",pending,()=>{pending=true;state=new();Draw();})),
                    Note(titles ? "仅恢复已公开的匿名片名，包含自动公开记录。保留自定义别名和未公开记录。" :
                        "匿名记录将使用本人列表的片名。保留自定义别名，新增公开仅限本次核对的已有记录。"),
                    request.Scope!=SyncScope.Hidden && request.Fields?.HasFlag(VisibleFields.Clock)==true
                        ? Hint(L.T("本次包含实际观看的日期和钟点。")) : null,
                    service.Concealed ? Hint(L.T("恢复后 · 保存不会解除快捷遮蔽。")) : null,
                    hidden ? Note(titles ? "全部隐藏期间访客列表为空，以下为允许展示后可见的内容。" : "全部隐藏") : null);
                var bottom=Bar(Text(L.F($"变更 {result.Changed} 次 · 跳过明确私密 {result.SkippedPrivate} 次 · 目录限制 {result.SkippedRestricted} 次")),
                    Command("取消",Return),confirm);
                ShowPage(Layout(MovieList(rows,state,false,Draw,Draw),top,bottom),Return);
                invalidatePreview=Expired;
            }
            Draw();
        }
        catch { if (Valid() && id==generation) { Return(); Notify("记录已变化，请重新核对。"); } }
    }
}
