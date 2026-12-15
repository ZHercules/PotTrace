using System.Diagnostics;
using System.IO;
using System.Text.Json;
using System.Windows;
using MessageBox = System.Windows.MessageBox;

namespace PotTrace.App.Views;

public partial class MainWindow
{
    private sealed record Installation(string Product, string Version, string Edition, string[] Components, string Package);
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
            ProductBadge.Text = "PotTrace  " + info.Product;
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
        var name = @"Local\PotTrace.Studio." + new DirectoryInfo(AppContext.BaseDirectory).Name;
        if (EventWaitHandle.TryOpenExisting(name, out var show))
        {
            using (show) show.Set();
            return;
        }
        MessageBox.Show(this, "请启动已安装 Studio 的播放器并勾选 PotTrace 播放统计扩展。", "PotTrace Studio");
    }

    private void ComponentsClick(object sender, RoutedEventArgs e)
    {
        if (installation is not { } info) return;
        var names = info.Components.Select(c => c switch
        {
            "Core" => "播放统计", "Beauty" => "基础美颜", "Face" => "精准面部",
            "Body" => "美体", "Person" => "人物同步", _ => c
        });
        var summary = $"PotTrace {info.Product} · {info.Edition} · v{info.Version}\n已安装　{string.Join("、", names)}\n\n";
        const string instructions = "退出播放器和 PotTrace 托盘后，运行解压目录中的「组件管理.cmd」即可调整组件、修复或回退。";
        var folder = info.Package;
        if (!Path.IsPathFullyQualified(folder) || folder.StartsWith(@"\\") ||
            !Directory.Exists(folder) || !File.Exists(Path.Combine(folder, "组件管理.cmd")))
        {
            MessageBox.Show(this, summary + instructions + "\n原安装包已移动，请重新解压。", "组件管理");
            return;
        }
        if (MessageBox.Show(this, summary + instructions + "\n现在打开安装包目录？", "组件管理",
            MessageBoxButton.YesNo) == MessageBoxResult.Yes)
        {
            try { Process.Start(new ProcessStartInfo(folder) {UseShellExecute = true}); }
            catch (System.ComponentModel.Win32Exception) { MessageBox.Show(this, "无法打开安装包目录。"); }
        }
    }
}
