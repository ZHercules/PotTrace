namespace PotTrace.App.Views;

using PotTrace.Storage;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Data;
using static PrivacyWindow;

internal sealed partial class RecordWorkspace
{
    private void Grants(Guid[] ids)
    {
        var actions=new List<(GrantAction Key,string Title)>
        {
            (GrantAction.MakePrivate,"设为仅本人"),(GrantAction.Add,"新增公开"),(GrantAction.Edit,"编辑展示字段"),
            (GrantAction.UseMovieTitle,"匿名记录改用片名")
        };
        if(ids.Length==1)
        {
            actions.Add((GrantAction.AuthorizeOne,"逐条授权明确私密的观看"));
            actions.Add((GrantAction.Transfer,"转为手动授权"));
            actions.Add((GrantAction.ReleaseLimit,"放宽同名组展示上限"));
        }
        var operation=Options("调整可见范围",0,actions.Select(x=>L.T(x.Title)).ToArray());
        var alias=Input("公开别名");
        alias.MaxLength=96;
        var naming=Options("公开名称",0,"使用片名","公开别名","匿名");
        naming.SelectionChanged+=(_,_)=>alias.Visibility=naming.SelectedIndex==1?Visibility.Visible:Visibility.Collapsed;
        var replace=Check("更改所选记录的公开别名",false,v=>alias.IsEnabled=v);
        var options=new ContentControl();
        VisibleFields fields=VisibleFields.Count & limit;
        var hint=Note("");
        GrantAction Action()=>actions[operation.SelectedIndex].Key;
        void Refresh()
        {
            var action=Action();
            hint.Text=L.T(action switch
            {
                GrantAction.MakePrivate=>"将收回授权并标为明确私密。以后批量公开时会跳过这些记录。",
                GrantAction.Transfer=>"转为手动后，关闭原自动规则仍会保留这条授权。",
                GrantAction.ReleaseLimit=>"重新按组内现有授权计算，可能增加访客看到的字段。",
                GrantAction.Edit=>"仅修改已有授权。自动公开只能收窄字段，改别名或扩展字段会跳过。",
                GrantAction.UseMovieTitle=>"仅将所选的手动匿名记录改为本人列表里的片名。保留原有展示字段，跳过自动公开、已有别名和未公开的记录。",
                GrantAction.AuthorizeOne=>"仅公开选中的一次观看，包括曾明确设为仅本人的记录。",
                _=>"仅增加未授权的观看。明确私密和受限记录将跳过。"
            });
            options.Content=null;
            if(action is not (GrantAction.Add or GrantAction.Edit or GrantAction.AuthorizeOne))return;
            // Controls belong to only one panel at a time.
            if(alias.Parent is Panel old)old.Children.Clear();
            alias.Visibility=action==GrantAction.Edit || naming.SelectedIndex==1?Visibility.Visible:Visibility.Collapsed;
            alias.IsEnabled=action!=GrantAction.Edit || replace.IsChecked==true;
            options.Content=Stack(action==GrantAction.Edit?replace:naming,alias,
                action==GrantAction.Edit?null:Note("默认使用本人列表的片名。无法安全展示的片名保持匿名。"),
                Note("别名留空则匿名。同名记录合并展示，仅保留共同允许的字段。"),
                Fields(fields,x=>fields=x,limit));
        }
        operation.SelectionChanged+=(_,_)=>{if(!disposed)Refresh();};
        var back=Command("取消",CloseOverlay);
        void Preview()
        {
            var action=Action();
            var name=action switch
            {
                GrantAction.Add or GrantAction.AuthorizeOne => naming.SelectedIndex switch
                {
                    0 => null, 1 => alias.Text.Trim(), _ => ""
                },
                GrantAction.Edit when replace.IsChecked==true => alias.Text.Trim(),
                _ => null
            };
            var request=new GrantRequest(ids,action,name,fields);
            Work(_=>owner!.PreviewGrants(request),preview=>
            {
                var cancelButton=Command("取消",CloseOverlay);
                void Save()=>Work(_=>{owner!.ApplyGrants(preview.Token);return true;},
                    _=>Done("可见范围已更新",true),true);
                var apply=Command("确认保存",Save,true);
                apply.IsEnabled=preview.Changed>0;
                Overlay(Stack(Heading("核对可见范围"),Text(L.T(actions[operation.SelectedIndex].Title),16,strong:true),
                    Text(hint.Text),Text(L.F($"变更 {preview.Changed} 次 · 收回 {preview.Withdrawn} 次 · 新标为明确私密 {preview.NewlyPrivate} 次 · 不变 {preview.Unchanged} 次")),
                    Text(L.F($"跳过  明确私密 {preview.SkippedPrivate} · 自动公开 {preview.SkippedAutomatic} · 未完成 {preview.SkippedIncomplete} · 目录受限 {preview.SkippedRestricted}")),
                    Impact(preview),Row(cancelButton,Command("返回修改",()=>Show()),apply)),cancelButton,width:780);
            });
        }
        var form=Stack(Heading("调整可见范围"),Text(L.F($"已选 {ids.Length} 次观看")),operation,options,hint);
        form.Children.Add(Row(back,Command("预览访客变化",Preview,true)));
        void Show()
        {
            if(form.Parent is ContentControl parent)parent.Content=null;
            Overlay(form,back);
        }
        Refresh();
        Show();
    }

    private UIElement Impact(GrantReview preview)
    {
        UIElement Groups(PrivacyMovie[] movies)
        {
            if(movies.Length==0)return Note("暂无可显示的记录");
            var select=new ComboBox{ItemsSource=new ListCollectionView(GuestTitles(movies).ToArray()),DisplayMemberPath="Name",MaxDropDownHeight=180};
            var detail=new ContentControl();
            select.SelectionChanged+=(_,_)=>
            {
                if(select.SelectedItem is PrivacyMovie movie)
                    detail.Content=GuestDetail(movie,new PrivacyLayout().Available(movies));
            };
            select.SelectedIndex=0;
            return Stack(select,detail);
        }
        var tabs=new TabControl{MaxHeight=310};
        tabs.Items.Add(new TabItem{Header=L.T("更改前"),Content=Groups(preview.Before)});
        tabs.Items.Add(new TabItem{Header=L.T("保存后"),Content=Groups(preview.After)});
        tabs.SelectedIndex=1;
        return Stack(Heading("受影响的公开分组"),
            preview.Hidden?Note("全部隐藏期间访客列表为空，以下为允许展示后可见的内容。"):
                concealed?Note("恢复后 · 保存不会解除快捷遮蔽。"):null,tabs);
    }
}
