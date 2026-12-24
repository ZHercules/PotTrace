using System.Diagnostics;
using System.IO;
using System.Security.Cryptography;
using System.Text;
using PotTrace.App;
using PotTrace.App.Settings;
using PotTrace.Storage;

if (args is ["--privacy-worker",var nonce]) return PrivacyService.RunWorker(nonce);
var fixture=Path.GetFullPath(args[0]);
var root=Path.Combine(fixture,File.Exists(Path.Combine(fixture,"app","mpv.id"))?"Data":"data");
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
    if (args is [_, "shortcuts"])
    {
        await ShortcutPlayback.Verify(fixture,service,password);
        return 0;
    }
    var folder=Directory.CreateDirectory(Path.Combine(fixture,"私密 目录")).FullName;
    int count=0;
    Require(args.Length>1,"Select a playback scenario");
    foreach (var mode in args.Skip(1).Where(mode=>mode!="records"))
    {
        bool studio=mode is "beauty" or "beautyStopped" or "beautyDenied";
        bool load=mode is "concealLoad" or "concealBusy" or "concealFour" or "concealCustom";
        bool conceal=load || mode is "conceal" or "concealEarly" or "concealPaused" or "concealDual" or "concealLate";
        Require(studio || conceal || mode is "locked" or "idle" or "approve" or "disabled" or "folder" or "deny" or "outside" or "mixed" or "resume" or "soak" or "cycles" or "delayed" or "timeout","Unknown scenario");
        bool active=mode is not ("folder" or "deny" or "outside" or "mixed" or "beautyDenied");
        bool recording=mode is not ("disabled" or "beautyStopped");
        bool recorded=recording && mode is not ("deny" or "beautyDenied" or "concealEarly");
        service.BindCapture((stop,_,encode,prepared)=>ProtectedCapture.Install(root,stop,encode,prepared));
        if (service.Concealed)
        {
            using var resume = service.Unlock(password);
            resume.Resume();
            var store = new SettingsStore(Path.Combine(root,"settings.json"));
            await store.SaveAsync((await store.LoadAsync(default)) with {RecordingPaused=false}, default);
        }
        using (var owner=service.Unlock(password))
            owner.Save(owner.Settings with {
                Active=active,Record=recording,Hidden=mode=="locked",
                Shortcuts=mode=="concealCustom" ? new() { Conceal=new(6,0x78) } : new(),
                Rules=conceal || mode is "approve" or "resume" or "timeout" ? [new(fixture,"Allowed",VisibleFields.Count,IncludePrivacy:true)] : [],
                Directories=active ? [] : [new(folder,Record:mode=="folder",Lock:true)]
            });
        // Leaving non-recording mode retains the pause until the owner resumes.
        if (service.Paused)
        {
            Require(mode is "folder" or "beautyDenied","Unexpected pause");
            using var owner=service.Unlock(password);
            owner.Resume();
        }
        service.Lock();
        service.PrepareNextCapture();
        var parent=mode is "folder" or "deny" or "beautyDenied" ? folder : fixture;
        string media=Path.Combine(parent,mode+"_"+Guid.NewGuid().ToString("N")+".mp4");
        File.Copy(Path.Combine(fixture,mode=="soak"?"long.mp4":load?"load.mp4":mode=="concealDual"?"dual.mp4":studio?"studio.mp4":"a.mp4"),media);
        if (mode=="mixed") File.Copy(media,Path.Combine(folder,Path.GetFileName(media)));
        long duration=await PlayAndWait(fixture,media,mode,writer);
        string? next=null;
        if (mode=="concealDual")
        {
            // No unlock or policy preparation between the two real player launches.
            var before=SealedFiles(root);
            next=Path.Combine(fixture,"next_"+Guid.NewGuid().ToString("N")+".mp4");
            File.Copy(Path.Combine(fixture,"a.mp4"),next);
            await PlayAndWait(fixture,next,"concealedNext",writer);
            Require(before.Length>0 && before.SequenceEqual(SealedFiles(root)),
                "A new movie changed the sealed data while still concealed");
        }
        long pending=Directory.GetFiles(root,"*.sealed",SearchOption.AllDirectories).Sum(f=>new FileInfo(f).Length);
        Require(recorded || conceal ? pending>0 : pending==0,"Unexpected sealed observations");
        Require(!File.Exists(Path.Combine(root,"pottrace.db")),"Legacy database reappeared");
        foreach (string file in Directory.GetFiles(root,"*",SearchOption.AllDirectories))
        {
            byte[] bytes=File.ReadAllBytes(file);
            foreach (var path in new[]{media,next}.OfType<string>())
            {
                string name=Path.GetFileName(path);
                Require(bytes.AsSpan().IndexOf(Encoding.UTF8.GetBytes(name))<0 &&
                    bytes.AsSpan().IndexOf(Encoding.Unicode.GetBytes(name))<0,"Unprotected media name");
            }
        }
        service=PrivacyService.OpenHost(root);
        if (conceal) Require(service.Concealed && service.CaptureStopped,"Concealment did not survive restart");
        var guest=service.Guest();
        if (mode=="approve")
            Require(guest.Count==1 && guest[0] is {Name:"Allowed",Count:1,PlayedMs:null,Last:null,Details:null},
                "Locked publication failed or exceeded its field limit");
        else if(guest.Count!=0)
        {
            using var audit=service.Unlock(password);
            foreach(var entry in audit.History().Where(x=>x.Session.SourcePath==media))
            {
                var session=entry.Session;
                Console.WriteLine($"Unexpected publication: played={session.PlayedMs} stay={session.StayMs} interruptions={session.Interruptions} ended={session.EndReason}");
                Console.WriteLine(string.Join(", ",audit.Details(session.SessionId).Timeline.Take(20)
                    .Select(t=>$"{t.Kind}@{t.PositionMs}+{(t.AtUtc-session.StartedUtc).TotalMilliseconds:F0}ms")));
            }
            throw new InvalidDataException("Unauthorized guest record");
        }
        DateTimeOffset key=default;
        double? latest=null;
        if (conceal)
        {
            key = DateTimeOffset.FromUnixTimeMilliseconds(long.Parse(File.ReadAllText(Path.Combine(fixture,"key-ms.txt"))));
            var vault=PrivacyVault.Open(root);
            using var owner=vault.Unlock(password);
            var audit=vault.PendingObservations(owner);
            Require(audit.Count>0 && audit.Latest.HasValue,"No observations to check");
            latest=(audit.Latest-key)?.TotalMilliseconds;
            Console.WriteLine($"  pending samples={audit.Count} latest-minus-key={latest:F1} ms");
        }
        var watch=Stopwatch.StartNew();
        using var check=service.Unlock(password);
        watch.Stop();
        var history=check.History();
        int expectedRows = load ? (mode=="concealFour" ? 4 : 2) : mode=="concealDual" ? 2 : recorded ? 1 : 0;
        count+=expectedRows;
        Require(history.Count==count,"Unexpected number of private sessions");
        Require(check.Settings.Active==active && check.Settings.Record==recording,"Lost protected settings");
        if (conceal)
        {
            Require(check.Current().Count==0 && service.CaptureStopped && check.PreviewAfterResume().Count==0,
                "An unfinished session was resumed or shared");
            Require(service.Shortcuts.Conceal.Key==(mode=="concealCustom" ? 0x78 : 'P'),"Lost concealment binding");
            var captured = history.Where(x => x.Session.SourcePath==media).ToArray();
            Require(captured.Length==expectedRows && captured.Select(x=>x.Session.InstanceId).Distinct().Count()==expectedRows,
                "Wrong number of players recorded");
            foreach (var row in captured)
            {
                var session = row.Session;
                var details = check.Details(session.SessionId);
                var lag = (session.EndedUtc!.Value-key).TotalMilliseconds;
                Console.WriteLine($"  end-minus-key={lag:F1} ms played={session.PlayedMs} ms segments={details.Segments.Length}");
                Require(row.Grant==null && !row.Automatic && session.IsValid && session.EndReason=="Disconnected" &&
                    session.PlayedMs>10000 && lag is >=-900 and <=0 && details.Segments.Length>0 &&
                    details.Segments.Sum(x=>x.PlayedMs)+session.ShortPlayedMs==session.PlayedMs &&
                    details.Segments.All(x=>x.EndedUtc<=key) && details.Timeline.All(x=>x.AtUtc<=key),
                    "Missing pre-key playback or private data beyond the key boundary");
            }
            Require(latest<=0,"The encrypted inbox contained a post-key observation");
            Console.WriteLine($"{mode} PASS owner={count} guest={guest.Count} sealed={pending} bytes");
            continue;
        }
        if (recorded)
        {
            var row=history.Single(x=>x.Session.SourcePath==media);
            var session=row.Session;
            Require(row.Automatic==(mode=="approve"),"Incorrect publication status");
            Console.WriteLine($"  played={session.PlayedMs} ms stay={session.StayMs} ms ended={session.EndReason} interruptions={session.Interruptions} cause={session.LastInterruption}");
            var details=check.Details(session.SessionId);
            Console.WriteLine("  events "+string.Join(", ",details.Timeline.Take(25).Select(t=>$"#{t.Sequence} {t.Kind}@{t.PositionMs}+{(t.AtUtc-session.StartedUtc).TotalMilliseconds:F0}ms")));
            foreach(var gap in session.Quality?.Breaks ?? [])
                Console.WriteLine($"  {gap.Reason} at {(gap.StartUtc-session.StartedUtc).TotalMilliseconds:F0}ms for {(gap.EndUtc-gap.StartUtc)?.TotalMilliseconds:F0}ms");
            if(mode=="idle")
            {
                Require(session.IsValid && session.StayMs>10000 && session.PlayedMs==0 && session.EndedUtc!=null &&
                    details.Segments.Length==0 && check.Select(new(Review:ReviewReason.Idle)).Ids.Contains(session.SessionId),
                    "An initially paused movie should appear in the idle review without a played interval");
                Console.WriteLine($"idle PASS owner={count} guest=0 sealed={pending} bytes");
                continue;
            }
            var played=mode=="soak" ? session.PlayedMs is >177000 and <181500 : session.PlayedMs is >12000 and <16500;
            Require(session.IsValid && played && session.EndedUtc!=null &&
                session.EndReason is "Completed" or "MediaClosed" or "Stopped","Incomplete playback");
            // One full traversal at 1x. Pause time must not affect the result.
            // The suspend probe pauses the player before suspending its process.
            if (mode != "timeout")
            {
                long error=session.PlayedMs-duration;
                Console.WriteLine($"  player={duration} ms error={error:+0;-0;0} ms");
                Require(Math.Abs(error)<=500,"Playback differs from the player by more than 500 ms");
            }
            if (mode=="resume")
                Require(session.Interruptions==1 && session.Quality?.Breaks is [var interruption] &&
                    (interruption.EndUtc-interruption.StartUtc)?.TotalMilliseconds>=3000 &&
                    session.StayMs<18000,"Suspension was missed or counted as viewing time");
            else if (mode=="timeout") Require(session.Interruptions==1 && session.LastInterruption=="Gap",
                "Long acknowledgement timeout did not interrupt the session");
            else Require(session.Interruptions==0,"Unexpected playback interruption");
            if (mode is "locked" or "delayed") Require(session.StayMs-session.PlayedMs>=1500,"Pause was counted as playing");
            if (mode=="cycles") Require(details.Timeline.Count(t=>t.Kind=="Paused")==12 &&
                details.Timeline.Count(t=>t.Kind=="Resumed")>=12,"Lost pause transitions");
            // Only intervals longer than five seconds have a detailed segment.
            Require(details.Segments.Sum(s=>s.PlayedMs)+session.ShortPlayedMs==session.PlayedMs,
                "Detailed and short intervals do not account for all playback");
            if(mode=="cycles") Require(session.ShortPlayedMs==session.PlayedMs,"Short intervals were merged across pauses");
            else Require(details.Segments.Length>0,"Missing playback segments");
            if(mode is "folder" or "outside" or "mixed" or "approve" or "soak")
            {
                long first=details.Segments.Min(s=>s.StartMs);
                Console.WriteLine($"  first detailed position={first} ms");
                Require(first is >=0 and <=500,"The first detailed segment missed the opening");
            }
        }
        Console.WriteLine($"{mode} PASS   owner={count} guest={guest.Count} sealed={pending} bytes unlock={watch.ElapsedMilliseconds} ms");
    }
    if(args[^1]=="records") RecordPlayback.Verify(fixture,root,password);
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

static string[] SealedFiles(string root) =>
    Directory.GetFiles(root,"*.sealed",SearchOption.AllDirectories).Order()
        .Select(path=>path+":"+Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(path)))).ToArray();

static async Task<long> PlayAndWait(string fixture,string media,string mode,string writer)
{
    long duration;
    try { duration=await Play(fixture,media,mode); }
    finally
    {
        await Task.Delay(500);
        for (int i=0;File.Exists(writer)&&i<150;i++) await Task.Delay(200);
    }
    Require(!File.Exists(writer),"Statistics host is still running");
    return duration;
}

static async Task<long> Play(string fixture,string media,string mode)
{
    var start=new ProcessStartInfo("python") { UseShellExecute=false,CreateNoWindow=true,
        WindowStyle=ProcessWindowStyle.Hidden,RedirectStandardOutput=true,RedirectStandardError=true };
    var driver=File.Exists(Path.Combine(fixture,"app","mpv.id"))?"private_mpv.py":"private_player.py";
    foreach (string arg in new[]{"-u","probes/DirectShowProbe/"+driver,fixture,media,mode})
        start.ArgumentList.Add(arg);
    using var proc=Process.Start(start)!;
    var output=proc.StandardOutput.ReadToEndAsync();
    var errors=proc.StandardError.ReadToEndAsync();
    await proc.WaitForExitAsync();
    string report=await output;
    Console.Write(report);
    Console.Error.Write(await errors);
    Require(proc.ExitCode==0,"Live playback failed");
    const string prefix="duration_ms=";
    string value=report.Split('\n').Single(line=>line.StartsWith(prefix,StringComparison.Ordinal));
    return long.Parse(value.AsSpan(prefix.Length),System.Globalization.CultureInfo.InvariantCulture);
}
