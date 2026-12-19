using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using Sodium;
using Aead = Sodium.SecretAeadXChaCha20Poly1305;

namespace PotTrace.Storage;

// The manifest pins both envelopes independently. Damage to one must not
// prevent the other credential from being used for its intended operation.
internal sealed record VaultIdentity(int Format, Guid Library, Guid Generation,
    byte[] Recipient, byte[] Signer, byte[] Writer);
internal sealed record VaultManifest(VaultIdentity Identity, byte[] Package,
    byte[] PasswordHash, byte[] RecoveryHash, VaultBackupAccess Backup);
internal sealed record VaultBackupAccess(Guid Epoch,byte[] Password,byte[] Recovery);
internal sealed record VaultPolicy(Guid Generation, long Revision, byte[] Content);
internal sealed record VaultEnvelope(string Algorithm, byte[] Salt, byte[] SealedRoot);

internal static class VaultKeys
{
    private const string PasswordAlgorithm = "Argon2id-1.3-m65536-t3-p1";
    private const string RecoveryAlgorithm = "HKDF-SHA256-recovery-v1";

    internal static byte[] RandomKey() => RandomNumberGenerator.GetBytes(32);

    internal static string NewRecoveryCode()
    {
        var code = RandomKey();
        try
        {
            var digits = Convert.ToHexString(code) + Convert.ToHexString(SHA256.HashData(code).AsSpan(0,4));
            return string.Join('-',Enumerable.Range(0,9).Select(index => digits.Substring(index*8,8)));
        }
        finally { CryptographicOperations.ZeroMemory(code); }
    }

    private static byte[] RecoveryBytes(string value)
    {
        string digits = value.Replace("-","").Replace(" ","").Trim();
        if (digits.Length != 72) throw new CryptographicException();
        Span<byte> input = stackalloc byte[36];
        try
        {
            if (Convert.FromHexString(digits,input,out _,out int written) != System.Buffers.OperationStatus.Done
                || written != input.Length
                || !CryptographicOperations.FixedTimeEquals(SHA256.HashData(input[..32]).AsSpan(0,4),input[32..]))
                throw new CryptographicException();
            return input[..32].ToArray();
        }
        finally { CryptographicOperations.ZeroMemory(input); }
    }

    private static byte[] PasswordBytes(string value)
    {
        var normalized = value.Normalize(NormalizationForm.FormC);
        if(normalized.EnumerateRunes().Count() is < 15 or > 128)
            throw new ArgumentException("Password must contain 15 to 128 Unicode characters.");
        return Encoding.UTF8.GetBytes(normalized);
    }

    private static byte[] Derive(string credential,bool recovery,byte[] salt)
    {
        if(salt.Length != 16) throw new CryptographicException();
        var input = recovery ? RecoveryBytes(credential) : PasswordBytes(credential);
        try
        {
            return recovery
                ? HKDF.DeriveKey(HashAlgorithmName.SHA256,input,32,salt,"PotTrace/recovery/v1"u8.ToArray())
                : PasswordHash.ArgonHashBinary(input,salt,3,64*1024*1024,32,PasswordHash.ArgonAlgorithm.Argon_2ID13);
        }
        finally { CryptographicOperations.ZeroMemory(input); }
    }

    internal static byte[] Seal(byte[] data,byte[] key,byte[] context)
    {
        byte[] nonce=Aead.GenerateNonce();
        return [..nonce,..Aead.Encrypt(data,nonce,key,context)];
    }

    internal static byte[] Unseal(byte[] data,byte[] key,byte[] context)
    {
        if(data.Length < 40) throw new CryptographicException();
        return Aead.Decrypt(data[24..],data[..24],key,context);
    }

    internal static byte[] Wrap<T>(T id,byte[] root,string credential,bool recovery)
    {
        var algorithm=recovery ? RecoveryAlgorithm : PasswordAlgorithm;
        var salt=RandomNumberGenerator.GetBytes(16);
        var key=Derive(credential,recovery,salt);
        try
        {
            var context=JsonSerializer.SerializeToUtf8Bytes(new { id, algorithm, salt });
            return JsonSerializer.SerializeToUtf8Bytes(new VaultEnvelope(algorithm,salt,Seal(root,key,context)));
        }
        finally { CryptographicOperations.ZeroMemory(key); }
    }

    internal static byte[] Unlock(VaultManifest manifest,byte[] encoded,string credential,bool recovery)
    {
        var expected=recovery ? manifest.RecoveryHash : manifest.PasswordHash;
        if(!SHA256.HashData(encoded).AsSpan().SequenceEqual(expected)) throw new CryptographicException();
        var root=Unwrap(manifest.Identity,encoded,credential,recovery);
        try { return Unseal(manifest.Package,root,JsonSerializer.SerializeToUtf8Bytes(manifest.Identity)); }
        finally { CryptographicOperations.ZeroMemory(root); }
    }

    internal static byte[] Unwrap<T>(T id,byte[] encoded,string credential,bool recovery)
    {
        var envelope=JsonSerializer.Deserialize<VaultEnvelope>(encoded) ?? throw new CryptographicException();
        var algorithm=recovery ? RecoveryAlgorithm : PasswordAlgorithm;
        if(envelope.Algorithm != algorithm || envelope.SealedRoot.Length!=72) throw new CryptographicException();
        var salt=envelope.Salt;
        var key=Derive(credential,recovery,salt);
        try
        {
            var context=JsonSerializer.SerializeToUtf8Bytes(new { id, algorithm, salt });
            return Unseal(envelope.SealedRoot,key,context);
        }
        finally { CryptographicOperations.ZeroMemory(key); }
    }

    internal static byte[] DatabaseKey(byte[] root,Guid database) =>
        HKDF.DeriveKey(HashAlgorithmName.SHA256,root,32,database.ToByteArray(),"PotTrace/private-db/v1"u8.ToArray());

    internal static VaultBackupAccess BackupEnvelopes(byte[] wrapping,string password,string recovery)
    {
        var epoch=Guid.NewGuid();
        var purpose="PotTrace/backup/v1/"+epoch.ToString("N");
        return new(epoch,Wrap(purpose,wrapping,password,false),Wrap(purpose,wrapping,recovery,true));
    }

    internal static byte[] BackupKey(VaultBackupAccess access,string credential,bool recovery) =>
        Unwrap("PotTrace/backup/v1/"+access.Epoch.ToString("N"),recovery ? access.Recovery : access.Password,credential,recovery);
}

public sealed class VaultOwner : IDisposable
{
    internal PrivacyVault Vault { get; }
    internal Guid Generation { get; }
    internal KeyPair Signing { get; }
    internal KeyPair Recipient { get; }
    internal byte[] BackupWrapping { get; }
    private readonly byte[] dataRoot;
    internal bool Closed { get; private set; }
    public Database Database { get; }

    internal byte[] KeyFor(Guid database) => VaultKeys.DatabaseKey(dataRoot,database);

    internal VaultOwner(PrivacyVault vault, VaultIdentity id, Guid database, string path, byte[] keys)
    {
        Vault=vault;
        Generation=id.Generation;
        dataRoot=keys[..32];
        var dbKey=KeyFor(database);
        try { Database=new Database(path,dbKey,create:false); }
        finally { CryptographicOperations.ZeroMemory(dbKey); }
        BackupWrapping=keys[96..128];
        Recipient=PublicKeyBox.GenerateKeyPair(keys[32..64]);
        Signing=PublicKeyAuth.GenerateKeyPair(keys[64..96]);
        if (!Signing.PublicKey.AsSpan().SequenceEqual(id.Signer) || !Recipient.PublicKey.AsSpan().SequenceEqual(id.Recipient))
        {
            Dispose();
            throw new CryptographicException();
        }
    }

    public void Dispose()
    {
        if(Closed) return;
        Closed=true;
        Database.Revoke();
        CryptographicOperations.ZeroMemory(dataRoot);
        CryptographicOperations.ZeroMemory(BackupWrapping);
        Signing.Dispose();
        Recipient.Dispose();
        Vault.Release(this);
    }
}
