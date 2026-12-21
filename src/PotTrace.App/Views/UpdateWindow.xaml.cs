using System.Diagnostics;
using System.IO;
using System.Net.Http;
using MessageBox = System.Windows.MessageBox;
using System.Windows;
using PotTrace.App.Services;
using PotTrace.Versioning;

namespace PotTrace.App.Views;

public partial class UpdateWindow : Window
{
    private readonly string? local, product, edition;
    private readonly CancellationTokenSource lifetime = new();
    private readonly ReleaseChecker checker;
    private readonly string variant, channel;
    private Uri page = new UpdateResult(UpdateStatus.Unavailable).Page;

    public UpdateWindow(string? current, string? product, string? edition, ReleaseChecker checker,
        string variant = "win11", string channel = "dev", bool offline = false)
    {
        InitializeComponent();
        this.checker = checker;
        this.variant = variant;
        this.channel = channel;
        this.product = product;
        this.edition = edition;
        local = current != null && ReleaseVersion.IsValid(current) ? current : null;
        Current.Text = local == null ? L.T("未识别安装版本") : $"v{local}  ·  {product} {edition}";
        if (offline)
        {
            Headline.Text = L.T("导入离线更新包…");
            Published.Text = L.T("未查询");
            Details.Text = L.T("请选择来源可信的 Update 或 Upgrade ZIP，同目录需有对应的 .sha256 文件。");
            Retry.Content = L.T("选择离线包…");
            Retry.IsEnabled = true;
            Retry.Click -= RetryClick;
            Retry.Click += ImportClick;
            OpenRelease.Visibility = Visibility.Collapsed;
            NetworkInfo.Visibility = Visibility.Collapsed;
        }
        else ContentRendered += FirstCheck;
        Closed += (_, _) => { lifetime.Cancel(); lifetime.Dispose(); };
    }

    private async void FirstCheck(object? sender, EventArgs e)
    {
        ContentRendered -= FirstCheck;
        await RefreshAsync();
    }

    private async void RetryClick(object sender, RoutedEventArgs e) => await RefreshAsync();

    private async Task RefreshAsync()
    {
        Retry.IsEnabled = false;
        DownloadUpdate.Visibility = DownloadUpgrade.Visibility = Visibility.Collapsed;
        Headline.Text = L.T("正在检查更新…");
        Published.Text = L.T("查询中");
        Details.Text = L.T("正在访问 GitHub Releases，包含开发版。");
        var token = lifetime.Token;
        UpdateResult result;
        try { result = await checker.CheckAsync(local, product, edition, token, variant, channel); }
        catch (OperationCanceledException) when (token.IsCancellationRequested) { return; }
        if (token.IsCancellationRequested) return;
        page = result.Page;
        Published.Text = result.Version == null ? L.T("未确认") :
            $"v{result.Version}  ·  {(result.Prerelease ? L.T("开发版") : L.T("正式版"))}";
        (Headline.Text, Details.Text) = result.Status switch
        {
            UpdateStatus.NewerAvailable => (L.T("发现新版本"), result.Package == null
                ? L.T("未找到与当前版本类型匹配的安装包，请在发布页核对。")
                : L.F($"推荐安装包（请同时下载对应的 .sha256 校验文件）\n{result.Package}")),
            UpdateStatus.Current => (L.T("已是最新版本"), L.T("当前版本与 GitHub 上的最新发布一致。")),
            UpdateStatus.LocalNewer => (L.T("本机版本较新"), L.T("本机版本高于最新公开发布，无需降级。")),
            UpdateStatus.UnknownLocal => (L.T("已获取发布信息"), L.T("无法确认本机安装版本，请手动核对。")),
            UpdateStatus.Incomplete => (L.T("发布列表不完整"), L.T("仅检查了最近一页，无法确认最新兼容版本。")),
            UpdateStatus.Limited => (L.T("GitHub 暂时限制访问"), L.T("请稍后重试，或在浏览器中查看发布页。")),
            UpdateStatus.Timeout => (L.T("检查更新超时"), L.T("请检查网络连接后重试。")),
            _ => (L.T("暂时无法确认版本"), L.T("无法获取有效的 GitHub 发布信息，请稍后重试或查看发布页。"))
        };
        if (result.ProjectVersion != null && result.ProjectVersion != result.Version)
            Details.Text += "\n" + L.T("项目最新版本") + "   v" + result.ProjectVersion;
        ShowOffer(DownloadUpdate, result.Download, L.T("下载更新包"));
        ShowOffer(DownloadUpgrade, result.Upgrade, L.T("升级到 Studio"));
        Retry.IsEnabled = true;
    }

    private static void ShowOffer(System.Windows.Controls.Button button, MaintenanceAsset? offer, string title)
    {
        if (offer == null) return;
        button.Tag = offer;
        button.Content = $"{title} · v{offer.Version} · {offer.Size/1048576d:F2} MiB";
        button.Visibility = Visibility.Visible;
    }

    private static string DownloadDirectory => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "PotTrace", "Downloads");

    private void ShowVerified(string folder)
    {
        Details.Text = L.T("已校验。请关闭播放器和托盘，再从目录中运行 Update.cmd 或 Upgrade.cmd 预览变更。") +
                       "\n" + folder;
        Process.Start(new ProcessStartInfo(folder) {UseShellExecute = true});
    }

    private async void ImportClick(object sender, RoutedEventArgs e)
    {
        var picker = new Microsoft.Win32.OpenFileDialog { Filter = "PotTrace ZIP|*-update.zip;*-upgrade.zip" };
        if (picker.ShowDialog(this) != true) return;
        Retry.IsEnabled = false;
        var token = lifetime.Token;
        try
        {
            Details.Text = L.T("正在校验离线包…");
            var folder = await checker.ImportAsync(picker.FileName, local ?? "", product ?? "", edition ?? "",
                variant, channel, token, DownloadDirectory);
            if (!token.IsCancellationRequested) ShowVerified(folder);
        }
        catch (OperationCanceledException) when (token.IsCancellationRequested) { }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or System.Text.Json.JsonException
            or InvalidDataException or System.ComponentModel.Win32Exception)
        {
            Details.Text = L.T("无法导入。请核对包类型、版本、播放器、校验文件和目录权限。当前安装未变更。");
        }
        finally { Retry.IsEnabled = true; }
    }

    private async void DownloadClick(object sender, RoutedEventArgs e)
    {
        if (sender is not System.Windows.Controls.Button { Tag: MaintenanceAsset asset }) return;
        var notice = L.T("下载并校验此包？所需的额外资源将在应用前列出。");
        if (MessageBox.Show(this, asset.Name + "\n\n" + notice, "PotTrace", MessageBoxButton.OKCancel,
                MessageBoxImage.Question, MessageBoxResult.Cancel) != MessageBoxResult.OK) return;
        DownloadUpdate.IsEnabled = DownloadUpgrade.IsEnabled = Retry.IsEnabled = false;
        var token = lifetime.Token;
        try
        {
            Details.Text = L.T("正在下载并校验…");
            var folder = await checker.DownloadAsync(asset, DownloadDirectory, token);
            if (!token.IsCancellationRequested) ShowVerified(folder);
        }
        catch (OperationCanceledException) when (token.IsCancellationRequested) { }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or HttpRequestException
            or InvalidDataException or OperationCanceledException or System.ComponentModel.Win32Exception)
        {
            Details.Text = L.T("下载、校验或打开目录失败。当前安装未变更，请重试或使用离线包。");
        }
        finally { DownloadUpdate.IsEnabled = DownloadUpgrade.IsEnabled = Retry.IsEnabled = true; }
    }

    private void OpenReleaseClick(object sender, RoutedEventArgs e)
    {
        try { Process.Start(new ProcessStartInfo(page.AbsoluteUri) { UseShellExecute = true }); }
        catch (Exception ex) when (ex is System.ComponentModel.Win32Exception or InvalidOperationException)
        {
            Details.Text = L.F($"无法打开浏览器，请手动访问 {page.AbsoluteUri}");
        }
    }
}
