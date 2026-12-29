using System.Diagnostics;
using System.IO;
using System.IO.MemoryMappedFiles;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace PotTrace.BeautyPreview;

// Only the dedicated 1.7.22859.0 INI fixture uses these command IDs.
// The main application and installer must never issue these commands.
internal sealed class TestPlayer
{
    private const int Clear = 37500, Enable = 37502, TogglePassThrough = 37503, Reload = 10289;
    private const uint Command = 0x111, Query = 0x400, SetRedraw = 11;
    private readonly Process process;
    private readonly nint main;
    private readonly string directory;
    private readonly OwnedShader? shader;
    private readonly MemoryMappedViewAccessor? mpv;
    private MemoryMappedViewAccessor? potPlayer;
    public bool IsMpv => mpv != null;
    public bool OriginalConfirmed { get; private set; } = true;
    private readonly bool rendererReady = true;
    public bool RendererReady => mpv != null ? mpv.ReadInt32(12) == 1 : rendererReady;
    public string Guidance => PotTrace.Localization.StudioGuidance.For(IsMpv, D3D11);
    public bool Installed { get; }
    public bool SupportsBody { get; }
    private readonly string models;
    private FacePreview? face;
    public PrerenderSample Prerender => bound.HasValue && !suspended && face != null ? face.Prerender : default;
    public bool Paused => bound.HasValue && !suspended && paused;
    private bool paused;
    public bool SupportsFace { get; }
    public bool SupportsPerson => SupportsFace && File.Exists(Path.Combine(models, "face_recognition_sface_2021dec.onnx"));
    public int PersonState => face?.PersonState ?? 0;
    public string? FaceFeedback => bound.HasValue ? face?.Feedback : null;
    public HitFrame? ReadFrame(out bool expired)
    {
        expired = false;
        return bound.HasValue ? face?.ReadFrame(out expired) : null;
    }
    public void PrepareFace()
    {
        if (!SupportsFace) throw new InvalidOperationException(L.T("未安装精准面部组件"));
        face ??= new FacePreview(process, main, models);
    }
    private PreviewTarget? bound;
    private InitialPlayback? opening;
    private bool suspended;
    public bool Exited => process.HasExited;
    public nint Main => main;
    public string SettingsPath { get; }
    public bool D3D11 { get; }
    // Unknown between sessions and before the first Present. A previously
    // incompatible renderer may be replaced on a new worker or surface.
    public bool? SupportsMakeup => !D3D11 ? false :
        face is not { Basic: false } current ? null :
        !current.MakeupWorker ? false : current.Acknowledged ? current.MakeupRenderer : null;
    public string Statistics { get; }

    private static string Verified(string path, string hash)
    {
        if (File.GetAttributes(path).HasFlag(FileAttributes.ReparsePoint)) throw new IOException(L.T("组件文件路径异常"));
        using var file = File.OpenRead(path);
        if (Convert.ToHexString(SHA256.HashData(file)) != hash) throw new IOException(L.T("组件文件版本不匹配"));
        return path;
    }

    internal static bool ValidProfile(bool registry, bool ini, int? renderer) =>
        registry ? !ini && renderer == 15 : ini && renderer == null;

    internal static bool ValidIni(string text, bool modern)
    {
        try { return new PotTrace.Compatibility.StudioProfile(text).Matches(modern); }
        catch (InvalidDataException) { return false; }
    }

    private static bool MatchesIni(string path, bool modern)
    {
        if (!File.Exists(path) || File.GetAttributes(path).HasFlag(FileAttributes.ReparsePoint)) return false;
        var bytes = File.ReadAllBytes(path);
        return bytes.Length >= 2 && bytes[0] == 0xff && bytes[1] == 0xfe &&
            ValidIni(new UnicodeEncoding(false, true, true).GetString(bytes, 2, bytes.Length - 2), modern);
    }

    // The mpv plugin owns the media token. A mutable window title and the
    // history database cannot establish the identity of a paused video.
    public static string MpvId() => "mpv-" + Guid.ParseExact(
        File.ReadAllText(Path.Combine(AppContext.BaseDirectory, "mpv.id")).Trim(), "N").ToString("N");

    public TestPlayer(int pid, string folder)
    {
        Installed = D3D11 = true;
        var root = Path.TrimEndingDirectorySeparator(Path.GetFullPath(folder));
        directory = Path.TrimEndingDirectorySeparator(AppContext.BaseDirectory);
        SettingsPath = Path.Combine(root, "Data", "settings.json");
        Statistics = Path.Combine(directory, "PotTrace.exe");
        L.SetLanguage(L.ReadPreference(SettingsPath));
        models = Path.Combine(directory, "models");
        SupportsFace = File.Exists(Path.Combine(models, "face_landmarker.task")) &&
            File.Exists(Path.Combine(directory, "PotTrace.FaceHost.exe"));
        SupportsBody = SupportsFace && File.Exists(Path.Combine(models, "pose_landmarker_lite.task"));
        process = Process.GetProcessById(pid);
        if (!directory.Equals(Path.Combine(root, "app"), StringComparison.OrdinalIgnoreCase) ||
            !string.Equals(process.MainModule?.FileName, Path.Combine(root, "mpv.exe"), StringComparison.OrdinalIgnoreCase) ||
            !File.Exists(Path.Combine(root, "PotTraceFace.addon64")))
            throw new InvalidOperationException(L.T("播放器已更换"));
        mpv = OpenSignal("Mpv");
        while (!process.HasExited)
        {
            process.Refresh();
            main = process.MainWindowHandle;
            if (main != 0 && Class(main) == "mpv") break;
            Thread.Sleep(80);
        }
        CheckOwner(main);
    }

    public TestPlayer(string folder, int? startupPid = null, bool installed = false)
    {
        Installed = installed;
        folder = Path.TrimEndingDirectorySeparator(Path.GetFullPath(folder));
        var ini = Path.Combine(folder, "PotPlayerMini64.ini");
        var plugin = Path.Combine(folder, "Extension", "Playback", "Statistics");
        using var manifest = JsonDocument.Parse(File.ReadAllText(Path.Combine(plugin, "pottrace-install.json")));
        var state = manifest.RootElement;
        var data = state.GetProperty("DataRoot").GetString() ?? throw new InvalidDataException();
        SettingsPath = Path.Combine(data, "settings.json");
        L.SetLanguage(L.ReadPreference(SettingsPath));
        Statistics = state.GetProperty("Shortcut").GetString() ?? throw new InvalidDataException();
        bool registry = installed && state.TryGetProperty("RegistryBackend", out var backend) && backend.GetBoolean();
        bool modern = registry || (installed && state.TryGetProperty("StudioRenderer", out var marker) &&
            marker.GetString() == "D3D11");
        D3D11 = modern;
        if (installed)
        {
            int? renderer = null;
            if (registry)
            {
                using var key = Microsoft.Win32.Registry.CurrentUser.OpenSubKey(@"Software\DAUM\PotPlayerMini64\Settings");
                renderer = key?.GetValue("VideoRen2") as int?;
                using var meta = Microsoft.Win32.Registry.CurrentUser.OpenSubKey(@"Software\DAUM\PotPlayer64");
                if (!string.Equals(meta?.GetValue("ProgramPath") as string, Path.Combine(folder, "PotPlayerMini64.exe"),
                    StringComparison.OrdinalIgnoreCase)) throw new InvalidOperationException(L.T("当前播放器与已登记的路径不符"));
            }
            rendererReady = registry ? ValidProfile(true, File.Exists(ini), renderer) : MatchesIni(ini, modern);
            var version = Path.TrimEndingDirectorySeparator(AppContext.BaseDirectory);
            var components = state.GetProperty("Components").EnumerateArray().Select(v => v.GetString()).ToArray();
            if (state.GetProperty("Product").GetString() != "Studio" || !components.Contains("Beauty") ||
                !version.Equals(state.GetProperty("ActiveDirectory").GetString(), StringComparison.OrdinalIgnoreCase) ||
                !folder.Equals(state.GetProperty("Player").GetString(), StringComparison.OrdinalIgnoreCase) ||
                !File.Exists(Path.Combine(folder, "PotTraceFace.addon64")))
                throw new InvalidOperationException(L.T("请用组件管理器修复本播放器的 Studio 安装"));
            models = Path.Combine(version, "models");
            SupportsFace = components.Contains("Face");
            SupportsBody = components.Contains("Body");
        }
        else
        {
            var test = new DirectoryInfo(AppContext.BaseDirectory).Parent!;
            var root = test.Parent!;
            var copy = new DirectoryInfo(folder);
            if (root.Name != "out" || !test.Name.StartsWith("beauty-", StringComparison.Ordinal) ||
                copy.Parent?.Parent?.FullName != root.FullName ||
                !copy.Parent.Name.StartsWith("installed-collector-", StringComparison.Ordinal) ||
                new[] { test, root, copy, copy.Parent }.Any(d => d.Attributes.HasFlag(FileAttributes.ReparsePoint)) ||
                !File.ReadLines(ini).Contains("[PotTraceFixture]") ||
                !File.ReadLines(Path.Combine(plugin, "pottrace-bridge.ini")).Any(line => line.StartsWith("Channel=beauty22859-")) ||
                data != Path.Combine(test.FullName, "Data") ||
                Statistics != Path.Combine(test.FullName, "Programs", "PotTrace", "播放统计.lnk"))
                throw new InvalidOperationException(L.T("未找到配套的测试统计配置"));
            models = Path.Combine(root.Parent!.FullName, ".tools", "beauty-runtime");
            SupportsFace = File.Exists(Path.Combine(folder, "PotTraceFace.addon64"));
            SupportsBody = true;
        }
        SupportsFace &= File.Exists(Path.Combine(plugin, "ReShade64.dll")) &&
            File.Exists(Path.Combine(AppContext.BaseDirectory, "PotTrace.FaceHost.exe")) &&
            File.Exists(Path.Combine(models, "face_landmarker.task"));
        SupportsBody &= SupportsFace && File.Exists(Path.Combine(models, "pose_landmarker_lite.task"));
        var exe = Verified(Path.Combine(folder, "PotPlayerMini64.exe"),
            installed && state.TryGetProperty("LauncherHash", out var launcher) ? launcher.GetString() ?? "" :
            "6F0F63BEE95D6715E0656F8B0BCBCCE0CC3B27F03F012C8B8C4C34557A2E1CB7");
        Verified(Path.Combine(folder, "PotPlayer64.dll"),
            installed && state.TryGetProperty("LibraryHash", out var library) ? library.GetString() ?? "" :
            modern ? "B72FDFE269DF2062502897E752A0E83A5DB938975A62D8F31D441F7D3E83461E"
                     : "A8DB6C0503449A5E83C3F053AA1E1671A23C06C33A1F36A5EC4E92CDE6D23D12");
        var players = Process.GetProcessesByName("PotPlayerMini64").Where(p =>
            string.Equals(p.MainModule?.FileName, exe, StringComparison.OrdinalIgnoreCase)).ToArray();
        if (players.Length != 1) throw new InvalidOperationException(L.T("请只打开一个匹配当前安装的播放器"));
        process = players[0];
        if (startupPid.HasValue)
        {
            if (process.Id != startupPid) throw new InvalidOperationException(L.T("播放器已更换"));
            var deadline = Environment.TickCount64 + 10000;
            while (!process.HasExited && Environment.TickCount64 < deadline)
            {
                process.Refresh();
                if (process.MainWindowHandle != 0 && Class(process.MainWindowHandle) == "PotPlayer64") break;
                Thread.Sleep(60);
            }
        }
        main = process.MainWindowHandle;
        CheckOwner(main);
        if (Class(main) != "PotPlayer64") throw new InvalidOperationException(L.T("未找到测试主窗口"));
        directory = Path.Combine(folder, "PxShader");
        if (installed) return;
        CheckPair();
        var path = Verified(Path.Combine(directory, "PotTraceCalibration.txt"),
            "5694ED1957247B484971402D524D8110DB285D1BC72A023FDACE462247B30EA8");
        shader = new(path, File.ReadAllText(path));
    }

    private void CheckPair()
    {
        if (File.GetAttributes(directory).HasFlag(FileAttributes.ReparsePoint) ||
            Directory.GetFiles(directory, "*.txt").Length != 2)
            throw new InvalidOperationException(L.T("测试着色器列表发生变化"));
        Verified(Path.Combine(directory, "PotTraceCalibrationB.txt"),
            "BDD42462F4690F64C35BABD177F8A15BD31F020E2177D50FEA0C227ADD43E00D");
    }

    // The two adapters expose the same four integers. Only the player writes
    // the signed current token. Zero means no bound video.
    private MemoryMappedViewAccessor OpenSignal(string adapter)
    {
        var name = FormattableString.Invariant($@"Local\PotTrace.{adapter}.{process.Id}.{process.StartTime.ToFileTimeUtc()}");
        try
        {
            using var file = MemoryMappedFile.OpenExisting(name, MemoryMappedFileRights.ReadWrite);
            return file.CreateViewAccessor(0, 16);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            throw new InvalidOperationException(L.T("暂时无法连接当前画面"));
        }
    }

    private void CheckOwner(nint window)
    {
        if (Exited || GetWindowThreadProcessId(window, out var owner) == 0 || owner != process.Id)
            throw new InvalidOperationException(L.T("播放器已断开"));
    }

    private long Send(nint window, uint message, int value)
    {
        CheckOwner(window);
        if (SendMessageTimeoutW(window, message, value, 0, 3, 400, out var result) == 0)
            throw new TimeoutException(L.T("播放器响应超时"));
        return result;
    }

    private static string Class(nint hwnd)
    {
        var buffer = new StringBuilder(256);
        GetClassNameW(hwnd, buffer, buffer.Capacity);
        return buffer.ToString();
    }

    private nint Surface()
    {
        var matches = new List<nint>();
        EnumChildWindows(main, (child, _) =>
        {
            var parent = GetParent(child);
            if (IsWindowVisible(child) && Class(child).StartsWith("Afx:", StringComparison.Ordinal) &&
                (parent == main || (GetParent(parent) == main && Class(parent) == "AfxWnd140su")) &&
                GetClientRect(child, out var rect) && rect.Right >= 160 && rect.Bottom >= 90)
                matches.Add(child);
            return true;
        }, 0);
        if (matches.Count != 1) throw new FrameUnavailableException(L.T("正在等待视频窗口"));
        CheckOwner(matches[0]);
        return matches[0];
    }

    public void Check() => Check(true, bound);

    private void Check(bool refresh, PreviewTarget? expected)
    {
        CheckOwner(main);
        var signal = mpv ?? (potPlayer ??= OpenSignal("PotPlayer"));
        int active = signal.ReadInt32(0);
        var confirming = Installed && !IsMpv && expected == null &&
            (opening.HasValue || InitialPlayback.CanWait(active, signal.ReadInt32(4), signal.ReadInt32(8)));
        if (confirming)
        {
            // Pin the first callback generation even when the video child
            // does not exist yet. This does not authorize a renderer.
            opening ??= new InitialPlayback(0);
            if (!InitialPlayback.CanWait(active, signal.ReadInt32(4), signal.ReadInt32(8)))
                throw new InvalidOperationException(L.T("影片或视频窗口已变化"));
        }
        if (active == int.MinValue || (active == 0 && !confirming))
            throw new InvalidOperationException(L.T("暂时无法连接当前画面"));
        if (expected is {} prior && !prior.Matches(active, signal.ReadInt32(4), prior.Surface))
            throw new InvalidOperationException(L.T("影片或视频窗口已变化"));
        nint surface;
        try
        {
            if (IsIconic(main) || !IsWindowVisible(main) || !RendererReady)
                throw new FrameUnavailableException(L.T("请保持影片可见"));
            if (confirming)
            {
                surface = Surface();
                if (opening is { Surface: 0 }) opening = new InitialPlayback(surface);
                if (opening?.Surface != surface) throw new InvalidOperationException(L.T("影片或视频窗口已变化"));
            }
            long state;
            try { state = IsMpv ? (active < 0 ? 1 : 2) : Send(main, Query, 0x5006); }
            catch (TimeoutException ex) { throw new FrameUnavailableException(ex.Message); }
            if (state is not (1 or 2))
                throw new FrameUnavailableException(L.T("正在等待播放器重绘"));
            paused = state == 1;
            surface = IsMpv ? main : Surface();
        }
        catch (FrameUnavailableException ex) when (confirming)
        {
            throw new FrameUnavailableException(ex.Message, initial:true);
        }
        if (confirming)
        {
            // PotPlayer can deliver Open, Start and several Time callbacks
            // together, seconds after playback began. Keep the same visible
            // surface, but never bind on window state or a position alone.
            active = signal.ReadInt32(0);
            if (opening is not {} initial || !initial.Matches(active, signal.ReadInt32(4), signal.ReadInt32(8), surface))
                throw new InvalidOperationException(L.T("影片或视频窗口已变化"));
            if (active == 0)
                throw new FrameUnavailableException(L.T("暂时无法连接当前画面"), initial:true,
                    waitingForCallback:!paused);
            opening = null;
        }
        var current = new PreviewTarget(Math.Abs(active), surface);
        if (expected == null) signal.Write(4, current.Token);
        if (!(expected ?? current).Matches(signal.ReadInt32(0), signal.ReadInt32(4), current.Surface))
            throw new InvalidOperationException(L.T("影片或视频窗口已变化"));
        bound = current;
        if (refresh && face != null)
        {
            face.Pulse(paused);
            if (paused && face.Retry) Repaint(current.Surface);
        }
    }

    public bool Suspend()
    {
        if (!Installed || bound is not {} target || face == null || Exited) return false;
        face.Suspend();
        if (!suspended) Repaint(target.Surface);
        suspended = true;
        var signal = (mpv ?? potPlayer)!;
        return target.Matches(signal.ReadInt32(0), signal.ReadInt32(4), target.Surface);
    }

    private void Repaint(nint surface)
    {
        CheckOwner(surface);
        if (mpv != null) { mpv.Write(8, 1); return; }
        if (IsChild(main, surface)) RedrawWindow(surface, 0, 0, 0x485);
    }

    public void Apply(PreviewCommand? command, long recoverBy = long.MaxValue)
    {
        if (command == null) { Reset(true); return; }
        if (command.Cancelled) return;
        var look = command.Look;
        if (!D3D11 && look.Makeup.Mask != 0) throw new MakeupUnavailableException();
        if (bound == null && !RendererReady) throw new InvalidOperationException(Guidance);
        if (!Installed) CheckPair();
        // Switching renderers must preserve the original edit target.
        var expected = bound;
        bool switching = (bound != null || face != null) && look.Precise != (face is { Basic: false });
        if (switching)
        {
            // Keep the old model dormant during an outage. Only start a
            // potentially slow mode switch once the target is visible again.
            if (expected != null) Check(false, expected);
            Reset(false, keepTarget: true);
        }
        bool first = switching || suspended || bound == null;
        Check(false, expected);
        var surface = bound!.Value.Surface;
        if (Installed || look.Precise)
        {
            if (look.Precise) PrepareFace();
            else face ??= new FacePreview(process, main, models, basic: true);
            if (first)
            {
                Check(false, bound);
                face!.Bind(surface);
            }
            if (Environment.TickCount64 >= recoverBy)
                throw new FrameUnavailableException(L.T("正在等待播放器重绘"));
            face!.Pulse(paused);
            if (!command.Publish(face)) return;
            if (paused) Repaint(surface);
            var deadline = Math.Min(recoverBy, Environment.TickCount64 + (IsMpv ? 650 : 180));
            while (!command.Cancelled && !face.Acknowledged && Environment.TickCount64 < deadline) Thread.Sleep(3);
            if (command.Cancelled) return;
            // The add-on may first see the new mapping on this very Present.
            if (face.Acknowledged && !look.Original && look.Makeup.Mask != 0 && !face.MakeupRenderer)
                throw new MakeupUnavailableException();
            if (!face.Acknowledged || Environment.TickCount64 >= recoverBy)
                throw new FrameUnavailableException(L.T("未收到目标视频窗口的渲染回执") + "\n" + Guidance);
            suspended = false;
            return;
        }
        shader!.Write(look);
        if (first)
        {
            Send(main, Command, Reload);
            Send(main, Command, Clear);
            Send(main, Command, Enable);
            return;
        }
        if (!IsWindowVisible(surface) || !IsChild(main, surface))
            throw new InvalidOperationException(L.T("视频窗口已变化"));
        Redraw.Batch(
            () => Send(surface, SetRedraw, 0),
            () => Send(main, Command, TogglePassThrough),
            () => Resume(surface),
            () => RedrawWindow(surface, 0, 0, 0x485)); // invalidate, erase, frame and children
    }

    private void Resume(nint surface)
    {
        try { Send(surface, SetRedraw, 1); }
        catch (TimeoutException)
        {
            CheckOwner(surface);
            PostMessageW(surface, SetRedraw, 1, 0);
            throw;
        }
    }

    public void Reset() => Reset(false);

    private void Reset(bool keepModel, bool keepTarget = false)
    {
        OriginalConfirmed = true;
        try
        {
            if (face != null)
            {
                var restoring = !keepTarget && IsMpv;
                try
                {
                    if (restoring && mpv != null && bound is {} target && !Exited)
                    {
                        OriginalConfirmed = face.RestoreOriginal(target.Surface,
                            () => !Exited && !IsIconic(main) && IsWindowVisible(main) && RendererReady &&
                                target.Matches(mpv.ReadInt32(0), mpv.ReadInt32(4), main),
                            () => Repaint(target.Surface));
                    }
                }
                finally
                {
                    try
                    {
                        // Even a failed redraw has to clear the session.
                        if (keepModel && !face.Basic) face.Clear();
                        else
                        {
                            var old = face;
                            face = null;
                            old.Dispose();
                        }
                    }
                    finally
                    {
                        if (!restoring && bound.HasValue && !Exited) Repaint(bound.Value.Surface);
                    }
                }
            }
            else if (!Installed && bound != null && !Exited)
            {
                CheckPair();
                Send(main, Command, Clear);
            }
        }
        finally
        {
            if (!keepTarget)
            {
                opening = null;
                (mpv ?? potPlayer)?.Write(4, 0);
                bound = null;
            }
            suspended = false;
            shader?.Restore();
        }
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct Rect { public int Left, Top, Right, Bottom; }
    private delegate bool EnumWindow(nint handle, nint param);
    [DllImport("user32.dll")] private static extern bool EnumChildWindows(nint h, EnumWindow callback, nint data);
    [DllImport("user32.dll")] private static extern nint GetParent(nint h);
    [DllImport("user32.dll")] private static extern bool IsChild(nint parent, nint h);
    [DllImport("user32.dll")] private static extern bool IsIconic(nint h);
    [DllImport("user32.dll")] private static extern bool IsWindowVisible(nint h);
    [DllImport("user32.dll")] private static extern bool GetClientRect(nint h, out Rect rect);
    [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(nint h, out uint owner);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern int GetClassNameW(nint h, StringBuilder text, int count);
    [DllImport("user32.dll")] private static extern nint SendMessageTimeoutW(nint h, uint msg, nint wp, nint lp, uint flags, uint ms, out nint result);
    [DllImport("user32.dll")] private static extern bool PostMessageW(nint h, uint msg, nint wp, nint lp);
    [DllImport("user32.dll")] private static extern bool RedrawWindow(nint h, nint rect, nint region, uint flags);
}
