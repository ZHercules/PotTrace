using Microsoft.Data.Sqlite;
using System.Runtime.CompilerServices;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using static PotTrace.Storage.RecordAction;

namespace PotTrace.Storage;

public sealed partial class RecordLibrary
{
    private sealed record UndoTicket(RecordAction Action,string Stamp,Guid Id,long[]? Positions);

    // Owner requests create new libraries but share the current unlocked database.
    // Keep only hashes of outstanding edits, never the selected rows or names.
    private static readonly ConditionalWeakTable<Database,Dictionary<string,(string Proof,long Expires)>> Pending=new();
    internal static void ForgetUndo(Database database) => Pending.Remove(database);
    private static string Proof(RecordEdit edit) =>
        Convert.ToHexString(SHA256.HashData(JsonSerializer.SerializeToUtf8Bytes(edit)));

    internal static bool ValidName(string name) => name.Length is >0 and <=200 && name==name.Trim()
        && !name.Any(char.IsControl) && name.IndexOfAny(['\u2028','\u2029'])<0;

    public RecordChange Edit(RecordEdit edit) => Edit(edit,null);

    internal RecordChange Edit(RecordEdit edit, Action? checkAccess)
    {
        checkAccess?.Invoke();
        db.WriteGate.Wait();
        try
        {
            checkAccess?.Invoke();
            DiskSpace.Require(db.Path);
            using var c=db.Open();
            using var tx=c.BeginTransaction();
            var ids=edit.Ids?.Distinct().ToArray()??[];
            var now=DateTimeOffset.UtcNow.ToUnixTimeSeconds();
            var pending=Pending.GetOrCreateValue(db);
            foreach(var (key,value) in pending)
                if(value.Expires<now) pending.Remove(key);
            string subject=edit.Folder?.ToString()??Convert.ToHexString(SHA256.HashData(
                Encoding.UTF8.GetBytes(edit.MovieKey??"")));
            UndoTicket? undo=null;
            if(edit.Action==Undo)
            {
                if(!pending.TryGetValue(subject,out var ticket) || ticket.Proof!=Proof(edit)) throw Changed();
                undo=Parse<UndoTicket>(edit.Expected??throw Changed());
                if(undo.Action is not (Add or Remove or Favorite or Unfavorite or MoveUp or MoveDown))
                    throw Changed();
                edit=edit with { Action=undo.Action };
            }
            var result=edit.Action switch {
                Favorite or Unfavorite=>SetFavorite(c,tx,edit,undo),
                CreateTag or CreateCollection or Rename or Drop=>ChangeFolder(c,tx,edit),
                Add or Remove or MoveUp or MoveDown=>ChangeMembers(c,tx,edit,ids,undo),
                Keep or Restore=>SetReview(c,tx,edit,ids),
                _=>throw new ArgumentException("Unknown edit")
            };
            DiskSpace.Require(db.Path);
            checkAccess?.Invoke();
            tx.Commit();
            if(result.Changed>0)
            {
                if(undo==null && result.Undo!=null) pending[subject]=(Proof(result.Undo),now+30);
                else if(undo!=null || edit.Action is Rename or Drop) pending.Remove(subject);
            }
            return undo==null ? result : result with { Undo=null };
        }
        finally { db.WriteGate.Release(); }
    }

    private static InvalidOperationException Changed()=>new("The selected records changed");
    private static RecordEdit Inverse(RecordAction action,string stamp,Guid[]? ids=null,Guid? folder=null,
        string? movie=null,long[]? positions=null) =>
        new(Undo,ids,folder,MovieKey:movie,Expected:JsonSerializer.Serialize(
            new UndoTicket(action,stamp,Guid.NewGuid(),positions)));

    private static RecordChange SetFavorite(SqliteConnection c,SqliteTransaction tx,RecordEdit edit,UndoTicket? undo)
    {
        var key=edit.MovieKey??throw new ArgumentException("Choose a movie");
        using var query=Database.Command(c,tx,"""
            SELECT m.DisplayName,m.PrimaryId,sg.SourceId,f.GroupId FROM LibraryMovie m
            JOIN SourceGroup sg ON sg.GroupId=m.GroupId LEFT JOIN RecordFavorite f ON f.GroupId=m.GroupId
            WHERE m.GroupId=$key AND EXISTS(SELECT 1 FROM Session s WHERE s.SourceId=sg.SourceId AND s.Valid=1)
            ORDER BY sg.SourceId
            """,("$key",key));
        string Stamp()
        {
            using var rows=query.ExecuteReader();
            var text=new StringBuilder();
            while(rows.Read())
                text.Append(rows.GetString(0)).Append('\0').Append(rows.GetString(1)).Append(rows.GetString(2)).Append(rows.IsDBNull(3));
            if(text.Length==0) throw Changed();
            return Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(text.ToString())));
        }
        var stamp=Stamp();
        if(undo!=null && undo.Stamp!=stamp) throw Changed();
        bool add=edit.Action==Favorite;
        using var cmd=Database.Command(c,tx,add ? "INSERT OR IGNORE INTO RecordFavorite VALUES($key)"
            : "DELETE FROM RecordFavorite WHERE GroupId=$key",("$key",key));
        if(cmd.ExecuteNonQuery()==0) return new(0);
        return new(1,Inverse(add?Unfavorite:Favorite,Stamp(),movie:key));
    }

    private static RecordChange ChangeFolder(SqliteConnection c,SqliteTransaction tx,RecordEdit edit)
    {
        bool collection=edit.Action==CreateCollection;
        if(edit.Action is Rename or Drop)
        {
            using var current=Database.Command(c,tx,"SELECT IsCollection FROM RecordFolder WHERE Id=$id AND ($expected IS NULL OR Revision=$expected)",
                ("$id",edit.Folder?.ToString()),("$expected",edit.Expected));
            collection=Convert.ToBoolean(current.ExecuteScalar()??throw Changed());
            if(edit.Action==Drop)
            {
                using var drop=Database.Command(c,tx,"DELETE FROM RecordFolder WHERE Id=$id",("$id",edit.Folder.ToString()));
                return new(drop.ExecuteNonQuery());
            }
        }
        var name=edit.Name?.Trim()??"";
        if(!ValidName(name)) throw new ArgumentException("Choose a single-line name of 1 to 200 characters");
        var normalized=name.ToUpperInvariant();
        using var duplicate=Database.Command(c,tx,"SELECT Id FROM RecordFolder WHERE IsCollection=$type AND NameKey=$name",
            ("$type",collection),("$name",normalized));
        if(duplicate.ExecuteScalar() is string found && (edit.Action!=Rename || found!=edit.Folder.ToString()))
            return new(0,Folder:Guid.Parse(found));
        var id=edit.Action==Rename ? edit.Folder!.Value : Guid.NewGuid();
        using var cmd=Database.Command(c,tx,edit.Action==Rename ?
            "UPDATE RecordFolder SET Name=$name,NameKey=$normalized,Revision=$stamp WHERE Id=$id AND Name<>$name" :
            "INSERT INTO RecordFolder VALUES($id,$name,$normalized,$type,$stamp)",
            ("$id",id.ToString()),("$name",name),("$normalized",normalized),("$type",collection),("$stamp",Guid.NewGuid().ToString()));
        return new(cmd.ExecuteNonQuery(),Folder:id);
    }

    private static RecordChange ChangeMembers(SqliteConnection c,SqliteTransaction tx,RecordEdit edit,Guid[] ids,UndoTicket? undo)
    {
        var folder=edit.Folder?.ToString()??throw new ArgumentException("Choose a folder");
        using var check=Database.Command(c,tx,"SELECT IsCollection,Revision FROM RecordFolder WHERE Id=$folder",("$folder",folder));
        bool collection;
        using(var row=check.ExecuteReader())
        {
            if(!row.Read() || (undo!=null && undo.Stamp!=row.GetString(1))) throw Changed();
            collection=row.GetBoolean(0);
        }
        var selected=JsonSerializer.Serialize(ids);
        using var eligible=Database.Command(c,tx,$"""
            SELECT count(*) FROM json_each($ids) j CROSS JOIN Session s ON s.Id=j.value
            WHERE s.Valid=1 AND {Ended}
            """,("$ids",selected));
        if(ids.Length==0 || Convert.ToInt32(eligible.ExecuteScalar())!=ids.Length) throw Changed();
        var stamp=Guid.NewGuid().ToString();
        RecordEdit inverse;
        int changed;
        if(edit.Action is MoveUp or MoveDown)
        {
            if(!collection || ids.Length!=1) throw new ArgumentException("Select one list entry");
            bool up=edit.Action==MoveUp;
            using var neighbor=Database.Command(c,tx,$"""
                SELECT a.Position,b.Position FROM RecordMember a JOIN RecordMember b ON b.FolderId=a.FolderId
                WHERE a.FolderId=$folder AND a.SessionId=$id AND b.Position {(up?"<":">")} a.Position
                ORDER BY b.Position {(up?"DESC":"ASC")} LIMIT 1
                """,("$folder",folder),("$id",ids[0].ToString()));
            long a,b;
            using(var row=neighbor.ExecuteReader())
            {
                if(!row.Read()) return new(0);
                a=row.GetInt64(0); b=row.GetInt64(1);
            }
            using var swap=Database.Command(c,tx,"""
                UPDATE RecordMember SET Position=0 WHERE FolderId=$folder AND Position=$a;
                UPDATE RecordMember SET Position=$a WHERE FolderId=$folder AND Position=$b;
                UPDATE RecordMember SET Position=$b WHERE FolderId=$folder AND Position=0;
                """,("$folder",folder),("$a",a),("$b",b));
            swap.ExecuteNonQuery();
            changed=1;
            inverse=Inverse(up?MoveDown:MoveUp,stamp,ids,edit.Folder);
        }
        else
        {
            var diff=new List<Guid>();
            var positions=new List<long>();
            bool add=edit.Action==Add;
            bool restore=add && undo!=null;
            if(restore && (undo!.Positions?.Length!=ids.Length || undo.Positions.Any(p=>p<=0))) throw Changed();
            var values=restore ? "json_extract(j.value,'$.id'),json_extract(j.value,'$.position')"
                : "j.value,j.key+1+(SELECT coalesce(max(Position),0) FROM RecordMember WHERE FolderId=$folder)";
            if(restore)
                selected=JsonSerializer.Serialize(ids.Zip(undo!.Positions!,(id,position)=>new {id,position}));
            var sql=add ? $"""
                INSERT INTO RecordMember(FolderId,SessionId,Position)
                SELECT $folder,{values} FROM json_each($ids) j WHERE true
                ON CONFLICT (FolderId,SessionId) DO NOTHING RETURNING SessionId,Position
                """ : """
                DELETE FROM RecordMember WHERE FolderId=$folder AND SessionId IN (SELECT value FROM json_each($ids))
                RETURNING SessionId,Position
                """;
            using var change=Database.Command(c,tx,sql,("$folder",folder),("$ids",selected));
            using(var rows=change.ExecuteReader())
                while(rows.Read())
                {
                    diff.Add(rows.GetGuid(0));
                    if(!add) positions.Add(rows.GetInt64(1));
                }
            changed=diff.Count;
            if(undo!=null && changed!=ids.Length) throw Changed();
            if(changed==0) return new(0);
            inverse=Inverse(add?Remove:Add,stamp,diff.ToArray(),edit.Folder,positions:add?null:positions.ToArray());
        }
        using var version=Database.Command(c,tx,"UPDATE RecordFolder SET Revision=$stamp WHERE Id=$folder",
            ("$folder",folder),("$stamp",stamp));
        version.ExecuteNonQuery();
        return new(changed,inverse,edit.Folder);
    }
}
