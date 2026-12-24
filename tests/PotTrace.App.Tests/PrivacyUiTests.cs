using PotTrace.App.Views;
using PotTrace.Storage;
using PotTrace.Core;

namespace PotTrace.App.Tests;

public sealed class PrivacyUiTests
{
    [System.Runtime.InteropServices.DllImport("kernel32.dll")]
    private static extern long GetTickCount64();

    [Fact]
    public void AnonymousStatusExcludesIdleAndExpiresStaleReports()
    {
        var active=Guid.NewGuid();
        var second=Guid.NewGuid();
        var now=GetTickCount64();
        using var map=System.IO.MemoryMappedFiles.MemoryMappedFile.CreateNew(
            @"Local\PotTrace.Status."+second.ToString("D").ToUpperInvariant(),8);
        using var view=map.CreateViewAccessor();
        string State(int code,long age=0)
        {
            view.Write(0,((now-age)<<2)| (uint)code);
            return Services.RecordingStatus.Summary([active,second],[active],false);
        }
        Assert.Equal("记录中",State(1));
        Assert.Equal("部分窗口记录中",State(2));
        Assert.Equal("状态待确认",State(2,4000));
        Assert.Equal("状态待确认",State(3));
        Assert.Equal("未记录",Services.RecordingStatus.Summary([second],[],true));
        Assert.Equal("等待播放",Services.RecordingStatus.Summary([],[],false));
    }

    [Theory]
    [InlineData(2999, false)]
    [InlineData(3000, true)]
    [InlineData(5000, true)]
    public void LongPressOnlyFiresOnceOnRelease(int elapsed, bool expected)
    {
        var gesture = new PrivacyEntryGesture();
        gesture.Press(int.MaxValue - 200);
        Assert.Equal(expected, gesture.Release(unchecked(int.MaxValue - 200 + elapsed)));
        Assert.False(gesture.Release(10000));
    }

    [Fact]
    public void CancellationDisarmsBothEntryMethods()
    {
        var gesture = new PrivacyEntryGesture();
        gesture.Press(10);
        gesture.Cancel();
        Assert.False(gesture.Release(5010));
        gesture.ArmShortcut();
        gesture.Cancel();
        Assert.False(gesture.ReleaseShortcut());
        gesture.ArmShortcut();
        Assert.True(gesture.ReleaseShortcut());
        Assert.False(gesture.ReleaseShortcut());
    }

    [Fact]
    public void PasswordLengthCountsNormalizedScalars()
    {
        Assert.False(PrivacyWindow.ValidPassword(new string('a', 13) + "e\u0301"));
        Assert.True(PrivacyWindow.ValidPassword(new string('a', 14) + "e\u0301"));
        Assert.True(PrivacyWindow.ValidPassword(string.Concat(Enumerable.Repeat("🍏", 128))));
        Assert.False(PrivacyWindow.ValidPassword(new string('a', 129)));
    }

    [Fact]
    public void DetailsRequireBothCountAndDurationAndDateIsOptIn()
    {
        var draft = new PrivacySelection([], false);
        Assert.Equal(VisibleFields.Count | VisibleFields.Played, draft.Fields);
        draft.SetFields(VisibleFields.Summary | VisibleFields.Details);
        Assert.True(draft.Fields.HasFlag(VisibleFields.Details));
        draft.SetFields(draft.Fields & ~VisibleFields.Count);
        Assert.False(draft.Fields.HasFlag(VisibleFields.Details));
        draft.SetFields(VisibleFields.Count | VisibleFields.Details);
        Assert.Equal(VisibleFields.Count, draft.Fields);
    }

    [Fact]
    public void LayoutResetCannotRestoreFieldsAbsentFromPublicRows()
    {
        var nameOnly = new PrivacyMovie("2", "B", null, null, null);
        var visible = new PrivacyLayout().Available([nameOnly]);
        Assert.False(visible.Last);
        Assert.False(visible.Count);
        Assert.False(visible.Played);
        Assert.Equal("Name", visible.Sort);
        Assert.Equal(["A", "B"], visible.Order([nameOnly, new("3", "A", null, null, null)]).Select(x => x.Name));
        Assert.Equal(visible, new PrivacyLayout().Available([]));
    }

    private static PrivacyHistory History(int minutes, bool share = false, bool explicitlyPrivate = false)
    {
        var session = new SessionRecord
        {
            SessionId = Guid.NewGuid(),
            SourcePath = @"C:\test\coast.mp4",
            IsValid = true, EndedUtc = DateTimeOffset.UtcNow,
            PlayedMs = minutes * 60_000
        };
        return new(session, share ? new(session.SessionId, "coast") : null, explicitlyPrivate, false);
    }

    [Fact]
    public void DraftAddsOneSessionWithoutChangingOtherGrantsOrSavedHistory()
    {
        PrivacyHistory[] history = [History(20, true), History(16, true), History(9), History(5)];
        var draft = new PrivacySelection(history, false);
        draft.Set(history[2], true);
        draft.SetFields(VisibleFields.Count | VisibleFields.Played);
        Assert.Equal(3, draft.Count);
        Assert.Equal(1, draft.Added);
        Assert.Equal(45 * 60_000, history.Where(x => draft.Get(x.Session.SessionId) != null).Sum(x => x.Session.PlayedMs));
        Assert.Equal(36 * 60_000, history.Where(x => x.Grant != null).Sum(x => x.Session.PlayedMs));
        Assert.Equal(history[0].Grant, draft.Get(history[0].Session.SessionId));
        Assert.Equal(history[1].Grant, draft.Get(history[1].Session.SessionId));
        Assert.True(draft.RequiresPreview);
        draft.Reviewed = true;
        Assert.False(draft.RequiresPreview);
        Assert.Equal(2, new PrivacySelection(history, false).Count);
        Assert.False(draft.StillCurrent([history[0], history[1] with { Grant = null }, history[2], history[3]]));
    }

    [Fact]
    public void BulkDraftSkipsPrivateAndInProgressAndRequiresFreshPreview()
    {
        var running = History(10);
        running = running with { Session = running.Session with { EndedUtc = null } };
        PrivacyHistory[] history = [History(12), History(14), History(10, explicitlyPrivate: true), running];
        var draft = new PrivacySelection(history, true);
        Assert.Equal((2,(bool?)false),draft.BulkState(history));
        draft.Set(history[0],true);
        Assert.Equal((2,(bool?)null),draft.BulkState(history));
        foreach (var row in history) draft.Set(row, true, true);
        Assert.Equal((2,(bool?)true),draft.BulkState(history));
        Assert.Equal(2, draft.Count);
        Assert.True(draft.Hidden);
        Assert.True(draft.RequiresPreview);
        draft.Reviewed = true;
        Assert.False(draft.RequiresPreview);
        draft.Hidden = false;
        Assert.True(draft.RequiresPreview);
        draft.Reviewed = true;
        draft.Edit(history[0].Session.SessionId, "new", VisibleFields.None);
        Assert.True(draft.RequiresPreview);
        draft.Set(history[2], true);
        draft.Set(running, true);
        Assert.Equal(3, draft.Count);
    }
}
