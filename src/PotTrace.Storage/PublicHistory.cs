using Microsoft.Data.Sqlite;
using System.Security.Cryptography;
using System.Text.Json;
using PotTrace.Core;

namespace PotTrace.Storage;

// A projection can be created only from an approved grant. This type has no
// path, private identifier, raw start time or serialized observation field.
internal static class PublicHistory
{
    internal static PrivacyMovie Project(SessionRecord session, PrivacyGrant grant, IEnumerable<SegmentRecord> segments)
    {
        if (grant.SessionId != session.SessionId || !session.IsValid || session.EndedUtc == null)
            throw new InvalidOperationException("Incomplete session");
        PrivacyPolicy.CheckFields(grant.Alias, grant.Fields);
        var key = grant.PublicId.ToString("N");
        DateTime? day = grant.Fields.HasFlag(VisibleFields.Date) ?
            TimeZoneInfo.ConvertTime(session.StartedUtc, TimeZoneInfo.FindSystemTimeZoneById(session.TimeZoneId)).Date : null;
        PrivacyPlayback[]? details = null;
        if (grant.Fields.HasFlag(VisibleFields.Details))
        {
            var heat = HeatmapBuilder.Build(segments.Where(s=>s.SessionId == session.SessionId));
            details = [new(session.PlayedMs,day,heat.Select(h=>new PrivacyInterval(h.StartMs,h.EndMs,h.Count)).ToArray())];
        }
        return new PrivacyMovie(key, grant.Alias.Length > 0 ? grant.Alias : "· " + key[..12],
            grant.Fields.HasFlag(VisibleFields.Count) ? 1 : null,
            grant.Fields.HasFlag(VisibleFields.Played) ? session.PlayedMs : null,
            day) { Details=details };
    }

    private static PrivacyMovie Combine(PrivacyMovie existing, PrivacyMovie next) =>
        existing with {
            Count = checked(existing.Count + next.Count),
            PlayedMs = checked(existing.PlayedMs + next.PlayedMs),
            Details = existing.Details == null || next.Details == null ? null :
                existing.Details.Concat(next.Details)
                    .Select(d=>existing.Last==null || next.Last==null ? d with {Day=null} : d)
                    .OrderByDescending(d=>d.Day).ThenBy(d=>d.PlayedMs).ToArray(),
            Last = existing.Last is null || next.Last is null ? null :
                existing.Last > next.Last ? existing.Last : next.Last
        };

    internal static PrivacyMovie[] Summarize(IEnumerable<PrivacyMovie> items) =>
        items.GroupBy(x=>x.Name, StringComparer.Ordinal).Select(g=>g.Aggregate(Combine)).ToArray();

    private static Database Connect(string root, PrivacyVault vault, Guid version, bool create = false)
    {
        var path = Path.Combine(root, "public", version.ToString("N"), "public.db");
        if (create) Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        var key = HKDF.DeriveKey(HashAlgorithmName.SHA256, vault.PublicKeyMaterial, 32, version.ToByteArray(), "PotTrace.public.v1"u8.ToArray());
        try { return new Database(path, key, create); }
        finally { CryptographicOperations.ZeroMemory(key); }
    }

    internal static void Replace(string root, PrivacyVault vault, Guid version, PrivacyMovie[] visible)
    {
        var db = Connect(root, vault, version, true);
        try
        {
            using var c = db.Open();
            using var tx = c.BeginTransaction();
            using var create = Database.Command(c, tx, """
                CREATE TABLE Visible(Id TEXT PRIMARY KEY,Name TEXT NOT NULL UNIQUE,
                    Total INTEGER,Played INTEGER,LastDay TEXT,Details TEXT);
                """);
            create.ExecuteNonQuery();
            foreach (var row in visible) Write(c, tx, row);
            tx.Commit();
        }
        finally { db.Revoke(); }
    }

    internal static PrivacyMovie[] Read(string root, PrivacyVault vault, Guid version)
    {
        var db = Connect(root, vault, version);
        try
        {
            using var c = db.Open();
            using var cmd = Database.Command(c, null, "SELECT Id,Name,Total,Played,LastDay,Details FROM Visible ORDER BY Name");
            using var reader = cmd.ExecuteReader();
            var rows = new List<PrivacyMovie>();
            while (reader.Read()) rows.Add(Row(reader));
            return rows.ToArray();
        }
        finally { db.Revoke(); }
    }

    // Run only after the encrypted final observation has been acknowledged.
    internal static void Publish(string root, PrivacyVault vault, Guid version, PrivacyMovie projection)
    {
        var db = Connect(root, vault, version);
        try
        {
            using var c = db.Open();
            using var tx = c.BeginTransaction();
            using (var cmd = Database.Command(c, tx, "SELECT Id,Name,Total,Played,LastDay,Details FROM Visible WHERE Name=$n", ("$n",projection.Name)))
            using (var reader = cmd.ExecuteReader())
                if (reader.Read()) projection = Combine(Row(reader), projection);
            Write(c, tx, projection);
            tx.Commit();
        }
        finally { db.Revoke(); }
    }

    internal static void Discard(string root, Guid version)
    {
        var dir = Path.Combine(root, "public", version.ToString("N"));
        try
        {
            if (!Directory.Exists(dir)) return;
            foreach (var suffix in new[] { "", "-wal", "-shm", "-journal" })
                File.Delete(Path.Combine(dir, "public.db" + suffix));
            Directory.Delete(dir);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { /* Unreferenced version */ }
    }

    private static PrivacyMovie Row(SqliteDataReader r) =>
        new(r.GetString(0), r.GetString(1), r.IsDBNull(2) ? null : r.GetInt32(2), r.IsDBNull(3) ? null : r.GetInt64(3),
            r.IsDBNull(4) ? null : DateTime.ParseExact(r.GetString(4), "yyyy-MM-dd", System.Globalization.CultureInfo.InvariantCulture))
        { Details=r.IsDBNull(5) ? null : JsonSerializer.Deserialize<PrivacyPlayback[]>(r.GetString(5)) };

    private static void Write(SqliteConnection c, SqliteTransaction tx, PrivacyMovie row)
    {
        using var cmd = Database.Command(c, tx, """
            INSERT INTO Visible VALUES($id,$name,$count,$played,$day,$details)
            ON CONFLICT(Id) DO UPDATE SET Total=$count, Played=$played, LastDay=$day, Details=$details
            """, ("$id",row.Key),("$name",row.Name),("$count",row.Count),("$played",row.PlayedMs),
            ("$day",row.Last?.ToString("yyyy-MM-dd", System.Globalization.CultureInfo.InvariantCulture)),
            ("$details",row.Details==null?null:JsonSerializer.Serialize(row.Details)));
        cmd.ExecuteNonQuery();
    }
}
