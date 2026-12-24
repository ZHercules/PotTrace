namespace PotTrace.App.Views;

using PotTrace.Storage;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;

public sealed partial class PrivacyWindow
{
    private sealed class DraftLine(PrivacyHistory row, PrivacySelection selection, string title, bool concealed)
    {
        internal PrivacyHistory Item => row;
        private PrivacyGrant? Grant => selection.Get(row.Session.SessionId);
        public string Mark => Grant == null ? "☐" : "☑";
        public string Name => title;
        public string Date => Opened(row.Session).ToString("yyyy-MM-dd");
        public string Played => TimeText(row.Session.PlayedMs);
        public string Source => System.IO.Path.GetFileName(System.IO.Path.GetDirectoryName(row.Session.SourcePath)) ?? "";
        public string State => L.T(row.Session.EndedUtc == null ? "结束后可选择" :
            Grant == null ? row.Grant != null ? "待收回" : "仅本人" :
            concealed || selection.Hidden ? "已加入清单" : Grant != row.Grant ? "待公开" :
            row.Automatic ? "自动公开" : "访客可见");
        public override string ToString() => $"{Mark} {Name} {Date} {State}";
    }

    internal static UIElement Fields(VisibleFields fields, Action<VisibleFields> change,
        VisibleFields limit = VisibleFields.All)
    {
        fields &= limit;
        bool DetailsAllowed() => limit.HasFlag(VisibleFields.Details) && fields.HasFlag(VisibleFields.Count | VisibleFields.Played);
        var details = Check("会话和热度", fields.HasFlag(VisibleFields.Details));
        var clock = Check("现实时间轴",fields.HasFlag(VisibleFields.Clock));
        bool ClockAllowed() => limit.HasFlag(VisibleFields.All) && fields.HasFlag(VisibleFields.Summary | VisibleFields.Details);
        clock.IsEnabled=ClockAllowed();
        clock.Click += (_,_)=>Toggle(VisibleFields.Clock,clock.IsChecked==true);
        details.IsEnabled = DetailsAllowed();
        details.Click += (_, _) => Toggle(VisibleFields.Details, details.IsChecked == true);
        void Toggle(VisibleFields mask, bool value)
        {
            fields = PrivacySelection.AllowedFields(value ? fields | mask : fields & ~mask);
            details.IsEnabled = DetailsAllowed();
            details.IsChecked = fields.HasFlag(VisibleFields.Details);
            clock.IsEnabled=ClockAllowed();
            clock.IsChecked=fields.HasFlag(VisibleFields.Clock);
            change(fields);
        }
        CheckBox Field(string label, VisibleFields field)
        {
            var option = Check(label, fields.HasFlag(field), b => Toggle(field, b));
            option.IsEnabled = limit.HasFlag(field);
            return option;
        }
        return Row(Field("次数", VisibleFields.Count), Field("累计播放", VisibleFields.Played),
            Field("最近日期", VisibleFields.Date), details, limit.HasFlag(VisibleFields.Clock) ? clock : null);
    }

    private void EditGrant(Edits draft, PrivacyHistory item)
    {
        var id = item.Session.SessionId;
        if (draft.Selection.Get(id) is not { } grant) return;
        var alias = Input("公开别名", grant.Alias);
        alias.MaxLength = 96;
        alias.IsReadOnly = item.Automatic;
        var fields = grant.Fields;
        void Apply()
        {
            draft.Selection.Edit(id, alias.Text, fields);
            Dismiss(false);
            SettingsPage(1);
        }
        Dialog(Stack(Heading("编辑展示字段"), Note("公开别名"), alias,
            item.Automatic ? null : Row(Link("使用片名", () => alias.Text = PrivacyGrant.TitleAlias(MovieName(item))),
                Link("匿名", alias.Clear)),
            Note("留空则匿名。相同别名将合并展示，仅保留所有记录都允许的字段。"),
            item.Automatic ? Note("自动公开只能收窄字段。改别名前，请在按次观看中转为手动授权。") : null,
            Fields(fields, value => fields = value, item.Automatic ? settings.FieldLimit & grant.Fields : settings.FieldLimit), Bar(new Border(), Command("取消", () => Dismiss()), Command("应用", Apply, true))),
            540, focus: alias);
    }

    private UIElement HistorySelection(Edits draft)
    {
        var selection = draft.Selection;
        var query = Input("影片名称", draft.Query, 148);
        var source = Input("来源或目录", draft.Source, 135);
        var day = Calendar("打开日期", draft.Day);
        var table = Table("可见历史");
        table.MinHeight = 132; table.Height = 253;
        table.SelectionMode = DataGridSelectionMode.Extended;
        Column(table, "选择", "Mark", 60);
        Column(table, "影片名称", "Name");
        Column(table, "打开日期", "Date", 116);
        Column(table, "实际播放", "Played", 109);
        Column(table, "文件来源", "Source");
        Column(table, "公开状态", "State", 128);
        var rows = new ContentControl();
        var summary = Text("", 13, "MutedBrush");
        var change = Text("", 13, "AccentBrush");
        var more = new ContentControl();
        var edit = Command("编辑展示字段", () =>
        {
            if (table.SelectedItem is DraftLine line) EditGrant(draft, line.Item);
        });
        var anonymous = Check("新增记录默认匿名", selection.Anonymous);
        var fields = Stack(Row(Heading("新增记录展示"), anonymous),
            Note("默认使用本人列表的片名。无法安全展示的片名保持匿名。"), Fields(selection.Fields, value =>
        {
            selection.SetFields(value);
            table.Items.Refresh();
        }, settings.FieldLimit));
        var preview = Command("预览访客窗口", () => Preview(() => SettingsPage(1), selection));
        var all = Link("选择全部匹配项", () => { });
        var selectPage = Check("选择本页", false);
        var selectMovie = Check("选择该影片", false);
        IReadOnlyList<PrivacyHistory> matches = [];
        PrivacyHistory[] pageRows = [];
        PrivacyHistory[] movieRows = [];
        int eligibleCount=0;
        bool Included(PrivacyHistory x) => selection.Get(x.Session.SessionId) != null;
        void Totals()
        {
            int added = selection.Added;
            fields.Visibility = added > 0 ? Visibility.Visible : Visibility.Collapsed;
            summary.Text = L.F($"已选 {selection.Count} 次观看  ·  新增 {added} 次  ·  收回 {selection.Removed} 次");
            var pageState=selection.BulkState(pageRows);
            selectPage.IsChecked=pageState.Checked;
            selectPage.IsEnabled=pageState.Count>0;
            movieRows=table.SelectedItem is DraftLine line
                ? matches.Where(x=>MovieKey(x)==MovieKey(line.Item) && PrivacySelection.CanBulk(x)).ToArray() : [];
            selectMovie.IsChecked=selection.BulkState(movieRows).Checked;
            selectMovie.IsEnabled=movieRows.Length>0;
            selectMovie.Content=L.F($"该影片匹配项（{movieRows.Length}）");
            all.Visibility = eligibleCount>pageState.Count
                ? Visibility.Visible : Visibility.Collapsed;
            edit.IsEnabled = table.SelectedItem is DraftLine row && Included(row.Item);
            bool hidden = service.Concealed || selection.Hidden;
            string hint = hidden ? L.T("全部隐藏时只更新清单，访客仍看不到记录。") :
                L.T("同名记录合并时，只有共同允许的字段可见。");
            if (!hidden && table.SelectedItem is DraftLine selected)
            {
                string alias = selection.Get(selected.Item.Session.SessionId)?.Alias ?? selected.Item.Grant?.Alias ?? "";
                if (alias.Length > 0)
                {
                    var before = history.Where(x => x.Grant?.Alias == alias && !settings.Hidden).ToArray();
                    var after = history.Where(x => selection.Get(x.Session.SessionId)?.Alias == alias).ToArray();
                    string Stats(PrivacyHistory[] group, bool saved)
                    {
                        var mask = group.Aggregate(VisibleFields.Summary & settings.FieldLimit, (m, x) =>
                            m & (saved ? x.Grant! : selection.Get(x.Session.SessionId)!).Fields);
                        var values = new List<string>();
                        if (mask.HasFlag(VisibleFields.Count)) values.Add(L.F($"{group.Length} 次"));
                        if (mask.HasFlag(VisibleFields.Played)) values.Add(TimeText(group.Sum(x => x.Session.PlayedMs)));
                        if (mask.HasFlag(VisibleFields.Date) && group.Length > 0)
                            values.Add(group.Max(x => x.Session.StartedUtc.LocalDateTime).ToString("yyyy-MM-dd"));
                        return values.Count > 0 ? string.Join(" · ", values) : L.T("仅名称");
                    }
                    hint = $"{alias}     {Stats(before, true)}   →   {Stats(after, false)}";
                }
            }
            change.Text = hint;
        }

        void Refresh()
        {
            matches = draft.Query.Length == 0 && draft.Source.Length == 0 && draft.Day == null
                ? history : history.Where(x =>
                (MovieName(x).Contains(draft.Query, StringComparison.CurrentCultureIgnoreCase) ||
                 System.IO.Path.GetFileName(x.Session.SourcePath).Contains(draft.Query, StringComparison.CurrentCultureIgnoreCase)) &&
                x.Session.SourcePath.Contains(draft.Source, StringComparison.OrdinalIgnoreCase) &&
                (draft.Day == null || draft.Day == Opened(x.Session).Date)).ToArray();
            if (draft.Target != null)
            {
                for (int i = 0; i < matches.Count; i++)
                    if (matches[i].Session.SessionId == draft.Target) { draft.Page = i / 100; break; }
            }
            int pages = Math.Max(1, (matches.Count + 99) / 100);
            draft.Page = Math.Clamp(draft.Page, 0, pages - 1);
            pageRows = matches.Skip(draft.Page * 100).Take(100).ToArray();
            var lines = pageRows.Select(x => new DraftLine(x, selection, MovieName(x), service.Concealed)).ToArray();
            var chosen = draft.Target;
            table.ItemsSource = lines;
            table.SelectedItem = lines.FirstOrDefault(x => x.Item.Session.SessionId == chosen);
            if (table.SelectedItem != null) table.ScrollIntoView(table.SelectedItem);
            rows.Content = lines.Length == 0 ? Note("当前筛选无匹配记录") : table;
            eligibleCount=matches.Count(PrivacySelection.CanBulk);
            all.Content = L.F($"选择全部 {eligibleCount} 条可选匹配项");
            void Move(int page) { draft.Target = null; draft.Page = page; Refresh(); }
            if (more.Content is WrapPanel previous) previous.Children.Clear();
            more.Content = Row(selectPage, selectMovie, all,
                draft.Page > 0 ? Command("上一页", () => Move(draft.Page - 1)) : null,
                pages > 1 ? Note(L.F($"第 {draft.Page + 1} / {pages} 页")) : null,
                draft.Page + 1 < pages ? Command("下一页", () => Move(draft.Page + 1)) : null, edit);
            Totals();
        }

        void Set(IEnumerable<PrivacyHistory> records, bool include, bool bulk)
        {
            foreach (var item in records.ToArray()) selection.Set(item, include, bulk);
            var ids = table.SelectedItems.Cast<DraftLine>().ToArray();
            table.Items.Refresh();
            foreach (var row in ids) if (!table.SelectedItems.Contains(row)) table.SelectedItems.Add(row);
            Totals();
        }
        void Filter()
        {
            draft.Query = query.Text.Trim(); draft.Source = source.Text.Trim();
            draft.Day = day.SelectedDate; draft.Page = 0; draft.Target = null;
            Refresh();
        }

        anonymous.Click += (_, _) =>
        {
            selection.SetAnonymous(anonymous.IsChecked == true);
            table.Items.Refresh();
            Totals();
        };
        selectPage.Click += (_, _) => Set(pageRows.Where(PrivacySelection.CanBulk), selectPage.IsChecked == true, true);
        selectMovie.Click += (_, _) => Set(movieRows, selectMovie.IsChecked == true, true);
        all.Click += (_, _) => Set(matches, true, true);
        table.SelectionChanged += (_, _) =>
        {
            draft.Target = (table.SelectedItem as DraftLine)?.Item.Session.SessionId;
            Totals();
        };
        table.PreviewKeyDown += (_, e) =>
        {
            if (e.Key != Key.Space || table.SelectedItem is not DraftLine line) return;
            e.Handled = true;
            Set(table.SelectedItems.Cast<DraftLine>().Select(x => x.Item), !Included(line.Item), table.SelectedItems.Count > 1);
        };
        table.PreviewMouseLeftButtonDown += (_, e) =>
        {
            if (e.OriginalSource is not DependencyObject hit ||
                ItemsControl.ContainerFromElement(table, hit) is not DataGridRow { Item: DraftLine line } ||
                e.GetPosition(table).X >= 60) return;
            e.Handled = true;
            table.SelectedItem = line;
            Set([line.Item], !Included(line.Item), false);
        };
        query.TextChanged += (_, _) => Filter();
        source.TextChanged += (_, _) => Filter();
        day.SelectedDateChanged += (_, _) => Filter();
        Refresh();
        return Form(Stack(Row(Text(L.T("影片名称")), query, Text(L.T("来源或目录")), source, Text(L.T("打开日期")), day,
                Link("清除筛选", () => { query.Clear(); source.Clear(); day.SelectedDate = null; }),
                Link("访客字段上限", FieldLimit)), rows, more, fields,
            Gap(change, 10), Check("全部隐藏", selection.Hidden, hidden =>
                { selection.Hidden = hidden; table.Items.Refresh(); Totals(); })),
            "可见历史", "只选择允许访客看到的观看记录。",
            Bar(summary, Command("取消", () =>
                {
                    draft.Selection = NewSelection();
                    SettingsPage(0);
                }),
                Command("保存可见范围", () => SaveSelection(draft), true)), preview);
    }

    private void SaveSelection(Edits draft)
    {
        var selection = draft.Selection;
        if (selection.RequiresPreview)
        {
            Preview(() => SettingsPage(1), selection);
            return;
        }
        var grants = selection.Grants;
        bool hidden = selection.Hidden;
        var expected = selection.Original;
        _ = OwnerAction(a => a.Share(hidden, grants, expected), () => ReloadOwner(() =>
        {
            draft.Selection = NewSelection();
            draft.Options = draft.Options with { Hidden = settings.Hidden };
            SettingsPage(0);
            Notify("可见范围已更新");
        }, full: true));
    }

    private async void Preview(Action returnTo, PrivacySelection? selection = null)
    {
        if (access is not { } current) return;
        bool draft = selection?.Dirty == true;
        bool concealed = service.Concealed;
        bool compare = draft || concealed;
        bool pending = draft;
        var state = new ListState();
        var id = ++generation;
        var revision = Interlocked.Read(ref guestRevision);
        try
        {
            var grants = selection?.Grants;
            bool hidden = selection?.Hidden ?? true;
            var saved = await Task.Run(service.Guest);
            var result = draft ? await Task.Run(() => current.Preview(hidden, grants!)) :
                concealed ? await Task.Run(current.PreviewAfterResume) : saved;
            if (id != generation || current != access || current.Revoked) return;
            if (concealed != service.Concealed || revision != Interlocked.Read(ref guestRevision) ||
                selection != null && (hidden != selection.Hidden || !grants!.SequenceEqual(selection.Grants)))
            { Notify("记录已变化，请重新核对。"); return; }
            void Switch(bool useDraft)
            {
                if (pending == useDraft) return;
                pending = useDraft;
                var target = pending ? result : saved;
                state = new()
                {
                    From = state.From, To = state.To, Details = state.Details,
                    Layout = state.Layout.Available(target)
                };
                Draw();
            }
            void Expired()
            {
                if (current != access) return;
                if (selection != null) selection.Reviewed = false;
                ShowPage(Stack(SectionBar("本人预览", returnTo), Note("记录已变化，请重新核对。")), returnTo);
            }
            void Draw()
            {
                if (current != access || current.Revoked) return;
                if (concealed != service.Concealed || revision != Interlocked.Read(ref guestRevision)) { Expired(); return; }
                var bar = SectionBar("本人预览", returnTo,
                    compare ? Choice("当前生效", !pending, () => Switch(false)) : null,
                    compare ? Choice(concealed ? "恢复后" : "保存后", pending, () => Switch(true)) : null);
                var footer=Text("",14,strong:true);
                var label = !pending ? "当前生效" : !concealed ? "保存后 · 尚未应用" :
                    draft ? "恢复后 · 草稿尚未应用，保存不会解除遮蔽" : "恢复后 · 当前仍在遮蔽";
                ShowPage(Layout(MovieList(pending ? result : saved, state, false, Draw, Draw), bar,
                    Gap(Row(footer,Note(label)), 9)), returnTo);
                if (pending && draft) selection!.Reviewed = true;
                refreshStatus=()=>footer.Text="●   "+app.RecordingSummary(service);
                refreshStatus();
                invalidatePreview = Expired;
            }
            Draw();
        }
        catch { if (id == generation && access == current) Notify("记录已变化，请重新核对。"); }
    }
}
