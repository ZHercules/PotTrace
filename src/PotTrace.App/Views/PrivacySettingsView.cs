namespace PotTrace.App.Views;

using PotTrace.Storage;
using PotTrace.App.Services;
using PotTrace.Core;
using System.Windows;
using System.Windows.Controls;

public sealed partial class PrivacyWindow
{
    private sealed class Edits(PrivacySettings settings)
    {
        internal PrivacySettings Options = settings;
        // An unloaded authorization list is never an empty selection.
        internal PrivacySelection? Loaded;
        internal PrivacySelection Selection
        {
            get => Loaded ?? throw new InvalidOperationException();
            set => Loaded = value;
        }
        internal string Query = "", Source = "";
        internal DateTime? Day;
        internal int Page;
        internal Guid? Target;
        internal string[]? KeyText;

        internal bool HasChanges(PrivacySettings saved) =>
            Loaded?.Dirty == true || KeyText!=null || !Options.Directories.SequenceEqual(saved.Directories) ||
            !Options.Rules.SequenceEqual(saved.Rules) ||
            (Options with { Directories = saved.Directories, Rules = saved.Rules }) != saved;
    }
    private Edits? edits;
    private PrivacySelection NewSelection() => new(history, settings.Hidden, settings.FieldLimit, MovieName);

    private void ReturnHome()
    {
        if (edits?.HasChanges(settings) == true)
            Confirm("尚有未保存的修改", L.T("离开隐私设置将放弃本次修改。"), "放弃修改", OwnerHome, "继续编辑");
        else OwnerHome();
    }

    private void SettingsPage(int tab, PrivacyHistory? select = null)
    {
        if (access == null) return;
        if (tab == 1 && select == null && historyPending && edits?.HasChanges(settings)!=true)
        {
            BrowseVisibility();
            return;
        }
        if ((tab == 1 || select != null) && LoadForEditing(() => SettingsPage(tab, select))) return;
        var draft = edits ??= new(settings);
        if (!historyPending) draft.Loaded ??= NewSelection();
        if (select != null)
        {
            draft.Query = MovieName(select);
            draft.Target = select.Session.SessionId;
            draft.Selection.Set(select, true);
        }
        var titles = new[] { "隐私播放", "可见历史", "自动隐私目录", "自动公开", "密码与上锁" };
        var nav = Stack(Note(app.IsMpv ? "当前安装 · mpv" : "当前安装 · PotPlayer"));
        foreach (var index in Enumerable.Range(0, titles.Length))
        {
            var choice = Choice(titles[index], index == tab, () => SettingsPage(index));
            choice.MinHeight = 44;
            nav.Children.Add(choice);
        }
        var side = Card(Layout(nav, bottom: Accent("本人视图")), 9);
        side.Width = 203;
        side.Margin = new Thickness(0, 0, 14, 0);
        var narrow = Options("隐私设置", tab, titles);
        narrow.SelectionChanged += (_, _) => { if (narrow.SelectedIndex >= 0 && narrow.SelectedIndex != tab) SettingsPage(narrow.SelectedIndex); };
        var main = tab switch
        {
            0 => PlaybackOptions(draft),
            1 => HistorySelection(draft),
            2 => FolderRules(draft),
            3 => PublishRules(draft),
            _ => SecurityOptions(draft)
        };
        var body = Layout(Card(main, 20), top: narrow, left: side);
        void Adapt()
        {
            side.Visibility = body.ActualWidth >= 1016 ? Visibility.Visible : Visibility.Collapsed;
            narrow.Visibility = body.ActualWidth < 1016 ? Visibility.Visible : Visibility.Collapsed;
        }
        body.SizeChanged += (_, _) => Adapt();
        Adapt();
        ShowPage(Layout(body, SectionBar("隐私设置", ReturnHome),
            Gap(Bar(Note("仅作用于当前安装，其他播放器副本保持原设置。"),
                Link("查看统计预览", () => Preview(() => SettingsPage(tab), draft.Loaded))), 8)), ReturnHome);
        if (select != null) EditGrant(draft, select);
    }

    private static FrameworkElement Form(UIElement fields, string title, string subtitle, FrameworkElement buttons,
        UIElement? extra = null)
        => Layout(Scroll(fields), Gap(Bar(Stack(Heading(title), Note(subtitle)), extra), bottom: 13), Gap(buttons, 12));

    private void SaveOptions(PrivacySettings update, int tab, SharingSnapshot? expected=null)
    {
        if (edits is not { } draft) return;
        _ = OwnerAction(a => a.Save(update,expected), () =>
        {
            draft.Options = tab switch
            {
                0 => draft.Options with { Active = update.Active, Record = update.Record },
                1 => draft.Options with { FieldLimit = update.FieldLimit },
                2 => draft.Options with { Directories = update.Directories },
                3 => draft.Options with { Rules = update.Rules },
                _ => draft.Options with { MouseEntry = update.MouseEntry, IdleMinutes = update.IdleMinutes,
                    AutoLockDisabled = update.AutoLockDisabled, Shortcuts=update.Shortcuts }
            };
            if(tab==4)draft.KeyText=null;
            ReloadOwner(() =>
            {
                if (draft.Loaded?.Dirty != true)
                    draft.Loaded = historyPending ? null : NewSelection();
                draft.Options = draft.Options with
                {
                    Directories = draft.Options.Directories.SequenceEqual(settings.Directories) ? settings.Directories : draft.Options.Directories,
                    Rules = draft.Options.Rules.SequenceEqual(settings.Rules) ? settings.Rules : draft.Options.Rules
                };
                SettingsPage(tab);
                Notify("设置已保存");
            }, full: !historyPending);
        });
    }

    private void FieldLimit()
    {
        if (access == null || edits == null) return;
        if (edits.Selection.Dirty)
        {
            Notify("请先保存或取消可见范围的修改。");
            return;
        }
        var limit = settings.FieldLimit;
        var summary = Note("");
        void Change(VisibleFields value)
        {
            limit = value;
            int affected = history.Count(x => x.Grant is { } grant && (grant.Fields & limit) != grant.Fields);
            summary.Text = L.F($"将收窄 {affected} 次观看的可见字段。");
        }
        Change(limit);
        void Save()
        {
            Dismiss(false);
            SaveOptions(settings with { FieldLimit = limit }, 1);
        }
        Dialog(Stack(Heading("访客字段上限"), Note("作用于本安装的全部手动和自动公开记录。放宽上限不会补发旧记录的字段。"),
            Fields(limit, Change), summary, Bar(new Border(), Command("取消", () => Dismiss()), Command("保存设置", Save, true))), 560);
    }

    private UIElement PlaybackOptions(Edits draft)
    {
        var options = draft.Options;
        bool hiddenNow = draft.Loaded?.Hidden ?? settings.Hidden;
        bool changed = draft.Loaded?.Dirty == true;
        bool all = false;
        var scopes = new ContentControl();
        void DisplayScope(bool existing)
        {
            all = existing && !hiddenNow;
            scopes.Content = Row(Choice("全部隐藏",hiddenNow,()=>Scope(true)),
                Choice("只展示所选历史",!hiddenNow && !all,()=>Scope(false)),
                Choice("全部已有历史",all,()=>ReviewSync(draft,new(SyncScope.AllExisting))));
        }
        DisplayScope(draft.Loaded is { Count:>0 } loaded &&
            history.Where(PrivacySelection.CanBulk).All(x=>loaded.Get(x.Session.SessionId)!=null));
        var count = Text("", 15, strong: true);
        if (draft.Loaded is {} list) count.Text = L.F($"已选 {list.Count} 次观看");
        else
        {
            count.Text = L.T("正在加载…");
            count.Loaded += async (_, _) =>
            {
                if (access is not {} current) return;
                var id = generation;
                try
                {
                    var total = await Task.Run(current.SelectionStatus);
                    if (id == generation && access == current && !current.Revoked)
                    {
                        count.Text = L.F($"已选 {total.Count} 次观看");
                        DisplayScope(total.All);
                    }
                }
                catch
                {
                    if (id == generation && access == current && !current.Revoked)
                        count.Text = L.T("状态待确认");
                }
            };
        }
        void Record(bool enabled)
        {
            draft.Options = options with { Record = enabled };
            SettingsPage(0);
        }
        void Scope(bool hidden)
        {
            if (LoadForEditing(() =>
            {
                draft.Loaded = NewSelection();
                Scope(hidden);
            })) return;
            draft.Selection.Hidden = hidden;
            SettingsPage(!hidden && all ? 1 : 0);
        }
        void Apply(bool active)
        {
            var update = settings with { Active = active, Record = options.Record };
            SaveOptions(update, 0);
        }
        void Start()
        {
            if (changed)
            {
                SettingsPage(1);
                Notify("请先核对并保存可见范围，再开启隐私播放。");
                return;
            }
            Confirm(settings.Active ? "保存并应用" : "保存并开启",
                L.T(options.Record ? "继续记录，默认仅本人可见。自动公开规则独立生效。" :
                    "停止记录，不删除已经保存的部分，恢复后不回填。") + "\n" +
                    L.T(hiddenNow ? "全部隐藏" : all ? "全部已有历史" : "只展示所选历史"), "确认", () => Apply(true));
        }
        var section = Stack(Heading("当前播放的影片"),
            Gap(Row(Choice("不记录", !options.Record, () => Record(false)),
                Choice("继续记录", options.Record, () => Record(true))), 7),
            Hint(L.T(options.Record ? "新记录默认仅本人可见。禁记目录仍然不记录。" :
                "不保存进度和观看历史。已保存部分不会删除，恢复后不回填。")),
            Gap(Heading("访客可以看到哪些历史"), 9),
            Gap(scopes, 7),
            Gap(Bar(count,
                Command("选择记录", () => SettingsPage(1))), 14),
            Note("全部已有历史仅包含已结束的观看，明确仅本人的记录须单独选择。"),
            Note("新增公开默认使用本人列表的片名，可在可见历史中改别名或匿名。"),
            Row(Command("一键同步可见设置",()=>SyncOptions(draft,hiddenNow,all)),
                Command("恢复旧记录片名",()=>ReviewSync(draft,new(SyncScope.AnonymousTitles)))));
        return Form(section, "隐私播放", "开启后覆盖当前安装的所有窗口，重启后保持。",
            Bar(Note(changed ? "可见范围将立即应用于当前安装。" : "更改记录方式将应用于当前安装的所有窗口。"),
                changed ? Command("保存可见范围", () => SaveSelection(draft)) :
                    !settings.Active ? Command("仅保存设置", () => Apply(false)) : null,
                Command(settings.Active ? "保存并应用" : "保存并开启", Start, true)),
            Command("退出隐私播放", ExitPlayback));
    }

    private void ExitPlayback() => Confirm("退出隐私播放",
        L.T("返回普通统计界面，仅展示已授权记录。保留加密库、密码、可见设置和已有暂停。"),
        "退出隐私播放", () =>
        {
            if (settings.Active) _ = OwnerAction(a => a.Save(settings with { Active = false }),LockAll);
            else LockAll();
        });

    private UIElement SecurityOptions(Edits draft)
    {
        static string[] Labels(PrivacyShortcuts keys) =>
            [HotkeyManager.Format(keys.Entry),HotkeyManager.Format(keys.Lock),HotkeyManager.Format(keys.Conceal)];
        var labels=Labels(draft.Options.Shortcuts);
        var text=draft.KeyText ?? labels;
        var entryKey=Input("进入本人视图",text[0],178);
        var lockKey=Input("立即上锁所有统计窗口",text[1],178);
        var stopKey=Input("隐藏历史、暂停统计并上锁",text[2],178);
        var fields=new[]{entryKey,lockKey,stopKey};
        foreach(var field in fields)field.TextChanged+=(_,_)=>
        {
            var all=fields.Select(f=>f.Text).ToArray();
            draft.KeyText=all.SequenceEqual(labels) ? null : all;
        };
        void ResetKeys()
        {
            var defaults=Labels(new());
            for(int i=0;i<fields.Length;i++)fields[i].Text=defaults[i];
        }
        void Save()
        {
            try
            {
                var keys=new PrivacyShortcuts
                {
                    Entry=HotkeyManager.ParseChord(entryKey.Text),
                    Lock=HotkeyManager.ParseChord(lockKey.Text),
                    Conceal=HotkeyManager.ParseChord(stopKey.Text)
                };
                if(!keys.ValidWith(new(app.Settings.HotKeyModifiers,app.Settings.HotKey)) ||
                    !HotkeyManager.Available(keys,service.Shortcuts))
                {
                    Notify("快捷键重复或已被占用，请换一个组合。");
                    return;
                }
                var update = settings with { IdleMinutes=draft.Options.IdleMinutes,
                    AutoLockDisabled=draft.Options.AutoLockDisabled, MouseEntry=draft.Options.MouseEntry, Shortcuts=keys };
                if (update.AutoLockDisabled && !settings.AutoLockDisabled)
                    Confirm("关闭全部自动上锁？", L.T("其他人返回统计窗口时可能直接看到本人历史。请在离开前手动上锁。"),
                        "确认关闭", () => SaveOptions(update,4));
                else SaveOptions(update,4);
            }
            catch(ArgumentException) { Notify("请用 Ctrl、Alt、Shift 或 Win 搭配 A–Z、0–9 或 F1–F11，例如 Ctrl+Alt+M。"); }
        }
        int[] delays = [1, 5, 15, 30, PrivacySettings.NeverIdleLock];
        var idle = Options("闲置后上锁", Array.IndexOf(delays, draft.Options.IdleMinutes),
            delays.Select(v => v == PrivacySettings.NeverIdleLock ? "永不" : L.F($"{v} 分钟")).ToArray());
        idle.SelectionChanged += (_, _) =>
        {
            if (idle.SelectedIndex >= 0) draft.Options = draft.Options with { IdleMinutes = delays[idle.SelectedIndex] };
        };
        var lockHint = Note("");
        void LockMode(bool disabled)
        {
            draft.Options = draft.Options with { AutoLockDisabled = disabled };
            idle.IsEnabled = !disabled;
            lockHint.Text = L.T(disabled
                ? "闲置、最小化、关闭到托盘、切换用户、系统锁屏、睡眠和进入隐私目录均不上锁。手动上锁和快捷遮蔽仍生效，退出程序后需重新验证。"
                : "「永不」仅关闭闲置计时。最小化、关闭窗口、切换用户、系统锁屏和睡眠仍会上锁。");
        }
        LockMode(draft.Options.AutoLockDisabled);
        return Form(Stack(
            Bar(Heading("隐私密码与离线恢复码"), Command("重设密码和恢复码", () => StartReset(false))),
            Note("修改前需要当前密码。旧备份仍需备份时的凭据。"),
            Gap(Heading("自动上锁"), 19), Bar(Text(L.T("闲置后上锁")), idle),
            Check("不上锁（关闭全部自动上锁）", draft.Options.AutoLockDisabled, LockMode), lockHint,
            Gap(Heading("本人入口"), 12),
            Check("长按 PotTrace 字样 3 秒后松开", draft.Options.MouseEntry,
                value => draft.Options = draft.Options with { MouseEntry = value }),
            Gap(Bar(Heading("窗口快捷键"),Link("恢复默认快捷键",ResetKeys)),13),
            Note("输入组合键名称，例如 Ctrl+Shift+P。每项需使用不同组合。"),
            Bar(Text(L.T("进入本人视图")), entryKey),
            Bar(Text(L.T("立即上锁所有统计窗口")), lockKey),
            Bar(Text(L.T("隐藏历史、暂停统计并上锁")), stopKey),
            Note("仅在统计窗口内生效。重新验证后，在「更多」中解除遮蔽。"),
            Gap(Bar(Heading("移除密码保护"),Command("卸载隐私播放…",UninstallPrivacy)),18),
            Note("全部历史将迁回未加密的普通库。仅停止隐私播放时，请选择「退出隐私播放」。")),
            "密码与上锁", "仅解锁发起验证的统计窗口。",
            Bar(Note("请记住本人入口的组合键。"), Command("保存设置",Save,true)));
    }

    private void More()
    {
        if (access == null) return;
        Button Option(string key, Action action) => Command(key, () => { Dismiss(false); action(); });
        Dialog(Stack(Bar(Heading("更多"), Link("×", () => Dismiss())),
            Option("打开播放统计", app.ShowHistory),
            service.Concealed ? Option("解除遮蔽…", () => Confirm("解除遮蔽",
                L.T("按已保存的访客可见范围显示历史，并按当前规则恢复统计。"), "解除遮蔽",
                () => _ = OwnerAction(a => a.Resume(), () => ReloadOwner()))) :
            app.Settings.RecordingPaused || !app.Settings.Enabled || service.Paused
                ? Option("恢复统计", () => _ = OwnerAction(a => a.Resume(), () => ReloadOwner())) : null,
            Option("播放采集", CaptureOptions),
            Option("管理文件来源…", () => ManageSources(ownerList.Key)),
            Option("导出观看记录…", () => Export(null)),
            Option("备份数据库…", Backup), Option("恢复备份…", Restore),
            GuestMenu()), 625);
    }

    private async void CaptureOptions()
    {
        if (access is not { } current) return;
        var id = generation;
        try
        {
            var paths = await Task.Run(() => current.ExcludedDirectories);
            if (id != generation || current != access) return;
            var mode = Options("采集模式", (int)app.Settings.Mode, "精简 · 次数、实际播放时长", "详细 · 同时保存片段与时间轴");
            var text = Input("排除目录", string.Join(Environment.NewLine, paths));
            text.AcceptsReturn = true;
            text.Height = 125;
            text.VerticalContentAlignment = VerticalAlignment.Top;
            text.VerticalScrollBarVisibility = ScrollBarVisibility.Auto;
            async void Save()
            {
                string[] updated = text.Text.Split(['\n', '\r'], StringSplitOptions.TrimEntries | StringSplitOptions.RemoveEmptyEntries);
                Dismiss();
                try
                {
                    if (!paths.SequenceEqual(updated)) await Task.Run(() => current.SetExcludedDirectories(updated));
                    if (id != generation || access != current) return;
                    await app.SaveSettingsAsync(app.Settings with { Mode = (CaptureMode)mode.SelectedIndex });
                    if (id == generation) ReloadOwner();
                }
                catch { if (id == generation) Notify("设置未保存"); }
            }
            Dialog(Stack(Heading("播放采集"), Note("采集模式"), mode, Heading("排除目录"),
                Note("每行输入一个完整路径。"), text, Bar(new Border(), Command("取消", () => Dismiss()), Command("保存设置", Save, true))), 580);
        }
        catch { if (id == generation) Notify("暂时无法加载，重试"); }
    }

}
