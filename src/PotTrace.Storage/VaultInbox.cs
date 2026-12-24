using System.Buffers;
using System.Buffers.Binary;
using System.IO.Compression;
using System.Security.Cryptography;
using System.Text.Json;
using Microsoft.Data.Sqlite;
using Sodium;

namespace PotTrace.Storage;

internal sealed record VaultPosition(long Sequence,long Volume,long Offset,byte[] Digest,int LastSize=0)
{
    internal static VaultPosition First() => new(0,0,0,new byte[32]);
    internal VaultPosition NextVolume() => this with { Volume=checked(Volume+1),Offset=0,LastSize=0 };
}

internal sealed record VaultReceipt(Guid Library,Guid Generation,long Volume,VaultPosition Tail);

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
    private string ReceiptFor(long volume) => Path.Combine(folder,$"{volume:x16}.receipt");

    internal static void MarkArchive(SqliteConnection c,SqliteTransaction tx,VaultPosition position)
    {
        using var mark=Database.Command(c,tx,"INSERT OR REPLACE INTO Metadata VALUES('vault-archive',$position)",
            ("$position",JsonSerializer.Serialize(position)));
        mark.ExecuteNonQuery();
    }

    internal static VaultPosition ArchiveHead(SqliteConnection c)
    {
        using var query=Database.Command(c,null,"SELECT Value FROM Metadata WHERE Key='vault-archive'");
        return query.ExecuteScalar() is string json
            ? JsonSerializer.Deserialize<VaultPosition>(json) ?? throw new InvalidDataException()
            : VaultPosition.First();
    }

    private byte[] Header(VaultPosition before,Guid request,int size,bool compressed)
    {
        var bytes=new byte[HeaderSize];
        (compressed ? "PTQ2"u8 : "PTQ1"u8).CopyTo(bytes);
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
        // Compress each observation independently. Acknowledgements, receipts and
        // recovery boundaries stay one-to-one even across a crash or key rotation.
        byte[] header;
        byte[] ciphertext;
        var inner=new byte[HeaderSize+plaintext.Length];
        try
        {
            // PTQ2 keeps the original length inside the box. Leave small or
            // incompressible payloads in the original PTQ1 format.
            var payload=inner.AsSpan(HeaderSize);
            if(plaintext.Length>=256 && BrotliEncoder.TryCompress(plaintext,payload[4..^1],
                out int written,quality:4,window:18))
            {
                BinaryPrimitives.WriteInt32LittleEndian(payload,plaintext.Length);
                var packed=inner.AsSpan(0,HeaderSize+4+written).ToArray();
                CryptographicOperations.ZeroMemory(inner);
                inner=packed;
                header=Header(tail,Guid.NewGuid(),4+written,true);
            }
            else
            {
                plaintext.CopyTo(payload);
                header=Header(tail,Guid.NewGuid(),plaintext.Length,false);
            }
            header.CopyTo(inner,0);
            ciphertext=SealedPublicKeyBox.Create(inner,id.Recipient);
        }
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
        var next=Advance(tail,frame);
        // A receipt identifies a signed range for offline recovery. Only the
        // independent binding can establish that it was actually acknowledged.
        VaultFiles.Write(ReceiptFor(tail.Volume),
            VaultFiles.Signed(new VaultReceipt(id.Library,id.Generation,tail.Volume,next),writer),replace:true);
        return next;
    }

    internal void Read(VaultBinding state,VaultOwner? owner=null,Action<byte[],VaultPosition>? consume=null) =>
        Read(state.Head,state.Tail,owner?.Recipient,consume);

    private void Read(VaultPosition cursor,VaultPosition tail,KeyPair? recipient,
        Action<byte[],VaultPosition>? consume)
    {
        VaultFiles.Regular(folder);
        while(cursor.Sequence < tail.Sequence)
        {
            var path=PathFor(cursor.Volume);
            VaultFiles.Regular(path);
            var volume=cursor.Volume;
            using var stream=File.OpenRead(path);
            stream.Position=cursor.Offset;
            while(cursor.Volume==volume && cursor.Sequence < tail.Sequence)
            {
                var start=new byte[SignatureSize+HeaderSize];
                stream.ReadExactly(start);
                var header=start.AsSpan(SignatureSize);
                int size=BinaryPrimitives.ReadInt32LittleEndian(header[92..]);
                bool compressed=header.StartsWith("PTQ2"u8);
                if(size is <= 0 or > MaxBatch || !header.SequenceEqual(Header(cursor,new Guid(header[76..92]),size,compressed)))
                    throw new InvalidDataException("Invalid sealed batch.");
                var frame=new byte[start.Length+HeaderSize+size+BoxOverhead];
                start.CopyTo(frame,0);
                stream.ReadExactly(frame.AsSpan(start.Length));
                var message=PublicKeyAuth.Verify(frame,id.Writer);
                cursor=Advance(cursor,frame);
                if(cursor.Sequence==tail.Sequence &&
                    (cursor.Volume!=tail.Volume || cursor.Offset!=tail.Offset
                    || !cursor.Digest.AsSpan().SequenceEqual(tail.Digest)))
                    throw new CryptographicException();
                if(recipient is null) continue;
                var inner=SealedPublicKeyBox.Open(message[HeaderSize..],recipient);
                try
                {
                    if(!inner.AsSpan(0,HeaderSize).SequenceEqual(header)) throw new CryptographicException();
                    var payload=compressed ? Expand(inner.AsSpan(HeaderSize)) : inner[HeaderSize..];
                    try { consume!(payload,cursor); }
                    finally { CryptographicOperations.ZeroMemory(payload); }
                }
                finally { CryptographicOperations.ZeroMemory(inner); }
            }
        }
    }

    // Only reached after signature, chain, box and inner header verification.
    // Reject partial output, trailing bytes and any expansion beyond MaxBatch.
    private static byte[] Expand(ReadOnlySpan<byte> packed)
    {
        if(packed.Length<=4) throw new InvalidDataException("Truncated compressed batch.");
        int length=BinaryPrimitives.ReadInt32LittleEndian(packed);
        if(length<=packed.Length || length>MaxBatch) throw new InvalidDataException("Invalid expanded size.");
        var result=new byte[length];
        try
        {
            using var decoder=new BrotliDecoder();
            if(decoder.Decompress(packed[4..],result,out int read,out int written)!=OperationStatus.Done ||
                read!=packed.Length-4 || written!=length)
                throw new InvalidDataException("Invalid compressed batch.");
            return result;
        }
        catch
        {
            CryptographicOperations.ZeroMemory(result);
            throw;
        }
    }

    // The first signed frame links each volume to the preceding archive
    // digest. Stop at the first gap, unverified receipt or conflicting tail.
    internal void Recover(VaultPosition cursor,KeyPair recipient,Action<byte[]> consume,Action verifiedVolume)
    {
        VaultFiles.Regular(folder);
        // After a crash the private transaction can be ahead of the local
        // binding and retired files can still exist. Never replay that prefix.
        long remaining=Directory.EnumerateFiles(folder).LongCount(path=>
            !long.TryParse(Path.GetFileNameWithoutExtension(path),System.Globalization.NumberStyles.HexNumber,
                System.Globalization.CultureInfo.InvariantCulture,out var volume) || volume<0 || volume>=cursor.Volume);
        if(cursor.Offset>0 && remaining==0) throw new InvalidDataException("Missing sealed volume.");
        while(remaining>0)
        {
            var path=PathFor(cursor.Volume);
            VaultFiles.Regular(path);
            var signed=VaultFiles.Read(ReceiptFor(cursor.Volume),4096);
            if(signed.Length<=SignatureSize) throw new InvalidDataException("Truncated recovery receipt.");
            var receipt=VaultFiles.Verify<VaultReceipt>(signed,id.Writer);
            var tail=receipt.Tail;
            if(receipt.Library!=id.Library || receipt.Generation!=id.Generation || receipt.Volume!=cursor.Volume ||
                tail.Sequence<=cursor.Sequence || tail.Volume<cursor.Volume || tail.Volume>cursor.Volume+1)
                throw new InvalidDataException("Invalid recovery receipt.");
            var length=new FileInfo(path).Length;
            if(length>VolumeBytes+MaxBatch+SignatureSize+HeaderSize*2+BoxOverhead ||
                (tail.Volume==cursor.Volume ? tail.Offset!=length : length<VolumeBytes || tail.Offset!=0))
                throw new InvalidDataException("Incomplete sealed volume.");
            Read(cursor,tail,recipient,(bytes,_)=>consume(bytes));
            verifiedVolume();
            remaining-=2;
            if(remaining<0 || remaining>0 && tail.Volume==cursor.Volume)
                throw new InvalidDataException("Unexpected sealed volume.");
            cursor=tail;
        }
    }

    internal void Remove(long volume)
    {
        File.Delete(PathFor(volume));
        File.Delete(ReceiptFor(volume));
    }
}
