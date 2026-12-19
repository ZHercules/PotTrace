namespace PotTrace.App.Views;

using PotTrace.Storage;

public sealed partial class PrivacyWindow
{
    // Only an intentional owner gesture reveals this affordance. Until the
    // rebind is complete both the ordinary list and the recorder stay empty.
    private void RescueEntry()
    {
        authenticating = true;
        Activity();
        Shield(this,true);
        void Cancel()
        {
            authenticating=false;
            Dismiss();
            Shield(this,false);
        }
        void Recover(bool recovery)
        {
            Dismiss(false);
            authenticating=false;
            StartReset(recovery);
        }
        var cancel = Command("取消",Cancel);
        Dialog(Stack(Heading("恢复本机绑定"),
            Gap(Note("无法核实本机绑定。记录和公开已暂停。请验证原凭据并设置不同的新密码，离线保存新恢复码。"),10,10),
            Note("无法确认这份副本是否最新。恢复后仍上锁、暂停并隐藏全部历史。使用新密码进入后，可另行确认未归档数据。"),
            Gap(Bar(cancel,Command("使用离线恢复码",()=>Recover(true)),Command("使用隐私密码",()=>Recover(false),true)),14)),
            590,Cancel,cancel);
    }

    private void ReviewRescue(PrivacyAccess session,VaultRescue rescue)
    {
        if (session.Revoked || access!=session) return;
        var later=Command("暂不处理",()=>Dismiss());
        var isolate=Command("隔离保留",()=>
        {
            Dismiss(false);
            Confirm("隔离保留",L.T("未归档数据将从待确认列表移入隔离区，不会计入统计。"),"确认隔离",
                ()=>_=OwnerAction(x=>x.QuarantineRescue(),()=>ReloadOwner()));
        });
        var confirm=Command("仅导入到本人历史",()=>
        {
            Dismiss(false);
            _=OwnerAction(x=>x.ConfirmRescue(),()=>ReloadOwner());
        },true);
        Dialog(Stack(Heading("核对恢复数据"),
            rescue.PendingBatches>0 ? Gap(Note(L.F($"有 {rescue.PendingBatches} 批未归档数据通过来源验证。无法确认最后一批是否完整，导入后不会自动公开。")),10,10) : null,
            rescue.Quarantined ? Note("部分数据无法核实，已隔离保留，不计入统计。") : null,
            Gap(Bar(later,rescue.PendingBatches>0 ? isolate : null,rescue.PendingBatches>0 ? confirm : null),14)),570,focus:later);
    }
}
