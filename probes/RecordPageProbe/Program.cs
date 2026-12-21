using System.Diagnostics;
using System.IO;
using System.Reflection;
using System.Text.Json;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Threading;
using Microsoft.Data.Sqlite;
using PotTrace.App.Views;
using PotTrace.Localization;
using PotTrace.Storage;
using PotTrace.Storage.Tests;

// Standalone because WPF and the privacy worker must both be cold on each visit.
// Only the parent creates and removes a synthetic fixture. No installation paths.
internal static class Program
{
    private const string Prefix = "PotTrace-pages-";

    [STAThread]
    private static int Main(string[] args)
    {
        if (args is ["--privacy-worker", var pipe]) return PrivacyService.RunWorker(pipe);
        if (args is ["--sample", var token, var mode] && Guid.TryParseExact(token,"N",out var id)
            && mode is "cold" or "manager" or "large" or "ordinary" or "owner")
        {
            var path = Path.Combine(Path.GetTempPath(), Prefix + id.ToString("N"));
            HistoryScaleProbe.UseTemporaryBindings(path);
            Console.WriteLine(JsonSerializer.Serialize(Sample(path, mode)));
            return 0;
        }
        if (args is not [var count] || !int.TryParse(count, out int runs) || runs is < 1 or > 100)
        {
            Console.Error.WriteLine("RecordPageProbe <runs per scenario, 1-100>");
            return 2;
        }

        var name = Guid.NewGuid().ToString("N");
        var folder = Directory.CreateDirectory(Path.Combine(Path.GetTempPath(), Prefix + name));
        try
        {
            HistoryScaleProbe.UseTemporaryBindings(folder.FullName);
            HistoryScaleProbe.SeedPages(folder.FullName).GetAwaiter().GetResult();
            SqliteConnection.ClearAllPools();
            var samples = new Dictionary<string,List<double>>();
            for (int i = 1; i <= runs; i++)
            foreach (var scenario in new[] { "cold", "manager", "large", "ordinary", "owner" })
            {
                using var child = Process.Start(new ProcessStartInfo(Environment.ProcessPath!)
                {
                    UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true,
                    ArgumentList = { "--sample", name, scenario }
                })!;
                var output = child.StandardOutput.ReadToEndAsync();
                if (!child.WaitForExit(30000))
                {
                    child.Kill(entireProcessTree: true);
                    child.WaitForExit();
                    throw new TimeoutException(scenario);
                }
                if (child.ExitCode != 0) throw new InvalidOperationException($"Failed {scenario} #{i}");
                var row = output.GetAwaiter().GetResult().Trim();
                Console.WriteLine($"{i} {row}");
                foreach (var (key,elapsed) in JsonSerializer.Deserialize<Dictionary<string,double>>(row)!)
                {
                    if (!samples.TryGetValue(key, out var values)) samples[key] = values = [];
                    values.Add(elapsed);
                }
            }
            foreach (var (key,values) in samples)
            {
                values.Sort();
                var median = (values[(runs-1)/2] + values[runs/2]) / 2;
                var p95 = values[(int)Math.Ceiling(.95 * runs)-1];
                Console.WriteLine($"{key} n={runs} median={median:F1} p95={p95:F1} max={values[^1]:F1} ms over300={values.Count(v=>v>300)}");
            }
            return samples.Values.Any(values => values.Any(v => v > 300)) ? 1 : 0;
        }
        finally
        {
            SqliteConnection.ClearAllPools();
            folder.Delete(true);
        }
    }

    private static Dictionary<string,double> Sample(string path, string scenario)
    {
        bool ordinary = scenario == "ordinary";
        var plain = new Database(Path.Combine(path,"ordinary.db"));
        using var owner = ordinary ? null : HistoryScaleProbe.OpenPages(path);
        IRecordLibrary library = ordinary ? new RecordLibrary(plain) : owner!;
        UiLanguage.SetLanguage("zh-CN");
        var dispatcher = Dispatcher.CurrentDispatcher;
        SynchronizationContext.SetSynchronizationContext(new DispatcherSynchronizationContext());
        var root = new Grid();
        foreach (var theme in new[] { "Dark", "Controls" })
            root.Resources.MergedDictionaries.Add(new ResourceDictionary
                { Source = new Uri($"pack://application:,,,/PotTrace;component/Themes/{theme}.xaml") });
        var size = new Size(1140,650);
        void Layout()
        {
            root.Measure(size);
            root.Arrange(new Rect(size));
            root.UpdateLayout();
        }
        var results = new Dictionary<string,double>();
        if (scenario != "cold")
        {
            // The ordinary settings entry is always reached from an existing window.
            if (ordinary)
            {
                var screen = new StackPanel();
                screen.Children.Add(new Button { Content = "管理记录…" });
                screen.Children.Add(new TextBox());
                screen.Children.Add(new DataGrid { Height = 220, ItemsSource = new[] { new { Name = "sample" } } });
                root.Children.Add(screen);
                Layout();
                root.Children.Clear();
                Layout();
            }
            var elapsed = Stopwatch.StartNew();
            var films = ordinary
                ? Task.Run(async () => (await new HistoryRepository(plain).GetAllMoviesAsync(new(),default))
                    .Select(x => new PrivacyMovie(x.MovieKey,x.FileName,checked((int)x.OpenCount),x.PlayedMs,x.LastOpened.LocalDateTime))
                    .ToArray()).GetAwaiter().GetResult()
                : scenario == "owner" ? owner!.Movies(new())
                : Enumerable.Range(0, scenario == "manager" ? 1 : 5000)
                    .Select(i => new PrivacyMovie(i.ToString(),$"sample-{i}.mp4",20,2000000,DateTime.Today.AddMinutes(-i))).ToArray();
            if ((ordinary || scenario == "owner") && (films.Length != 5000 || films.Sum(m => m.Count) != 100000))
                throw new InvalidDataException("Incomplete movie aggregate");
            var factory = typeof(PrivacyWindow).GetMethod("ManagerContents",BindingFlags.NonPublic|BindingFlags.Static)!;
            var view = (FrameworkElement)factory.Invoke(null,[films,new PrivacyLayout(),
                (Action<PrivacyLayout,string?>)((_,_)=>{}),(Action<bool?>)(_=>{}),null])!;
            root.Children.Add(view);
            Layout();
            CheckTable(view, films.Length);
            results.Add(scenario + ".movies", elapsed.Elapsed.TotalMilliseconds);
            root.Children.Clear();
            Layout();
        }

        var clock = Stopwatch.StartNew();
        using var browser = new RecordBrowser(library,!ordinary,false,new(),()=>{},(_,_,_)=>{});
        root.Children.Add(browser);
        var table = Find<DataGrid>(browser).Single();
        Layout();
        while (!table.IsEnabled || table.Items.Count != 100)
        {
            dispatcher.Invoke(()=>{},DispatcherPriority.Background);
            if (clock.Elapsed.TotalSeconds > 8) throw new TimeoutException("First page");
            Thread.Sleep(1);
        }
        Layout();
        CheckTable(browser, 100);
        results.Add(scenario + ".sessions", clock.Elapsed.TotalMilliseconds);
        return results;
    }

    private static void CheckTable(DependencyObject root, int count)
    {
        var table = Find<DataGrid>(root).Single();
        if (!table.IsEnabled || table.Items.Count != count ||
            table.ItemContainerGenerator.ContainerFromIndex(0) is not DataGridRow { ActualHeight: > 0 } row ||
            !Texts(row).Any(text => text.StartsWith("sample-",StringComparison.Ordinal)))
            throw new InvalidDataException("No populated first row");
    }

    private static IEnumerable<T> Find<T>(DependencyObject root)
    {
        if (root is T element) yield return element;
        foreach (var child in LogicalTreeHelper.GetChildren(root).OfType<DependencyObject>())
        foreach (var match in Find<T>(child)) yield return match;
    }

    private static IEnumerable<string> Texts(DependencyObject root)
    {
        if (root is TextBlock block) yield return block.Text;
        for (int i=0; i<VisualTreeHelper.GetChildrenCount(root); i++)
        foreach (var text in Texts(VisualTreeHelper.GetChild(root,i))) yield return text;
    }
}
