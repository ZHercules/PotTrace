namespace PotTrace.App.Views;

using Microsoft.Win32;
using PotTrace.Storage;
using System.Windows;
using System.Windows.Controls;

public sealed partial class PrivacyWindow
{
    private CancellationTokenSource? exportCancellation;

    private void Export(string? movieKey)
    {
        if (access is not { } current || exportCancellation != null) return;
        var scope = movieKey == null
            ? Options("导出范围", 0, "访客可见记录", "当前筛选的完整历史", "全部完整历史")
            : Options("导出范围", 0, "所选影片的完整历史（当前筛选）");
        var format = Options("导出格式", 0, "JSON", "CSV");
        var preview = new ContentControl();
        var accept = Check("我确认将这些记录导出为不受密码保护的明文。", false);
        var choose = Command("选择保存位置", () => { }, true);
        Guid[]? ids = null;
        int version = 0;
        bool guest = false;
        void Validate()
        {
            choose.IsEnabled = guest || (ids is { Length: > 0 } && accept.IsChecked == true);
        }
        async void Update()
        {
            int id = ++version;
            var dialog = modal;
            ids = null;
            guest = movieKey == null && scope.SelectedIndex == 0;
            accept.IsChecked = false;
            accept.Visibility = Visibility.Collapsed;
            Validate();
            if (guest)
            {
                preview.Content = Hint(L.T("仅导出当前访客可见的名称与字段。CSV 仅含汇总，JSON 可含已授权的会话与热度。"));
                return;
            }
            preview.Content = Note("正在加载…");
            var filter = scope.SelectedIndex == 2 ? new HistoryFilter() : OwnerFilter() with { MovieKey = movieKey };
            bool Active() => id == version && modal == dialog && current == access && !current.Revoked;
            ExportSelection selection;
            try { selection = await Task.Run(() => current.SelectExport(filter)); }
            catch
            {
                if (Active()) preview.Content = Command("暂时无法加载，重试", Update);
                return;
            }
            if (!Active()) return;
            ids = selection.SessionIds;
            accept.Visibility = Visibility.Visible;
            int count = service.Concealed || settings.Hidden ? ids.Length : selection.PrivateCount;
            var paths = selection.Paths;
            var list = new ListBox { MaxHeight = 158, ItemsSource = paths };
            preview.Content = Stack(Text(L.F($"共 {ids.Length} 次观看，其中仅本人可见 {count} 次，涉及 {paths.Length} 个文件。")),
                list, Hint(L.T("将导出包含完整路径和观看时间的明文文件。导出后的文件不受隐私密码保护。")));
        }
        scope.SelectionChanged += (_, _) => Update();
        accept.Click += (_, _) => Validate();
        choose.Click += (_, _) =>
        {
            if (!choose.IsEnabled || access == null) return;
            bool csv = format.SelectedIndex == 1;
            var save = new SaveFileDialog
            {
                Filter = csv ? "CSV|*.csv" : "JSON|*.json", DefaultExt = csv ? ".csv" : ".json",
                AddToRecent = false, FileName = "PotTrace"
            };
            if (!Pick(save)) return;
            Dismiss(false);
            RunExport(new(save.FileName, csv, L.Current.Code == "en-US", ids));
        };
        Dialog(Stack(Heading("导出观看记录…"), Gap(Row(Stack(Note("导出范围"), scope),
            Stack(Note("导出格式"), format)), 8, 10), preview, accept,
            Gap(Bar(new Border(), Command("取消", () => Dismiss()), choose), 12)), 650, focus: scope);
        Update();
    }

    private async void RunExport(PrivacyExport request)
    {
        if (access is not { } current || exportCancellation != null) return;
        using var cancel = exportCancellation = new();
        var progress = new ProgressBar { Minimum = 0, Maximum = 100, IsIndeterminate = true, Height = 9 };
        var cancelButton = Command("取消", cancel.Cancel);
        Dialog(Stack(Heading("正在保存…"), Gap(progress, 12, 12), cancelButton), 480, cancel.Cancel, cancelButton);
        var dialog = modal;
        string message;
        try
        {
            var updates = new Progress<int>(value => { progress.IsIndeterminate = false; progress.Value = value; });
            await Task.Run(() => current.ExportHistory(request, cancel.Token, updates));
            message = "导出完成";
        }
        catch (InsufficientSpaceException) { message = "磁盘空间不足，请释放空间后重试。"; }
        catch (OperationCanceledException) { message = "导出已取消"; }
        catch { message = "操作未完成，记录可能已变化。请重新核对。"; }
        finally { exportCancellation = null; }
        if (current != access || modal != dialog || current.Revoked) return;
        Dismiss();
        Notify(message);
    }
}
