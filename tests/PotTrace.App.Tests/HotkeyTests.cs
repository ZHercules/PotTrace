using PotTrace.App.Services;
using PotTrace.Storage;
using Shortcut=PotTrace.Storage.Shortcut;
namespace PotTrace.App.Tests;
public class HotkeyTests
{
    [Fact]
    public void PrivateCommandsUseTheirCurrentBindingsAndRoundTripDigits()
    {
        var keys=new PrivacyShortcuts { Conceal=HotkeyManager.ParseChord("shift+Ctrl+7") };
        Assert.Equal("Ctrl+Shift+7",HotkeyManager.Format(keys.Conceal));
        Assert.Throws<ArgumentException>(()=>HotkeyManager.Parse("Ctrl+Shift+7",keys));
        Assert.Equal((6,0x50),HotkeyManager.Parse("Ctrl+Shift+P",keys));
        Assert.Equal(new Shortcut(3,0x7a),HotkeyManager.ParseChord("Ctrl+Alt+F11"));
        Assert.False(keys.ValidWith(new(6,0x37)));
        Assert.True(keys.ValidWith(new(3,0x48)));
    }

    [Theory]
    [InlineData("Alt++G")]
    [InlineData("Ctrl+Ctrl+K")]
    [InlineData("Ctrl+65")]
    [InlineData("Win+F12")]
    [InlineData("Ctrl+Esc")]
    [InlineData("X")]
    public void InvalidBindingsDoNotDisableAnEntry(string value)
        => Assert.Throws<ArgumentException>(()=>HotkeyManager.ParseChord(value));

    [Fact] public void ShortcutRoundTripsWithoutClaimingUnmodifiedKeys()
    {
        var value=HotkeyManager.Parse("Ctrl+Alt+H");Assert.Equal(3,value.Modifiers);Assert.Equal(0x48,value.Key);
        Assert.Equal("Ctrl+Alt+H",HotkeyManager.Format(value.Modifiers,value.Key));
        Assert.Throws<ArgumentException>(()=>HotkeyManager.Parse("H"));
    }
}
