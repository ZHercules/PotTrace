using System.Security.Cryptography;
using System.Text.Json;
using Sodium;

namespace PotTrace.Storage;

internal sealed record PublicationProof(Guid Generation,Guid Revision,Guid Before,byte[] Batch,
    PrivacyMovie Movie,VisibleFields Fields);
internal sealed record PublicationPermit(byte[] Key,byte[] Writer,byte[] Signer,byte[] Policy,byte[] Proof);
internal sealed record PublicationHead(Guid Version,Guid Ticket);

public sealed partial class PrivacyVault
{
    internal Guid ActiveGeneration => state.Generation;
    internal void CheckPublication(Guid version,Guid current,Guid previous,bool confirm,
        IReadOnlyDictionary<Guid,byte[]> receipts,Guid? preparing=null)
    {
        Check();
        if (PrivacyPolicy.Decode(policy).Revision!=version) throw new CryptographicException();
        // A matching ticket alone can still describe the older, broader
        // guest view if the writer stopped before staging a narrower grant.
        if (state.PendingPublicId is {} expected &&
            (expected==Guid.Empty || (preparing is {} id ? id!=expected : !receipts.ContainsKey(expected))))
            throw new InvalidDataException("Incomplete publication");
        var accepted=state.Published?.Version==version ? state.Published.Ticket : Guid.Empty;
        if (accepted==current) return;
        // A crash can leave at most one in-flight transaction. Two old files
        // replayed together must not override the independent binding.
        if (accepted!=previous || current==Guid.Empty) throw new CryptographicException();
        if (confirm) Save(state with { Published=new(version,current),PendingPublicId=null });
    }

    internal PublicationPermit Issue(PrivacyMovie movie,VisibleFields fields,Guid revision,Guid before)
    {
        var acknowledged=state.Tail;
        Check();
        if (acknowledged.Sequence==0 || !acknowledged.Digest.SequenceEqual(state.Tail.Digest))
            throw new CryptographicException();
        var id=manifest.Identity;
        using var writer=PublicKeyAuth.GenerateKeyPair(state.WriterSeed);
        var proof=new PublicationProof(id.Generation,revision,before,acknowledged.Digest,movie,fields);
        return new(PublicHistory.Key(this,revision),id.Writer,id.Signer,
            VaultFiles.ReadPinned(PolicyFile(state.Revision),state.PolicyHash),VaultFiles.Signed(proof,writer));
    }
}

// The public database contains only the current projection and a random
// commit pointer. The independently authenticated record lives alongside
// the machine binding. It contains no source, playback id or rule path.
internal static class PublicationLedger
{
    private sealed record Pending(Guid Next,byte[] Digest,PrivacyMovie Value);
    private sealed record Settlement(Guid Version,Guid Ticket,byte[] Digest,Guid Generation);
    private sealed record State(Guid Pointer,byte[] Digest,Dictionary<Guid,byte[]> Receipts,Pending? Pending=null,
        Guid Ticket=default,Guid Previous=default,byte[]? Settlement=null);
    internal static string PathFor(string root,Guid version) =>
        Path.ChangeExtension(VaultFiles.BindingPath(root),$"{version:N}.receipts");

    private static byte[] Hash<T>(T value) => SHA256.HashData(JsonSerializer.SerializeToUtf8Bytes(value));
    private static byte[] Digest(IEnumerable<PrivacyMovie> rows) => Hash(rows.OrderBy(x=>x.Name,StringComparer.Ordinal).ToArray());

    private static byte[] ReceiptKey(byte[] key,Guid version) =>
        HKDF.DeriveKey(HashAlgorithmName.SHA256,key,32,version.ToByteArray(),"PotTrace.receipts.v1"u8.ToArray());

    private static State Load(string root,byte[] key,Guid version)
    {
        var secret=ReceiptKey(key,version);
        try
        {
            var bytes=VaultKeys.Unseal(VaultFiles.Read(PathFor(root,version),64*1024*1024),secret,version.ToByteArray());
            try { return JsonSerializer.Deserialize<State>(bytes) ?? throw new InvalidDataException(); }
            finally { CryptographicOperations.ZeroMemory(bytes); }
        }
        finally { CryptographicOperations.ZeroMemory(secret); }
    }

    private static void Save(string root,byte[] key,Guid version,State state)
    {
        var secret=ReceiptKey(key,version);
        var bytes=JsonSerializer.SerializeToUtf8Bytes(state);
        try
        {
            if (bytes.Length>60*1024*1024) throw new InvalidDataException();
            VaultFiles.Write(PathFor(root,version),VaultKeys.Seal(bytes,secret,version.ToByteArray()),replace:true);
        }
        finally { CryptographicOperations.ZeroMemory(secret); CryptographicOperations.ZeroMemory(bytes); }
    }

    internal static void Initialize(string root,byte[] key,Guid version,Guid pointer,PrivacyMovie[] rows)
        => Save(root,key,version,new(pointer,Digest(rows),[]));

    // Called between the two durable writes by fault-injection tests.
    internal static AsyncLocal<Action<string>?> Checkpoint { get; } = new();

    private static PrivacyMovie[] Recover(string root,byte[] key,Guid version,State state)
    {
        var (pointer,rows)=PublicHistory.Read(root,key,version);
        if (pointer==state.Pointer && !Digest(rows).SequenceEqual(state.Digest)) throw new CryptographicException();
        if (state.Pending is not {} pending)
        {
            if (pointer!=state.Pointer) throw new CryptographicException();
            return rows;
        }
        if (pointer==state.Pointer)
        {
            PublicHistory.Publish(root,key,version,pending.Value,state.Pointer,pending.Next);
            Checkpoint.Value?.Invoke("applied");
            (pointer,rows)=PublicHistory.Read(root,key,version);
        }
        if (pointer!=pending.Next || !Digest(rows).SequenceEqual(pending.Digest)) throw new CryptographicException();
        Save(root,key,version,state with { Pointer=pointer,Digest=pending.Digest,Pending=null });
        return rows;
    }

    internal static PrivacyMovie[] Read(string root,PrivacyVault vault,Guid version)
    {
        var key=PublicHistory.Key(vault,version);
        try
        {
            var state=Load(root,key,version);
            vault.CheckPublication(version,state.Ticket,state.Previous,false,state.Receipts);
            var rows=Recover(root,key,version,state);
            vault.CheckPublication(version,state.Ticket,state.Previous,true,state.Receipts);
            return rows;
        }
        finally { CryptographicOperations.ZeroMemory(key); }
    }

    internal static PublicationPermit Prepare(string root,PrivacyVault vault,Guid version,PrivacyMovie row,VisibleFields fields)
    {
        var key=PublicHistory.Key(vault,version);
        try
        {
            var state=Load(root,key,version);
            if (state.Pending!=null) throw new InvalidOperationException("Unconfirmed publication");
            vault.CheckPublication(version,state.Ticket,state.Previous,true,state.Receipts,Guid.ParseExact(row.Key,"N"));
            return vault.Issue(row,fields,version,state.Ticket);
        }
        finally { CryptographicOperations.ZeroMemory(key); }
    }

    internal static void Publish(string root,PublicationPermit permit)
    {
        try
        {
            var proof=VaultFiles.Verify<PublicationProof>(permit.Proof,permit.Writer);
            var policy=VaultFiles.Verify<VaultPolicy>(permit.Policy,permit.Signer);
            var rules=PrivacyPolicy.Decode(policy.Content);
            var version=proof.Revision;
            var movie=proof.Movie;
            var fields=proof.Fields;
            var id=Guid.ParseExact(movie.Key,"N");
            PrivacyPolicy.CheckFields("",fields);
            if (proof.Generation!=policy.Generation || rules.Revision!=version || proof.Batch.Length!=32 ||
                rules.Stopped || rules.Options.Hidden || (fields & rules.Options.FieldLimit)!=fields ||
                !rules.Rules.Any(x=> (fields & x.Rule.Fields)==fields &&
                    (!rules.Options.Active || x.Rule.IncludePrivacy) &&
                    (x.Rule.Alias.Length>0 ? x.Rule.Alias : PublicHistory.AnonymousName(movie.Key))==movie.Name) ||
                (movie.Count!=null)!=fields.HasFlag(VisibleFields.Count) || movie.Count is not (null or 1) ||
                (movie.PlayedMs!=null)!=fields.HasFlag(VisibleFields.Played) ||
                (movie.Last!=null)!=fields.HasFlag(VisibleFields.Date) ||
                (movie.Details!=null)!=fields.HasFlag(VisibleFields.Details) ||
                movie.Details is {} d && (d.Length!=1 || d[0].Day!=movie.Last || d[0].PlayedMs!=movie.PlayedMs ||
                    (d[0].Clock!=null)!=fields.HasFlag(VisibleFields.Clock) ||
                    d[0].Clock?.Any(s=>s.StartMs<0 || s.EndMs>86400000 || s.EndMs<=s.StartMs)==true))
                throw new CryptographicException();

            var key=permit.Key;
            var state=Load(root,key,version);
            var rows=Recover(root,key,version,state);
            var receipt=Hash(movie);
            if (state.Receipts.TryGetValue(id,out var prior))
            {
                if (!prior.SequenceEqual(receipt)) throw new CryptographicException();
                return;
            }
            if (state.Pending!=null || proof.Before!=state.Ticket) throw new CryptographicException();
            state=state with { Previous=state.Ticket, Ticket=Guid.NewGuid() };
            state.Receipts.Add(id,receipt);
            var previous=rows.SingleOrDefault(x=>x.Name==movie.Name);
            var result=previous==null ? movie : PublicHistory.Combine(previous,movie);
            var digest=Digest(rows.Where(x=>x.Name!=movie.Name).Append(result));
            if (digest.SequenceEqual(state.Digest))
            {
                Save(root,key,version,state);
                return;
            }
            var staged=state with { Pending=new(Guid.NewGuid(),digest,result) };
            Save(root,key,version,staged);
            Checkpoint.Value?.Invoke("prepared");
            Recover(root,key,version,staged);
        }
        finally { CryptographicOperations.ZeroMemory(permit.Key); }
    }

    // The owner reconstructs each grant from its encrypted original. Compare
    // values, allowing only the order-dependent random key of an alias group
    // to differ. A failed comparison needs a fresh signed projection.
    internal static bool Matches(string root,PrivacyVault vault,Guid version,PrivacyMovie[] individual,VaultOwner owner,
        IReadOnlyDictionary<string, VisibleFields> limits)
    {
        var key=PublicHistory.Key(vault,version);
        try
        {
            var actual=Read(root,vault,version);
            var state=Load(root,key,version);
            // Receipts attest to each original grant. Only the combined guest
            // projection is subject to the encrypted alias display limits.
            var expected=PublicHistory.Summarize(individual.Select(row=>PublicHistory.Restrict(row, limits)));
            var byId=individual.ToDictionary(x=>Guid.ParseExact(x.Key,"N"));
            if (!state.Receipts.All(x=>byId.TryGetValue(x.Key,out var item) && x.Value.SequenceEqual(Hash(item))))
                return false;
            if (!actual.All(x=>byId.TryGetValue(Guid.ParseExact(x.Key,"N"),out var item) && item.Name==x.Name))
                return false;
            if (!Digest(actual.Select(x=>x with {Key=""})).SequenceEqual(Digest(expected.Select(x=>x with {Key=""}))))
                return false;
            if (state.Receipts.Count==0 && state.Settlement is {} signed)
            {
                try
                {
                    var settled=VaultFiles.Verify<Settlement>(signed,owner.Signing.PublicKey);
                    return settled.Version==version && settled.Generation==owner.Generation &&
                        settled.Ticket==state.Ticket && settled.Digest.SequenceEqual(state.Digest);
                }
                catch (CryptographicException)
                {
                    // A credential change rotates the signer. The encrypted
                    // originals were just verified, so sign the new baseline.
                }
            }
            if (state.Receipts.Count>0 || state.Settlement!=null)
            {
                var settlement=VaultFiles.Signed(new Settlement(version,state.Ticket,state.Digest,owner.Generation),owner.Signing);
                Save(root,key,version,state with { Receipts=[], Settlement=settlement });
            }
            return true;
        }
        finally { CryptographicOperations.ZeroMemory(key); }
    }
}
