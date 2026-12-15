using PotTrace.BeautyPreview;

public class ShortcutTests
{
    [Fact]
    public void RegistrationUsesFreeCombinationsAndNeverClaimsTheStatisticsShortcut()
    {
        Assert.Equal(3u, PreviewKeys.Bind('M', _ => true));
        Assert.Equal(7u, PreviewKeys.Bind('M', mask => mask != 3));
        Assert.Equal(7u, PreviewKeys.Bind('O', mask => mask == 7));
        Assert.Equal(0u, PreviewKeys.Bind('B', mask => mask == 7));
        Assert.Equal(0u, PreviewKeys.Bind('O', _ => false));
        Assert.Equal("Ctrl + Alt + Shift + O", PreviewKeys.Caption('O', 7));
        Assert.Equal("Ctrl + Alt + B", PreviewKeys.Caption('B', 3));
        Assert.Equal("已被占用", PreviewKeys.Caption('M', 0));
    }

    [Fact]
    public void OnlyThePlayerAndThePanelAcceptCommands()
    {
        var keys = new PreviewKeys();
        Assert.Equal(PreviewAction.None, keys.Press('M'));
        Assert.Equal(PreviewAction.None, keys.Press('B'));
        Assert.Equal(PreviewAction.None, keys.Press('O'));
        keys.Update(true, false);
        Assert.Equal(PreviewAction.Panel, keys.Press('M'));
        Assert.Equal(PreviewAction.Toggle, keys.Press('B'));
        Assert.Equal(PreviewAction.None, keys.Press('C'));
        keys.Update(false, false);
        Assert.Equal(PreviewAction.None, keys.Press('M'));
    }

    [Fact]
    public void HoldOriginalStopsOnAnyKeyReleaseOrOnFocusLoss()
    {
        var keys = new PreviewKeys();
        keys.Update(true, false);
        Assert.Equal(PreviewAction.Original, keys.Press('O'));
        Assert.Equal(PreviewAction.None, keys.Press('O'));
        Assert.Equal(PreviewAction.None, keys.Update(true, true));
        Assert.Equal(PreviewAction.Restore, keys.Update(true, false));
        Assert.Equal(PreviewAction.None, keys.Update(true, false));
        Assert.Equal(PreviewAction.Original, keys.Press('O'));
        Assert.Equal(PreviewAction.Restore, keys.Update(false, true));
        Assert.Equal(PreviewAction.None, keys.Update(true, true));
    }

    [Fact]
    public void HidingAndShowingDoNotResetTheActiveLook()
    {
        Assert.True(PreviewKeys.ShouldShow(false, false));
        Assert.True(PreviewKeys.ShouldShow(true, true));
        Assert.False(PreviewKeys.ShouldShow(true, false));
    }
}
