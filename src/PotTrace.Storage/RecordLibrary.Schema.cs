using Microsoft.Data.Sqlite;

namespace PotTrace.Storage;

public sealed partial class RecordLibrary
{
    // An additive extension to the v2 history schema, never installed in public projections.
    internal static readonly string[] Tables = ["RecordFolder","RecordMember","RecordFavorite","RecordReview"];

    internal static void Install(SqliteConnection c, SqliteTransaction? tx = null, bool restoring = false)
    {
        using var cmd=Database.Command(c,tx,"""
            CREATE TABLE IF NOT EXISTS RecordFolder(
                Id TEXT PRIMARY KEY NOT NULL, Name TEXT NOT NULL, NameKey TEXT NOT NULL,
                IsCollection INTEGER NOT NULL CHECK(IsCollection IN (0,1)), Revision TEXT NOT NULL,
                UNIQUE(IsCollection,NameKey));
            CREATE TABLE IF NOT EXISTS RecordMember(
                FolderId TEXT NOT NULL REFERENCES RecordFolder(Id) ON DELETE CASCADE,
                SessionId TEXT NOT NULL REFERENCES Session(Id) ON DELETE CASCADE,
                Position INTEGER NOT NULL CHECK(Position>=0),
                PRIMARY KEY(FolderId,SessionId), UNIQUE(FolderId,Position));
            CREATE INDEX IF NOT EXISTS IX_RecordMember_Session ON RecordMember(SessionId,FolderId);
            CREATE TABLE IF NOT EXISTS RecordFavorite(
                GroupId TEXT PRIMARY KEY NOT NULL REFERENCES LibraryGroup(GroupId) ON DELETE CASCADE);
            CREATE TABLE IF NOT EXISTS RecordReview(
                A TEXT NOT NULL REFERENCES Session(Id) ON DELETE CASCADE, Reason INTEGER NOT NULL,
                B TEXT NOT NULL REFERENCES Session(Id) ON DELETE CASCADE, Evidence TEXT NOT NULL,
                PRIMARY KEY(A,Reason,B));
            CREATE INDEX IF NOT EXISTS IX_RecordReview_B ON RecordReview(B);
            CREATE INDEX IF NOT EXISTS IX_RecordPage ON Session(StartedUtc DESC,Id,PlayedMs,SourceId,OpenedDate)
                WHERE Valid=1;
            -- Cover the movie aggregate and retain the source/date prefix for
            -- filtered session counts. Build before retiring the older indexes.
            CREATE INDEX IF NOT EXISTS IX_RecordSourceTotals
                ON Session(SourceId,OpenedDate,PlayedMs,StartedUtc) WHERE Valid=1;
            DROP INDEX IF EXISTS IX_RecordBySource;
            DROP INDEX IF EXISTS IX_OwnerSummary;
            CREATE INDEX IF NOT EXISTS IX_RecordActive ON Session(Id)
                WHERE Valid=1 AND (CASE WHEN json_valid(Payload) THEN json_extract(Payload,'$.EndedUtc') END) IS NULL;
            CREATE TRIGGER IF NOT EXISTS RecordFolderChanged BEFORE DELETE ON Session WHEN OLD.Valid=1
            BEGIN
                UPDATE RecordFolder SET Revision=lower(hex(randomblob(16)))
                WHERE Id IN (SELECT FolderId FROM RecordMember WHERE SessionId=OLD.Id);
            END;
            CREATE TRIGGER IF NOT EXISTS RecordLastWatch AFTER DELETE ON Session WHEN OLD.Valid=1
            BEGIN
                DELETE FROM RecordFavorite WHERE GroupId IN (
                    SELECT GroupId FROM SourceGroup WHERE SourceId=OLD.SourceId
                    UNION SELECT PreviousGroup FROM SourceHistory WHERE SourceId=OLD.SourceId)
                AND NOT EXISTS(SELECT 1 FROM SourceGroup sg JOIN Session s ON s.SourceId=sg.SourceId
                    WHERE sg.GroupId=RecordFavorite.GroupId AND s.Valid=1)
                AND NOT EXISTS(SELECT 1 FROM SourceHistory h JOIN Session s ON s.SourceId=h.SourceId
                    WHERE h.PreviousGroup=RecordFavorite.GroupId AND s.Valid=1);
            END;
            """);
        cmd.ExecuteNonQuery();
        InstallMovieTotals(c,tx,restoring);
        // Unfiltered session totals use the same source rollup as the movie list.
        using var retire=Database.Command(c,tx,"DROP INDEX IF EXISTS IX_RecordTotal");
        retire.ExecuteNonQuery();
    }

    internal static bool HasTables(SqliteConnection c)
    {
        using var check=Database.Command(c,null,"""
            SELECT count(*) FROM sqlite_master WHERE type='table'
                AND name IN ('RecordFolder','RecordMember','RecordFavorite','RecordReview')
            """);
        int count=Convert.ToInt32(check.ExecuteScalar());
        if(count!=0 && count!=Tables.Length) throw new InvalidDataException("Incomplete record metadata");
        return count!=0;
    }

    internal static void CleanupAfterDelete(SqliteConnection c, SqliteTransaction tx)
    {
        // Earlier installations can have dormant favorites for a temporarily merged group.
        using var clean=Database.Command(c,tx,"""
            DELETE FROM RecordFavorite WHERE NOT EXISTS(
                SELECT 1 FROM SourceGroup sg JOIN Session s ON s.SourceId=sg.SourceId
                WHERE sg.GroupId=RecordFavorite.GroupId AND s.Valid=1)
            AND NOT EXISTS(SELECT 1 FROM SourceHistory h JOIN Session s ON s.SourceId=h.SourceId
                WHERE h.PreviousGroup=RecordFavorite.GroupId AND s.Valid=1)
            """);
        clean.ExecuteNonQuery();
    }
}
