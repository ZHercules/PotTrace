using Microsoft.Data.Sqlite;

namespace PotTrace.Storage;

public sealed partial class RecordLibrary
{
    // Derived entirely from Session. Source membership and names are always
    // resolved at read time, so a merge or rename cannot invalidate the totals.
    internal static bool HasMovieTotals(SqliteConnection c, SqliteTransaction? tx=null)
    {
        using var check=Database.Command(c,tx,"""
            SELECT count(*) FROM sqlite_master WHERE (type='table' AND name='MovieSourceTotal')
                OR (type='trigger' AND tbl_name='Session' AND name IN
                    ('MovieWatchAdded','MovieWatchRemoved','MovieWatchMoved','MovieWatchProgress'))
            """);
        return check.ExecuteScalar() is 5L;
    }

    private static void InstallMovieTotals(SqliteConnection c,SqliteTransaction? tx,bool restoring)
    {
        if(!restoring && HasMovieTotals(c,tx)) return;
        using var own=tx==null ? c.BeginTransaction() : null;
        tx??=own;
        // Restore only the facts from a backup. Rebuild this derived table, as
        // well as its triggers, atomically on the staged copy or on first upgrade.
        const string add="""
            INSERT INTO MovieSourceTotal
            SELECT NEW.SourceId,1,NEW.PlayedMs,NEW.StartedUtc,NEW.OpenedDate WHERE NEW.Valid=1
            ON CONFLICT(SourceId) DO UPDATE SET
                Opens=Opens+1, PlayedMs=PlayedMs+NEW.PlayedMs,
                OpenedDate=CASE WHEN NEW.StartedUtc>StartedUtc THEN NEW.OpenedDate
                    WHEN NEW.StartedUtc=StartedUtc THEN min(OpenedDate,NEW.OpenedDate)
                    ELSE OpenedDate END,
                StartedUtc=max(StartedUtc,NEW.StartedUtc);
            """;
        const string remove="""
            DELETE FROM MovieSourceTotal WHERE OLD.Valid=1 AND SourceId=OLD.SourceId AND Opens=1;
            UPDATE MovieSourceTotal SET Opens=Opens-1,PlayedMs=PlayedMs-OLD.PlayedMs
                WHERE OLD.Valid=1 AND SourceId=OLD.SourceId;
            UPDATE MovieSourceTotal SET (StartedUtc,OpenedDate)=(
                SELECT max(StartedUtc),OpenedDate FROM Session WHERE Valid=1 AND SourceId=OLD.SourceId)
                WHERE OLD.Valid=1 AND SourceId=OLD.SourceId AND StartedUtc=OLD.StartedUtc;
            """;
        const string moved="""
            (OLD.Valid<>NEW.Valid OR OLD.SourceId<>NEW.SourceId OR OLD.StartedUtc<>NEW.StartedUtc
                OR OLD.OpenedDate<>NEW.OpenedDate)
            """;
        using var install=Database.Command(c,tx,$"""
            DROP TRIGGER IF EXISTS MovieWatchAdded;
            DROP TRIGGER IF EXISTS MovieWatchRemoved;
            DROP TRIGGER IF EXISTS MovieWatchMoved;
            DROP TRIGGER IF EXISTS MovieWatchProgress;
            DROP TABLE IF EXISTS MovieSourceTotal;
            CREATE TABLE MovieSourceTotal(
                SourceId TEXT PRIMARY KEY, Opens INTEGER NOT NULL, PlayedMs INTEGER NOT NULL,
                StartedUtc TEXT NOT NULL, OpenedDate TEXT NOT NULL) WITHOUT ROWID;
            INSERT INTO MovieSourceTotal
                SELECT SourceId,count(*),sum(PlayedMs),max(StartedUtc),OpenedDate
                FROM Session WHERE Valid=1 GROUP BY SourceId;
            CREATE TRIGGER MovieWatchAdded AFTER INSERT ON Session WHEN NEW.Valid=1
            BEGIN
                {add}
            END;
            CREATE TRIGGER MovieWatchRemoved AFTER DELETE ON Session WHEN OLD.Valid=1
            BEGIN
                {remove}
            END;
            CREATE TRIGGER MovieWatchMoved AFTER UPDATE OF Valid,SourceId,StartedUtc,OpenedDate ON Session
                WHEN {moved}
            BEGIN
                {remove}
                {add}
            END;
            CREATE TRIGGER MovieWatchProgress AFTER UPDATE OF PlayedMs ON Session
                WHEN NEW.Valid=1 AND NEW.PlayedMs<>OLD.PlayedMs AND NOT {moved}
            BEGIN
                UPDATE MovieSourceTotal SET PlayedMs=PlayedMs-OLD.PlayedMs+NEW.PlayedMs
                    WHERE SourceId=NEW.SourceId;
            END;
            """);
        install.ExecuteNonQuery();
        own?.Commit();
    }
}
