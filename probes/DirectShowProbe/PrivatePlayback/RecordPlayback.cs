using PotTrace.Storage;
using System.IO;
using System.Text;
using System.Text.Json;

// Exercise only real sessions collected by the current run. The parent probe
// has required a fresh installation and all its player processes have exited.
internal static class RecordPlayback
{
    internal static void Verify(string fixture,string root,string password)
    {
        static void Check(bool ok,string reason)
        {
            if(!ok) throw new InvalidDataException(reason);
        }
        var host=PrivacyService.OpenHost(root);
        using var owner=host.Unlock(password);
        var page=owner.Read(new(Ended:true));
        Check(page.Total>=2 && page.Total==page.Rows.Length && page.Total==page.Eligible,"Unexpected sample size");
        var chosen=page.Rows.Single(x=>x.Automatic);
        var other=page.Rows.First(x=>x.Grant==null);
        Guid a=chosen.Session.SessionId,b=other.Session.SessionId;
        var ids=new[]{a,b};
        var query=new RecordFilter(MovieKey:chosen.MovieKey, SourceId:chosen.Session.SourceId,
            Source:Path.GetFileName(chosen.Session.SourcePath),MinPlayedMs:10_000,MaxPlayedMs:16_000,
            Mode:chosen.Session.Mode,Ended:true,Interrupted:false);
        Check(owner.Select(query).Ids.SequenceEqual([a]),"Filters");
        Check(owner.Details(a).Segments.Length>0,"Details");
        var before=host.Guest().Single();
        Check(before.Name=="Allowed" && before.Count==1 && before.Details==null,"Initial authorization");
        Console.WriteLine($"PASS records filters, details, playback totals ({page.Total} sessions)");
        var marker="fixture-"+Guid.NewGuid().ToString("N");
        var tag=owner.Edit(new(RecordAction.CreateTag,Name:marker)).Folder!.Value;
        var list=owner.Edit(new(RecordAction.CreateCollection,Name:marker)).Folder!.Value;
        owner.Edit(new(RecordAction.Favorite,MovieKey:chosen.MovieKey));
        owner.Edit(new(RecordAction.Add,ids,tag));
        owner.Edit(new(RecordAction.Add,ids,list));
        Check(owner.Read(new(Favorites:true,Tags:[tag],Collection:list)).Rows.Single().Session.SessionId==a,"Intersection");
        var order=new RecordFilter(Collection:list,Sort:"Order",Descending:false);
        var first=owner.Select(order).Ids;
        Check(first.Length==2,"List size");
        owner.Edit(new(RecordAction.MoveUp,[first[1]],list));
        Check(owner.Select(order).Ids.SequenceEqual(first.Reverse()),"List order");
        var undo=owner.Edit(new(RecordAction.Remove,[a],tag)).Undo!;
        Check(owner.Read(new(Tags:[tag])).Total==1,"Remove");
        owner.Edit(undo);
        Check(owner.Read(new(Tags:[tag])).Total==2,"Undo");
        Check(host.Guest().Single()==before,"Organization changed public history");
        Console.WriteLine("PASS records favorite, tag, list, order, undo and guest isolation");
        var review=new RecordFilter(Review:ReviewReason.Short,ShortSeconds:60);
        Check(owner.Select(review).Ids.Contains(a),"Short play");
        foreach (var (reason,match) in new (ReviewReason,Func<RecordRow,bool>)[] {
            (ReviewReason.Idle,r=>r.Session.PlayedMs==0),
            (ReviewReason.Interrupted,r=>r.Session.Interruptions>0) })
        {
            var expected=page.Rows.Where(match).Select(r=>r.Session.SessionId).Order();
            Check(owner.Select(new(Review:reason)).Ids.Order().SequenceEqual(expected),"Wrong review group: "+reason);
        }
        owner.Edit(new(RecordAction.Keep,[a],Reason:ReviewReason.Short));
        Check(!owner.Select(review).Ids.Contains(a) && owner.Select(new(Review:ReviewReason.Reviewed)).Ids.Contains(a),
            "Dismiss reminder");
        owner.Edit(new(RecordAction.Restore,[a],Reason:ReviewReason.Short));
        Check(owner.Select(review).Ids.Contains(a),"Restore reminder");
        Check(owner.Read(new(Review:ReviewReason.Duplicate)).Total==0,"Distinct player instances are not duplicates");
        Console.WriteLine("PASS records review reasons, dismiss, restore and distinct player identity");
        foreach(bool csv in new[]{false,true})
        {
            var path=Path.Combine(fixture,csv?"selected.csv":"selected.json");
            try
            {
                owner.ExportHistory(new(path,csv,true,ids));
                var text=File.ReadAllText(path);
                Check(!text.Contains(marker),"Organizing metadata in export");
                if(csv) Check(text.Split('\n',StringSplitOptions.RemoveEmptyEntries).Length==3,"CSV selection");
                else
                {
                    using var doc=JsonDocument.Parse(text);
                    var exported=doc.RootElement.GetProperty("Sessions").EnumerateArray().Select(x=>x.GetProperty("SessionId").GetGuid());
                    Check(ids.Order().SequenceEqual(exported.Order()),"JSON selection");
                }
            }
            finally {File.Delete(path);}
        }
        Check(owner.Read(new()).PlayedMs==page.PlayedMs,"Changed total");
        var draft=owner.PreviewGrants(new([a],GrantAction.Transfer));
        Check(draft.Changed==1 && host.Guest().Single()==before,"Preview changed public history");
        owner.ApplyGrants(draft.Token);
        var revoke=owner.PreviewGrants(new([a],GrantAction.MakePrivate));
        Check(revoke.Withdrawn==1 && revoke.After.Length==0,"Withdrawal preview");
        owner.ApplyGrants(revoke.Token);
        Check(host.Guest().Count==0,"Withdrawal");
        Check(owner.PreviewGrants(new(ids,GrantAction.Add,"Reviewed",VisibleFields.Count)).SkippedPrivate>=1,"Private auto-selection");
        Console.WriteLine("PASS records selected CSV/JSON, preview, transfer, withdrawal and explicit privacy");
        host.Lock();
        Check(owner.Revoked && host.Guest().Count==0,"Lock");
        using var again=host.Unlock(password);
        Check(again.Read(new(Tags:[tag],Collection:list)).Total==2,"Organization lost after lock");
        var removal=again.ReviewDelete([a],new(Ended:true));
        Check(removal.Tagged==1 && removal.Collections[marker]==1,"Deletion preview");
        again.Edit(new(RecordAction.Rename,Folder:list,Name:marker+"2"));
        try {again.DeleteReviewed(removal);throw new InvalidDataException("Stale review accepted");}
        catch(InvalidOperationException) {}
        Check(again.DeleteReviewed(again.ReviewDelete([a],new(Ended:true)))==RemovalResult.Deleted,"Deletion");
        var remaining=again.Read(new());
        Check(remaining.Total==page.Total-1 && remaining.PlayedMs==page.PlayedMs-chosen.Session.PlayedMs &&
            again.Select(new(Collection:list)).Ids.SequenceEqual([b]) && File.Exists(chosen.Session.SourcePath),"Deletion scope");
        Check(host.Guest().Count==0 && !File.Exists(Path.Combine(root,"pottrace.db")),"Plain database");
        foreach(var path in Directory.EnumerateFiles(root,"*",SearchOption.AllDirectories))
        {
            var data=File.ReadAllBytes(path);
            Check(data.AsSpan().IndexOf(Encoding.UTF8.GetBytes(marker))<0 &&
                data.AsSpan().IndexOf(Encoding.Unicode.GetBytes(marker))<0,"Plaintext metadata");
        }
        Console.WriteLine("PASS records lock, persistence, stale confirmation, exact deletion and encrypted metadata");
    }
}
