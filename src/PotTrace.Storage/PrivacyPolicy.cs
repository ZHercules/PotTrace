using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using PotTrace.Core;

namespace PotTrace.Storage;

// Only the signed, compiled form can be used without a credential. Neither a
// visited path nor its token is stored as part of a playback decision.
internal sealed record PrivacyPolicy(Guid Revision, PrivacySettings Options, bool Paused,
    PrivacyPolicy.DirectoryToken[] Folders, PrivacyPolicy.AutoToken[] Rules, string[] Excluded)
{
    internal sealed record DirectoryToken(string Token, PrivacyDirectory Rule);
    internal sealed record AutoToken(string Token, PublishRule Rule);
    internal sealed record Decision(bool Deny, bool Lock, bool Protect, bool Publish, string[] Ancestors, string? File=null);

    internal static PrivacyPolicy Default(bool paused) => new(Guid.NewGuid(), new(), paused, [], [], []);
    internal bool Stopped => Paused || (Options.Active && !Options.Record);
    // A JSON-only reader must reject an installation whose display limits
    // it would drop on the next rebuild. The limits themselves stay encrypted.
    internal bool RequiresGroupLimits { get; init; }
    internal byte[] Encode()
    {
        var json = JsonSerializer.SerializeToUtf8Bytes(this);
        return RequiresGroupLimits ? [.. "PTP2"u8, .. json] : json;
    }
    internal static PrivacyPolicy Decode(byte[] data)
    {
        bool marked = data.AsSpan().StartsWith("PTP2"u8);
        var policy = JsonSerializer.Deserialize<PrivacyPolicy>(data.AsSpan(marked ? 4 : 0))
            ?? throw new InvalidDataException();
        return policy with { RequiresGroupLimits = marked };
    }

    internal static PrivacyPolicy Compile(PrivacySettings options, bool paused, string[] excluded, byte[] key)
    {
        CheckFields("", options.FieldLimit);
        if (options.Shortcuts?.ValidWith()!=true || options.IdleMinutes is not (PrivacySettings.NeverIdleLock or 1 or 5 or 15 or 30) ||
            options.Directories.Length + excluded.Length > 4095 || options.Rules.Length > 4096)
            throw new ArgumentException("Invalid privacy preferences");
        var dirs = options.Directories.Select(d =>
        {
            if (d.AllowPublish && (!d.Record || d.HideExisting)) throw new ArgumentException("Conflicting folder policy");
            return new DirectoryToken(Token(d.Path, key), d with { Path = "" });
        }).ToArray();
        if (dirs.Select(x=>x.Token).Distinct().Count() != dirs.Length) throw new ArgumentException("Duplicate folder");
        var rules = options.Rules.Select(r =>
        {
            CheckFields(r.Alias, r.Fields);
            if (r.From>r.To || r.ThroughDay!=null && r.Day==null ||
                r.Day is {} day && !Enum.IsDefined(day) || r.ThroughDay is {} last && !Enum.IsDefined(last))
                throw new ArgumentException("Invalid publication range");
            if (r.Alias.Length == 0 && !r.Fields.HasFlag(VisibleFields.Count))
                throw new ArgumentException("Anonymous publication requires an explicit count");
            return new AutoToken(Token(r.Directory, key), r with { Directory = "" });
        }).ToArray();
        return new(Guid.NewGuid(), options with { Directories = [], Rules = [] }, paused, dirs, rules,
            excluded.Select(x => Token(x, key)).Distinct().ToArray());
    }

    internal static bool ValidAlias(string alias) =>
        alias.Length <= 96 && alias == alias.Trim() && !alias.Any(char.IsControl) &&
        alias.IndexOfAny(['/', '\\', ':']) < 0;

    internal static void CheckFields(string alias, VisibleFields fields)
    {
        if ((fields & ~VisibleFields.All) != 0 ||
            fields.HasFlag(VisibleFields.Clock) && !fields.HasFlag(VisibleFields.Summary | VisibleFields.Details) ||
            fields.HasFlag(VisibleFields.Details) && !fields.HasFlag(VisibleFields.Played | VisibleFields.Count) ||
            !ValidAlias(alias))
            throw new ArgumentException("Invalid public name or fields");
    }

    private static string Token(string path, byte[] key)
    {
        if (!Path.IsPathFullyQualified(path) || path.StartsWith(@"\\", StringComparison.Ordinal))
            throw new ArgumentException("A local folder is required");
        var canonical = Path.GetFullPath(path).TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar).ToUpperInvariant();
        return Convert.ToHexString(HMACSHA256.HashData(key, Encoding.UTF8.GetBytes(canonical)));
    }

    private static string[] Parents(string path, byte[] key, bool checkLinks)
    {
        if (!Path.IsPathFullyQualified(path) || path.StartsWith(@"\\", StringComparison.Ordinal))
            throw new ArgumentException("Unknown source");
        var full = Path.GetFullPath(path);
        // Fail closed on reparse points. Without a stable opened file handle
        // a second path lookup cannot prove the target did not change.
        if (checkLinks && (File.GetAttributes(full) & FileAttributes.ReparsePoint) != 0)
            throw new IOException();
        var tokens = new List<string>();
        for (var folder = Path.GetDirectoryName(full); folder != null; folder = Path.GetDirectoryName(folder))
        {
            if (checkLinks && (File.GetAttributes(folder) & FileAttributes.ReparsePoint) != 0)
                throw new IOException();
            tokens.Add(Token(folder, key));
        }
        return tokens.ToArray();
    }

    private IEnumerable<PrivacyDirectory> Matching(string[] ancestors)
    {
        for (int i=0; i<ancestors.Length; i++)
            foreach (var item in Folders)
                if (item.Token == ancestors[i] && (i == 0 || item.Rule.Recursive))
                {
                    yield return item.Rule;
                    if (item.Rule.Exception) yield break;
                }
    }

    internal bool HidesExisting(string path, byte[] key)
    {
        if (Folders.Length == 0) return false;
        try { return Matching(Parents(path, key, false)).Any(d => d.HideExisting); }
        catch (Exception e) when (e is IOException or ArgumentException or NotSupportedException)
        { return Folders.Any(f=>f.Rule.HideExisting); }
    }

    internal Decision Decide(string path, byte[] key, bool archived=false)
    {
        var denied = new Decision(true, false, true, false, []);
        // Recording exclusions govern new observations. Recheck old grants
        // against their saved source without requiring the file to still exist.
        if (!archived && Stopped) return denied;
        try
        {
            var parents = Parents(path, key, checkLinks:!archived);
            if (!archived && parents.Any(Excluded.Contains)) return denied;
            var matched = Matching(parents).ToArray();
            return new(matched.Any(d=>!d.Record), matched.Any(d=>d.Lock), Options.Active || matched.Length > 0,
                matched.All(d=>d.AllowPublish && !d.HideExisting), parents,
                Rules.Any(r=>r.Rule.FileSource && r.Rule.Enabled) ? Token(path,key) : null);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException)
        { return denied; }
    }

    private IEnumerable<AutoToken> MatchingRules(SessionRecord session, Decision decision)
    {
        var opened = TimeZoneInfo.ConvertTime(session.StartedUtc, TimeZoneInfo.FindSystemTimeZoneById(session.TimeZoneId)).DateTime;
        return Rules.Where(item => (item.Rule.FileSource ? item.Token==decision.File :
                item.Rule.Recursive ? decision.Ancestors.Contains(item.Token) :
                decision.Ancestors.FirstOrDefault() == item.Token) &&
                item.Rule.Matches(session.Mode,opened) &&
                (!decision.Protect || item.Rule.IncludePrivacy));
    }

    internal PrivacyGrant? RecheckAutomatic(SessionRecord session, PrivacyPolicy previous, byte[] key)
    {
        var decision = Decide(session.SourcePath,key,archived:true);
        if (!decision.Publish || decision.Deny) return null;
        // Legacy rules have no independent ID. Keep all matching conditions
        // and their multiplicities so an overlapping rule cannot inherit the
        // removed rule's authority. Only field changes retain that identity.
        var original = decision with
        {
            Protect = previous.Options.Active || previous.Matching(decision.Ancestors).Any(),
            File = decision.File ?? Token(session.SourcePath,key)
        };
        static AutoToken Identity(AutoToken entry) =>
            entry with { Rule=entry.Rule with { Fields=VisibleFields.None } };
        var remaining = MatchingRules(session,decision).CountBy(Identity).ToDictionary();
        var prior = previous.MatchingRules(session,original).CountBy(Identity).ToArray();
        if (prior.Length==0 || prior.Any(x=>remaining.GetValueOrDefault(x.Key)<x.Value))
            return null;
        return Authorize(session,decision);
    }

    internal PrivacyGrant? Authorize(SessionRecord session, Decision decision)
    {
        if (!decision.Publish || decision.Deny) return null;
        var matches = MatchingRules(session,decision).Select(x=>x.Rule).ToArray();
        if (matches.Length == 0 || matches.Any(x=>x.Alias != matches[0].Alias)) return null;
        var fields = matches.Aggregate(Options.FieldLimit, (f, r) => f & r.Fields);
        if (matches[0].Alias.Length == 0 && !fields.HasFlag(VisibleFields.Count)) return null;
        return new(session.SessionId, matches[0].Alias, fields);
    }

    internal byte[] NativePolicy(long revision, byte[] key,bool paused=false)
    {
        using var buffer = new MemoryStream();
        using var writer = new BinaryWriter(buffer);
        writer.Write("PTC1"u8);
        writer.Write(revision);
        writer.Write(key);
        // Keep the wire layout stable. Retired bits 32 and 4 remain clear.
        int global=Stopped || paused ? 128 : 0;
        // The anonymous timer may run only during deliberate non-recording.
        if (Options.Active && !Options.Record && !Paused && !paused) global |= 1;
        writer.Write(Folders.Length + Excluded.Length + (global!=0 ? 1 : 0));
        foreach (var item in Folders)
        {
            var r = item.Rule;
            writer.Write((byte)((r.Recursive?1:0) | (!r.Record?2:0) | (r.Lock?8:0) | (r.Exception?16:0)));
            writer.Write(Convert.FromHexString(item.Token));
        }
        foreach (var excluded in Excluded)
        {
            writer.Write((byte)67);
            writer.Write(Convert.FromHexString(excluded));
        }
        if (global!=0) { writer.Write((byte)global); writer.Write(new byte[32]); }
        return buffer.ToArray();
    }
}
