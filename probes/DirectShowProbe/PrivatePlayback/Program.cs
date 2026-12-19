using System.Diagnostics;
using System.IO;
using System.Security.Cryptography;
using System.Text;
using PotTrace.App;
using PotTrace.Storage;

if (args is ["--privacy-worker",var nonce]) return PrivacyService.RunWorker(nonce);
var fixture=Path.GetFullPath(args.Single());
var root=Path.Combine(fixture,"data");
var writer=Path.Combine(root,".pottrace.writer");
if (Path.GetDirectoryName(fixture)!=Path.Combine(Environment.CurrentDirectory,"out") ||
    !Path.GetFileName(fixture).StartsWith("pp-private-",StringComparison.Ordinal) ||
    !Guid.TryParseExact(Path.GetFileName(fixture)["pp-private-".Length..],"N",out _) ||
    File.Exists(Path.Combine(root,"pottrace.db")) || File.Exists(writer) || PrivacyVault.Exists(root))
    throw new InvalidOperationException("Run the setup script with a fresh, disposable directory.");

var bindings=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"PotTrace","VaultBindings");
var id=Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(root.ToUpperInvariant())));
if (Directory.Exists(bindings) && Directory.EnumerateFiles(bindings,id+".*").Any())
    throw new InvalidOperationException("Refusing to reuse a machine binding.");

var password=Convert.ToHexString(RandomNumberGenerator.GetBytes(20));
try
{
    var db=await Database.CreateAsync(Path.Combine(root,"pottrace.db"));
    var service=PrivacyService.CreateHost(root,password,PrivacyVault.NewRecoveryCode(),db,[],false);
    File.WriteAllBytes(Path.Combine(root,"privacy.enabled"),"PTC1"u8.ToArray());
    var folder=Directory.CreateDirectory(Path.Combine(fixture,"私密 目录")).FullName;
    int count=0;
    foreach (var mode in new[]{"locked","approve","disabled","folder","deny","outside"})
    {
        bool active=mode is "locked" or "approve" or "disabled";
        bool recorded=mode is not ("deny" or "disabled");
        service.BindCapture((stop,_,encode,prepared)=>ProtectedCapture.Install(root,stop,encode,prepared));
        using (var owner=service.Unlock(password))
            owner.Save(owner.Settings with {
                Active=active,Record=mode!="disabled",Hidden=mode=="locked",
                Rules=mode=="approve" ? [new(fixture,"Allowed",VisibleFields.Count,IncludePrivacy:true)] : [],
                Directories=active ? [] : [new(folder,Record:mode=="folder",Lock:true)]
            });
        // Leaving non-recording mode retains the pause until the owner resumes.
        if (service.Paused)
        {
            Require(mode=="folder","Unexpected pause");
            using var owner=service.Unlock(password);
            owner.Resume();
        }
        service.Lock();
        service.PrepareNextCapture();
        var parent=mode is "folder" or "deny" ? folder : fixture;
        string media=Path.Combine(parent,mode+"_"+Guid.NewGuid().ToString("N")+".mp4");
        File.Copy(Path.Combine(fixture,"a.mp4"),media);
        await Play(fixture,media,mode);
        await Task.Delay(500);
        for (int i=0;File.Exists(writer)&&i<150;i++) await Task.Delay(200);
        Require(!File.Exists(writer),"Statistics host is still running");
        long pending=Directory.GetFiles(root,"*.sealed",SearchOption.AllDirectories).Sum(f=>new FileInfo(f).Length);
        Require(recorded ? pending>0 : pending==0,"Unexpected sealed observations");
        Require(!File.Exists(Path.Combine(root,"pottrace.db")),"Legacy database reappeared");
        foreach (string file in Directory.GetFiles(root,"*",SearchOption.AllDirectories))
        {
            byte[] bytes=File.ReadAllBytes(file);
            string name=Path.GetFileName(media);
            Require(bytes.AsSpan().IndexOf(Encoding.UTF8.GetBytes(name))<0 &&
                bytes.AsSpan().IndexOf(Encoding.Unicode.GetBytes(name))<0,"Unprotected media name");
        }
        service=PrivacyService.OpenHost(root);
        var guest=service.Guest();
        if (mode=="approve")
            Require(guest.Count==1 && guest[0] is {Name:"Allowed",Count:1,PlayedMs:null,Last:null,Details:null},
                "Locked publication failed or exceeded its field limit");
        else Require(guest.Count==0,"Unauthorized guest record");
        var watch=Stopwatch.StartNew();
        using var check=service.Unlock(password);
        watch.Stop();
        var history=check.History();
        if (recorded) count++;
        Require(history.Count==count,"Unexpected number of private sessions");
        Require(check.Settings.Active==active && check.Settings.Record==(mode!="disabled"),"Lost protected settings");
        if (recorded)
        {
            var row=history.Single(x=>x.Session.SourcePath==media);
            var session=row.Session;
            Require(row.Automatic==(mode=="approve"),"Incorrect publication status");
            Console.WriteLine($"  played={session.PlayedMs} ms stay={session.StayMs} ms ended={session.EndReason} interruptions={session.Interruptions} cause={session.LastInterruption}");
            var details=check.Details(session.SessionId);
            Console.WriteLine("  events "+string.Join(", ",details.Timeline.Take(25).Select(t=>$"{t.Kind}@{t.PositionMs}")));
            Require(session.IsValid && session.PlayedMs is >12000 and <16500 &&
                session.EndedUtc!=null && session.Interruptions==0,"Incomplete playback");
            if (mode=="locked") Require(session.StayMs-session.PlayedMs>=1500,"Pause was counted as playing");
            Require(details.Segments.Length>0,"Missing playback segments");
        }
        Console.WriteLine($"{mode} PASS   owner={count} guest={guest.Count} sealed={pending} bytes unlock={watch.ElapsedMilliseconds} ms");
    }
    return 0;
}
catch (Exception e)
{
    Console.Error.WriteLine(e);
    return 1;
}
finally
{
    // The real desktop host uses the current Windows user's DPAPI directory.
    // Only this fixture's new binding and publication receipts belong to us.
    if (!File.Exists(writer) && Directory.Exists(bindings))
        foreach (var path in Directory.EnumerateFiles(bindings,id+".*"))
            if (Path.GetFileName(path)==id+".binding" || Path.GetExtension(path)==".receipts")
                File.Delete(path);
}

static void Require(bool valid,string reason)
{
    if (!valid) throw new InvalidDataException(reason);
}

static async Task Play(string fixture,string media,string mode)
{
    var start=new ProcessStartInfo("python") { UseShellExecute=false,CreateNoWindow=true,
        WindowStyle=ProcessWindowStyle.Hidden,RedirectStandardOutput=true,RedirectStandardError=true };
    foreach (string arg in new[]{"-u","probes/DirectShowProbe/private_player.py",fixture,media,mode})
        start.ArgumentList.Add(arg);
    using var proc=Process.Start(start)!;
    var output=proc.StandardOutput.ReadToEndAsync();
    var errors=proc.StandardError.ReadToEndAsync();
    await proc.WaitForExitAsync();
    Console.Write(await output);
    Console.Error.Write(await errors);
    Require(proc.ExitCode==0,"Live playback failed");
}
