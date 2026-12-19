using System.Security.Cryptography;
using PotTrace.App.Services;
using PotTrace.App.Settings;

namespace PotTrace.App.Tests;

public sealed class ProtectedCaptureTests
{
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
    public void PrivateWindowCommandsCannotBecomeGlobalHotkeys(string text)
        => Assert.Throws<ArgumentException>(()=>HotkeyManager.Parse(text));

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
