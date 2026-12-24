using PotTrace.App.Views;
using PotTrace.Core;
using PotTrace.Storage;

namespace PotTrace.App.Tests;

public sealed class PrivacyOwnerTests
{
    [Fact]
    public void AnonymousChoiceAndIndividualAliasesNeverRenameSavedRecords()
    {
        PrivacyHistory Item() => new(new SessionRecord {SessionId = Guid.NewGuid(),
            SourcePath = @"C:\Private\never-show.mp4", IsValid = true, EndedUtc = DateTimeOffset.UtcNow},
            null, false, false);
        var saved = Item();
        saved = saved with { Grant = new(saved.Session.SessionId, "") };
        var first = Item();
        var second = Item();
        var third = Item();
        var rows = new[]{saved, first, second, third};
        var draft = new PrivacySelection(rows, false, movieName: _ => "我的片名");
        foreach (var row in rows) draft.Set(row, true, true);
        Assert.Equal("我的片名", draft.Get(first.Session.SessionId)!.Alias);
        draft.Edit(second.Session.SessionId, "别名", VisibleFields.Count);
        draft.Reviewed = true;
        draft.SetAnonymous(true);
        Assert.False(draft.Reviewed);
        Assert.Empty(draft.Get(first.Session.SessionId)!.Alias);
        draft.Edit(third.Session.SessionId, "", VisibleFields.Count);
        draft.SetAnonymous(false);
        Assert.Equal("我的片名", draft.Get(first.Session.SessionId)!.Alias);
        Assert.Empty(draft.Get(third.Session.SessionId)!.Alias);
        Assert.Equal("别名", draft.Get(second.Session.SessionId)!.Alias);
        Assert.Equal(saved.Grant, draft.Get(saved.Session.SessionId));
        Assert.Empty(PrivacyGrant.TitleAlias(@"C:\Private\never-show.mp4"));
        Assert.Empty(PrivacyGrant.TitleAlias("sub/folder"));
        Assert.Empty(PrivacyGrant.TitleAlias(new string('x', 97)));
    }

    [Fact]
    public void NewManualGrantsUseTheMovieTitleAndRespectTheInstallationFieldLimit()
    {
        var item = new PrivacyHistory(new SessionRecord
        {
            SessionId = Guid.NewGuid(), SourcePath = @"D:\Synthetic\private name.mp4",
            IsValid = true, EndedUtc = DateTimeOffset.UnixEpoch
        }, null, false, false);
        var selection = new PrivacySelection([item], false, VisibleFields.Count);
        selection.Set(item, true);
        var grant = Assert.Single(selection.Grants);
        Assert.Equal("private name", grant.Alias);
        Assert.Equal(VisibleFields.Count, grant.Fields);
        selection.SetFields(VisibleFields.Summary | VisibleFields.Details);
        Assert.Equal(VisibleFields.Count, Assert.Single(selection.Grants).Fields);
        selection.Edit(grant.SessionId, "Safe", VisibleFields.Summary);
        Assert.Equal(grant with { Alias = "Safe" }, Assert.Single(selection.Grants));
    }
}
