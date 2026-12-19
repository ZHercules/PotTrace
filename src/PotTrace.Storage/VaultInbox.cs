using System.Buffers.Binary;
using System.Security.Cryptography;
using Sodium;

namespace PotTrace.Storage;

internal sealed record VaultPosition(long Sequence,long Volume,long Offset,byte[] Digest,int LastSize=0)
{
    internal static VaultPosition First() => new(0,0,0,new byte[32]);
    internal VaultPosition NextVolume() => this with { Volume=checked(Volume+1),Offset=0,LastSize=0 };
}

// Each frame contains an Ed25519 signature and a sealed box. The fixed-width
// routing header is also inside the box. A locally committed digest ties the
// acknowledged tail to its predecessor all the way back to the archive cursor.
internal sealed class VaultInbox(string folder,VaultIdentity id)
{
    private const int VolumeBytes=32*1024*1024;
    private const int MaxBatch=256*1024;
    private const int HeaderSize=96;
    private const int SignatureSize=64;
    private const int BoxOverhead=48;
    private string PathFor(long volume) => Path.Combine(folder,$"{volume:x16}.sealed");

    private byte[] Header(VaultPosition before,Guid request,int size)
    {
        var bytes=new byte[HeaderSize];
        "PTQ1"u8.CopyTo(bytes);
        id.Library.TryWriteBytes(bytes.AsSpan(4));
        id.Generation.TryWriteBytes(bytes.AsSpan(20));
        BinaryPrimitives.WriteInt64LittleEndian(bytes.AsSpan(36),checked(before.Sequence+1));
        before.Digest.CopyTo(bytes,44);
        request.TryWriteBytes(bytes.AsSpan(76));
        BinaryPrimitives.WriteInt32LittleEndian(bytes.AsSpan(92),size);
        return bytes;
    }

    private static VaultPosition Advance(VaultPosition before,byte[] frame)
    {
        var after=new VaultPosition(before.Sequence+1,before.Volume,before.Offset+frame.Length,SHA256.HashData(frame),frame.Length);
        return after.Offset >= VolumeBytes ? after.NextVolume() : after;
    }

    internal VaultPosition Append(VaultPosition tail,byte[] writerSeed,byte[] plaintext)
    {
        if(plaintext.Length is <= 0 or > MaxBatch) throw new InvalidDataException("Invalid encrypted batch size.");
        var header=Header(tail,Guid.NewGuid(),plaintext.Length);
        byte[] inner=[..header,..plaintext];
        byte[] ciphertext;
        try { ciphertext=SealedPublicKeyBox.Create(inner,id.Recipient); }
        finally { CryptographicOperations.ZeroMemory(inner); }

        using var writer=PublicKeyAuth.GenerateKeyPair(writerSeed);
        if(!writer.PublicKey.AsSpan().SequenceEqual(id.Writer)) throw new CryptographicException();
        byte[] frame=PublicKeyAuth.Sign([..header,..ciphertext],writer.PrivateKey);
        var file=PathFor(tail.Volume);
        VaultFiles.Regular(folder);
        if(VaultFiles.Present(file)) VaultFiles.Regular(file);
        using var stream=new FileStream(file,tail.Offset==0 ? FileMode.OpenOrCreate : FileMode.Open,
            FileAccess.ReadWrite,FileShare.None);
        if(stream.Length < tail.Offset) throw new InvalidDataException("Missing confirmed batch.");
        if(tail.LastSize>0)
        {
            var last=new byte[tail.LastSize];
            stream.Position=tail.Offset-tail.LastSize;
            stream.ReadExactly(last);
            if(!SHA256.HashData(last).AsSpan().SequenceEqual(tail.Digest)) throw new CryptographicException();
        }
        // Only bytes beyond the protected tail can have been left by an interrupted write.
        if(stream.Length != tail.Offset) stream.SetLength(tail.Offset);
        stream.Position=tail.Offset;
        stream.Write(frame);
        stream.Flush(true);
        return Advance(tail,frame);
    }

    internal void Read(VaultBinding state,VaultOwner? owner=null,Action<byte[]>? consume=null,
        Action<VaultPosition>? committed=null)
    {
        VaultFiles.Regular(folder);
        var cursor=state.Head;
        while(cursor.Sequence < state.Tail.Sequence)
        {
            var path=PathFor(cursor.Volume);
            VaultFiles.Regular(path);
            var volume=cursor.Volume;
            using var stream=File.OpenRead(path);
            stream.Position=cursor.Offset;
            while(cursor.Volume==volume && cursor.Sequence < state.Tail.Sequence)
            {
                var start=new byte[SignatureSize+HeaderSize];
                stream.ReadExactly(start);
                var header=start.AsSpan(SignatureSize);
                int size=BinaryPrimitives.ReadInt32LittleEndian(header[92..]);
                if(size is <= 0 or > MaxBatch || !header.SequenceEqual(Header(cursor,new Guid(header[76..92]),size)))
                    throw new InvalidDataException("Invalid sealed batch.");
                var frame=new byte[start.Length+HeaderSize+size+BoxOverhead];
                start.CopyTo(frame,0);
                stream.ReadExactly(frame.AsSpan(start.Length));
                var message=PublicKeyAuth.Verify(frame,id.Writer);
                cursor=Advance(cursor,frame);
                if(cursor.Sequence==state.Tail.Sequence &&
                    (cursor.Volume!=state.Tail.Volume || cursor.Offset!=state.Tail.Offset
                    || !cursor.Digest.AsSpan().SequenceEqual(state.Tail.Digest)))
                    throw new CryptographicException();
                if(owner is null) continue;
                var inner=SealedPublicKeyBox.Open(message[HeaderSize..],owner.Recipient);
                try
                {
                    if(!inner.AsSpan(0,HeaderSize).SequenceEqual(header)) throw new CryptographicException();
                    var payload=inner[HeaderSize..];
                    try { consume!(payload); }
                    finally { CryptographicOperations.ZeroMemory(payload); }
                }
                finally { CryptographicOperations.ZeroMemory(inner); }
                committed?.Invoke(cursor);
            }
        }
    }

    internal void Remove(long volume) => File.Delete(PathFor(volume));
}
