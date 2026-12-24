using System.Security.Cryptography;
using PotTrace.App.Services;
using PotTrace.App.Settings;

namespace PotTrace.App.Tests;

public sealed class ProtectedCaptureTests
{
    [Fact]
    public void ConcealReachesAllConnectedPlayersAndOnlyTheirCurrentRevision()
    {
        var a=Guid.NewGuid();
        var b=Guid.NewGuid();
        static EventWaitHandle Listen(Guid id, long revision) =>
            new(false,EventResetMode.ManualReset,@"Local\PotTrace.Conceal."+$"{id:D}.{revision}".ToUpperInvariant());
        using var first=Listen(a,1234);
        using var second=Listen(b,1234);
        using var different=Listen(Guid.NewGuid(),1234);
        using var later=Listen(a,1235);
        ProtectedCapture.SignalConceal([a,Guid.NewGuid(),b],1234);
        Assert.True(first.WaitOne(0) && second.WaitOne(0));
        Assert.False(different.WaitOne(0) || later.WaitOne(0));
    }

    [Fact]
    public void StopSignalIsSpecificToThePlayerAndActualOpen()
    {
        var instance=Guid.NewGuid();
        var epoch=Guid.NewGuid();
        var name=@"Local\PotTrace.Stop."+$"{instance:D}.{epoch:D}".ToUpperInvariant();
        using var signal=new EventWaitHandle(false,EventResetMode.ManualReset,name);
        ProtectedCapture.SignalStop(instance,Guid.NewGuid());
        Assert.False(signal.WaitOne(0));
        ProtectedCapture.SignalStop(instance,epoch);
        Assert.True(signal.WaitOne(0));
    }
    [Theory]
    [InlineData("Ctrl+Shift+U")]
    [InlineData("Shift+Ctrl+L")]
    [InlineData("Ctrl+Shift+P")]
    public void PrivateWindowCommandsCannotBecomeGlobalHotkeys(string text)
        => Assert.Throws<ArgumentException>(()=>HotkeyManager.Parse(text));

    [Fact]
    public void OnlyAPreparedMatchingPairSurvivesColdStart()
    {
        var root=Directory.CreateTempSubdirectory();
        try
        {
            byte[] key=RandomNumberGenerator.GetBytes(32);
            byte[] Encode(long id) => [.."PTC1"u8,..BitConverter.GetBytes(id),..key,0,0,0,0];
            string path=Path.Combine(root.FullName,"privacy.capture");
            long ready=ProtectedCapture.Install(root.FullName,false,Encode);
            byte[] original=File.ReadAllBytes(path);
            Assert.Equal(ready,ProtectedCapture.Install(root.FullName,false,Encode,ready));
            Assert.Equal(original,File.ReadAllBytes(path));
            key[0]^=1;
            long changed=ProtectedCapture.Install(root.FullName,false,Encode,ready);
            Assert.True(changed>ready);
            File.WriteAllBytes(path,original);
            long replaced=ProtectedCapture.Install(root.FullName,false,Encode,changed);
            Assert.True(replaced>changed);
            File.WriteAllBytes(path,[1,2,3]);
            Assert.True(ProtectedCapture.Install(root.FullName,false,Encode,replaced)>replaced);
        }
        finally { root.Delete(true); }
    }

    [Fact]
    public async Task BriefPolicyReaderCannotLeaveConcealmentHalfInstalled()
    {
        var root=Directory.CreateTempSubdirectory();
        try
        {
            var path=Path.Combine(root.FullName,"capture-policy.json");
            var store=new CapturePolicyStore(path);
            await store.UpdateAsync(true,false,default);
            using var reader=File.OpenRead(path); // Third-party reader without FILE_SHARE_DELETE.
            var publish=Task.Factory.StartNew(()=>ProtectedCapture.Install(root.FullName,true,
                id=>[.. "PTC1"u8,..BitConverter.GetBytes(id),..new byte[36]]),
                CancellationToken.None,TaskCreationOptions.LongRunning,TaskScheduler.Default);
            Assert.True(SpinWait.SpinUntil(()=>File.Exists(Path.Combine(root.FullName,"privacy.capture")),
                TimeSpan.FromSeconds(3)));
            Thread.Sleep(35);
            reader.Dispose();
            var revision=await publish;
            Assert.Equal(new CapturePolicy(true,true,revision),await store.LoadAsync(default));
            Assert.Empty(root.GetFiles("*.tmp"));
        }
        finally {root.Delete(true);}
    }

    [Fact]
    public async Task ProtectedCaptureReplacesBothRevisionsAndScrubsTemporaryMaterial()
    {
        var root = Directory.CreateTempSubdirectory();
        try
        {
            var store = new CapturePolicyStore(Path.Combine(root.FullName,"capture-policy.json"));
            var previous = await store.UpdateAsync(true,false,default);
            byte[] plaintext=[];
            var rev = ProtectedCapture.Install(root.FullName,true,id=>
            {
                plaintext=[.."PTC1"u8,..BitConverter.GetBytes(id),..RandomNumberGenerator.GetBytes(32),0,0,0,0];
                return plaintext;
            });
            Assert.True(rev>previous.Revision);
            Assert.Equal(new CapturePolicy(true,true,rev),await store.LoadAsync(default));
            Assert.All(plaintext,b=>Assert.Equal((byte)0,b));
            var bytes = File.ReadAllBytes(Path.Combine(root.FullName,"privacy.capture"));
            var body = ProtectedData.Unprotect(bytes,null,DataProtectionScope.CurrentUser);
            Assert.True(body.AsSpan().StartsWith("PTC1"u8));
            Assert.Equal(rev,BitConverter.ToInt64(body,4));
            Assert.Equal(48,body.Length);
            var next = ProtectedCapture.Install(root.FullName,false,id=>
            {
                BitConverter.GetBytes(id).CopyTo(body,4);
                return body;
            });
            Assert.True(next>rev);
            Assert.Equal(new CapturePolicy(true,false,next),await store.LoadAsync(default));
        }
        finally {root.Delete(true);}
    }
}
