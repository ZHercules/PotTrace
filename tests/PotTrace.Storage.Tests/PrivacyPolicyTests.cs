using PotTrace.Core;
using System.Security.Cryptography;
using System.Text;

namespace PotTrace.Storage.Tests;

public sealed class PrivacyPolicyTests : IDisposable
{
    private readonly DirectoryInfo scratch=Directory.CreateTempSubdirectory();
    private readonly byte[] key=RandomNumberGenerator.GetBytes(32);

    private string CreateMedia(string directory)
    {
        var folder=scratch.CreateSubdirectory(directory);
        var media=Path.Combine(folder.FullName,"synthetic.mp4");
        File.WriteAllBytes(media,[]);
        return media;
    }

    [Fact]
    public void StrictDirectoryWinsUnlessExplicitExceptionAndExclusionsAlwaysWin()
    {
        var path=CreateMedia("unique_private_folder/sub");
        var neighbor=CreateMedia("unique_private_folder_02");
        var parent=Path.Combine(scratch.FullName,"unique_private_folder");
        var child=Path.GetDirectoryName(path)!;
        var options=new PrivacySettings { Directories=[new(parent),new(child,Record:true)] };
        var strict=PrivacyPolicy.Compile(options,false,[],key);
        Assert.True(strict.Decide(path,key).Deny);
        Assert.False(strict.Decide(neighbor,key).Deny);
        Assert.False(Encoding.UTF8.GetString(strict.Encode()).Contains("unique_private_folder",StringComparison.Ordinal));
        options=options with {Directories=[new(parent),new(child,Record:true,Exception:true)]};
        var exception=PrivacyPolicy.Compile(options,false,[],key);
        Assert.False(exception.Decide(path,key).Deny);
        var exclusion=PrivacyPolicy.Compile(options,false,[parent],key);
        Assert.True(exclusion.Decide(path,key).Deny);
        var wire=exclusion.NativePolicy(130,key);
        Assert.Equal(3,BitConverter.ToInt32(wire,44));
        Assert.Equal(67,wire[48+33*2]);
    }

    [Fact]
    public void PublicationNeedsDirectoryAndRulePermissionsAndUsesFieldIntersection()
    {
        var media=CreateMedia("private");
        var folder=Path.GetDirectoryName(media)!;
        var options=new PrivacySettings {
            Directories=[new(folder,Record:true,HideExisting:false,AllowPublish:true)],
            Rules=[new(folder,"Approved",IncludePrivacy:true),
                new(folder,"Approved",VisibleFields.Count,IncludePrivacy:true)]
        };
        var row=new SessionRecord{SessionId=Guid.NewGuid(),StartedUtc=DateTimeOffset.UtcNow};
        PrivacyGrant? Decide(PrivacySettings choice)
        {
            var policy=PrivacyPolicy.Compile(choice,false,[],key);
            return policy.Authorize(row,policy.Decide(media,key));
        }
        Assert.Equal(VisibleFields.Count,Decide(options)?.Fields);
        Assert.Null(Decide(options with {Rules=[new(folder,"Approved")]}));
        Assert.Null(Decide(options with {Directories=[new(folder,Record:true,HideExisting:false)]}));
        Assert.Null(Decide(options with {Active=true,Record=false}));
        Assert.Null(Decide(options with {Rules=[..options.Rules,new(folder,"Conflict",IncludePrivacy:true)]}));
        Assert.Throws<ArgumentException>(()=>PrivacyPolicy.CheckFields("name",VisibleFields.Details));
    }

    public void Dispose() => scratch.Delete(true);
}
