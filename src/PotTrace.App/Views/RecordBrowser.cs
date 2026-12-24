namespace PotTrace.App.Views;

using PotTrace.Storage;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Data;
using System.Windows.Input;
using System.Windows.Threading;
using static PrivacyWindow;

// Keep the worker's closure limited to the storage function and its input.
// A synchronous storage call can outlive the page that started it.
internal static class RecordTask
{
    internal static Task<T> Start<TInput, T>(Func<TInput, T> work, TInput input, CancellationToken token = default)
        => Task.Run(() => work(input), token);

    internal static async Task<T> WaitAsync<T>(Task<T> task, CancellationToken token)
    {
        try { return await task.WaitAsync(token).ConfigureAwait(false); }
        catch (OperationCanceledException) when (token.IsCancellationRequested)
        {
            // Observe any late storage failure without retaining the view.
            _ = task.ContinueWith(static failed => { _ = failed.Exception; }, CancellationToken.None,
                TaskContinuationOptions.OnlyOnFaulted | TaskContinuationOptions.ExecuteSynchronously, TaskScheduler.Default);
            throw;
        }
    }
}

public sealed partial class RecordBrowser : UserControl, IDisposable
{
    private const int PageSize = 100;
    private readonly IRecordLibrary library;
    private readonly bool owner, hidden;
    private readonly Action back;
    private readonly Action<RecordCommand, Guid[], RecordRow?> command;
    private readonly Grid shell = new();
    private readonly Border body;
    private readonly DataGrid table;
    private readonly TextBox search, source;
    private readonly ContentControl conditions = new(), footer = new(), status = new(), undoArea = new();
    private readonly HashSet<Guid> selected = [];
    private readonly DispatcherTimer undoTimer = new() { Interval = TimeSpan.FromSeconds(15) };
    private long selectedMs;
    private int? returnOffset;
    private int? anchor;
    private CancellationTokenSource? pending;
    private bool disposed, writing;
    private RecordPage? page;
    private Border? modal;
    private IInputElement? previousFocus;
    private RecordEdit? undo;
    public RecordFilter Filter { get; private set; }

    public RecordBrowser(IRecordLibrary library, bool owner, bool hidden, RecordFilter initial,
        Action back, Action<RecordCommand, Guid[], RecordRow?> command)
        // Start only on an explicit visit. Overlap the first read with WPF's
        // first-time control initialization, without caching data across visits.
        : this(library,owner,hidden,initial,back,command,RecordTask.Start(library.Read, initial)) { }

    private RecordBrowser(IRecordLibrary library, bool owner, bool hidden, RecordFilter initial,
        Action back, Action<RecordCommand, Guid[], RecordRow?> command, Task<RecordPage> firstPage)
    {
        HistoryViewStartup.Begin();
        var panel = new DockPanel();
        shell.Children.Add(panel);
        table = Table("按次观看");
        search = Input("影片名称", width: 155);
        source = Input("文件来源", width: 145);
        this.library = library;
        this.owner = owner;
        this.hidden = hidden;
        this.back = back;
        this.command = command;
        Filter = initial;
        HorizontalContentAlignment = HorizontalAlignment.Stretch;
        VerticalContentAlignment = VerticalAlignment.Stretch;
        FontSize = 13;
        SetSearch();
        SetupTable();
        var filterBar = Row(Choice("按影片", false, back), Choice("按次观看", true, Reload),
            Command("整理", Organize), Note("影片名称"), search, Note("文件来源"), source,
            Command("筛选 / 刷新", ApplySearch, true), Command("更多筛选", MoreFilters), Link("清除筛选", ClearFilters));
        search.KeyDown += SearchKey;
        source.KeyDown += SearchKey;
        undoTimer.Tick += (_, _) => ForgetUndo();
        // Keep at least one row usable when long translations wrap onto another line at high DPI.
        var filterSection = ScrollSection(Stack(filterBar, conditions), 110);
        var actions = ScrollSection(Stack(footer, undoArea), 108);
        body = Card(Layout(table, filterSection, actions), 9);
        SizeChanged += (_, _) =>
        {
            filterSection.MaxHeight = Math.Max(66, ActualHeight * .32);
            actions.MaxHeight = Math.Max(70, ActualHeight * .33);
        };
        DockPanel.SetDock(status, Dock.Bottom);
        panel.Children.Add(status);
        panel.Children.Add(body);
        Content = shell;
        KeyDown += (_, e) =>
        {
            if (e.Key != Key.Escape || e.Handled) return;
            e.Handled = true;
            Back();
        };
        // Expose the grid to layout and UI Automation once, with real rows.
        // Keep the loading message outside the collapsed region.
        if (!firstPage.IsCompleted) body.Visibility = Visibility.Collapsed;
        LoadPage(firstPage);
    }

    private static ScrollViewer ScrollSection(UIElement element, double maxHeight) => new()
    {
        Content = element, MaxHeight = maxHeight,
        VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
        HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled
    };

    public void Back()
    {
        if (disposed || writing) return;
        if (modal != null) ClosePanel();
        else if (returnOffset.HasValue) ShowSelected(false);
        else back();
    }

    public void Reload() => LoadPage(null);

    private void LoadPage(Task<RecordPage>? firstPage)
    {
        if (disposed || writing) return;
        var query = returnOffset.HasValue
            ? new RecordFilter(Selected: selected.ToArray(), Offset: Filter.Offset,
                Sort: Filter.Sort == "Order" ? "Started" : Filter.Sort, Descending: Filter.Descending)
            : Filter;
        var focused = (table.SelectedItem as Line)?.Id;
        Run(library.Read, query, result =>
        {
            if (query.Offset > 0 && result.Total <= query.Offset)
            {
                GoTo(Math.Max(0, result.Total - 1) / PageSize * PageSize);
                return;
            }
            bool changed = query.Selected == null && query.Offset > 0 && page != null && result.Total > page.Total;
            page = result;
            reviewColumn.Visibility=query.Review==ReviewReason.None ? Visibility.Collapsed : Visibility.Visible;
            anchor = null;
            // Preserve the realized WPF cells on full-page navigation. Focus and
            // checkmarks still follow the session ID, never the visual row index.
            Line[] lines;
            if (table.ItemsSource is ListCollectionView { SourceCollection: Line[] previous } &&
                previous.Length == page.Rows.Length)
            {
                table.SelectedItem = null;
                lines = previous;
                for (int i=0; i<lines.Length; i++)
                {
                    var row=page.Rows[i];
                    lines[i].Replace(row,selected.Contains(row.Session.SessionId));
                }
            }
            else
            {
                lines=page.Rows.Select(r => new Line(r, selected.Contains(r.Session.SessionId), hidden)).ToArray();
                // Own the view here. WPF can retain its default view of a raw
                // array, including every session, after the grid is detached.
                table.ItemsSource = new ListCollectionView(lines);
            }
            table.SelectedItem = lines.FirstOrDefault(x => x.Id == focused);
            if (table.SelectedItem != null) table.ScrollIntoView(table.SelectedItem);
            else if (firstPage == null && lines.Length > 0) table.ScrollIntoView(lines[0]);
            DrawConditions();
            DrawFooter();
            body.Visibility = Visibility.Visible;
            if (changed) status.Content = Note("有新记录");
        }, retry: Reload, started: firstPage);
    }

    private void GoTo(int offset)
    {
        Filter = Filter with { Offset = offset };
        Reload();
    }

    private void SelectAll()
    {
        var query = Filter with { Offset = 0 };
        Run(library.Select, query, scope =>
        {
            selected.Clear();
            selected.UnionWith(scope.Ids);
            selectedMs = scope.PlayedMs;
            UpdateChecks();
        }, cancelable: true);
    }

    internal void ReviewCollection(RecordScope scope)
    {
        if(disposed || writing || scope.Ids.Length==0)return;
        selected.Clear();
        selected.UnionWith(scope.Ids);
        selectedMs=scope.PlayedMs;
        ShowSelected(true);
    }

    private void ShowSelected(bool show)
    {
        int target = show ? 0 : returnOffset ?? 0;
        returnOffset = show ? Filter.Offset : null;
        GoTo(target);
    }

    public void ClearSelection()
    {
        selected.Clear();
        selectedMs = 0;
        anchor = null;
        if (disposed) return;
        if (returnOffset.HasValue) ShowSelected(false);
        else UpdateChecks();
    }

    private void UpdateChecks()
    {
        foreach (var line in table.Items.OfType<Line>()) line.SetChecked(selected.Contains(line.Id));
        DrawFooter();
    }

    private void DrawFooter()
    {
        if (page == null || disposed) return;
        int count = selected.Count;
        int here = page.Rows.Count(r => selected.Contains(r.Session.SessionId));
        int available = page.Rows.Count(Eligible);
        int pages = Math.Max(1, (page.Total + PageSize - 1) / PageSize);
        int number = Filter.Offset / PageSize + 1;
        int skipped = page.Total - page.Eligible;
        var prev = Command("上一页", () => GoTo(Filter.Offset - PageSize));
        var next = Command("下一页", () => GoTo(Filter.Offset + PageSize));
        prev.IsEnabled = number > 1;
        next.IsEnabled = number < pages;
        var controls = Row(Text(L.F($"当前筛选 {page.Total} 次 · 实播 {TimeText(page.PlayedMs)}")),
            skipped > 0 ? Note(L.F($"进行中 {skipped} 次，已跳过")) : null,
            !returnOffset.HasValue && available > 0 ? Command(L.F($"勾选本页 {available} 次"), () =>
            {
                foreach (var r in page.Rows.Where(Eligible)) SetSelected(r, true);
                UpdateChecks();
            }) : null,
            !returnOffset.HasValue && page.Eligible > 0 ? Command(L.F($"选择全部 {page.Eligible} 次"), SelectAll) : null,
            prev, Note(L.F($"第 {number} / {pages} 页")), next);
        void Send(RecordCommand action) => command(action, selected.ToArray(), null);
        var selection = count == 0 ? null : Row(Accent(L.F($"已选 {count} 次 · 本页 {here} 次 · 其他页 {count - here} 次 · 实播 {TimeText(selectedMs)}")),
            returnOffset.HasValue ? Command("返回全部", () => ShowSelected(false)) :
                Command(L.F($"仅看已选 {count}"), () => ShowSelected(true)), Link("清空选择", ClearSelection));
        var actions = count == 0 ? null : Row(Command("加标签", () => Membership(false)),
            Command("加入清单", () => Membership(true)), Command("导出所选", () => Send(RecordCommand.Export)),
            owner ? Command("调整可见范围", () => Send(RecordCommand.Visibility)) : null,
            Command("删除所选…", () => Send(RecordCommand.Delete)));
        foreach (var bar in new[] { controls, selection, actions }.OfType<WrapPanel>())
        foreach (var button in bar.Children.OfType<Button>())
        {
            button.MinHeight = 28;
            button.Padding = new Thickness(8, 3, 8, 3);
        }
        footer.Content = Stack(controls, selection, actions);
    }

    // Only one read may publish its result. Closing, locking, cancelling or starting
    // a later read invalidates the previous result, including any error message.
    private async void Run<TInput, T>(Func<TInput, T> work, TInput input, Action<T> complete, Action? retry = null,
        bool cancelable = false, bool edit = false, Task<T>? started = null)
    {
        if (disposed || writing) return;
        ClosePanel();
        pending?.Cancel();
        using var request = pending = new CancellationTokenSource();
        writing = edit;
        body.IsEnabled = false;
        void Cancel()
        {
            if (pending != request) return;
            request.Cancel();
            status.Content = null;
            body.IsEnabled = true;
        }
        status.Content = cancelable ? Row(Note("正在核对"), Command("取消", Cancel)) : Note("正在加载…");
        T result;
        var task = started ?? RecordTask.Start(work, input, edit ? CancellationToken.None : request.Token);
        try { result = await RecordTask.WaitAsync(task, request.Token); }
        catch (Exception error)
        {
            if (disposed || request.IsCancellationRequested) return;
            writing = false;
            body.IsEnabled = true;
            if (retry != null)
            {
                page = null;
                table.ItemsSource = null;
                footer.Content = conditions.Content = null;
                body.Visibility = Visibility.Visible;
                status.Content = Command("暂时无法加载，重试", retry);
            }
            else status.Content = Note(error is InsufficientSpaceException
                ? "磁盘空间不足，请释放空间后重试。" : "操作未完成，记录可能已变化。请重新核对。");
            return;
        }
        finally
        {
            if (pending == request) pending = null;
        }
        if (disposed || request.IsCancellationRequested) return;
        writing = false;
        body.IsEnabled = true;
        status.Content = null;
        complete(result);
    }

    private void Panel(UIElement content, double width, IInputElement focus)
    {
        if (disposed) return;
        if (modal == null) previousFocus = Keyboard.FocusedElement;
        else shell.Children.Remove(modal);
        body.IsEnabled = false;
        modal = Shade(content, width, focus);
        shell.Children.Add(modal);
    }

    private void ClosePanel()
    {
        if (modal == null) return;
        shell.Children.Remove(modal);
        modal = null;
        body.IsEnabled = true;
        if (previousFocus is UIElement { IsVisible: true } previous) previous.Focus();
        previousFocus = null;
    }

    private static IEnumerable<DependencyObject> Children(DependencyObject root)
    {
        foreach (var child in LogicalTreeHelper.GetChildren(root).OfType<DependencyObject>())
        {
            yield return child;
            foreach (var nested in Children(child)) yield return nested;
        }
    }

    // Popups and automation peers can outlive their page. Detach their data
    // and clear draft values before removing the controls from the tree.
    internal static void ClearPrivateContent(DependencyObject root)
    {
        foreach (var control in Children(root).ToArray())
        {
            if (control is ComboBox combo) combo.IsDropDownOpen = false;
            if (control is DatePicker date)
            {
                date.IsDropDownOpen = false;
                date.SelectedDate = null;
            }
            if (control is ItemsControl { ItemsSource: not null } items) items.ItemsSource = null;
            if (control is CheckBox { Content: string } check) check.Content = null;
            if (control is TextBox field) field.Clear();
            if (control is TextBlock text) text.Text = "";
            control.ClearValue(AutomationProperties.NameProperty);
        }
    }

    public void Dispose()
    {
        if (disposed) return;
        disposed = true;
        pending?.Cancel();
        Visibility = Visibility.Collapsed;
        ForgetUndo();
        ClearSelection();
        Filter = new();
        page = null;
        ClearPrivateContent(shell);
        previousFocus = null;
        ClosePanel();
        footer.Content = conditions.Content = status.Content = null;
        shell.Children.Clear();
        Content = null;
    }

    private static string TimeText(long ms) => ms >= 3600000
        ? $"{ms / 3600000}:{ms / 60000 % 60:00}:{ms / 1000 % 60:00}"
        : $"{ms / 60000:00}:{ms / 1000 % 60:00}";
}
