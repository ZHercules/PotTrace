using PotTrace.App.Views;
using PotTrace.Core;
using PotTrace.Storage;

namespace PotTrace.App.Tests;

public sealed class PrivacyOwnerTests
{
    [Fact]
    public void NewGrantsStayAnonymousAndRespectTheInstallationFieldLimit()
    {
        var item = new PrivacyHistory(new SessionRecord
        {
            SessionId = Guid.NewGuid(), SourcePath = @"D:\Synthetic\private name.mp4",
            IsValid = true, EndedUtc = DateTimeOffset.UnixEpoch
        }, null, false, false);
        var selection = new PrivacySelection([item], false, VisibleFields.Count);
        selection.Set(item, true);
        var grant = Assert.Single(selection.Grants);
        Assert.Empty(grant.Alias);
        Assert.Equal(VisibleFields.Count, grant.Fields);
        selection.SetFields(VisibleFields.Summary | VisibleFields.Details);
        Assert.Equal(VisibleFields.Count, Assert.Single(selection.Grants).Fields);
        selection.Edit(grant.SessionId, "Safe", VisibleFields.Summary);
        Assert.Equal(grant with { Alias = "Safe" }, Assert.Single(selection.Grants));
    }
}
