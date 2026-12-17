using System.Diagnostics;
using System.Windows;
using PotTrace.App.Services;
using PotTrace.Versioning;

namespace PotTrace.App.Views;

public partial class UpdateWindow : Window
{
    private readonly string? local, product, edition;
    private readonly CancellationTokenSource lifetime = new();
    private readonly ReleaseChecker checker;
    private Uri page = new UpdateResult(UpdateStatus.Unavailable).Page;

    public UpdateWindow(string? current, string? product, string? edition, ReleaseChecker checker)
    {
        InitializeComponent();
        this.checker = checker;
        this.product = product;
        this.edition = edition;
        local = current != null && ReleaseVersion.IsValid(current) ? current : null;
        Current.Text = local == null ? L.T("未识别安装版本") : $"v{local}  ·  {product} {edition}";
        ContentRendered += FirstCheck;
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
        Headline.Text = L.T("正在检查更新…");
        Published.Text = L.T("查询中");
        Details.Text = L.T("正在访问 GitHub Releases，包含开发版。");
        var token = lifetime.Token;
        UpdateResult result;
        try { result = await checker.CheckAsync(local, product, edition, token); }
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
            UpdateStatus.Limited => (L.T("GitHub 暂时限制访问"), L.T("请稍后重试，或在浏览器中查看发布页。")),
            UpdateStatus.Timeout => (L.T("检查更新超时"), L.T("请检查网络连接后重试。")),
            _ => (L.T("暂时无法确认版本"), L.T("无法获取有效的 GitHub 发布信息，请稍后重试或查看发布页。"))
        };
        Retry.IsEnabled = true;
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
