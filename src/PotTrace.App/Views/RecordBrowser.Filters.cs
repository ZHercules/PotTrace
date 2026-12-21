namespace PotTrace.App.Views;

using CaptureMode = PotTrace.Core.CaptureMode;
using PotTrace.Storage;
using System.Globalization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Data;
using System.Windows.Input;
using static PrivacyWindow;

public sealed partial class RecordBrowser
{
    private static readonly ReviewReason[] Reasons = [ReviewReason.None, ReviewReason.All, ReviewReason.Short,
        ReviewReason.Idle, ReviewReason.Interrupted, ReviewReason.Duplicate, ReviewReason.Reviewed];

    private static string ReasonName(ReviewReason reason) => L.T(reason switch
    {
        ReviewReason.Short => "短时观看", ReviewReason.Idle => "仅停留", ReviewReason.Interrupted => "有中断",
        ReviewReason.Duplicate => "疑似重复", ReviewReason.All => "待核对", ReviewReason.Reviewed => "已核对",
        _ => "全部观看"
    });

    private void SetSearch()
    {
        search.Text = Filter.Search ?? "";
        source.Text = Filter.Source ?? "";
    }

    private void SearchKey(object sender, KeyEventArgs e)
    {
        if (e.Key != Key.Enter) return;
        e.Handled = true;
        ApplySearch();
    }

    private RecordFilter Draft() => Filter with
    {
        Search = string.IsNullOrWhiteSpace(search.Text) ? null : search.Text.Trim(),
        Source = string.IsNullOrWhiteSpace(source.Text) ? null : source.Text.Trim()
    };

    private void ApplySearch() => ChangeFilter(Draft());
    private void ClearFilters() => ChangeFilter(new());

    private void ChangeFilter(RecordFilter next)
    {
        ClosePanel();
        if (next == Filter) { Reload(); return; }
        void Apply()
        {
            ClosePanel();
            selected.Clear();
            selectedMs = 0;
            returnOffset = null;
            Filter = next with { Offset = 0 };
            SetSearch();
            Reload();
        }
        if (selected.Count == 0) { Apply(); return; }
        var cancel = Command("取消", () => { SetSearch(); ClosePanel(); });
        Panel(Stack(Heading(L.F($"更改筛选将清空已选 {selected.Count} 次")),
            Row(cancel, Command("清空并筛选", Apply, true))), 460, cancel);
    }

    private void DrawConditions()
    {
        if (disposed || page == null) return;
        var f = Filter;
        var chips = Row();
        void Chip(string name, RecordFilter without) => chips.Children.Add(Link(name + " ×", () => ChangeFilter(without)));
        if (!returnOffset.HasValue)
        {
            if (f.MovieKey != null) Chip(page.Rows.FirstOrDefault()?.Name ?? L.T("指定影片"), f with { MovieKey = null });
            if (f.SourceId != null) Chip(L.T("指定来源"), f with { SourceId = null });
            if (f.From != null || f.To != null) Chip($"{f.From:yyyy-MM-dd} — {f.To:yyyy-MM-dd}", f with { From = null, To = null });
            if (f.Favorites) Chip(L.T("收藏影片"), f with { Favorites = false });
            if (f.MinPlayedMs != null || f.MaxPlayedMs != null)
                Chip(L.F($"实播 {Seconds(f.MinPlayedMs)} – {Seconds(f.MaxPlayedMs)} 秒"),
                    f with { MinPlayedMs = null, MaxPlayedMs = null });
            if (f.MinStayMs != null || f.MaxStayMs != null)
                Chip(L.F($"停留 {Seconds(f.MinStayMs)} – {Seconds(f.MaxStayMs)} 秒"),
                    f with { MinStayMs = null, MaxStayMs = null });
            if (f.Mode != null) Chip(L.T(f.Mode == CaptureMode.Detailed ? "详细" : "精简"), f with { Mode = null });
            if (f.Ended != null) Chip(L.T(f.Ended.Value ? "已结束" : "进行中"), f with { Ended = null });
            if (f.Interrupted != null) Chip(L.T(f.Interrupted.Value ? "有中断" : "未检测到中断"), f with { Interrupted = null });
            if (f.Visibility != RecordVisibility.All)
                Chip(L.T(AccessLabels[(int)f.Visibility]), f with { Visibility = RecordVisibility.All });
            foreach (var folder in page.Folders)
            {
                if (folder.Id == f.Collection) Chip(folder.Name, f with { Collection = null, Sort = "Started", Descending = true });
                if (f.Tags?.Contains(folder.Id) == true)
                    Chip(folder.Name, f with { Tags = f.Tags.Length == 1 ? null : f.Tags.Except([folder.Id]).ToArray() });
            }
            if (f.Review != ReviewReason.None)
            {
                Chip(ReasonName(f.Review), f with { Review = ReviewReason.None });
                if (page.Counts != null)
                    foreach (var reason in Reasons.Skip(2).Take(4))
                    {
                        int count = page.Counts.GetValueOrDefault(reason);
                        string name = reason == ReviewReason.Duplicate ? L.F($"疑似重复 {count} 对") :
                            $"{ReasonName(reason)} {count}";
                        chips.Children.Add(f.Review == ReviewReason.Reviewed ? Note(name) :
                            Link(name, () => ChangeFilter(f with { Review = reason })));
                    }
            }
        }
        if (table.SelectedItem is Line current)
        {
            var row = current.Record;
            if (row.Session.EndedUtc == null)
                chips.Children.Add(Command("停止本次记录并删除…", () => command(RecordCommand.Delete, [current.Id], row)));
            if (row.Reasons.Length > 0 || row.Duplicates.Length > 0)
                chips.Children.Add(Command("核对原因", () => Review(row)));
            if (!returnOffset.HasValue && f.Collection is { } list)
            {
                chips.Children.Add(Command("上移", () => Edit(new(RecordAction.MoveUp, [current.Id], list))));
                chips.Children.Add(Command("下移", () => Edit(new(RecordAction.MoveDown, [current.Id], list))));
                chips.Children.Add(Link("从清单移出", () => Edit(new(RecordAction.Remove, [current.Id], list))));
            }
        }
        if (page.Total == 0) chips.Children.Add(Note("当前筛选无匹配记录"));
        conditions.Content = chips;
    }

    private static readonly string[] AccessLabels = ["全部", "仅本人", "已授权", "自动公开"];
    private static string Seconds(long? ms) => (ms / 1000m)?.ToString("0.###") ?? "";

    private void MoreFilters()
    {
        var f = Draft();
        var from = Calendar("开始日期", f.From?.ToDateTime(TimeOnly.MinValue));
        var to = Calendar("结束日期", f.To?.ToDateTime(TimeOnly.MinValue));
        var minPlayed = Input("最少实播秒数", Seconds(f.MinPlayedMs), 90);
        var maxPlayed = Input("实播不足秒数", Seconds(f.MaxPlayedMs), 90);
        var minStay = Input("最少停留秒数", Seconds(f.MinStayMs), 90);
        var maxStay = Input("停留不足秒数", Seconds(f.MaxStayMs), 90);
        var mode = Options("采集模式", f.Mode == null ? 0 : (int)f.Mode + 1, "全部模式", "精简", "详细");
        var ended = Options("状态", f.Ended switch { true => 1, false => 2, null => 0 }, "全部状态", "已结束", "进行中");
        var breaks = Options("中断", f.Interrupted switch { true => 1, false => 2, null => 0 }, "不限中断", "有中断", "未检测到中断");
        var access = Options("可见范围", (int)f.Visibility, AccessLabels);
        var favorites = Check("收藏影片", f.Favorites);
        var requireAll = Check("匹配所有标签", f.RequireAll);
        var review = Options("核对原因", Array.IndexOf(Reasons, f.Review), Reasons.Select(ReasonName).ToArray());
        var limit = Input("短时秒数", f.ShortSeconds.ToString(), 78);
        var tags = page?.Folders.Where(x => !x.IsCollection).Select(folder =>
        {
            var box = Check("", f.Tags?.Contains(folder.Id) == true);
            box.Content = folder.Name;
            return (folder.Id, Box: box);
        }).ToArray() ?? [];
        var lists = page?.Folders.Where(x => x.IsCollection).ToArray() ?? [];
        var list = Options("清单", 0, "全部清单");
        list.ItemsSource = new ListCollectionView(new[] { L.T("全部清单") }.Concat(lists.Select(x => x.Name)).ToArray());
        list.MaxWidth = 280;
        list.SelectedIndex = Array.FindIndex(lists, x => x.Id == f.Collection) + 1;
        var error = Note("");
        void LastWeek()
        {
            var today = DateTime.Today;
            from.SelectedDate = today.AddDays(-7 - ((int)today.DayOfWeek + 6) % 7);
            to.SelectedDate = from.SelectedDate.Value.AddDays(6);
        }
        void Apply()
        {
            static long? Duration(TextBox input)
            {
                if (string.IsNullOrWhiteSpace(input.Text)) return null;
                if (!decimal.TryParse(input.Text, NumberStyles.AllowDecimalPoint, CultureInfo.CurrentCulture, out var value)
                    || value < 0 || value > long.MaxValue / 1000m) return -1;
                return (long)(value * 1000);
            }
            var lo = Duration(minPlayed);
            var hi = Duration(maxPlayed);
            var start = Duration(minStay);
            var stop = Duration(maxStay);
            if (lo < 0 || hi <= 0 || start < 0 || stop <= 0 || lo >= hi || start >= stop ||
                from.SelectedDate > to.SelectedDate || !int.TryParse(limit.Text, out int seconds) || seconds <= 0)
            { error.Text = L.T("请检查日期和时长范围。"); return; }
            Guid? collection = list.SelectedIndex > 0 ? lists[list.SelectedIndex - 1].Id : null;
            var ids = tags.Where(t => t.Box.IsChecked == true).Select(t => t.Id).ToArray();
            ChangeFilter(f with
            {
                From = from.SelectedDate is { } a ? DateOnly.FromDateTime(a) : null,
                To = to.SelectedDate is { } b ? DateOnly.FromDateTime(b) : null,
                MinPlayedMs = lo, MaxPlayedMs = hi, MinStayMs = start, MaxStayMs = stop,
                Mode = mode.SelectedIndex == 0 ? null : (CaptureMode)(mode.SelectedIndex - 1),
                Ended = ended.SelectedIndex switch { 1 => true, 2 => false, _ => null },
                Interrupted = breaks.SelectedIndex switch { 1 => true, 2 => false, _ => null },
                Visibility = (RecordVisibility)access.SelectedIndex, Favorites = favorites.IsChecked == true,
                Review = Reasons[review.SelectedIndex], ShortSeconds = seconds,
                Tags = ids.SequenceEqual(f.Tags ?? []) ? f.Tags : ids.Length == 0 ? null : ids,
                RequireAll = requireAll.IsChecked == true, Collection = collection,
                Sort = collection != null ? "Order" : f.Sort == "Order" ? "Started" : f.Sort,
                Descending = collection == null && (f.Sort == "Order" || f.Descending)
            });
        }
        var cancel = Command("取消", ClosePanel);
        Panel(Stack(Heading("更多筛选"), Row(Note("打开日期"), from, Note("至"), to, Link("上周", LastWeek)),
            Row(Note("实际播放"), Note("至少"), minPlayed, Note("秒，不足"), maxPlayed, Note("秒")),
            Row(Note("停留时长"), Note("至少"), minStay, Note("秒，不足"), maxStay, Note("秒")),
            Row(mode, ended, breaks), Row(favorites, owner ? access : null, list),
            tags.Length == 0 ? null : Row(Note("标签"), requireAll),
            Row(tags.Select(t => t.Box).ToArray()), Row(review, Note("短时秒数"), limit,
                Link("15", () => limit.Text = "15"), Link("30", () => limit.Text = "30"), Link("60", () => limit.Text = "60")),
            error, Row(cancel, Command("应用", Apply, true))), 680, from);
    }
}
