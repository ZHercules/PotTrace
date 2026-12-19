namespace PotTrace.App.Views;

using PotTrace.Core;
using PotTrace.Storage;
using System.IO;
using System.Windows;
using System.Windows.Controls;

public sealed partial class PrivacyWindow
{
    private string? PickDirectory()
    {
        var dialog = new Microsoft.Win32.OpenFolderDialog { AddToRecent = false, Title = L.T("选择目录") };
        return Pick(dialog) ? dialog.FolderName : null;
    }

    private static bool MatchesFolder(string source, string path, bool recursive)
    {
        var folder = Path.GetDirectoryName(source);
        if (string.IsNullOrEmpty(folder) || string.IsNullOrWhiteSpace(path)) return false;
        path = Path.TrimEndingDirectorySeparator(path);
        return folder.Equals(path, StringComparison.OrdinalIgnoreCase) || recursive &&
            folder.StartsWith(path.TrimEnd('\\') + "\\", StringComparison.OrdinalIgnoreCase);
    }

    private static bool Hides(string source, PrivacyDirectory[] directories)
    {
        foreach (var directory in directories.Where(x => MatchesFolder(source, x.Path, x.Recursive))
                     .OrderByDescending(x => x.Path.Length))
        {
            if (directory.HideExisting) return true;
            if (directory.Exception) break;
        }
        return false;
    }

    private UIElement FolderRules(Edits draft)
    {
        var folders = draft.Options.Directories;
        var contents = Stack();
        void Change(PrivacyDirectory[] next)
        {
            draft.Options = draft.Options with { Directories = next };
            SettingsPage(2);
        }

        void Add()
        {
            var selected = PickDirectory();
            if (selected == null) return;
            if (folders.Any(x => string.Equals(x.Path, selected, StringComparison.OrdinalIgnoreCase)))
            { Notify("该目录已经存在。"); return; }
            Change([.. folders, new(selected)]);
        }

        foreach (var folder in folders.OrderBy(x => x.Path, StringComparer.OrdinalIgnoreCase))
        {
            var parent = folders.Where(x => x != folder && x.Recursive &&
                MatchesFolder(Path.Combine(folder.Path, "_"), x.Path, true)).MaxBy(x => x.Path.Length);
            void Edit(PrivacyDirectory changed) => Change(folders.Select(x => x == folder ? changed : x).ToArray());
            var record = Options("记录方式", folder.Record ? 1 : 0, "不记录", "仅本人记录");
            record.SelectionChanged += (_, _) => Edit(folder with { Record = record.SelectedIndex == 1, AllowPublish = false });
            var box = Card(Stack(
                Bar(Text(folder.Path, 15, strong: true), Link("移除", () => Change(folders.Where(x => x != folder).ToArray()))),
                parent != null ? Row(Check("覆盖父目录规则", folder.Exception, v => Edit(folder with { Exception = v })),
                    Text(parent.Path, 13, "MutedBrush")) : null,
                Row(record, Check("包含子目录", folder.Recursive, v => Edit(folder with { Recursive = v })),
                    Check("进入时立即上锁", folder.Lock, v => Edit(folder with { Lock = v })),
                    HasBeauty ? Check("保持原画", folder.Original, v => Edit(folder with { Original = v })) : null),
                Row(Check("隐藏已有和新增", folder.HideExisting, v => Edit(folder with { HideExisting = v,
                    AllowPublish = !v && folder.AllowPublish })),
                    folder.Record && !folder.HideExisting ? Check("允许自动公开", folder.AllowPublish,
                        v => Edit(folder with { AllowPublish = v })) : null)), 11);
            box.Margin = new Thickness(parent == null ? 1 : 27, 0, 2, 11);
            contents.Children.Add(box);
        }
        if (folders.Length == 0) contents.Children.Add(Note("尚未添加目录。"));
        void Review()
        {
            if (LoadForEditing(() => { SettingsPage(2); Review(); })) return;
            int withdrawn = history.Count(x => x.Grant != null && Hides(x.Session.SourcePath, folders));
            int exceptions = folders.Count(x => x.Record && x.Exception);
            Confirm("检查影响", L.F($"匹配隐藏规则的授权 {withdrawn} 次，允许记录的子目录例外 {exceptions} 个。") +
                "\n" + L.T("自动公开授权将重新核对，移除规则不会重新公开历史。"),
                "保存设置", () => SaveOptions(settings with { Directories = folders }, 2));
        }
        return Form(contents, "自动隐私目录", "仅在实际打开影片后应用。离开目录不会自动解锁。",
            Bar(Note("目录规则只作用于当前安装。"), Command("检查影响", Review, true)), Command("添加目录", Add));
    }

    private UIElement PublishRules(Edits draft)
    {
        var rules = draft.Options.Rules;
        var body = Stack();
        void Replace(PublishRule[] next)
        {
            draft.Options = draft.Options with { Rules = next };
            SettingsPage(3);
        }
        void Edit(PublishRule? rule, bool singleFile=false)
        {
            if (LoadForEditing(() => { SettingsPage(3); Edit(rule,singleFile); })) return;
            singleFile=rule?.FileSource ?? singleFile;
            string? PickFile()
            {
                var file=new Microsoft.Win32.OpenFileDialog { AddToRecent=false, Title=L.T("选择影片") };
                return Pick(file) ? file.FileName : null;
            }
            var directory = rule?.Directory ?? (singleFile ? PickFile() : PickDirectory());
            if (directory == null) return;
            var alias = Input("公开别名", rule?.Alias ?? "");
            alias.MaxLength = 96;
            var recursive = Check("包含子目录", rule?.Recursive ?? true);
            var privacy = Check("包含手动隐私播放或已允许的受保护目录", rule?.IncludePrivacy == true);
            var merge = Check("允许合并到同名公开分组", false);
            var mode = Options("采集模式", rule?.Mode == null ? 0 : 1 + (int)rule.Mode, "全部模式", "精简", "详细");
            var date = Options("打开日期", rule?.Day == null ? 0 : 1 + (int)rule.Day,
                "全部日期", "星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六");
            var through=Options("截至星期",rule?.ThroughDay==null ? 0 : 1+(int)rule.ThroughDay,
                "仅当天","星期日","星期一","星期二","星期三","星期四","星期五","星期六");
            through.IsEnabled=date.SelectedIndex>0;
            date.SelectionChanged+=(_,_)=>through.IsEnabled=date.SelectedIndex>0;
            var from=Calendar("起始日期",rule?.From?.ToDateTime(default));
            var to=Calendar("截止日期",rule?.To?.ToDateTime(default));
            var enabled=Check("启用规则",rule?.Enabled ?? true);
            var fields = (rule?.Fields ?? (VisibleFields.Count | VisibleFields.Played)) & settings.FieldLimit;
            var sample = Note("预览不会公开旧历史。");
            PublishRule Value() => new(directory, alias.Text.Trim(), fields, recursive.IsChecked == true, privacy.IsChecked == true,
                mode.SelectedIndex == 0 ? null : (CaptureMode)(mode.SelectedIndex - 1),
                date.SelectedIndex == 0 ? null : (DayOfWeek)(date.SelectedIndex - 1),
                enabled.IsChecked==true,singleFile,
                from.SelectedDate is {} first ? DateOnly.FromDateTime(first) : null,
                to.SelectedDate is {} last ? DateOnly.FromDateTime(last) : null,
                date.SelectedIndex==0 || through.SelectedIndex==0 ? null : (DayOfWeek)(through.SelectedIndex-1));
            void Sample()
            {
                var value = Value();
                int count = history.Count(x => (singleFile ? string.Equals(x.Session.SourcePath,directory,StringComparison.OrdinalIgnoreCase)
                        : MatchesFolder(x.Session.SourcePath, directory, value.Recursive)) &&
                    value.Matches(x.Session.Mode,Opened(x.Session)));
                sample.Text = L.F($"来源、日期和采集模式匹配 {count} 次观看。仅作样例，禁记和私密规则仍生效。");
            }
            void Save()
            {
                var next = Value();
                if (next.From>next.To) { sample.Text=L.T("截止日期不能早于起始日期。"); return; }
                if (next.Alias.Length == 0 && !fields.HasFlag(VisibleFields.Count))
                { sample.Text = L.T("匿名记录需展示次数，或请指定安全别名。"); return; }
                bool sameName = next.Alias.Length != 0 && (history.Any(x => x.Grant?.Alias == next.Alias) ||
                    rules.Any(x => x != rule && x.Alias == next.Alias));
                if (sameName && merge.IsChecked != true)
                { sample.Text = L.T("请确认允许合并。同名分组将只显示共同允许的字段。"); return; }
                Dismiss(false);
                Replace(rule == null ? [.. rules, next] : rules.Select(x => ReferenceEquals(x,rule) ? next : x).ToArray());
            }
            Dialog(Stack(Heading("自动公开"), Text(directory), Row(enabled, singleFile ? null : recursive, mode),
                Row(Note("打开日期"),from,Note("至"),to),Row(Note("星期范围"),date,Note("至"),through),
                Note("日期可留空，包含起止日。星期范围可跨周。"),
                Note("公开别名"), alias, Note("留空则匿名。相同别名将合并展示，仅保留所有记录都允许的字段。"),
                Fields(fields, value => fields = value, settings.FieldLimit), merge, privacy,
                Hint(L.T("上锁时也会在正常结束后立即公开。全部隐藏时只加入授权清单。")),
                sample, Bar(Command("预览匹配样例", Sample), Command("取消", () => Dismiss()), Command("加入草稿", Save, true))), 660, focus: alias);
        }
        string FieldsText(VisibleFields mask)
        {
            string[] names=[.. new[]{(VisibleFields.Count,"次数"),(VisibleFields.Played,"累计播放"),
                (VisibleFields.Date,"最近日期"),(VisibleFields.Details,"会话和热度")}
                .Where(x=>mask.HasFlag(x.Item1)).Select(x=>L.T(x.Item2))];
            return names.Length==0 ? L.T("仅名称") : string.Join(" · ",names);
        }
        void Review()
        {
            RuleImpact impact=null!;
            _=OwnerAction(a=>impact=a.ReviewRules(rules),()=>
            {
                var message=L.F($"将收回 {impact.Withdrawn} 次观看的授权，收窄 {impact.Narrowed} 次观看的字段。");
                var aliases=rules.Select(r=>r.Alias).ToHashSet();
                var groups=impact.Groups.Where(g=>g.Count>1 || aliases.Contains(g.Alias))
                    .Select(g=>L.F($"{g.Alias} · {g.Count} 次 · {FieldsText(g.Fields)}"));
                Confirm("检查影响",string.Join(Environment.NewLine,groups.Prepend(message).Append(L.T("只更新已有授权，不补发旧记录。"))),
                    "保存设置",()=>SaveOptions(settings with { Rules=rules },3,impact.Expected));
            });
        }
        foreach (var rule in rules)
        {
            body.Children.Add(Gap(Card(Stack(
                Bar(Text(rule.Directory, 15, strong: true),
                    Check("启用规则",rule.Enabled,value=>Replace(rules.Select(x=>ReferenceEquals(x,rule) ? x with {Enabled=value} : x).ToArray())),
                    Command("编辑", () => Edit(rule)),
                    Link("移除", () => Replace(rules.Where(x => !ReferenceEquals(x,rule)).ToArray()))),
                Row(Note(rule.FileSource ? "单个文件" : rule.Recursive ? "包含子目录" : "仅当前目录"),
                    rule.From==null && rule.To==null ? null : Note($"{rule.From:yyyy-MM-dd} ～ {rule.To:yyyy-MM-dd}"),
                    rule.Day is {} start ? Note($"{System.Globalization.CultureInfo.CurrentCulture.DateTimeFormat.GetDayName(start)}" +
                        (rule.ThroughDay is {} end ? " ～ "+System.Globalization.CultureInfo.CurrentCulture.DateTimeFormat.GetDayName(end) : "")) : null),
                Row(Text(rule.Alias.Length == 0 ? L.T("匿名") : rule.Alias, 15, "AccentBrush"),
                    rule.Fields.HasFlag(VisibleFields.Count) ? Note("次数") : null,
                    rule.Fields.HasFlag(VisibleFields.Played) ? Note("累计播放") : null,
                    rule.Fields.HasFlag(VisibleFields.Date) ? Note("最近日期") : null,
                    rule.Fields.HasFlag(VisibleFields.Details) ? Note("会话和热度") : null),
                rule.IncludePrivacy ? Note("包含手动隐私播放或已允许的受保护目录") : null)), bottom: 12));
        }
        if (rules.Length == 0) body.Children.Add(Note("尚未添加规则。"));
        body.Children.Add(Hint(L.T("上锁时也会在正常结束后立即公开。全部隐藏时只加入授权清单。")));
        return Form(body, "自动公开", "只影响后续符合条件的有效观看，不公开旧历史。",
            Bar(Note("规则变动将重新核对已有自动授权。"), Command("检查影响", Review, true)),
            Row(Command("添加目录", () => Edit(null)),Command("添加文件",()=>Edit(null,true))));
    }
}
