using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using Sodium;

namespace PotTrace.Storage;

// This file is the single commit point. The protected state contains the
// background writer's secret and the public projection key, never owner keys.
internal sealed record VaultBinding(Guid Generation, Guid DatabaseId, byte[] DatabaseSalt,
    byte[] Signer, byte[] ManifestHash, long Revision, byte[] PolicyHash,
    byte[] WriterSeed, byte[] Matching, byte[] Public, VaultPosition Head, VaultPosition Tail,
    int Failures=0, long RetryUtc=0, bool UserPaused=false,
    Dictionary<Guid,OpenRestriction>? Restrictions=null, PublicationHead? Published=null,
    long NextCapture=0, bool Concealed=false,
    [property: System.Text.Json.Serialization.JsonIgnore(Condition=System.Text.Json.Serialization.JsonIgnoreCondition.WhenWritingNull)]
    Guid? PendingPublicId=null);

internal static class VaultFiles
{
    internal static bool Present(string path)
    {
        try { File.GetAttributes(path); return true; }
        catch(FileNotFoundException) { return false; }
        catch(DirectoryNotFoundException) { return false; }
    }

    internal static byte[] DatabaseSalt(string path)
    {
        Regular(path);
        using var file=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.ReadWrite);
        var salt=new byte[16];
        file.ReadExactly(salt);
        if(salt.AsSpan().SequenceEqual("SQLite format 3\0"u8)) throw new CryptographicException();
        return salt;
    }

    internal static void Regular(string path)
    {
        if((File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0)
            throw new InvalidDataException("Invalid vault location.");
    }

    private static byte[] Entropy(string directory) =>
        SHA256.HashData(Encoding.UTF8.GetBytes(Path.TrimEndingDirectorySeparator(Path.GetFullPath(directory)).ToUpperInvariant()));

    internal static string BindingPath(string directory)
    {
        var folder = PrivacyVault.BindingDirectory.Value ??
            Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"PotTrace","VaultBindings");
        if(!Path.IsPathFullyQualified(folder)) throw new InvalidDataException("Cannot locate local storage.");
        return Path.Combine(folder,Convert.ToHexString(Entropy(directory))+".binding");
    }

    internal static VaultBinding Load(string directory)
    {
        if (!OperatingSystem.IsWindows()) throw new PlatformNotSupportedException();
        var bytes=ProtectedData.Unprotect(Read(BindingPath(directory),64*1024),Entropy(directory),DataProtectionScope.CurrentUser);
        try { return JsonSerializer.Deserialize<VaultBinding>(bytes) ?? throw new InvalidDataException(); }
        finally { CryptographicOperations.ZeroMemory(bytes); }
    }

    internal static void Commit(string directory,VaultBinding state,bool initial=false)
    {
        if (!OperatingSystem.IsWindows()) throw new PlatformNotSupportedException();
        var path=BindingPath(directory);
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        var bytes=JsonSerializer.SerializeToUtf8Bytes(state);
        try
        {
            var local=ProtectedData.Protect(bytes,Entropy(directory),DataProtectionScope.CurrentUser);
            Write(path,local,replace:!initial);
        }
        finally { CryptographicOperations.ZeroMemory(bytes); }
    }

    internal static void Write(string path,byte[] bytes,bool replace=false)
    {
        var staging=path+"."+Guid.NewGuid().ToString("N")+".new";
        try
        {
            using(var stream=new FileStream(staging,FileMode.CreateNew,FileAccess.Write,FileShare.None))
            {
                stream.Write(bytes);
                stream.Flush(true);
            }
            File.Move(staging,path,replace);
        }
        catch { File.Delete(staging); throw; }
    }

    internal static byte[] Read(string path,int limit=8*1024*1024)
    {
        Regular(path);
        using var stream=File.OpenRead(path);
        if(stream.Length <= 0 || stream.Length > limit) throw new InvalidDataException();
        var bytes=new byte[(int)stream.Length];
        stream.ReadExactly(bytes);
        return bytes;
    }

    internal static byte[] ReadPinned(string path,byte[] digest,int limit=8*1024*1024)
    {
        var bytes=Read(path,limit);
        if(!SHA256.HashData(bytes).AsSpan().SequenceEqual(digest)) throw new CryptographicException();
        return bytes;
    }

    internal static bool ValidEnvelope(string path,byte[] digest)
    {
        try { ReadPinned(path,digest,4096); return true; }
        catch(Exception e) when(e is IOException or InvalidDataException or CryptographicException) { return false; }
    }

    internal static byte[] Signed<T>(T value,KeyPair signer) =>
        PublicKeyAuth.Sign(JsonSerializer.SerializeToUtf8Bytes(value),signer.PrivateKey);

    internal static T Verify<T>(byte[] signed,byte[] signer) =>
        JsonSerializer.Deserialize<T>(PublicKeyAuth.Verify(signed,signer)) ?? throw new InvalidDataException();
}
