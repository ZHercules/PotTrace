using System.Globalization;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace PotTrace.Storage;

// Null means the current public projection. An empty owner selection must
// stay empty and never be interpreted as "export everything".
public sealed record PrivacyExport(string Path, bool Csv, bool English, Guid[]? SessionIds = null);
public sealed record ExportSelection(Guid[] SessionIds, string[] Paths, int PrivateCount);
internal sealed record ExportRead(Guid[]? SessionIds = null, bool Csv = false, bool Close = false);
internal sealed record ExportBatch(long Total, HistorySnapshot? Page, bool Preparing=false);

public sealed partial class PrivacyService
{
    internal readonly SemaphoreSlim BulkOperation = new(1, 1);
}

public sealed partial class PrivacyAccess
{
    private IEnumerator<ExportBatch>? exportReader;

    public ExportSelection SelectExport(HistoryFilter filter) => Worker != null
        ? Remote<ExportSelection>(Operation.SelectExport, filter)
        : service.Use(this, archive => archive.SelectExport(filter), true);

    // One cursor per authenticated connection. Keep the database transaction
    // in the owner process, returning only a bounded page at each IPC call.
    internal ExportBatch ReadExport(ExportRead request)
    {
        if (!request.Close) service.YieldToEditor();
        if (Worker != null) return Remote<ExportBatch>(Operation.ReadExport, request);
        return service.Use(this, _ =>
        {
            if (request.SessionIds is { } ids)
            {
                if (exportReader != null) throw new InvalidOperationException();
                exportReader = new HistoryRepository(Owner.Database).ExportBatches(ids, request.Csv).GetEnumerator();
            }
            if (!request.Close && exportReader?.MoveNext() == true) return exportReader.Current;
            CloseReader();
            return new ExportBatch(0, null);
        }, request.SessionIds != null);
    }

    private void CloseReader()
    {
        var reader = exportReader;
        exportReader = null;
        reader?.Dispose();
    }

    public void ExportHistory(PrivacyExport request, CancellationToken ct = default, IProgress<int>? progress = null)
    {
        string path = Path.GetFullPath(request.Path);
        service.CheckDestination(path);
        if (!service.BulkOperation.Wait(0, ct)) throw new InvalidOperationException("Another operation is running");
        try
        {
            void Check()
            {
                ct.ThrowIfCancellationRequested();
                ObjectDisposedException.ThrowIf(Revoked, this);
            }
            var (visible, revision, publication) = service.Live(this, () =>
                (request.SessionIds == null ? service.Guest() : [], service.VisibleRevision, service.PublicationVersion));
            bool CheckVisibility()
            {
                Check();
                if (request.SessionIds == null &&
                    (revision != service.VisibleRevision || publication != service.PublicationVersion))
                    throw new InvalidOperationException("Guest visibility changed during export");
                return true;
            }
            Check();
            using var stage = new ExportStage(path, Check);
            try { WriteExport(stage, request, visible, Check, progress); }
            finally
            {
                if (request.SessionIds != null)
                {
                    if (!Revoked) ReadExport(new(Close: true));
                    else if (Worker == null) CloseReader();
                }
            }
            service.Live(this, CheckVisibility);
            stage.Finish(temp => service.Live(this, () =>
            {
                CheckVisibility();
                File.Move(temp, path, true);
                return true;
            }));
        }
        finally { service.BulkOperation.Release(); }
    }

    private void WriteExport(ExportStage stage, PrivacyExport request,
        IReadOnlyList<PrivacyMovie> visible, Action check, IProgress<int>? progress)
    {
        ExportBatch? batch = request.SessionIds == null ? null : ReadExport(new(request.SessionIds, request.Csv));
        while (batch?.Preparing==true)
        {
            check();
            batch=ReadExport(new());
        }
        var total = batch?.Total ?? visible.Count;
        long done = 0;
        int previous = -1;
        IEnumerable<T> Section<T>(Func<HistorySnapshot, IReadOnlyList<T>> values)
        {
            while (batch?.Page is { } page && values(page) is { Count: > 0 } rows)
            {
                foreach (var row in rows) yield return row;
                check();
                batch = ReadExport(new());
            }
        }
        void Advance()
        {
            check();
            int percent = (int)(++done * 100L / total);
            if (percent != previous) progress?.Report(previous = percent);
        }
        if (request.Csv)
        {
            using var output = new StreamWriter(stage.Buffer, new UTF8Encoding(true), leaveOpen: true);
            static string Cell(string value)
            {
                if (value.Length > 0 && "=+-@\t\r\n".Contains(value[0])) value = "'" + value;
                return "\"" + value.Replace("\"", "\"\"") + "\"";
            }
            void Line(params object?[] values)
            {
                output.WriteLine(string.Join(',', values));
                if (stage.Buffer.Length >= 65536) { output.Flush(); stage.Seal(); }
                Advance();
            }
            if (batch == null)
            {
                bool count = visible.Any(x => x.Count != null), played = visible.Any(x => x.PlayedMs != null),
                    date = visible.Any(x => x.Last != null);
                string Columns(string name, string? opens, string? ms, string? last) =>
                    name + (count ? "," + opens : "") + (played ? "," + ms : "") + (date ? "," + last : "");
                output.WriteLine(request.English ? Columns("Name", "Opens", "Played ms", "Last day") :
                    Columns("名称", "次数", "实际播放毫秒", "最近日期"));
                foreach (var item in visible)
                    Line(Columns(Cell(item.Name), item.Count?.ToString(CultureInfo.InvariantCulture),
                        item.PlayedMs?.ToString(CultureInfo.InvariantCulture),
                        item.Last?.ToString("yyyy-MM-dd", CultureInfo.InvariantCulture)));
            }
            else
            {
                output.WriteLine(request.English
                    ? "Filename,Source,Opened,Ended,Played ms,Short segments ms,Capture mode,Display title"
                    : "文件名,来源,打开时间,结束时间,实际播放毫秒,短片段毫秒,采集模式,影片显示名称");
                var names = Section(x => x.Sources).ToDictionary(x => x.SourceId, x => x.DisplayName);
                foreach (var s in Section(x => x.Sessions))
                    Line(Cell(Path.GetFileName(s.SourcePath)), Cell(s.SourcePath), Cell(s.StartedUtc.ToString("O")),
                        Cell(s.EndedUtc?.ToString("O") ?? ""), s.PlayedMs, s.ShortPlayedMs, s.Mode, Cell(names[s.SourceId]));
            }
        }
        else
        {
            using var json = new Utf8JsonWriter(stage.Buffer);
            void Rows<T>(string name, IEnumerable<T> rows, JsonSerializerOptions? options = null)
            {
                json.WriteStartArray(name);
                foreach (var row in rows)
                {
                    JsonSerializer.Serialize(json, row, options);
                    if (stage.Buffer.Length >= 65536) { json.Flush(); stage.Seal(); }
                    Advance();
                }
                json.WriteEndArray();
            }
            json.WriteStartObject();
            if (batch == null)
                Rows("Movies", visible.Select(x => new { x.Name, x.Count, x.PlayedMs, x.Last, x.Details }),
                    new() { DefaultIgnoreCondition = JsonIgnoreCondition.WhenWritingNull });
            else
            {
                json.WriteNumber("RuleVersion", 1);
                Rows("Sources", Section(x => x.Sources));
                Rows("Sessions", Section(x => x.Sessions));
                Rows("Segments", Section(x => x.Segments));
                Rows("Timeline", Section(x => x.Timeline));
            }
            json.WriteEndObject();
        }
        if (batch?.Page != null || done != total) throw new InvalidDataException();
    }

    // Only ciphertext is staged during generation. The random key is unique
    // to this export and the ordered chunk lengths never leave memory.
    private sealed class ExportStage : IDisposable
    {
        private readonly string file;
        private readonly Action check;
        private readonly FileStream encrypted;
        private readonly AesGcm cipher;
        private readonly List<int> sizes = [];
        internal readonly MemoryStream Buffer = new();

        internal ExportStage(string path, Action check)
        {
            file = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
            this.check = check;
            encrypted = new(file + ".stage", FileMode.CreateNew, FileAccess.ReadWrite, FileShare.None,
                65536, FileOptions.DeleteOnClose);
            Span<byte> key = stackalloc byte[32];
            RandomNumberGenerator.Fill(key);
            try { cipher = new AesGcm(key, 16); }
            catch { encrypted.Dispose(); throw; }
            finally { CryptographicOperations.ZeroMemory(key); }
        }

        private static byte[] Nonce(int index)
        {
            byte[] bytes = new byte[12];
            BitConverter.TryWriteBytes(bytes, index);
            return bytes;
        }

        internal void Seal()
        {
            check();
            int length = checked((int)Buffer.Length);
            if (length == 0) return;
            var plaintext = Buffer.GetBuffer().AsSpan(0, length);
            var block = new byte[length + 16];
            cipher.Encrypt(Nonce(sizes.Count), plaintext, block.AsSpan(0, length), block.AsSpan(length));
            CryptographicOperations.ZeroMemory(plaintext);
            Buffer.SetLength(0);
            encrypted.Write(block);
            sizes.Add(length);
        }

        internal void Finish(Action<string> commit)
        {
            Seal();
            encrypted.Position = 0;
            var output = new FileStream(file, FileMode.CreateNew, FileAccess.Write, FileShare.None);
            try
            {
                using (output)
                {
                    for (int i = 0; i < sizes.Count; i++)
                    {
                        check();
                        int length = sizes[i];
                        var block = new byte[length + 16];
                        encrypted.ReadExactly(block);
                        var plaintext = Buffer.GetBuffer().AsSpan(0, length);
                        cipher.Decrypt(Nonce(i), block.AsSpan(0, length), block.AsSpan(length), plaintext);
                        output.Write(plaintext);
                        CryptographicOperations.ZeroMemory(plaintext);
                    }
                    output.Flush(true);
                }
                commit(file);
            }
            catch { File.Delete(file); throw; }
        }

        public void Dispose()
        {
            cipher.Dispose();
            CryptographicOperations.ZeroMemory(Buffer.GetBuffer());
            Buffer.Dispose();
            encrypted.Dispose();
        }
    }
}
