namespace PotTrace.App.Views;

using Microsoft.Win32;
using System.Windows;

public sealed partial class PrivacyWindow
{
    private const string BackupFilter = "PotTrace (*.ptbackup)|*.ptbackup";

    private void Backup()
    {
        var save = new SaveFileDialog { Filter = BackupFilter, DefaultExt = ".ptbackup", AddToRecent = false };
        if (!Pick(save)) return;
        var path = save.FileName;
        Notify("正在保存…");
        _ = OwnerAction(a => a.Backup(path), () => Notify("备份完成。恢复时需要备份时的密码或离线恢复码。"));
    }

    private void Restore()
    {
        var open = new OpenFileDialog { Filter = BackupFilter, CheckFileExists = true, AddToRecent = false };
        if (!Pick(open)) return;
        var path = open.FileName;
        var current = Password("当前密码");
        var backup = Password("备份凭据");
        var recovery = Check("使用备份时的离线恢复码", false);
        var accept = Check("我确认用备份替换当前观看历史。", false);
        var save = Command("恢复备份…", () => { }, true);
        save.IsEnabled = false;
        accept.Click += (_, _) => save.IsEnabled = accept.IsChecked == true;
        save.Click += (_, _) =>
        {
            if (accept.IsChecked != true || access == null) return;
            string target = current.Password, credential = backup.Password;
            bool useCode = recovery.IsChecked == true;
            editor = false;
            Dismiss(false);
            Notify("正在恢复…");
            _ = OwnerAction(a => a.Restore(target, path, credential, useCode), LockAll);
        };
        void Leave() { editor = false; Dismiss(); }
        editor = true;
        Dialog(Stack(Heading("恢复备份…"), Text(path),
            Hint(L.T("恢复会替换现有历史并暂停统计，清除自动公开规则，全部记录将隐藏。请先另存当前备份。")),
            Note("当前密码"), current, Note("备份凭据"), recovery, backup, accept,
            Bar(new System.Windows.Controls.Border(), Command("取消", Leave), save)), 570, Leave, current);
        clearAuth = () => { current.Clear(); backup.Clear(); };
    }
}
