using System.IO;
using System.Security.Cryptography;
using System.Text.Json;
using PotTrace.App.Settings;
using PotTrace.Storage;

namespace PotTrace.App;

public partial class App
{
    public async Task EnablePrivacyAsync(string password, string recoveryCode)
    {
        if (Privacy != null || migrating || stopping) throw new InvalidOperationException();
        migrating = true;
        await settingsGate.WaitAsync();
        await ingestionGate.WaitAsync();
        var old = Settings;
        try
        {
            capturePolicy ??= new(Path.Combine(dataDirectory,"capture-policy.json"));
            await capturePolicy.UpdateAsync(false,true,default);
            await Writer.SetCaptureEnabledAsync(false,default);
            var protectedService = await Task.Run(() => PrivacyService.CreateHost(dataDirectory,password,recoveryCode,
                Database,old.ExcludedDirectories ?? [],!old.Enabled || old.RecordingPaused));
            Privacy = protectedService;
            Latest = null;
            window?.Close();
            window = null;
            Writer = null!;
            Database = null!;
            Settings = old with { ExcludedDirectories=null };
            await SettingsStore.SaveAsync(Settings,default);
            BindPrivacy(false);
        }
        catch
        {
            if (PrivacyVault.Exists(dataDirectory))
            {
                // No legacy fallback, even when migration was interrupted.
                window?.Hide();
                Shutdown(1);
            }
            else
            {
                await Writer.SetCaptureEnabledAsync(old.Enabled && !old.RecordingPaused,default);
                if (capturePolicy != null) await capturePolicy.UpdateAsync(old.Enabled,old.RecordingPaused,default);
            }
            throw;
        }
        finally
        {
            ingestionGate.Release();
            settingsGate.Release();
            migrating = false;
        }
        ShowHistory();
    }

    internal async Task UninstallPrivacyAsync(PrivacyAccess owner,string password)
    {
        if (Privacy == null || migrating || stopping || owner.Revoked) throw new InvalidOperationException();
        migrating = true;
        await settingsGate.WaitAsync();
        await ingestionGate.WaitAsync();
        try
        {
            var policy = capturePolicy ??= new(Path.Combine(dataDirectory,"capture-policy.json"));
            var excluded = await Task.Run(() =>
            {
                var paths = owner.ExcludedDirectories;
                // Keep capture paused across the database switch and any restart.
                // The ordinary collector cannot enforce protected directory rules.
                owner.UninstallPrivacy(password, () => policy.UpdateAsync(true,true,default).GetAwaiter().GetResult());
                return paths;
            });
            Settings = Settings with { Enabled=true,RecordingPaused=true,ExcludedDirectories=excluded };
            await SettingsStore.SaveAsync(Settings,default);
            Database = await Database.CreateAsync(Path.Combine(dataDirectory,"pottrace.db"));
            Writer = new(Database,new PotTrace.Core.SessionTracker(Settings.Mode));
            Writer.SetNextCaptureMode(Settings.Mode);
            await Writer.SetCaptureEnabledAsync(false,default);
            Latest = null;
            Privacy = null;
            foreach (var protectedWindow in Windows.OfType<Views.PrivacyWindow>().ToArray())
                protectedWindow.Close();
            hotkey?.Register(Settings.HotKeyModifiers,Settings.HotKey,null);
        }
        catch
        {
            if (!PrivacyVault.Exists(dataDirectory)) Shutdown(1);
            throw;
        }
        finally
        {
            ingestionGate.Release();
            settingsGate.Release();
            migrating = false;
        }
        ShowHistory();
    }

    internal string RecordingSummary(PrivacyService service)
    {
        if (!Settings.Enabled) return L.T("统计已关闭");
        if (Settings.RecordingPaused || service.Paused || service.Concealed) return L.T("统计已暂停");
        if (service.SpacePaused) return L.T("磁盘空间不足，统计已暂停");
        var recording=service.RecordingInstances();
        return L.T(recording==null ? "状态待确认" :
            Services.RecordingStatus.Summary(ConnectedPlayers,recording,service.CaptureStopped));
    }

    private void BindPrivacy(bool keepPaused)
    {
        var service = Privacy ?? throw new InvalidOperationException();
        service.StopRequested += ProtectedCapture.SignalStop;
        service.ConcealRequested += revision => ProtectedCapture.SignalConceal(ConnectedPlayers,revision);
        var marker = Path.Combine(dataDirectory,"privacy.enabled");
        if (!File.Exists(marker)) File.WriteAllBytes(marker, "PTC1"u8.ToArray());
        Settings = Settings with { ExcludedDirectories=null };
        service.BindCapture((stop, paused, encode, prepared) =>
        {
            var revision = ProtectedCapture.Install(dataDirectory,stop,encode,prepared);
            if(stopping) return revision;
            void Sync()
            {
                Settings = Settings with { Enabled=true, RecordingPaused=paused, ExcludedDirectories=null };
            }
            if (Dispatcher.CheckAccess()) Sync();
            else Dispatcher.InvokeAsync(async () =>
            {
                await settingsGate.WaitAsync();
                try { if (Privacy == service) { Sync(); await SettingsStore.SaveAsync(Settings,default); } }
                catch (Exception e) when (e is UnauthorizedAccessException or IOException) { Log(e); }
                finally { settingsGate.Release(); }
            });
            return revision;
        },keepPaused);
    }

}

public static class ProtectedCapture
{
    public static void SignalConceal(IReadOnlyList<Guid> players, long revision)
    {
        string suffix = "." + revision.ToString(System.Globalization.CultureInfo.InvariantCulture);
        foreach (var player in players)
            Signal(@"Local\PotTrace.Conceal."+player.ToString("D").ToUpperInvariant()+suffix);
    }

    public static void SignalStop(Guid instance, Guid epoch) =>
        Signal(@"Local\PotTrace.Stop."+instance.ToString("D").ToUpperInvariant()+"."+epoch.ToString("D").ToUpperInvariant());

    private static void Signal(string name)
    {
        try
        {
            if (EventWaitHandle.TryOpenExisting(name,out var signal))
                using (signal) signal.Set();
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or WaitHandleCannotBeOpenedException)
        {
            // The service enforces the stop even if the player has exited.
        }
    }
    private static bool Matches(string directory, long prepared, Func<long,byte[]> encode)
    {
        var path=Path.Combine(directory,"privacy.capture");
        try
        {
            if((File.GetAttributes(path)&FileAttributes.ReparsePoint)!=0) return false;
            using var stream=File.OpenRead(path);
            if(stream.Length is <=0 or >256*1024) return false;
            var bytes=new byte[stream.Length];
            stream.ReadExactly(bytes);
            var actual=ProtectedData.Unprotect(bytes,null,DataProtectionScope.CurrentUser);
            try
            {
                var expected=encode(prepared);
                try { return CryptographicOperations.FixedTimeEquals(actual,expected); }
                finally { CryptographicOperations.ZeroMemory(expected); }
            }
            finally { CryptographicOperations.ZeroMemory(actual); }
        }
        catch(Exception e) when(e is IOException or UnauthorizedAccessException or CryptographicException)
        { return false; }
    }

    public static long Install(string directory, bool stopped, Func<long,byte[]> encode, long prepared=0)
    {
        string filename = Path.Combine(directory,"capture-policy.json");
        long previous = 0;
        if (File.Exists(filename))
        {
            try
            {
                using var file = File.OpenRead(filename);
                if (file.Length <= 4096)
                {
                    var bytes=new byte[file.Length];
                    file.ReadExactly(bytes);
                    previous=JsonSerializer.Deserialize<CapturePolicy>(bytes)?.Revision ?? 0;
                    // Require the exact unmodified pair written on clean exit.
                    if(prepared>0 && previous==prepared &&
                        bytes.AsSpan().SequenceEqual(JsonSerializer.SerializeToUtf8Bytes(new CapturePolicy(true,stopped,prepared))) &&
                        Matches(directory,prepared,encode)) return prepared;
                }
            }
            catch (JsonException) { /* A malformed old grant never supplies the new state. */ }
        }
        long revision = Math.Max(DateTime.UtcNow.Ticks / TimeSpan.TicksPerMillisecond,checked(Math.Max(previous,prepared) + 1));
        var rules = encode(revision);
        try
        {
            // Native readers require both files and identical revisions. The
            // intermediate state blocks capture regardless of update order.
            Replace(Path.Combine(directory,"privacy.capture"),
                ProtectedData.Protect(rules,null,DataProtectionScope.CurrentUser));
            Replace(filename,JsonSerializer.SerializeToUtf8Bytes(new CapturePolicy(true,stopped,revision)));
            return revision;
        }
        finally { CryptographicOperations.ZeroMemory(rules); }
    }

    private static void Replace(string path,byte[] contents)
    {
        string stage = path+"."+Guid.NewGuid().ToString("N")+".tmp";
        try
        {
            using (var file = new FileStream(stage,FileMode.CreateNew,FileAccess.Write,FileShare.None))
            {
                file.Write(contents);
                file.Flush(true);
            }
            // A brief reader without FILE_SHARE_DELETE can block either swap.
            // Keep the same flushed bytes and revision. A mismatched pair
            // continues to deny capture until the second rename succeeds.
            for (int attempt = 0; ; attempt++)
            {
                try { File.Move(stage,path,true); break; }
                catch (Exception ex) when (attempt < 7 &&
                    ex is IOException or UnauthorizedAccessException &&
                    (ex.HResult & 0xffff) is 5 or 32 or 33)
                {
                    Thread.Sleep(2 << attempt);
                }
            }
        }
        finally { if(File.Exists(stage))File.Delete(stage); }
    }
}
