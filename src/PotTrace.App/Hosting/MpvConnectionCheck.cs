using System.Diagnostics;
using System.IO;
using PotTrace.Contracts;

namespace PotTrace.App.Hosting;

// No settings, tray, media or SQLite. Exit 20 = host/plugin, 21 = pipe, 22 = Studio output.
internal static class MpvConnectionCheck
{
    public static async Task<int> RunAsync(string player, string product)
    {
        if (product is not ("Studio" or "Standard") || !Path.IsPathFullyQualified(player) ||
            !Path.GetFileName(player).Equals("mpv.exe", StringComparison.OrdinalIgnoreCase)) return 20;
        using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(12));
        try
        {
            var plugin = Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "..", "portable_config", "scripts", "PotTrace.dll"));
            var nonce = Guid.NewGuid().ToString("N");
            using var instance = new SingleInstanceCoordinator("check-" + nonce);
            if (!instance.IsOwner) return 21;
            var seen = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
            await using var server = new NamedPipeServer(instance.PipeName, new HostLifetimeCoordinator(),
                (item, _) =>
                {
                    if (item.Kind != PlaybackEventKind.InstanceStarted || item.SourcePath != null)
                        throw new InvalidDataException();
                    seen.TrySetResult();
                    return Task.FromResult(item.Sequence);
                }, (_, _) => Task.CompletedTask, _ => Task.CompletedTask);
            server.Start();
            var start = new ProcessStartInfo(player)
            {
                UseShellExecute = false, CreateNoWindow = true, WindowStyle = ProcessWindowStyle.Hidden,
                WorkingDirectory = AppContext.BaseDirectory,
                ArgumentList = { "--no-config", "--load-scripts=no", "--no-osc", "--idle=yes",
                    "--no-terminal", "--force-window=no", "--script=" + plugin }
            };
            start.Environment["POTTRACE_MPV_PROBE"] = nonce;
            using var process = Process.Start(start);
            if (process == null) return 20;
            try { await process.WaitForExitAsync(timeout.Token); }
            finally { if (!process.HasExited) process.Kill(); }
            if (!seen.Task.IsCompletedSuccessfully || process.ExitCode != 0) return process.ExitCode == 21 ? 21 : 20;
            if (product == "Studio" &&
                (!await SupportsAsync(player, "vo", "gpu-next", timeout.Token) ||
                 !await SupportsAsync(player, "gpu-context", "d3d11", timeout.Token) ||
                 !await SupportsAsync(player, "gpu-api", "d3d11", timeout.Token))) return 22;
            return 0;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or System.ComponentModel.Win32Exception
            or OperationCanceledException or InvalidOperationException or ArgumentException) { return 20; }
    }

    private static async Task<bool> SupportsAsync(string player, string option, string name, CancellationToken ct)
    {
        using var p = Process.Start(new ProcessStartInfo(player)
        {
            UseShellExecute = false, CreateNoWindow = true, WindowStyle = ProcessWindowStyle.Hidden,
            RedirectStandardOutput = true, RedirectStandardError = true,
            ArgumentList = { "--no-config", "--load-scripts=no", "--" + option + "=help" }
        });
        if (p == null) return false;
        try
        {
            var output = p.StandardOutput.ReadToEndAsync(ct);
            var error = p.StandardError.ReadToEndAsync(ct);
            await p.WaitForExitAsync(ct);
            var list = await output + "\n" + await error;
            return p.ExitCode == 0 && list.Split('\n').Any(line =>
                line.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries).FirstOrDefault() == name);
        }
        finally { if (!p.HasExited) p.Kill(); }
    }
}
