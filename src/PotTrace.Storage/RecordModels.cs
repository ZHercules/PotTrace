using PotTrace.Core;

namespace PotTrace.Storage;

public enum ReviewReason { None, Short, Idle, Interrupted, Duplicate, All, Reviewed }
public enum RecordVisibility { All, Private, Granted, Automatic }
public sealed record RecordFilter(
    string? Search=null, string? Source=null, string? MovieKey=null, Guid? SourceId=null,
    DateOnly? From=null, DateOnly? To=null, long? MinPlayedMs=null, long? MaxPlayedMs=null,
    long? MinStayMs=null, long? MaxStayMs=null, CaptureMode? Mode=null, bool? Ended=null,
    bool? Interrupted=null, bool Favorites=false, Guid[]? Tags=null, bool RequireAll=false,
    Guid? Collection=null, RecordVisibility Visibility=RecordVisibility.All,
    ReviewReason Review=ReviewReason.None, int ShortSeconds=60,
    string Sort="Started", bool Descending=true, int Offset=0, Guid[]? Selected=null);

public sealed record RecordRow(SessionRecord Session, string MovieKey, string Name, bool Favorite,
    Guid[] Tags, Guid[] Collections, ReviewReason[] Reasons, Guid[] Duplicates,
    PrivacyGrant? Grant=null, bool ExplicitPrivate=false, bool Automatic=false, Guid[]? Parallel=null);
public sealed record RecordFolder(Guid Id, string Name, bool IsCollection, int Count, string? Revision=null);
public sealed record RecordPage(RecordRow[] Rows, int Total, long PlayedMs, int Eligible,
    RecordFolder[] Folders, Dictionary<ReviewReason,int>? Counts=null);
public sealed record RecordScope(Guid[] Ids, long PlayedMs);

public enum RecordAction
{
    Favorite, Unfavorite, CreateTag, CreateCollection, Rename, Drop,
    Add, Remove, MoveUp, MoveDown, Keep, Restore, Undo
}
public sealed record RecordEdit(RecordAction Action, Guid[]? Ids=null, Guid? Folder=null,
    string? Name=null, string? MovieKey=null, ReviewReason Reason=ReviewReason.None,
    int ShortSeconds=60, Guid? Other=null, string? Expected=null);
public sealed record RecordChange(int Changed, RecordEdit? Undo=null, Guid? Folder=null);

public interface IRecordLibrary
{
    RecordPage Read(RecordFilter filter);
    RecordScope Select(RecordFilter filter);
    RecordChange Edit(RecordEdit edit);
}

public enum RecordCommand { Details, Delete, Export, Visibility }
