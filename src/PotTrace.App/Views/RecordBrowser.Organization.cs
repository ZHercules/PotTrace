namespace PotTrace.App.Views;

using PotTrace.Storage;
using System.Windows;
using System.Windows.Controls;
using static PrivacyWindow;

public sealed partial class RecordBrowser
{
    private void ForgetUndo()
    {
        undoTimer.Stop();
        undoArea.Content = null;
        undo = null;
    }

    private void Edit(RecordEdit edit, Action<RecordChange>? after = null)
    {
        ForgetUndo();
        Run(library.Edit, edit, change =>
        {
            if (change.Undo != null)
            {
                undo = change.Undo;
                undoArea.Content = Row(Note(L.F($"已更改 {change.Changed} 项")), Link("撤销", () =>
                {
                    if (undo != null) Edit(undo);
                }));
                undoTimer.Start();
            }
            if (edit.Action == RecordAction.Drop)
            {
                if (Filter.Collection == edit.Folder)
                    Filter = Filter with { Collection = null, Sort = "Started", Descending = true };
                if (Filter.Tags is { } tags && edit.Folder is Guid id && tags.Contains(id))
                    Filter = Filter with { Tags = tags.Length == 1 ? null : tags.Except([id]).ToArray() };
            }
            if (after != null) after(change);
            else Reload();
        }, edit: true);
    }

    private void Organize() => Run(library.Read, new RecordFilter(), result => Folders(result.Folders));

    private void Folders(RecordFolder[] folders, Guid? highlight = null)
    {
        var cancel = Command("完成", ClosePanel);
        var content = Stack(Heading("整理"), Row(Command("全部观看", ClearFilters),
            Command("收藏影片", () => ChangeFilter(Filter with { Favorites = true })),
            Command("待核对", () => ChangeFilter(Filter with { Review = ReviewReason.All })),
            Command("已核对", () => ChangeFilter(Filter with { Review = ReviewReason.Reviewed }))));
        foreach (var collection in new[] { false, true })
        {
            content.Children.Add(Gap(Row(Heading(collection ? "清单" : "标签"),
                Link(collection ? "新建清单" : "新建标签", () => NameFolder(collection))), 10));
            foreach (var folder in folders.Where(x => x.IsCollection == collection).OrderByDescending(x => x.Id == highlight))
            {
                var open = Choice("", highlight == folder.Id, () => ChangeFilter(collection
                    ? Filter with { Collection = folder.Id, Sort = "Order", Descending = false }
                    : Filter with { Tags = [folder.Id], RequireAll = false }));
                open.Content = Text(folder.Name);
                open.MaxWidth = 295;
                content.Children.Add(Row(open, Note(L.F($"{folder.Count} 次")),
                    Link("重命名…", () => NameFolder(collection, folder)), Link("删除…", () => RemoveFolder(folder))));
            }
        }
        content.Children.Add(cancel);
        Panel(content, 670, cancel);
    }

    private void RemoveFolder(RecordFolder folder)
    {
        var cancel = Command("取消", Organize);
        Panel(Stack(Heading(folder.IsCollection ? "删除清单" : "删除标签"), Text(folder.Name, 17, strong: true),
            Note(L.F($"将移除 {folder.Count} 个关联，保留全部观看记录。")),
            Row(cancel, Command("删除", () => Edit(new(RecordAction.Drop, Folder: folder.Id, Expected: folder.Revision))))), 470, cancel);
    }

    private void NameFolder(bool collection, RecordFolder? original = null, bool membership = false)
    {
        var name = Input(collection ? "清单名称" : "标签名称", original?.Name ?? "");
        name.MaxLength = 200;
        var accept = Command("保存", () =>
        {
            var action = original != null ? RecordAction.Rename :
                collection ? RecordAction.CreateCollection : RecordAction.CreateTag;
            Edit(new(action, Folder: original?.Id, Name: name.Text.Trim(), Expected: original?.Revision), change =>
            {
                if (membership) Membership(collection, change.Folder);
                else Run(library.Read, new RecordFilter(), result => Folders(result.Folders, change.Folder));
            });
        }, true);
        accept.IsEnabled = false;
        name.TextChanged += (_, _) => accept.IsEnabled = !string.IsNullOrWhiteSpace(name.Text);
        Panel(Stack(Heading(collection ? "清单名称" : "标签名称"), name,
            Row(Command("取消", () => { if (membership) Membership(collection); else Organize(); }), accept)), 460, name);
    }

    private void Membership(bool collection, Guid? highlight = null)
    {
        var ids = selected.ToArray();
        Run(library.Read, new RecordFilter(Selected: ids), result =>
        {
            if (result.Eligible != ids.Length)
            {
                status.Content = Note("操作未完成，记录可能已变化。请重新核对。");
                return;
            }
            var find = Input(collection ? "搜索清单" : "搜索标签", width: 205);
            var matches = Stack();
            void Draw()
            {
                matches.Children.Clear();
                foreach (var folder in result.Folders.Where(x => x.IsCollection == collection &&
                    x.Name.Contains(find.Text.Trim(), StringComparison.OrdinalIgnoreCase)).OrderByDescending(x => x.Id == highlight))
                {
                    int added = ids.Length - folder.Count;
                    var state = folder.Count == 0 ? "都没有" : added == 0 ? "全部已有" : "部分已有";
                    var title = Text(folder.Name, 15, folder.Id == highlight ? "AccentBrush" : "TextBrush", true);
                    matches.Children.Add(Stack(title,
                        Row(Note(state), Note(L.F($"已有 {folder.Count} 次，将新增 {added} 次")),
                            added > 0 ? Command(collection ? L.F($"加入 {added} 次") : "全部添加",
                                () => Edit(new(RecordAction.Add, ids, folder.Id))) : null,
                            folder.Count > 0 ? Link("从所选移除", () => Edit(new(RecordAction.Remove, ids, folder.Id))) : null)));
                }
            }
            find.TextChanged += (_, _) => { if (!disposed) Draw(); };
            Draw();
            Panel(Stack(Heading(collection ? "加入清单" : "加标签"), Note(L.F($"已选 {ids.Length} 次观看")),
                Row(Note(collection ? "搜索清单" : "搜索标签"), find,
                    Link(collection ? "新建清单" : "新建标签", () => NameFolder(collection, membership: true))),
                Note("只更改所选观看，后续播放不会自动加入。"), matches,
                Command("取消", ClosePanel)), 690, find);
        }, cancelable: true);
    }
}
