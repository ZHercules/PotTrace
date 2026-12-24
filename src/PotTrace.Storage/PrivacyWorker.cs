using Microsoft.Win32.SafeHandles;
using System.Buffers.Binary;
using System.Diagnostics;
using System.IO.Pipes;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace PotTrace.Storage;

internal enum Operation : byte
{
    Initialize = 1, Create, Rescue, Reset, Unlock,
    Settings, Exclusions, SetExclusions, Resume, Delete, History, Preview, Share, Save,
    Backup, Restore, Pending, Confirm, Sources, Rename, Merge, Detach, Primary, Details, ReadExport,
    Publish, Quarantine, Revoke, ReviewRules, Movies, MovieSessions, SelectExport, Editor, SelectedCount,
    RecordPage, RecordSelect, RecordEdit, Favorites, ReviewDelete, DeleteReviewed, PreviewGrants, ApplyGrants,
    PreviewFavorites, ReviewDirectories, MovieSnapshot, PreviewSync, SelectionStatus, PrepareRemoval
}

internal sealed record WorkerStart(string Directory, string? BindingDirectory);
internal sealed record Migration(string Password, string Code, string[] Excluded, bool Paused);
internal sealed record Credentials(string Old, bool Recovery, string Password, string Code);
internal sealed record RestoreRequest(string Password, string Path, string Credential, bool Recovery);
internal sealed record Authentication(string Password, Guid[] Live, string Revocation);
internal sealed record Sharing(bool Hidden, PrivacyGrant[] Grants, SharingSnapshot? Expected=null);
internal sealed record SettingsUpdate(PrivacySettings Settings, SharingSnapshot? Expected);
internal sealed record RenameRequest(string Key, string? Name);
internal sealed record MergeRequest(Guid[] Sources, Guid Primary, string Name, bool? Favorite, string? Expected);
internal sealed record DetachRequest(Guid Source, bool? Favorite, string? Expected);
internal sealed record PrimaryRequest(string Key, Guid Source);
internal enum HistoryRead { Start, Next, Close }

// Only the authenticated Movies reply has five non-null fields and no details.
// Leave public projections, previews and their nullable fields on the normal wire format.
[JsonConverter(typeof(OwnerMovieRows.Converter))]
internal sealed record OwnerMovieRows(PrivacyMovie[] Rows)
{
    internal sealed class Converter : JsonConverter<OwnerMovieRows>
    {
        public override void Write(Utf8JsonWriter writer,OwnerMovieRows value,JsonSerializerOptions options)
        {
            writer.WriteStartArray();
            foreach(var movie in value.Rows)
            {
                writer.WriteStringValue(movie.Key);
                writer.WriteStringValue(movie.Name);
                writer.WriteNumberValue(movie.Count!.Value);
                writer.WriteNumberValue(movie.PlayedMs!.Value);
                writer.WriteNumberValue(movie.Last!.Value.ToBinary());
            }
            writer.WriteEndArray();
        }

        public override OwnerMovieRows Read(ref Utf8JsonReader reader,Type type,JsonSerializerOptions options)
        {
            if(reader.TokenType!=JsonTokenType.StartArray) throw new JsonException();
            var rows=new List<PrivacyMovie>();
            while(reader.Read() && reader.TokenType!=JsonTokenType.EndArray)
            {
                string key=reader.GetString() ?? throw new JsonException();
                reader.Read();
                string name=reader.GetString() ?? throw new JsonException();
                reader.Read();
                int count=reader.GetInt32();
                reader.Read();
                long played=reader.GetInt64();
                reader.Read();
                rows.Add(new(key,name,count,played,DateTime.FromBinary(reader.GetInt64())));
            }
            return new(rows.ToArray());
        }
    }
}

// One private, single-client connection for each owner window or publication.
// The command line contains only a fresh rendezvous name. Both ends check the
// OS process handles before sending credentials or opening the installation.
internal sealed class PrivacyWorker : IDisposable
{
    private const int RequestLimit = 16 * 1024 * 1024;
    private const int ResponseLimit = 128 * 1024 * 1024;
    private readonly NamedPipeServerStream pipe;
    private readonly Process child;
    private volatile bool disposed;
    internal bool Alive
    {
        get
        {
            try { return !disposed && !child.HasExited; }
            catch (InvalidOperationException) { return false; }
        }
    }
    internal int Id => child.Id;

    [DllImport("kernel32.dll")]
    private static extern bool GetNamedPipeClientProcessId(SafePipeHandle pipe, out uint pid);
    [DllImport("kernel32.dll")]
    private static extern bool GetNamedPipeServerProcessId(SafePipeHandle pipe, out uint pid);

    private static void Verify(Process other)
    {
        using var self = Process.GetCurrentProcess();
        if (other.HasExited || other.SessionId != self.SessionId ||
            !string.Equals(other.MainModule?.FileName, Environment.ProcessPath, StringComparison.OrdinalIgnoreCase))
            throw new UnauthorizedAccessException();
    }

    internal PrivacyWorker(string root)
    {
        if (!OperatingSystem.IsWindows()) throw new PlatformNotSupportedException();
        var name = Guid.NewGuid().ToString("N");
        pipe = new("PotTrace.Private." + name, PipeDirection.InOut, 1, PipeTransmissionMode.Byte,
            PipeOptions.Asynchronous | PipeOptions.CurrentUserOnly, 65536, 65536);
        try
        {
            child = Process.Start(new ProcessStartInfo(Environment.ProcessPath!)
            {
                UseShellExecute = false, CreateNoWindow = true,
                ArgumentList = { "--privacy-worker", name }
            }) ?? throw new IOException();
            using var wait = new CancellationTokenSource(TimeSpan.FromSeconds(10));
            pipe.WaitForConnectionAsync(wait.Token).GetAwaiter().GetResult();
            if (!GetNamedPipeClientProcessId(pipe.SafePipeHandle, out var pid) || pid != child.Id)
                throw new UnauthorizedAccessException();
            Verify(child);
            Call<bool>(Operation.Initialize, new WorkerStart(Path.GetFullPath(root), PrivacyVault.BindingDirectory.Value));
        }
        catch { Dispose(); throw; }
    }

    private static void Write(Stream connection, byte opcode, object payload, int limit, CancellationToken ct)
    {
        var data = JsonSerializer.SerializeToUtf8Bytes(payload);
        try
        {
            if (data.Length > limit) throw new InvalidDataException();
            byte[] header = [opcode,0,0,0,0];
            BinaryPrimitives.WriteInt32LittleEndian(header.AsSpan(1), data.Length);
            connection.WriteAsync(header.AsMemory(), ct).AsTask().GetAwaiter().GetResult();
            connection.WriteAsync(data.AsMemory(), ct).AsTask().GetAwaiter().GetResult();
        }
        finally { CryptographicOperations.ZeroMemory(data); }
    }

    private static (byte Code, byte[] Data) Read(Stream connection, int limit, CancellationToken ct)
    {
        var header = new byte[5];
        connection.ReadExactlyAsync(header, ct).AsTask().GetAwaiter().GetResult();
        int length = BinaryPrimitives.ReadInt32LittleEndian(header.AsSpan(1));
        if (length <= 0 || length > limit) throw new InvalidDataException();
        var bytes = new byte[length];
        try { connection.ReadExactlyAsync(bytes, ct).AsTask().GetAwaiter().GetResult(); }
        catch { CryptographicOperations.ZeroMemory(bytes); throw; }
        return (header[0],bytes);
    }

    internal T Call<T>(Operation operation, object? value = null)
    {
        ObjectDisposedException.ThrowIf(disposed, this);
        using var timeout = new CancellationTokenSource(TimeSpan.FromMinutes(5));
        (byte status,byte[] data) response;
        try
        {
            Write(pipe, (byte)operation, value ?? true, RequestLimit, timeout.Token);
            response = Read(pipe, ResponseLimit, timeout.Token);
        }
        catch { Dispose(); throw; }
        try
        {
            return response.status switch
            {
                0 => Decode<T>(response.data),
                1 => throw new CryptographicException(),
                2 => throw new ArgumentException(),
                4 => throw new InsufficientSpaceException(),
                _ => throw new InvalidOperationException("Protected operation failed.")
            };
        }
        finally { CryptographicOperations.ZeroMemory(response.data); }
    }

    private static T Decode<T>(byte[] data) => JsonSerializer.Deserialize<T>(data) ?? throw new InvalidDataException();

    // The authenticated pipe is busy during a request. A separate one-way signal
    // lets the owner worker see a lock before it commits a prepared change.
    private EventWaitHandle? revocation;
    internal string PrepareRevocation()
    {
        var name="PotTrace.Revoke."+Guid.NewGuid().ToString("N");
        revocation=new EventWaitHandle(false,EventResetMode.ManualReset,name,out bool created);
        if(!created) throw new InvalidOperationException();
        return name;
    }

    internal void Revoke()
    {
        try { revocation?.Set(); }
        catch (ObjectDisposedException) { /* the worker has already exited */ }
    }

    internal void Disconnect() => pipe.Dispose();

    public void Dispose()
    {
        if (disposed) return;
        disposed = true;
        Revoke();
        revocation?.Dispose();
        pipe.Dispose();
        if (child == null) return;
        try { if (!child.WaitForExit(1200)) { child.Kill(); child.WaitForExit(1200); } }
        catch (Exception e) when (e is InvalidOperationException or System.ComponentModel.Win32Exception)
        { /* The private channel has already been revoked. */ }
        finally { child.Dispose(); }
    }

    internal static int Serve(string name)
    {
        if (!Guid.TryParseExact(name, "N", out _)) return 2;
        try
        {
            using var pipe = new NamedPipeClientStream(".", "PotTrace.Private." + name,
                PipeDirection.InOut, PipeOptions.Asynchronous | PipeOptions.CurrentUserOnly);
            pipe.Connect(5000);
            if (!GetNamedPipeServerProcessId(pipe.SafePipeHandle, out var pid)) return 2;
            using var parent = Process.GetProcessById(checked((int)pid));
            Verify(parent);
            var (first, start) = Read(pipe, RequestLimit, default);
            if ((Operation)first != Operation.Initialize) return 2;
            var init = Decode<WorkerStart>(start);
            PrivacyVault.BindingDirectory.Value = init.BindingDirectory;
            Write(pipe, 0, true, ResponseLimit, default);
            using var session = new WorkerSession(init.Directory,parent);
            while (!parent.HasExited)
            {
                var (verb, data) = Read(pipe, RequestLimit, default);
                try
                {
                    object result;
                    try { result = session.Execute((Operation)verb,data); }
                    catch (Exception e)
                    {
                        // No exception messages, stack traces or paths on this channel.
                        Write(pipe, (byte)(e is CryptographicException ? 1 : e is ArgumentException ? 2 : e is InsufficientSpaceException ? 4 : 3),
                            false, ResponseLimit, default);
                        continue;
                    }
                    Write(pipe, 0, result, ResponseLimit, default);
                }
                finally { CryptographicOperations.ZeroMemory(data); }
                if (session.Done) break;
            }
            return 0;
        }
        catch (EndOfStreamException) { return 0; }
        catch { return 1; }
    }

    private sealed class WorkerSession(string root, Process parent) : IDisposable
    {
        private EventWaitHandle? revoked;
        private PrivacyAccess? owner;
        internal bool Done { get; private set; }

        internal object Execute(Operation op, byte[] data)
        {
            if (owner == null)
            {
                Done = true;
                switch (op)
                {
                    case Operation.Create:
                        var setup = Decode<Migration>(data);
                        PrivacyService.Create(root, setup.Password, setup.Code,
                            new Database(Path.Combine(root, "pottrace.db")), setup.Excluded, setup.Paused);
                        return true;
                    case Operation.Reset:
                    case Operation.Rescue:
                        var reset = Decode<Credentials>(data);
                        if (op == Operation.Rescue)
                            PrivacyVault.Rescue(root,reset.Old,reset.Recovery,reset.Password,reset.Code);
                        else PrivacyVault.Open(root).Reset(reset.Old,reset.Recovery,reset.Password,reset.Code);
                        return true;
                    case Operation.Publish:
                        PublicationLedger.Publish(root, Decode<PublicationPermit>(data));
                        return true;
                    case Operation.Unlock:
                        var auth = Decode<Authentication>(data);
                        if(!OperatingSystem.IsWindows()) throw new PlatformNotSupportedException();
                        revoked=EventWaitHandle.OpenExisting(auth.Revocation);
                        owner = PrivacyService.Open(root).UnlockLocal(auth.Password, auth.Live.ToHashSet());
                        owner.HostRevoked=()=>revoked.WaitOne(0) || parent.HasExited;
                        Done = false;
                        return true;
                    default: throw new UnauthorizedAccessException();
                }
            }
            switch (op)
            {
                case Operation.Favorites: return owner.Favorites();
                case Operation.RecordPage: return owner.Read(Decode<RecordFilter>(data));
                case Operation.RecordSelect: return owner.Select(Decode<RecordFilter>(data));
                case Operation.RecordEdit: return owner.Edit(Decode<RecordEdit>(data));
                case Operation.ReviewDelete: return owner.ReadRemoval(Decode<RemovalRequest>(data));
                case Operation.DeleteReviewed: return owner.DeleteReviewed(Decode<RecordRemoval>(data));
                case Operation.PreviewGrants: return owner.PreviewGrants(Decode<GrantRequest>(data));
                case Operation.PreviewSync: return owner.PreviewSync(Decode<VisibilitySync>(data));
                case Operation.SelectionStatus: return owner.SelectionStatus();
                case Operation.PrepareRemoval: return owner.PrepareRemoval(Decode<string>(data));
                case Operation.ApplyGrants: owner.ApplyGrants(Decode<Guid>(data)); break;
                case Operation.Settings: return owner.Settings;
                case Operation.Exclusions: return owner.ExcludedDirectories;
                case Operation.SetExclusions: owner.SetExcludedDirectories(Decode<string[]>(data)); break;
                case Operation.Resume: owner.Resume(); break;
                case Operation.Delete: owner.Delete(Decode<Guid>(data)); break;
                case Operation.Revoke: owner.Revoke(Decode<Guid>(data)); break;
                case Operation.History: return owner.ReadPage(Decode<HistoryRead>(data));
                case Operation.SelectedCount: return owner.SelectedCount();
                case Operation.Editor: return owner.ReadEditor(Decode<HistoryRead>(data));
                case Operation.Movies: return new OwnerMovieRows(owner.Movies(Decode<HistoryFilter>(data)));
                case Operation.MovieSessions: return owner.MovieSessions(Decode<HistoryFilter>(data));
                case Operation.MovieSnapshot: return owner.ReadMoviePage(Decode<MovieRead>(data));
                case Operation.SelectExport: return owner.SelectExport(Decode<HistoryFilter>(data));
                case Operation.Preview:
                case Operation.Share:
                    var share = Decode<Sharing>(data);
                    if (op == Operation.Preview) return owner.Preview(share.Hidden,share.Grants);
                    owner.Share(share.Hidden,share.Grants,share.Expected);
                    break;
                case Operation.ReviewRules: return owner.ReviewRules(Decode<PublishRule[]>(data));
                case Operation.ReviewDirectories: return owner.ReviewDirectories(Decode<PrivacyDirectory[]>(data));
                case Operation.Save:
                    var update=Decode<SettingsUpdate>(data);
                    owner.Save(update.Settings,update.Expected);
                    break;
                case Operation.Backup: owner.PrepareBackup(Decode<BackupRequest>(data)); break;
                case Operation.Restore:
                    var restore = Decode<RestoreRequest>(data);
                    owner.Restore(restore.Password,restore.Path,restore.Credential,restore.Recovery);
                    break;
                case Operation.Pending: return owner.PendingRescue();
                case Operation.Confirm: owner.ConfirmRescue(); break;
                case Operation.Quarantine: owner.QuarantineRescue(); break;
                case Operation.Sources: return owner.Sources();
                case Operation.Rename:
                    var rename = Decode<RenameRequest>(data);
                    owner.Rename(rename.Key,rename.Name);
                    break;
                case Operation.Merge:
                    var merge = Decode<MergeRequest>(data);
                    return owner.Merge(merge.Sources,merge.Primary,merge.Name,merge.Favorite,merge.Expected);
                case Operation.Detach:
                    var detach = Decode<DetachRequest>(data);
                    return owner.Detach(detach.Source,detach.Favorite,detach.Expected);
                case Operation.PreviewFavorites: return owner.PreviewFavorites(Decode<Guid[]>(data));
                case Operation.Primary:
                    var primary = Decode<PrimaryRequest>(data);
                    owner.SetPrimary(primary.Key,primary.Source);
                    break;
                case Operation.Details: return owner.Details(Decode<Guid>(data));
                case Operation.ReadExport: return owner.ReadExport(Decode<ExportRead>(data));
                default: throw new UnauthorizedAccessException();
            }
            Done = owner.Revoked;
            return true;
        }
        public void Dispose()
        {
            try { owner?.Dispose(); }
            finally { revoked?.Dispose(); }
        }
    }
}
