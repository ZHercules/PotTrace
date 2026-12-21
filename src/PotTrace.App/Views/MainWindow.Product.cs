using System.Diagnostics;
using System.IO;
using System.Text.Json;
using System.Windows;
using MessageBox = System.Windows.MessageBox;

namespace PotTrace.App.Views;

public partial class MainWindow
{
    private sealed record Installation(string Product, string Version, string Edition, string[] Components, string Package, string? StudioRenderer = null,
        string? PackageProduct = null, string Variant = "win11", string Channel = "dev");
    private Installation? installation;

    private void ShowProduct()
    {
        try
        {
            var file = Path.Combine(AppContext.BaseDirectory, "installation.json");
            if (!File.Exists(file)) return;
            var info = JsonSerializer.Deserialize<Installation>(File.ReadAllText(file));
            if (info is not {Product: "Standard" or "Studio", Components: not null, Package: not null}) return;
            installation = info;
            ProductBadge.Text = (host.IsMpv ? "mpv  ·  " : "PotTrace  ") + info.Product;
            ProductBadge.ToolTip = $"v{info.Version} · {info.Edition}";
            ComponentsMenu.Visibility = Visibility.Visible;
            if (info.Components.Contains("Beauty")) StudioPanel.Visibility = Visibility.Visible;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or JsonException)
        {
            // An unreadable optional installation marker must never prevent history access.
        }
    }

    private void StudioClick(object sender, RoutedEventArgs e)
    {
        var name = @"Local\PotTrace.Studio." + host.StudioId;
        if (EventWaitHandle.TryOpenExisting(name, out var show))
        {
            using (show) show.Set();
            return;
        }
        MessageBox.Show(this, (host.IsMpv ? L.T("请用 mpv 版 Studio 打开影片，等待视频窗口就绪。") : L.T("请启动已安装 Studio 的播放器并勾选 PotTrace 播放统计扩展。"))
            + "\n\n" + PotTrace.Localization.StudioGuidance.For(host.IsMpv, installation?.StudioRenderer != "EVR"), "PotTrace Studio");
    }

    private void CheckUpdatesClick(object sender, RoutedEventArgs e) => OpenUpdateWindow(false);
    private void ImportUpdateClick(object sender, RoutedEventArgs e) => OpenUpdateWindow(true);

    private void OpenUpdateWindow(bool offline)
    {
        new UpdateWindow(installation?.Version, installation?.PackageProduct ?? installation?.Product, installation?.Edition,
            host.IsMpv ? Services.ReleaseChecker.Portable : Services.ReleaseChecker.Public,
            installation?.Variant ?? "win11", installation?.Channel ?? "dev", offline) { Owner = this }.ShowDialog();
    }

    private void ComponentsClick(object sender, RoutedEventArgs e)
    {
        if (installation is not { } info) return;
        var names = info.Components.Select(c => c switch
        {
            "Core" => L.T("播放统计"), "Beauty" => L.T("基础美颜"), "Face" => L.T("精准面部"),
            "Body" => L.T("美体"), "Person" => L.T("人物同步"), _ => c
        });
        var summary = L.F($"PotTrace {info.Product} · {info.Edition} · v{info.Version}\n已安装　{string.Join(L.T("、"), names)}\n\n");
        summary += L.T("如需恢复原设置，请在安装包的组件管理中选择「一键还原配置」。") + "\n";
        if (host.IsMpv)
        {
            MessageBox.Show(this, summary + L.T("此便携版使用独立的 Data 目录。") + "\n" +
                L.T("退出播放器和托盘后，在解压包中运行「组件管理.cmd」，选择此副本的 mpv.exe 来调整组件、升级或回退。"), "PotTrace · mpv");
            return;
        }
        string instructions = L.T("退出播放器和 PotTrace 托盘后，运行解压目录中的「组件管理.cmd」即可调整组件、修复或回退。");
        var folder = info.Package;
        if (!Path.IsPathFullyQualified(folder) || folder.StartsWith(@"\\") ||
            !Directory.Exists(folder) || (!File.Exists(Path.Combine(folder, "组件管理.cmd")) &&
                                          !File.Exists(Path.Combine(folder, "Manage.cmd"))))
        {
            MessageBox.Show(this, summary + instructions + L.T("\n原安装包已移动，请重新解压。"), L.T("组件管理"));
            return;
        }
        if (MessageBox.Show(this, summary + instructions + L.T("\n现在打开安装包目录？"), L.T("组件管理"),
            MessageBoxButton.YesNo) == MessageBoxResult.Yes)
        {
            try { Process.Start(new ProcessStartInfo(folder) {UseShellExecute = true}); }
            catch (System.ComponentModel.Win32Exception) { MessageBox.Show(this, L.T("无法打开安装包目录。")); }
        }
    }
}
