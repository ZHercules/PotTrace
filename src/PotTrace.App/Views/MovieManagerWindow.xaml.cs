using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Data;
using PotTrace.App.Services;
using PotTrace.Storage;

namespace PotTrace.App.Views;

public partial class MovieManagerWindow : Window
{
    private readonly MovieLibrary library;
    private readonly SourceRow[] rows;
    private readonly Queue<SourceRow> inspectionQueue = new();
    private CancellationTokenSource? operation;
    private bool inspecting, batching, closing, closeAfterOperation, changingName, editedName;
    public string? ResultMovieKey { get; private set; }

    public MovieManagerWindow(MovieLibrary library, IReadOnlyList<LibrarySource> available, IReadOnlyCollection<Guid> selected)
    {
        this.library = library;
        var ids = selected.ToHashSet();
        rows = available.DistinctBy(x => x.SourceId).Select(x => new SourceRow(x, ids.Contains(x.SourceId)))
            .OrderByDescending(x => x.Included).ThenBy(x => x.Source.DisplayName).ThenBy(x => x.Source.Path).ToArray();
        InitializeComponent();
        foreach (var row in rows) row.PropertyChanged += SourceChanged;
        SourceTable.ItemsSource = rows;
        SourceTable.SelectedItem = rows.FirstOrDefault();
        RefreshSelection();
        Loaded += (_, _) => QueueInspections(rows.Where(x => x.Included));
    }

    private SourceRow[] Included => rows.Where(x => x.Included).ToArray();
    private SourceRow? Highlighted => SourceTable.SelectedItems.Count == 1 ? SourceTable.SelectedItem as SourceRow : null;

    private void SourceChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName != nameof(SourceRow.Included) || batching || operation != null) return;
        RefreshSelection();
    }

    private void RefreshSelection()
    {
        var selected = Included;
        var previous = PrimaryChoice.SelectedItem as SourceRow;
        PrimaryChoice.ItemsSource = selected;
        PrimaryChoice.SelectedItem = previous?.Included == true ? previous
            : selected.FirstOrDefault(x => x.Source.IsPrimary) ?? selected.FirstOrDefault();
        SuggestName();
        RefreshPreview();
        QueueInspections(selected);
    }

    private void RefreshPreview()
    {
        var selected = Included;
        int groups = selected.Select(x => x.Source.MovieKey).Distinct(StringComparer.OrdinalIgnoreCase).Count();
        long opens = selected.Sum(x => x.Source.OpenCount);
        string played = MainWindow.Duration(selected.Sum(x => x.Source.PlayedMs));
        Before.Text = L.F($"合并前 · 全部日期 · {groups} 部影片中的 {selected.Length} 个勾选来源 · 有效打开 {opens} 次 · 实际播放 {played}");
        After.Text = selected.Length == 0 ? L.T("请勾选来源以预览合并。") :
            L.F($"合并后 · {NameInput.Text.Trim()} · {selected.Length} 个来源 · 有效打开 {opens} 次 · 实际播放 {played}");
        int unverified = selected.Count(x => x.Fingerprint == null);
        var shared = selected.Where(x => x.Fingerprint != null)
            .GroupBy(x => x.Fingerprint, StringComparer.OrdinalIgnoreCase).Where(g => g.Count() > 1).ToArray();
        string comparison = selected.Where(x => x.Length.HasValue).Select(x => x.Length).Distinct().Take(2).Count() > 1
            ? L.T("文件大小有差异。 ") : "";
        Heat.Text = comparison + (shared.Length == 0 ? L.T("各来源独立统计热度") :
            L.F($"{shared.Sum(g => g.Count())} 个来源可按 {shared.Length} 组相同内容叠加热度")) + L.F($" · 未经验证 {unverified} 个");
        bool idle = operation == null;
        var current = Highlighted;
        Verify.IsEnabled = idle && selected.Length > 0;
        SaveVerification.IsEnabled = idle && selected.Length > 0 && selected.All(x => x.Staged);
        string name = NameInput.Text.Trim();
        Merge.IsEnabled = idle && selected.Length > 1 && PrimaryChoice.SelectedItem != null &&
            name.Length is > 0 and <= 200 && NameInput.Text.IndexOfAny(['\r', '\n', '\u0085', '\u2028', '\u2029']) < 0;
        SetPrimary.IsEnabled = idle && current is { Source.IsPrimary: false };
        Detach.IsEnabled = idle && current != null &&
            (current.Source.MovieKey.StartsWith("group:", StringComparison.Ordinal) || rows.Any(x => x.Id != current.Id && SameMovie(x, current)));
        ShowFile.IsEnabled = ShowFolder.IsEnabled = idle && current != null;
    }

    private static bool SameMovie(SourceRow first, SourceRow second) =>
        StringComparer.OrdinalIgnoreCase.Equals(first.Source.MovieKey, second.Source.MovieKey);

    private void SuggestName()
    {
        if (editedName || PrimaryChoice.SelectedItem is not SourceRow primary) return;
        changingName = true;
        try { NameInput.Text = primary.Source.DisplayName; }
        finally { changingName = false; }
    }

    private void NameChanged(object sender, TextChangedEventArgs e)
    {
        if (!IsInitialized) return;
        if (!changingName) editedName = true;
        RefreshPreview();
    }

    private void PrimaryChanged(object sender, SelectionChangedEventArgs e)
    {
        if (!IsInitialized) return;
        SuggestName();
        RefreshPreview();
    }

    private void SearchChanged(object sender, TextChangedEventArgs e)
    {
        if (SourceTable?.ItemsSource == null) return;
        string term = Search.Text.Trim();
        CollectionViewSource.GetDefaultView(rows).Filter = value => value is SourceRow row &&
            (row.Source.Path.Contains(term, StringComparison.OrdinalIgnoreCase) ||
             row.Source.DisplayName.Contains(term, StringComparison.OrdinalIgnoreCase));
    }

    private void RowSelected(object sender, SelectionChangedEventArgs e)
    {
        if (!IsInitialized) return;
        QueueInspections(SourceTable.SelectedItems.Cast<SourceRow>());
        RefreshPreview();
    }

    private void IncludeClick(object sender, RoutedEventArgs e) => SetIncluded(SourceTable.SelectedItems.Cast<SourceRow>(), true);
    private void ExcludeClick(object sender, RoutedEventArgs e) => SetIncluded(SourceTable.SelectedItems.Cast<SourceRow>(), false);
    private void IncludeMovieClick(object sender, RoutedEventArgs e)
    {
        var keys = SourceTable.SelectedItems.Cast<SourceRow>().Select(x => x.Source.MovieKey).ToHashSet(StringComparer.OrdinalIgnoreCase);
        SetIncluded(rows.Where(x => keys.Contains(x.Source.MovieKey)), true);
    }

    private void SetIncluded(IEnumerable<SourceRow> items, bool value)
    {
        batching = true;
        try { foreach (var row in items) row.Included = value; }
        finally { batching = false; }
        RefreshSelection();
    }

    private void QueueInspections(IEnumerable<SourceRow> candidates)
    {
        foreach (var row in candidates)
        {
            if (row.Inspected || row.InspectionQueued) continue;
            row.InspectionQueued = true;
            inspectionQueue.Enqueue(row);
        }
        if (!inspecting && operation == null) _ = InspectPendingAsync();
    }

    private async Task InspectPendingAsync()
    {
        inspecting = true;
        try
        {
            while (!closing && operation == null && inspectionQueue.TryDequeue(out var row))
            {
                var observed = await Task.Run(() => SourceFingerprint.Inspect(row.Source.Path, row.Id));
                row.InspectionQueued = false;
                if (closing) return;
                if (!row.Inspected && operation == null) row.ApplyInspection(observed);
                RefreshPreview();
            }
        }
        finally { inspecting = false; }
    }

    private async void VerifyClick(object sender, RoutedEventArgs e) => await RunAsync(async ct =>
    {
        var selected = Included;
        var results = new List<(SourceRow Row, SourceFileVersion? Version, string? Digest)>();
        for (int index = 0; index < selected.Length; index++)
        {
            var row = selected[index];
            string label = L.F($"校验 {index + 1}/{selected.Length} · {row.FileName}");
            Status.Text = label;
            var progress = new Progress<long>(bytes =>
            {
                if (!ct.IsCancellationRequested && operation?.Token == ct)
                    Status.Text = L.F($"{label} · 已读取 {bytes / 1048576d:N1} MiB");
            });
            string? digest = await SourceFingerprint.VerifyAsync(row.Source.Path, row.Id, ct, progress);
            var observed = await Task.Run(() => SourceFingerprint.Inspect(row.Source.Path, row.Id), ct);
            results.Add((row, observed, digest));
        }
        ct.ThrowIfCancellationRequested();
        foreach (var result in results) result.Row.Stage(result.Version, result.Digest);
        Status.Text = L.F($"已校验 {selected.Length} 个来源，可核对结果后保存。");
        return null;
    });

    // Recheck versions immediately before committing a preview. If a file changed since
    // preview, redisplay the downgraded result and require confirmation of that new state.
    private async Task<bool> ValidatePreviewAsync(SourceRow[] selected, CancellationToken ct)
    {
        bool changed = false;
        foreach (var row in selected)
        {
            var expected = row.Fingerprint;
            var observed = await Task.Run(() => SourceFingerprint.Inspect(row.Source.Path, row.Id), ct);
            row.ApplyInspection(observed);
            changed |= expected != row.Fingerprint;
        }
        if (changed) Status.Text = L.T("来源版本或可用状态已变化，请核对更新后的热度预览并再次确认。");
        return !changed;
    }

    private async void MergeClick(object sender, RoutedEventArgs e) => await RunAsync(async ct =>
    {
        var selected = Included;
        if (selected.Length < 2 || PrimaryChoice.SelectedItem is not SourceRow primary) return null;
        var ids = selected.Select(x => x.Id).ToArray();
        var preview = await Task.Run(() => library.PreviewFavorites(ids), ct);
        ct.ThrowIfCancellationRequested();
        if (ConfirmFavorites(preview, true, After.Text + "\n" + L.T("合并影响勾选来源的全部历史和后续播放。")) is not bool favorite)
            return null;
        if (!await ValidatePreviewAsync(selected, ct)) return null;
        var hashes = selected.Where(x => x.Fingerprint != null).ToDictionary(x => x.Id, x => x.Fingerprint!);
        string name = NameInput.Text.Trim();
        return await Task.Run(() => library.MergeAsync(ids, primary.Id, name, hashes, ct, favorite, preview.Stamp), ct);
    });

    private async void SaveVerificationClick(object sender, RoutedEventArgs e) => await RunAsync(async ct =>
    {
        var selected = Included;
        if (selected.Length == 0 || !selected.All(x => x.Staged) || !await ValidatePreviewAsync(selected, ct)) return null;
        var hashes = selected.ToDictionary(x => x.Id, x => x.Fingerprint);
        await Task.Run(() => library.UpdateFingerprintsAsync(hashes, ct), ct);
        return (PrimaryChoice.SelectedItem as SourceRow ?? selected[0]).Source.MovieKey;
    });

    private async void SetPrimaryClick(object sender, RoutedEventArgs e)
    {
        if (Highlighted is not { } row) return;
        await RunAsync(async ct =>
        {
            await Task.Run(() => library.SetPrimaryAsync(row.Source.MovieKey, row.Id, ct), ct);
            return row.Source.MovieKey;
        });
    }

    private async void DetachClick(object sender, RoutedEventArgs e)
    {
        if (Highlighted is not { } row) return;
        await RunAsync(async ct =>
        {
            var preview = await Task.Run(() => library.PreviewFavorites([row.Id]), ct);
            ct.ThrowIfCancellationRequested();
            var summary = L.F($"从「{row.Source.DisplayName}」解除此来源的关联？\n{row.Label}\n作用于全部日期，保留该来源的播放历史。");
            if (ConfirmFavorites(preview, false, summary) is not bool favorite) return null;
            return await Task.Run(() => library.DetachAsync(row.Id, ct, favorite, preview.Stamp), ct);
        });
    }

    private bool? ConfirmFavorites(MovieFavoritePreview preview, bool merge, string summary)
    {
        var dialog = new Window {
            Owner = this, Title = L.T("核对收藏状态"), WindowStartupLocation = WindowStartupLocation.CenterOwner,
            Width = 555, MaxHeight = Math.Min(640,SystemParameters.WorkArea.Height), SizeToContent = SizeToContent.Height,
            Background = Background, Foreground = Foreground, FontFamily = FontFamily, ShowInTaskbar = false
        };
        bool? result = null;
        var cancel = PrivacyWindow.Command("取消", () => dialog.DialogResult = false);
        cancel.IsCancel = true;
        var panel = PrivacyWindow.FavoritePanel(preview, merge, summary, cancel, value =>
        {
            result = value;
            dialog.DialogResult = true;
        });
        panel.Margin = new Thickness(18);
        dialog.Content = new ScrollViewer { Content = panel, VerticalScrollBarVisibility = ScrollBarVisibility.Auto };
        dialog.Loaded += (_, _) => cancel.Focus();
        return dialog.ShowDialog() == true ? result : null;
    }

    private void ShowFileClick(object sender, RoutedEventArgs e) => OpenExplorer(true);
    private void ShowFolderClick(object sender, RoutedEventArgs e) => OpenExplorer(false);
    private void OpenExplorer(bool selectFile)
    {
        if (Highlighted is not { } row) return;
        try
        {
            string path = Path.GetFullPath(row.Source.Path);
            string? folder = Path.GetDirectoryName(path);
            if (selectFile ? !File.Exists(path) : !Directory.Exists(folder))
            {
                Status.Text = selectFile ? L.T("文件已离线或不可读。") : L.T("文件夹已离线或不可读。");
                return;
            }
            var start = new ProcessStartInfo("explorer.exe") { UseShellExecute = false };
            start.Arguments = selectFile ? $"/select,\"{path}\"" : $"\"{folder}\"";
            using var explorer = Process.Start(start);
        }
        catch (Exception error) when (error is IOException or Win32Exception or UnauthorizedAccessException or ArgumentException or NotSupportedException)
        { Status.Text = error.Message; }
    }

    private async Task RunAsync(Func<CancellationToken, Task<string?>> action)
    {
        if (operation != null) return;
        using var cancel = new CancellationTokenSource();
        operation = cancel;
        SourcePanel.IsEnabled = EditPanel.IsEnabled = false;
        CloseButton.Content = L.T("取消操作");
        Status.Text = "";
        RefreshPreview();
        string? result = null;
        try { result = await action(cancel.Token); }
        catch (OperationCanceledException) when (cancel.IsCancellationRequested) { Status.Text = L.T("操作已取消。"); }
        catch (Exception error) { Status.Text = L.F($"操作未完成：{error.Message}"); }
        finally
        {
            operation = null;
            SourcePanel.IsEnabled = EditPanel.IsEnabled = true;
            CloseButton.Content = L.T("关闭");
            RefreshPreview();
        }
        if (result != null)
        {
            ResultMovieKey = result;
            DialogResult = true;
        }
        else if (closeAfterOperation) Close();
        else QueueInspections(Included);
    }

    private void CloseClick(object sender, RoutedEventArgs e)
    {
        if (operation != null) operation.Cancel();
        else Close();
    }

    private void WindowKeyDown(object sender, System.Windows.Input.KeyEventArgs e)
    {
        if (e.Key != System.Windows.Input.Key.Escape || PrimaryChoice.IsDropDownOpen) return;
        e.Handled = true;
        CloseClick(sender, e);
    }

    private void WindowClosing(object? sender, CancelEventArgs e)
    {
        if (operation == null) { closing = true; return; }
        e.Cancel = true;
        closeAfterOperation = true;
        operation.Cancel();
    }
}
