namespace PotTrace.App.Views;

using PotTrace.Storage;
using System.Windows;
using System.Windows.Controls;
using static PrivacyWindow;

public sealed partial class RecordBrowser
{
    private void Review(RecordRow row)
    {
        bool restore = Filter.Review == ReviewReason.Reviewed;
        var done = Command("稍后处理", ClosePanel);
        var s = row.Session;
        var content = Stack(Heading("核对原因"), Text(row.Name, 17, strong: true),
            Text(s.SourcePath), Note(Local(s, s.StartedUtc).ToString("yyyy-MM-dd HH:mm:ss")),
            Row(Note("实际播放"), Text(TimeText(s.PlayedMs)), Note("停留"), Text(TimeText(s.StayMs))),
            row.Parallel is { Length: > 0 } ? Note("并行播放") : null,
            s.Interruptions == null ? Note("旧记录，未评估") : null);
        foreach (var reason in row.Reasons.Where(x => x != ReviewReason.Duplicate))
        {
            var explanation = reason switch
            {
                ReviewReason.Short => L.F($"实际播放不足 {Filter.ShortSeconds} 秒"),
                ReviewReason.Idle => L.T("停留期间没有实际播放"),
                ReviewReason.Interrupted => ViewModels.MainViewModel.QualityNotice(s),
                _ => ""
            };
            content.Children.Add(Row(Accent(ReasonName(reason)), Text(explanation),
                Command(restore ? "恢复提醒" : "保留", () => Edit(new(restore ? RecordAction.Restore : RecordAction.Keep,
                    [s.SessionId], Reason: reason, ShortSeconds: Filter.ShortSeconds)))));
        }
        for (int i = 0; i < row.Duplicates.Length; i++)
        {
            int index = i;
            content.Children.Add(Row(Accent("疑似重复"), Note(L.F($"第 {i + 1} / {row.Duplicates.Length} 对")),
                Command("对照", () => Compare(row, index))));
        }
        content.Children.Add(Row(done, Link("查看详情", () => Inspect(row))));
        Panel(content, 665, done);
    }

    private void Compare(RecordRow row, int index)
    {
        Guid id = row.Session.SessionId;
        Guid other = row.Duplicates[index];
        var query = Filter with { Offset = 0, Selected = [id, other] };
        Run(library.Read, query, result =>
        {
            var a = result.Rows.FirstOrDefault(r => r.Session.SessionId == id);
            var b = result.Rows.FirstOrDefault(r => r.Session.SessionId == other);
            if (a == null || b == null || !a.Duplicates.Contains(other))
            {
                status.Content = Note("操作未完成，记录可能已变化。请重新核对。");
                return;
            }
            var first = a.Session;
            var second = b.Session;
            long startA = first.StartedUtc.UtcTicks, startB = second.StartedUtc.UtcTicks;
            long endA = first.EndedUtc!.Value.UtcTicks, endB = second.EndedUtc!.Value.UtcTicks;
            double delta = Math.Abs(startA - startB) / (double)TimeSpan.TicksPerSecond;
            double overlap = (Math.Min(endA, endB) - Math.Max(startA, startB)) /
                (double)Math.Min(endA - startA, endB - startB);
            bool restore = Filter.Review == ReviewReason.Reviewed;
            var done = Command("稍后处理", ClosePanel);
            var columns = new Grid();
            void Side(int column, RecordRow item)
            {
                columns.ColumnDefinitions.Add(new ColumnDefinition());
                var s = item.Session;
                string labels = string.Join(" · ", result.Folders.Where(folder =>
                    item.Tags.Contains(folder.Id) || item.Collections.Contains(folder.Id)).Select(folder => folder.Name));
                var side = Card(Stack(Accent(column == 0 ? "记录 A" : "记录 B"), Text(item.Name, 16, strong: true),
                    Row(Note("打开时间"), Text(Local(s, s.StartedUtc).ToString("yyyy-MM-dd HH:mm:ss"))),
                    Row(Note("结束时间"), Text(Local(s, s.EndedUtc!.Value).ToString("yyyy-MM-dd HH:mm:ss"))),
                    Row(Note("实际播放"), Text(TimeText(s.PlayedMs)), Note("停留"), Text(TimeText(s.StayMs))),
                    Row(Note("整理"), Text(labels.Length == 0 ? L.T("无") : labels)),
                    Link("查看详情", () => Inspect(item))));
                Grid.SetColumn(side, column);
                columns.Children.Add(side);
            }
            void Pick(RecordRow choose)
            {
                ClosePanel();
                SetSelected(choose, true);
                UpdateChecks();
            }
            Side(0, a);
            Side(1, b);
            Panel(Stack(Heading("疑似重复"), Text(first.SourcePath),
                Note(L.F($"同一来源版本 · 同一实例 · 打开相差 {delta:0.###} 秒 · 时间重叠 {overlap:P0}")),
                columns, Row(done,
                    Command(restore ? "恢复提醒" : "两次都保留", () => Edit(new(restore ? RecordAction.Restore : RecordAction.Keep,
                        [id], Reason: ReviewReason.Duplicate, Other: other))),
                    Command("选择 A…", () => Pick(a)), Command("选择 B…", () => Pick(b)))) , 800, done);
        }, cancelable: true);
    }
}
