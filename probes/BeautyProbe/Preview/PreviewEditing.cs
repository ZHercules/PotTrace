using System.Windows;
using System.Windows.Input;

namespace PotTrace.BeautyPreview;

public partial class PreviewWindow
{
    private readonly RetouchHistory history = new();
    private EditLayer? layer;
    private Stroke? pending;
    private int pendingTrack;
    private bool lost;
    private bool Editing => EditMode.IsChecked == true && Mesh.IsChecked == true;
    private bool HasEdits => history.Target != 0 || pending != null;
    private bool Syncing => PersonSync.IsChecked == true;

    private void SetupEditing()
    {
        PersonSync.IsEnabled = player.SupportsPerson;
        PersonSync.Checked += (_, _) => { ShowTools(); Submit(true); };
        PersonSync.Unchecked += (_, _) =>
        {
            layer?.Pause();
            history.Clear();
            lost = false;
            RefreshHistory();
        };
        Mesh.Checked += (_, _) => { ShowTools(); Submit(true); };
        Mesh.Unchecked += (_, _) =>
        {
            EditMode.IsChecked = false;
            ShowTools();
            if (Precise.IsChecked == true) Submit(true);
        };
        EditMode.Checked += (_, _) =>
        {
            Mesh.IsChecked = true;
            lost = false;
            ShowTools();
            Submit(true);
        };
        EditMode.Unchecked += (_, _) => { layer?.Pause(); ShowTools(); Submit(true); };
        BrushTool.SelectionChanged += (_, _) => ShowTools();
        Tint.SelectionChanged += (_, _) => Submit(true);
        Alpha.SelectionChanged += (_, _) => Submit(true);
        Thick.Checked += (_, _) => Submit(true);
        Thick.Unchecked += (_, _) => Submit(true);
        UndoEdit.Click += (_, _) => { if (history.Undo()) RefreshHistory(); };
        RedoEdit.Click += (_, _) => { if (history.Redo()) RefreshHistory(); };
        ResetEdit.Click += (_, _) => { history.Clear(); lost = false; RefreshHistory(); };
        PreviewKeyDown += (_, e) =>
        {
            if (EditingShortcuts) return;
            if (e.Key == Key.Escape && Editing)
            {
                if (layer?.Dragging == true) layer.Cancel();
                else EditMode.IsChecked = false;
                e.Handled = true;
            }
            if (!HasEdits && !Makeup.IsVisible) return;
            int key = KeyInterop.VirtualKeyFromKey(e.Key == Key.System ? e.SystemKey : e.Key);
            int modifiers = (int)Keyboard.Modifiers;
            var action = shortcuts.EditAction(modifiers, key);
            if (action == PreviewAction.None || new StudioChord(modifiers, key) == statisticsShortcut) return;
            if (Makeup.IsVisible)
            {
                if (e.OriginalSource is System.Windows.Controls.TextBox) return;
                Makeup.Move(action == PreviewAction.Undo);
            }
            else if (action == PreviewAction.Undo ? history.Undo() : history.Redo()) RefreshHistory();
            e.Handled = true;
        };
    }

    private void ClearEditing()
    {
        PersonSync.IsChecked = false;
        history.Clear();
        pending = null;
        pendingTrack = 0;
        lost = false;
        EditMode.IsChecked = false;
        layer?.Pause();
        ShowTools();
    }

    private Retouch? EditSettings(bool original)
    {
        int target = history.Target != 0 ? history.Target : pendingTrack;
        if (original) return target > 0 || Syncing ? new(target, [], false, 0, 0, false, true, Syncing) : null;
        if (!Syncing && target == 0 && !Editing && (Mesh.IsChecked != true ||
            (Tint.SelectedIndex == 0 && Alpha.SelectedIndex == 0 && Thick.IsChecked != true))) return null;
        Stroke[] strokes = pending is { } stroke ? [.. history.Current, stroke] : history.Current;
        return new(target, strokes, Editing, Alpha.SelectedIndex * 20, Tint.SelectedIndex, Thick.IsChecked == true,
            Sync: Syncing);
    }

    private void RefreshHistory()
    {
        pending = null;
        pendingTrack = 0;
        ShowTools();
        Submit(true);
    }

    private void ShowTools()
    {
        PersonHint.Visibility = Syncing ? Visibility.Visible : Visibility.Collapsed;
        PersonLegend.Visibility = Syncing ? Visibility.Visible : Visibility.Collapsed;
        if (!Syncing || !enabled) PersonLegend.Text = "";
        if (Syncing && !HasEdits) PersonHint.Text = L.T("打开网格查看字母，精修一人即可绑定。编号仅在本片内有效。");
        LineTools.Visibility = Mesh.IsChecked == true ? Visibility.Visible : Visibility.Collapsed;
        EditTools.Visibility = Editing ? Visibility.Visible : Visibility.Collapsed;
        HistoryBar.Visibility = HasEdits || Editing ? Visibility.Visible : Visibility.Collapsed;
        EditHint.Visibility = HasEdits || Editing || lost ? Visibility.Visible : Visibility.Collapsed;
        UndoEdit.IsEnabled = history.CanUndo;
        RedoEdit.IsEnabled = history.CanRedo;
        ResetEdit.IsEnabled = HasEdits;
        EditCount.Text = $"{history.Current.Length} / {RetouchHistory.Limit}";
        EditHint.Text = lost ? L.T("已丢失目标，精修已清除。可重新选择人脸。") :
            !enabled ? L.T("请先开启美颜，再在画面上操作。") :
            history.Current.Length >= RetouchHistory.Limit ? L.T("已达 24 步，请撤销或清空后继续。") :
            !Editing && Syncing ? L.T("只同步手动精修。清空后可选择另一人。") :
            !Editing ? L.T("精修跟随当前人脸。丢失或切镜时自动清除。") :
            (Tool)BrushTool.SelectedIndex switch
            {
                Tool.Correct => L.T("拖动关键点修正定位，重新计算面部区域。"),
                Tool.Protect => L.T("点选要保护的皮肤，减弱此处磨皮和调色。"),
                Tool.Restore => L.T("点选已保护的皮肤，恢复原有处理范围。"),
                Tool.Move => L.T("拖动网格塑形。建议暂停操作，右键取消本次拖动。"),
                _ => L.T("点选网格局部放大或收缩，范围按眼距计算。")
            };
    }

    private void StrokeChanged(int track, Stroke? stroke, bool commit)
    {
        if (closing || !enabled || !Editing || compare || keyCompare) stroke = null;
        if (history.Current.Length >= RetouchHistory.Limit) return;
        if (stroke != null) lost = false;
        if (commit)
        {
            if (stroke.HasValue) history.Add(track, stroke.Value);
            RefreshHistory();
        }
        else
        {
            pending = stroke;
            pendingTrack = stroke.HasValue ? track : 0;
            Submit(false);
        }
    }

    private void UpdateEditing()
    {
        if (!enabled || (!Editing && !HasEdits && !Syncing))
        {
            layer?.Pause();
            return;
        }
        var frame = player.ReadFrame(out bool expired);
        if (frame == null)
        {
            // Cancel only the pending drag. A missing observation says
            // nothing about whether the selected person is still visible.
            if (expired) layer?.Pause();
            return;
        }
        if (Syncing)
        {
            PersonLegend.Text = compare || keyCompare ? L.T("原画对比") : frame.Legend();
            PersonHint.Text = player.PersonState switch
            {
                > 0 => L.T("已匹配 · 金色字母标记精修目标，取消同步会清空精修。"),
                -2 => L.T("人物模型不可用，仅跟随当前人脸。请检查本机组件。"),
                -3 => L.T("尚未绑定，请在清晰正脸上精修。清空后可重新选择。"),
                -4 => L.T("正在确认人物和影片…"),
                _ when !HasEdits => L.T("打开网格查看字母，精修一人即可绑定。编号仅在本片内有效。"),
                _ => L.T("等待同一人物出现 · 精修步骤已保留。")
            };
        }
        if (history.Lost(frame.Tracks, Syncing && player.PersonState != -2) ||
            (pendingTrack != 0 && !frame.Tracks.Contains(pendingTrack)))
        {
            layer?.Pause();
            lost = true;
            RefreshHistory();
            return;
        }
        if (!Editing || compare || keyCompare || WindowState == WindowState.Minimized || frame.XY.Length == 0)
        {
            layer?.Pause();
            return;
        }
        if (layer == null)
        {
            layer = new EditLayer(player.Main, this);
            layer.Change += StrokeChanged;
        }
        layer.Update(frame, history.Target, (Tool)BrushTool.SelectedIndex, (float)Radius.Value / 100, (float)Power.Value / 100);
    }
}
