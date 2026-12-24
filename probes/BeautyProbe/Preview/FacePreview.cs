using System.Diagnostics;
using System.IO;
using System.IO.MemoryMappedFiles;

namespace PotTrace.BeautyPreview;

// Map only controls, projected hit coordinates and aggregate renderer status.
// The thumbnail and processing buffers remain outside this view.
internal sealed class FacePreview : IDisposable
{
    private readonly MemoryMappedFile memory;
    private readonly MemoryMappedViewAccessor view, statusView;
    private readonly EventWaitHandle request, reply;
    private Process? worker;
    private int revision;
    private int lastHitRevision, lastMissed;
    private const int Controls = 16456; // FaceChannel.h, up to (but excluding) rgb
    private const int StatusOffset = Controls + 384 * 384 * 7 + 4 * 468 * 8 + 16 + 616 + 8 + 32 + 160;
    // One coverage bit per analysis vertex, after the existing status block.
    private const int BodyGridBytes = 384 * 384 / 8 + 33 * 8 + 8;

    public bool Basic { get; }

    public static long Pack(Look look, int id, bool basic = false)
    {
        if (look.Precise == basic || (basic && (look.Mesh || look.BodyMesh || look.Edit != null || look.Shape != default ||
            look.Slim != 0 || look.Eyes != 0)) || id is <= 0 or >= (1 << 27) ||
            look.Smooth is < 0 or > 100 || look.Lift is < 0 or > 100 ||
            look.Tone is < -50 or > 50 || look.Slim is < 0 or > 100 || look.Eyes is < 0 or > 100 ||
            look.Shape.Values.Any(value => value is < 0 or > 100))
            throw new ArgumentOutOfRangeException(nameof(look));
        long version = (long)id << 36;
        if (look.Original && look.Edit == null) return version;
        return version | (look.Mesh || look.BodyMesh || look.Edit?.Target > 0 || look.Edit?.Sync == true ? 1L << 35 : 0L) |
            (long)(uint)look.Smooth | ((long)look.Lift << 7) |
            ((long)(look.Tone + 50) << 14) | ((long)look.Slim << 21) | ((long)look.Eyes << 28);
    }

    internal static int OverlayFlags(Look look) =>
        (look.Mesh ? (look.Edit?.Interactive == true ? 3 : 1) : 0) |
        (look.Edit?.Sync == true ? 4 : 0) | (look.BodyMesh && look.Edit?.Compare != true ? 16 : 0);

    public FacePreview(Process player, nint main, string models, bool basic = false)
    {
        var created = player.StartTime.ToFileTimeUtc();
        var name = FormattableString.Invariant($@"Local\PotTrace.Face7.{player.Id}.{created}");
        // The previous worker or the last Present can retain a handle briefly.
        // Never attach to that stale mapping, even for the same player.
        var deadline = Environment.TickCount64 + 400;
        while (true)
        {
            try
            {
                memory = MemoryMappedFile.CreateNew(name, StatusOffset + RenderStatus.Size + BodyGridBytes);
                break;
            }
            catch (IOException ex) when ((ex.HResult & 0xffff) == 183)
            {
                if (Environment.TickCount64 >= deadline)
                    throw new IOException(L.T("另一个面部预览仍在退出"), ex);
                Thread.Sleep(8);
            }
        }
        view = memory.CreateViewAccessor(0, Controls);
        statusView = memory.CreateViewAccessor(StatusOffset, RenderStatus.Size, MemoryMappedFileAccess.Read);
        request = new(false, EventResetMode.AutoReset, name + ".in", out var newRequest);
        reply = new(false, EventResetMode.AutoReset, name + ".out", out var newReply);
        try
        {
            if (!newRequest || !newReply) throw new IOException(L.T("另一个面部预览仍在退出"));
            view.Write(0, created);
            view.Write(16, main.ToInt64());
            view.Write(88, Environment.ProcessId);
            Basic = basic;
            if (basic)
            {
                // Direct shader path. No worker, thumbnail or model for basic controls.
                view.Write(44, 1);
                return;
            }
            worker = Process.Start(new ProcessStartInfo(Path.Combine(AppContext.BaseDirectory, "PotTrace.FaceHost.exe"))
            {
                UseShellExecute = false, CreateNoWindow = true, WorkingDirectory = AppContext.BaseDirectory,
                ArgumentList = { player.Id.ToString(), Environment.ProcessId.ToString(), models }
            });
            var watch = Stopwatch.StartNew();
            while (worker is { HasExited: false } && view.ReadInt32(44) == 0 && watch.ElapsedMilliseconds < 5000)
                Thread.Sleep(4);
            if (worker == null || worker.HasExited || view.ReadInt32(44) != 1 || view.ReadInt32(60) != worker.Id)
                throw new InvalidOperationException(L.T("面部模型未就绪，请检查离线资源"));
        }
        catch { Dispose(); throw; }
    }

    public RenderStatus? Status => !Basic && Acknowledged && view.ReadInt32(92) == 0 && view.ReadInt64(15800) == 1
        ? RenderStatus.Read(statusView, view.ReadInt64(32), Environment.TickCount64) : null;

    public void Withdraw()
    {
        view.Write(32, 0L);
        view.Write(15800, 0L);
    }

    public void Bind(nint surface) => view.Write(24, surface.ToInt64());

    public bool RestoreOriginal(nint surface, Func<bool> bound, Action redraw) =>
        OriginalReceipt.Wait(view, revision, surface, bound, redraw, OriginalReceipt.DwmFlush);

    public void Suspend()
    {
        // Withdraw the command before dropping the surface. An in-flight
        // render must not be acknowledged as the first frame after resume.
        Withdraw();
        view.Write(8, 0L);
        view.Write(24, 0L);
    }

    public void Clear()
    {
        Withdraw();
        view.Write(8, 0L);
        view.Write(104, 1);
        request.Set();
        var deadline = Environment.TickCount64 + 180;
        while (view.ReadInt32(104) != 0 && Environment.TickCount64 < deadline) Thread.Sleep(2);
        view.Write(24, 0L);
        if (view.ReadInt32(104) != 0) throw new TimeoutException(L.T("清理面部分区超时"));
        const int writer = 16452; // Native renderWriter controls exclusive access even during a reset.
        view.WriteArray(128, new byte[writer - 128], 0, writer - 128);
    }

    public void Pulse(bool paused)
    {
        if ((!Basic && (worker == null || worker.HasExited)) || view.ReadInt32(44) != 1)
            throw new InvalidOperationException(L.T("面部处理进程已断开"));
        view.Write(92, paused ? 1 : 0);
        view.Write(8, Environment.TickCount64);
    }

    public void Set(Look look)
    {
        long command = Pack(look, ++revision, Basic);
        var edit = look.Edit;
        if (edit != null && (edit.Strokes.Length > RetouchHistory.Limit || edit.Strokes.Any(s => !s.Valid) ||
            edit.Target < 0 || (edit.Strokes.Length > 0 && edit.Target == 0)))
            throw new InvalidOperationException(L.T("精修参数无效"));
        // Publish the packet first and the matching command last. A renderer
        // racing a drag discards a partial update, never a mix of two strokes.
        // Retain a complete prior packet for a present racing slider edits.
        // The render side also checks the live command before submission.
        if (revision > 1)
        {
            view.Write(15808, -revision);
            Thread.MemoryBarrier();
            var snapshot = new byte[612];
            view.ReadArray(132, snapshot, 0, snapshot.Length);
            view.WriteArray(15812, snapshot, 0, snapshot.Length);
            view.ReadArray(15768, snapshot, 0, 28);
            view.WriteArray(16424, snapshot, 0, 28);
            Thread.MemoryBarrier();
            view.Write(15808, view.ReadInt32(128));
        }
        view.Write(128, -revision);
        Thread.MemoryBarrier();
        view.WriteArray(15768, look.Shape.Values, 0, 7);
        int flags = Basic ? 8 : OverlayFlags(look);
        view.Write(132, flags);
        view.Write(136, edit?.Opacity ?? 0);
        view.Write(140, edit?.Tint ?? 0);
        view.Write(144, edit?.Thick == true ? 1 : 0);
        view.Write(148, edit?.Compare == true ? 1 : 0);
        view.Write(152, edit?.Target ?? 0);
        view.Write(156, edit?.Strokes.Length ?? 0);
        for (int i = 0; i < RetouchHistory.Limit; ++i)
        {
            var op = edit != null && i < edit.Strokes.Length ? edit.Strokes[i] : default;
            int offset = 160 + i * 24;
            view.Write(offset, (int)op.Tool);
            view.Write(offset + 4, op.Index);
            view.Write(offset + 8, op.X);
            view.Write(offset + 12, op.Y);
            view.Write(offset + 16, op.Radius);
            view.Write(offset + 20, op.Strength);
        }
        Thread.MemoryBarrier();
        view.Write(128, revision);
        view.Write(15800, !Basic && look.Prerender ? 1L : 0L);
        Thread.MemoryBarrier();
        view.Write(32, command);
    }

    public HitFrame? ReadFrame(out bool expired)
    {
        expired = false;
        if (!Acknowledged) return null;
        // A Late result may already have been replaced by a successful
        // presentation during one dispatcher tick. Only compare counters
        // within one revision, as superseded slider commands also miss.
        int missed = view.ReadInt32(56);
        int status = view.ReadInt32(40);
        expired = status == 3 || (lastHitRevision == revision && missed != lastMissed);
        lastHitRevision = revision;
        lastMissed = missed;
        if (expired || status == 0) return null;
        int seq = view.ReadInt32(744);
        if ((seq & 1) != 0) return null;
        Thread.MemoryBarrier();
        int count = view.ReadInt32(748);
        if (count is < 0 or > 4) return null;
        var ids = new int[count];
        if (count > 0) view.ReadArray(752, ids, 0, count);
        float[] points = (view.ReadInt32(132) & 3) == 3 ? new float[count * 468 * 2] : [];
        if (points.Length > 0) view.ReadArray(784, points, 0, points.Length);
        var letters = new byte[count];
        if (count > 0) view.ReadArray(15760, letters, 0, count);
        var frame = new HitFrame((nint)view.ReadInt64(24), ids, view.ReadInt32(768), view.ReadInt32(772),
            view.ReadInt32(776), view.ReadInt32(780), points)
        {
            Letters = letters, SelectedLetter = view.ReadInt32(15764)
        };
        Thread.MemoryBarrier();
        return seq == view.ReadInt32(744) ? frame : null;
    }

    public bool Acknowledged => revision > 0 && view.ReadInt32(84) == revision &&
        (view.ReadInt64(32) >> 36) == revision;
    public int PersonState => Acknowledged ? view.ReadInt32(124) : 0;
    public bool Retry => !Acknowledged || view.ReadInt32(40) == 3 || PersonState == -4;
    public string Feedback => !Acknowledged ? L.T("正在等待播放器重绘") : view.ReadInt32(40) switch
    {
        1 or 2 when view.ReadInt32(15796) == -1 => L.T("美体模型不可用 · 请检查本地模型文件"),
        1 or 2 when view.ReadInt32(15796) == 2 => L.T("美体 · 暂无可靠人体定位，已跳过身体处理"),
        1 or 2 when view.ReadInt32(15796) == 3 => L.T("美体 · 腿部交叉或定位不完整，已跳过受影响的调节"),
        2 when view.ReadInt32(15796) == 1 => L.T("美体 · 当前画面没有可调节的区域"),
        1 when view.ReadInt32(15796) == 1 && (view.ReadInt32(132) & 16) != 0 => L.T("美体 · 人体网格已显示"),
        1 when view.ReadInt32(15796) == 1 => L.T("美体 · 已处理当前画面"),
        1 when view.ReadInt32(120) is > 0 and var count => L.F($"精准面部 · 网格已显示 · {count} 张人脸"),
        1 when Basic => L.T("基础美颜 · 已处理当前画面"),
        1 => L.T("精准面部 · 已处理当前画面"),
        2 => L.T("未检测到可用人脸 · 保留原画"),
        3 => L.T("本帧处理超时 · 保留原画"),
        6 => L.T("精准面部 · 原画"),
        _ => throw new InvalidOperationException(L.T("当前画面不支持面部处理"))
    };

    public void Dispose()
    {
        Withdraw();
        view.Write(44, -2);
        request.Set();
        if (worker != null)
        {
            worker.WaitForExit(250);
            worker.Dispose();
        }
        reply.Dispose();
        request.Dispose();
        statusView.Dispose();
        view.Dispose();
        memory.Dispose();
    }
}
