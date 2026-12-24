namespace PotTrace.Storage;

public sealed partial class PrivacyAccess : IRecordLibrary
{
    public string[] Favorites() => Worker != null
        ? Remote<string[]>(Operation.Favorites)
        : service.Records(this,library=>library.Favorites());

    public RecordPage Read(RecordFilter filter) => Worker != null
        ? Remote<RecordPage>(Operation.RecordPage,filter)
        : service.Records(this, library => library.Read(filter));

    public RecordScope Select(RecordFilter filter) => Worker != null
        ? Remote<RecordScope>(Operation.RecordSelect,filter)
        : service.Records(this, library => library.Select(filter));

    public RecordChange Edit(RecordEdit edit) => Worker != null
        ? Remote<RecordChange>(Operation.RecordEdit,edit)
        : service.Records(this, library => library.Edit(edit,()=>ObjectDisposedException.ThrowIf(Revoked,this)));

    public RecordRemoval ReviewDelete(Guid[] ids,RecordFilter? filter=null) => ReadRemoval(new(ids,filter));

    internal RecordRemoval ReadRemoval(RemovalRequest request) => Worker != null
        ? Remote<RecordRemoval>(Operation.ReviewDelete,request)
        : service.ReviewDelete(this,request);

    public RemovalResult DeleteReviewed(RecordRemoval review) => Worker != null
        ? Remote<RemovalResult>(Operation.DeleteReviewed,review)
        : service.DeleteReviewed(this,review);

    // The instance, open and session must all still match. A completed or
    // switched playback must be reviewed again as an archived record.
    public RecordRemoval ReviewPlaying(Guid instance, Guid epoch, Guid session) =>
        service.ReviewPlaying(this,instance,epoch,session);

    public RemovalResult DeletePlaying(Guid instance, Guid epoch, RecordRemoval review) =>
        service.DeletePlaying(this,instance,epoch,review);
}

public sealed partial class PrivacyService
{
    internal T Records<T>(PrivacyAccess lease,Func<RecordLibrary,T> action) =>
        Use(lease,_=>action(new(lease.Owner.Database,policy.Revision)),true);

    internal RecordRemoval ReviewDelete(PrivacyAccess lease,RemovalRequest request) =>
        Use(lease,_=>RecordDeletion.Review(lease.Owner.Database,request.Ids,request.Playing,policy.Revision,request.Filter),true);

    internal RecordRemoval ReviewPlaying(PrivacyAccess lease,Guid instance,Guid epoch,Guid session) => Live(lease,()=>
    {
        if (!current.TryGetValue(instance,out var live) || live.Now.Waiting || live.Now.Session.MediaEpoch!=epoch ||
            live.Now.Session.SessionId!=session || !live.Now.Session.IsValid)
            throw new InvalidOperationException("Playback changed");
        var review=lease.ReadRemoval(new([session],null,true));
        // A live privacy override stays on the host until this playback ends.
        return review with { Stamp=$"{review.Stamp}/{live.Private}/{live.Now.MayPublish}" };
    });

    internal RemovalResult DeletePlaying(PrivacyAccess lease,Guid instance,Guid epoch,RecordRemoval review) => Live(lease,()=>
    {
        var session=review.Ids.Single();
        RecordDeletion.Validate(ReviewPlaying(lease,instance,epoch,session),review);
        try
        {
            Delete(lease,session);
            return RemovalResult.Deleted;
        }
        // Restrict durably blocks this opening before asking the worker to
        // remove its history. A failed deletion must never undo that block.
        catch when (deleted.TryGetValue(instance,out var stopped) && stopped==epoch)
        {
            return RemovalResult.StoppedOnly;
        }
    });

    internal RemovalResult DeleteReviewed(PrivacyAccess lease,RecordRemoval review) =>
        Use(lease,archive=>
        {
            var db=lease.Owner.Database;
            var checkedRows=RecordDeletion.Review(db,review.Ids,false,policy.Revision,review.Filter);
            RecordDeletion.Validate(checkedRows,review);
            var removed=WithdrawForDeletion(lease,archive,checkedRows.Ids.ToHashSet());
            try
            {
                ObjectDisposedException.ThrowIf(lease.Revoked,lease);
                using var c=db.Open();
                using var tx=c.BeginTransaction();
                RecordDeletion.Remove(c,tx,checkedRows.Ids,true,default);
                ObjectDisposedException.ThrowIf(lease.Revoked,lease);
                tx.Commit();
                return RemovalResult.Deleted;
            }
            catch when (removed) { return RemovalResult.WithdrawnOnly; }
        },true);
}

public sealed partial class HistoryRepository
{
    public void ExportRecords(Guid[] selected,string path,bool csv,bool english,CancellationToken ct)
    {
        if (selected.Length==0) throw new ArgumentException("No rows selected");
        path=Path.GetFullPath(path);
        if (string.Equals(Path.GetFullPath(database.Path),path,StringComparison.OrdinalIgnoreCase))
            throw new ArgumentException("Export must use a different file");
        void Check(long bytes)
        {
            ct.ThrowIfCancellationRequested();
            DiskSpace.Require(database.Path);
            DiskSpace.Require(path,bytes);
            ct.ThrowIfCancellationRequested();
        }
        Check(0);
        using var pages=ExportBatches(selected,csv).GetEnumerator();
        using var stage=new PrivacyAccess.ExportStage(path,Check);
        PrivacyAccess.WriteExport(stage,new(path,csv,english,selected),[],ct.ThrowIfCancellationRequested,
            null,_=>pages.MoveNext()?pages.Current:new(0,null));
        stage.Finish(file=>{ Check(0);File.Move(file,path,true); });
    }
}
