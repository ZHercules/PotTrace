using Microsoft.Data.Sqlite;
using System.Security.Cryptography;
using System.Text.Json;
using PotTrace.Core;

namespace PotTrace.Storage;

// A projection can be created only from an approved grant. This type has no
// path, private identifier, raw start time or serialized observation field.
internal static class PublicHistory
{
    internal static string AnonymousName(string key) => "· " + key[..12];
    internal static string Name(PrivacyGrant grant) => grant.Alias.Length > 0
        ? grant.Alias : AnonymousName(grant.PublicId.ToString("N"));

    internal static PrivacyMovie Restrict(PrivacyMovie row, IReadOnlyDictionary<string,VisibleFields> limits)
    {
        if (!limits.TryGetValue(row.Name, out var fields)) return row;
        var date = fields.HasFlag(VisibleFields.Date);
        return row with
        {
            Count = fields.HasFlag(VisibleFields.Count) ? row.Count : null,
            PlayedMs = fields.HasFlag(VisibleFields.Played) ? row.PlayedMs : null,
            Last = date ? row.Last : null,
            Details = !fields.HasFlag(VisibleFields.Details) ? null : !date ?
                row.Details?.Select(d=>d with { Day=null,Clock=null }).OrderBy(d=>d.PlayedMs).ToArray() :
                fields.HasFlag(VisibleFields.Clock) ? row.Details : row.Details?.Select(d=>d with {Clock=null}).ToArray()
        };
    }

    internal static PrivacyMovie Project(SessionRecord session, PrivacyGrant grant, IEnumerable<SegmentRecord> segments)
    {
        if (grant.SessionId != session.SessionId || !session.IsValid || session.EndedUtc == null)
            throw new InvalidOperationException("Incomplete session");
        PrivacyPolicy.CheckFields(grant.Alias, grant.Fields);
        var key = grant.PublicId.ToString("N");
        var zone=grant.Fields.HasFlag(VisibleFields.Date) ? TimeZoneInfo.FindSystemTimeZoneById(session.TimeZoneId) : null;
        DateTime? day = zone==null ? null : TimeZoneInfo.ConvertTime(session.StartedUtc,zone).Date;
        PrivacyPlayback[]? details = null;
        if (grant.Fields.HasFlag(VisibleFields.Details))
        {
            var parts=segments.Where(s=>s.SessionId==session.SessionId).ToArray();
            var heat = HeatmapBuilder.Build(parts);
            details = [new(session.PlayedMs,day,heat.Select(h=>new PrivacyInterval(h.StartMs,h.EndMs,h.Count)).ToArray())
            {
                Clock=grant.Fields.HasFlag(VisibleFields.Clock) ? ClockSlices(parts,zone!).ToArray() : null
            }];
        }
        return new PrivacyMovie(key, Name(grant),
            grant.Fields.HasFlag(VisibleFields.Count) ? 1 : null,
            grant.Fields.HasFlag(VisibleFields.Played) ? session.PlayedMs : null,
            day) { Details=details };
    }

    private static IEnumerable<PrivacyClock> ClockSlices(IEnumerable<SegmentRecord> segments,TimeZoneInfo zone)
    {
        foreach (var part in segments.Where(s=>s.PlayedMs>5000 && s.EndedUtc>s.StartedUtc))
        {
            long? Position(long ticks) => part.StartMs<0 || part.EndMs<=part.StartMs ? null :
                part.StartMs+(long)Math.Round((double)(ticks-part.StartedUtc.UtcTicks) /
                    (part.EndedUtc.UtcTicks-part.StartedUtc.UtcTicks)*(part.EndMs-part.StartMs));
            foreach (var slice in PlaybackClock.WallSlices(part,zone))
            {
                long start=slice.Start.Ticks/TimeSpan.TicksPerMillisecond;
                long end=(slice.Start.Ticks+slice.To-slice.From)/TimeSpan.TicksPerMillisecond;
                if(end>start) yield return new(slice.Date,start,end,Position(slice.From),Position(slice.To));
            }
        }
    }

    internal static PrivacyMovie Combine(PrivacyMovie existing,PrivacyMovie next) => Merge([existing,next]);

    internal static PrivacyMovie[] Summarize(IEnumerable<PrivacyMovie> items) =>
        items.GroupBy(x=>x.Name,StringComparer.Ordinal).Select(Merge).ToArray();

    private static PrivacyMovie Merge(IEnumerable<PrivacyMovie> group)
    {
        if (group.Count()==1) return group.First();
        // A title can have thousands of sessions. Intersect permissions
        // once and sort its complete session list only at the end.
        bool dates=group.All(x=>x.Last!=null);
        bool clock=dates && group.All(x=>x.Details is {Length:>0} d && d.All(p=>p.Clock!=null));
        var details=group.Any(x=>x.Details==null) ? null : group.SelectMany(x=>x.Details!)
            .Select(d=>!dates ? d with {Day=null,Clock=null} : clock ? d : d with {Clock=null})
            .OrderByDescending(d=>d.Day).ThenBy(d=>d.PlayedMs).ToArray();
        return group.First() with
        {
            Count=group.Any(x=>x.Count==null) ? null : group.Sum(x=>x.Count),
            PlayedMs=group.Any(x=>x.PlayedMs==null) ? null : group.Sum(x=>x.PlayedMs),
            Details=details, Last=dates ? group.Max(x=>x.Last) : null
        };
    }

    internal static byte[] Key(PrivacyVault vault, Guid version) =>
        HKDF.DeriveKey(HashAlgorithmName.SHA256, vault.PublicKeyMaterial, 32, version.ToByteArray(), "PotTrace.public.v1"u8.ToArray());

    private static Database Connect(string root, byte[] key, Guid version, bool create = false)
    {
        var path = Path.Combine(root, "public", version.ToString("N"), "public.db");
        if (create) Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        VaultFiles.Regular(Path.Combine(root,"public"));
        VaultFiles.Regular(Path.GetDirectoryName(path)!);
        if (!create) VaultFiles.Regular(path);
        return new Database(path,key,create);
    }

    internal static void Replace(string root, PrivacyVault vault, Guid version, PrivacyMovie[] visible)
    {
        var key = Key(vault, version);
        var db = Connect(root, key, version, true);
        var pointer = Guid.NewGuid();
        try
        {
            using var c = db.Open();
            using var tx = c.BeginTransaction();
            using var create = Database.Command(c, tx, """
                CREATE TABLE CurrentCommit(Pointer TEXT PRIMARY KEY);
                INSERT INTO CurrentCommit VALUES($pointer);
                CREATE TABLE Visible(Id TEXT PRIMARY KEY,Name TEXT NOT NULL UNIQUE,
                    Total INTEGER,Played INTEGER,LastDay TEXT,Details TEXT);
                """, ("$pointer",pointer.ToString()));
            create.ExecuteNonQuery();
            for (int i=0; i<visible.Length; i++)
            {
                if (i%256==0) DiskSpace.Require(db.Path);
                Write(c, tx, visible[i]);
            }
            tx.Commit();
            PublicationLedger.Initialize(root,key,version,pointer,visible);
        }
        finally { db.Revoke(); CryptographicOperations.ZeroMemory(key); }
    }

    internal static (Guid Pointer, PrivacyMovie[] Rows) Read(string root, byte[] key, Guid version)
    {
        var db = Connect(root, key, version);
        try
        {
            using var c = db.Open();
            using var tx=c.BeginTransaction(deferred:true);
            using var pointer=Database.Command(c,tx,"SELECT Pointer FROM CurrentCommit");
            var id=Guid.Parse((string)pointer.ExecuteScalar()!);
            using var cmd = Database.Command(c, tx, "SELECT Id,Name,Total,Played,LastDay,Details FROM Visible ORDER BY Name");
            using var reader = cmd.ExecuteReader();
            var rows = new List<PrivacyMovie>();
            while (reader.Read()) rows.Add(Row(reader));
            return (id,rows.ToArray());
        }
        finally { db.Revoke(); }
    }

    // Run only after the encrypted final observation has been acknowledged.
    internal static void Publish(string root, byte[] key, Guid version, PrivacyMovie projection, Guid before, Guid after)
    {
        var db = Connect(root, key, version);
        try
        {
            using var c = db.Open();
            using var tx = c.BeginTransaction();
            using var move = Database.Command(c,tx,"UPDATE CurrentCommit SET Pointer=$next WHERE Pointer=$old",
                ("$next",after.ToString()),("$old",before.ToString()));
            if (move.ExecuteNonQuery()!=1) throw new CryptographicException();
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
            File.Delete(PublicationLedger.PathFor(root,version));
            if (!Directory.Exists(dir)) return;
            VaultFiles.Regular(Path.Combine(root,"public"));
            VaultFiles.Regular(dir);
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
