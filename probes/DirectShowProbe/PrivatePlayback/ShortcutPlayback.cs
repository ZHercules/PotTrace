using System.Diagnostics;
using System.IO;
using System.Text;
using PotTrace.App;
using PotTrace.App.Settings;
using PotTrace.Storage;

internal static class ShortcutPlayback
{
    private static void Check(bool result,string message)
    {
        if (!result) throw new InvalidDataException(message);
    }

    internal static async Task Verify(string fixture,PrivacyService service,string password)
    {
        var root=Path.Combine(fixture,"data");
        var store=new SettingsStore(Path.Combine(root,"settings.json"));
        bool mpv=File.Exists(Path.Combine(fixture,"app","mpv.id"));
        var options=await store.LoadAsync(default);
        await store.SaveAsync(options with { HotKey=mpv?'P':'H', Language="zh-CN" },default);
        service.BindCapture((stop,_,encode,prepared)=>ProtectedCapture.Install(root,stop,encode,prepared));
        using (var owner=service.Unlock(password))
            owner.Save(owner.Settings with { Active=true,Record=true,Hidden=true,Original=false });
        service.Lock();

        foreach (var phase in new[]{"default","change","custom"})
        {
            if (service.Concealed)
            {
                using var owner=service.Unlock(password);
                owner.Resume();
                await store.SaveAsync((await store.LoadAsync(default)) with {RecordingPaused=false},default);
            }
            service.Lock();
            service.PrepareNextCapture();
            string media=Path.Combine(fixture,"keys_"+Guid.NewGuid().ToString("N")+".mp4");
            File.Copy(Path.Combine(fixture,"keys.mp4"),media);
            var start=new ProcessStartInfo("python") { UseShellExecute=false,CreateNoWindow=true,
                WindowStyle=ProcessWindowStyle.Hidden,RedirectStandardInput=true };
            foreach (string arg in new[]{"-u","probes/DirectShowProbe/shortcut_player.py",fixture,media,phase})
                start.ArgumentList.Add(arg);
            using var proc=Process.Start(start)!;
            await proc.StandardInput.WriteLineAsync(password);
            proc.StandardInput.Close();
            await proc.WaitForExitAsync();
            var writer=Path.Combine(root,".pottrace.writer");
            for (int i=0;File.Exists(writer)&&i<100;i++) await Task.Delay(200);
            Check(proc.ExitCode==0 && !File.Exists(writer),"Shortcut test failed or fixture host is still running");
            service=PrivacyService.OpenHost(root);
            Check(service.Guest().Count==0 && !File.Exists(Path.Combine(root,"pottrace.db")),"Unexpected public data");
            foreach (string file in Directory.GetFiles(root,"*",SearchOption.AllDirectories))
            {
                var bytes=File.ReadAllBytes(file);
                foreach (var text in new[]{Path.GetFileNameWithoutExtension(media),password})
                    Check(bytes.AsSpan().IndexOf(Encoding.UTF8.GetBytes(text))<0 &&
                          bytes.AsSpan().IndexOf(Encoding.Unicode.GetBytes(text))<0,"Plaintext test identity");
            }
            service.BindCapture((stop,_,encode,prepared)=>ProtectedCapture.Install(root,stop,encode,prepared));
            if (phase=="change")
            {
                Check(service.Shortcuts is { Entry.Key:0x76,Lock.Key:0x77,Conceal.Key:0x78 } &&
                    (await store.LoadAsync(default)).HotKey==0x75,"Changed shortcuts did not persist");
                Console.WriteLine("PASS changed settings verified after process exit");
                continue;
            }
            var key=DateTimeOffset.FromUnixTimeMilliseconds(long.Parse(File.ReadAllText(Path.Combine(fixture,"key-ms.txt"))));
            Check(service.CaptureStopped && service.Concealed,"Concealment did not survive restart");
            var vault=PrivacyVault.Open(root);
            using (var auth=vault.Unlock(password))
            {
                var audit=vault.PendingObservations(auth);
                Console.WriteLine($"Pending {audit.Count}, last sample minus key {(audit.Latest-key)?.TotalMilliseconds:F1} ms");
                Check(audit.Count>0 && audit.Latest<=key,"Missing observations or post-key sample");
            }
            using var check=service.Unlock(password);
            Check(check.PreviewAfterResume().Count==0 && check.Current().Count==0,"Unexpected preview after concealment");
            var row=check.History().Single(x=>x.Session.SourcePath==media);
            var details=check.Details(row.Session.SessionId);
            Check(row.Grant==null && !row.Automatic && row.Session.EndedUtc<=key && row.Session.PlayedMs>10000 &&
                details.Segments.All(x=>x.EndedUtc<=key) && details.Timeline.All(x=>x.AtUtc<=key),"Unexpected history");
            Console.WriteLine($"PASS {phase} protected history, end minus key {(row.Session.EndedUtc-key)?.TotalMilliseconds:F1} ms");
        }
    }
}
