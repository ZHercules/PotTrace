using PotTrace.BeautyPreview;
using System.Text.Json;

public class ShortcutTests
{
    [Theory]
    [InlineData('M')]
    [InlineData('O')]
    public void StatisticsCannotTakeTheLastWorkingStudioShortcut(char letter)
    {
        var candidate = new StudioChord(7, letter);
        var defaults = StudioShortcuts.Defaults;
        Assert.True(defaults.ConflictsWithStatistics(new(3,letter), _ => true));
        Assert.True(defaults.ConflictsWithStatistics(candidate, _ => false));
        Assert.False(defaults.ConflictsWithStatistics(candidate, _ => true));
        var changed = defaults with { Panel = new(6,0x70), Original = new(6,0x72) };
        Assert.False(changed.ConflictsWithStatistics(candidate, _ => false));
        Assert.True(changed.ConflictsWithStatistics(changed.Panel, _ => true));
    }

    [Fact]
    public void RegistrationUsesFreeCombinationsAndNeverClaimsTheStatisticsShortcut()
    {
        var keys = StudioShortcuts.Defaults;
        var active = keys.Register(default, (_, _) => true);
        Assert.Equal(3, active.Count);
        Assert.Equal("Ctrl + Alt + M", active[PreviewAction.Panel].Caption);
        Assert.Equal("Ctrl + Alt + B", active[PreviewAction.Toggle].Caption);
        var fallback = keys.Register(default, (_, chord) => chord.Modifiers == 7);
        Assert.Equal("Ctrl + Alt + Shift + M", fallback[PreviewAction.Panel].Caption);
        Assert.Equal("Ctrl + Alt + Shift + O", fallback[PreviewAction.Original].Caption);
        Assert.False(fallback.ContainsKey(PreviewAction.Toggle));
        Assert.Empty(keys.Register(default, (_, _) => false));
        Assert.Contains("已被占用", keys.Hint(fallback, default));
    }

    [Fact]
    public void AlternateBindingsCannotTakeOverExplicitBindingsOrStatistics()
    {
        var keys = StudioShortcuts.Parse("Ctrl+Alt+M", "Ctrl+Alt+Shift+M", "Ctrl+Alt+O", "Ctrl+Z", "Ctrl+Y");
        var stats = StudioChord.Parse("Ctrl+Alt+Shift+O");
        var active = keys.Register(stats, (_, chord) => chord.Modifiers == 7);
        Assert.Equal(PreviewAction.Toggle, Assert.Single(active).Key);
        var custom = StudioShortcuts.Parse("Alt+F7", "Ctrl+F7", "Win+Shift+0", "Ctrl+Shift+Z", "Alt+9");
        active = custom.Register(custom.Panel, (_, _) => true);
        Assert.False(active.ContainsKey(PreviewAction.Panel));
        Assert.Equal(custom.Toggle, active[PreviewAction.Toggle]);
        Assert.Equal(custom.Original, active[PreviewAction.Original]);
        Assert.Empty(custom.Register(default, (_, chord) => chord.Modifiers == 7));
        Assert.Equal(PreviewAction.Undo, custom.EditAction(6, 'Z'));
        Assert.Equal(PreviewAction.Redo, custom.EditAction(1, '9'));
        Assert.Equal(PreviewAction.None, custom.EditAction(2, 'Y'));
        Assert.Equal(PreviewAction.None, custom.EditAction(2, 'Z'));
        Assert.Contains("Ctrl + Shift + Z", custom.Hint(active, custom.Panel));
    }

    [Theory]
    [InlineData(null)]
    [InlineData("M")]
    [InlineData("Ctrl+")]
    [InlineData("Ctrl++H")]
    [InlineData("Ctrl+Ctrl+M")]
    [InlineData("Ctrl+A+B")]
    [InlineData("Foo+M")]
    [InlineData("Ctrl+Enter")]
    [InlineData("Alt+Esc")]
    [InlineData("Alt+F4")]
    [InlineData("Win+L")]
    [InlineData("Ctrl+F12")]
    [InlineData("Ctrl+F01")]
    [InlineData("Ctrl+65")]
    [InlineData("Ctrl+Alt+Shift+B")]
    public void InvalidOrReservedChordsAreRejected(string? text)
        => Assert.Throws<ArgumentException>(() => StudioChord.Parse(text));

    [Fact]
    public void DuplicatesAreRejectedAcrossScopesRegardlessOfOrderOrCase()
    {
        Assert.Equal(new StudioChord(3, 'K'), StudioChord.Parse(" Alt + cTrL + k "));
        Assert.Throws<ArgumentException>(() =>
            StudioShortcuts.Parse("Ctrl+Alt+M", "Ctrl+Alt+B", "Shift+Ctrl+Z", "Ctrl+shift+z", "Ctrl+Y"));
    }

    [Fact]
    public void RejectedBindingsDoNotBlockEditingAnotherAction()
    {
        var previous = StudioShortcuts.Defaults;
        var next = previous with { Panel = StudioChord.Parse("Ctrl+K") };
        var busy = next.Register(default, (_, chord) => chord != next.Panel);
        Assert.Throws<ArgumentException>(() => next.ValidateChange(previous, default, busy, (_, _) => true));
        var changedUndo = next with { Undo = StudioChord.Parse("Alt+F9") };
        changedUndo.ValidateChange(next, default, busy, (action, key) => action == PreviewAction.Undo && key == changedUndo.Undo);
        Assert.Throws<ArgumentException>(() => changedUndo.ValidateChange(next, changedUndo.Undo, busy, (_, _) => true));
        Assert.Throws<ArgumentException>(() => changedUndo.ValidateChange(next, default, busy, (_, _) => false));
    }

    [Fact]
    public void StaleEventsCannotRunAfterEditingOrReleasingHotkeys()
    {
        var custom = StudioShortcuts.Parse("Ctrl+F6", "Alt+F6", "Ctrl+Shift+F6", "Ctrl+Z", "Ctrl+Y");
        var active = custom.Register(default, (_, _) => true);
        int oldPanel = ('M' << 16) | 3;
        Assert.Equal(PreviewAction.Panel, PreviewKeys.Resolve(StudioShortcuts.Defaults.Register(default, (_, _) => true), 'M', oldPanel));
        Assert.Equal(PreviewAction.None, PreviewKeys.Resolve(active, 'M', oldPanel));
        Assert.Equal(PreviewAction.None, PreviewKeys.Resolve(active, 'M', (0x75 << 16) | 1));
        Assert.Equal(PreviewAction.Panel, PreviewKeys.Resolve(active, 'M', (0x75 << 16) | 2));
        Assert.Equal(PreviewAction.Toggle, PreviewKeys.Resolve(active, 'B', (0x75 << 16) | 1));
        var keys = new PreviewKeys();
        keys.Update(true, false);
        Assert.Equal(PreviewAction.Original, keys.Press(PreviewKeys.Resolve(active, 'O', (0x75 << 16) | 6)));
        Assert.Equal(PreviewAction.Restore, keys.Update(true, true, rebind: true));
        Assert.False(keys.Holding);
        active.Clear();
        Assert.Equal(PreviewAction.None, PreviewKeys.Resolve(active, 'O', (0x75 << 16) | 6));
    }

    [Fact]
    public void StudioAndStatisticsUseIndependentFilesForEachDataRoot()
    {
        var folder = Directory.CreateTempSubdirectory("studio-shortcuts-");
        try
        {
            var path = Path.Combine(folder.FullName, "settings.json");
            var pot = new StudioShortcutStore(path, false);
            var mpv = new StudioShortcutStore(path, true);
            Assert.Equal(new StudioChord(3, 'H'), pot.Statistics());
            Assert.Equal(new StudioChord(3, 'P'), mpv.Statistics());
            Assert.Equal(StudioShortcuts.Defaults, mpv.Load());
            Assert.Empty(folder.GetFiles());
            const string settings = """{"Language":"en-US","HotKeyModifiers":5,"HotKey":70,"Other":true}""";
            File.WriteAllText(path, settings);
            Assert.Equal(new StudioChord(5, 'F'), pot.Statistics());
            var custom = StudioShortcuts.Parse("Alt+Ctrl+j", "Ctrl+F7", "Alt+8", "Ctrl+K", "Ctrl+Shift+K");
            mpv.Save(custom);
            Assert.Equal(custom, pot.Load());
            Assert.Equal(settings, File.ReadAllText(path));
            var file = Path.Combine(folder.FullName, "studio-shortcuts.json");
            var json = JsonSerializer.Deserialize<Dictionary<string,string>>(File.ReadAllText(file))!;
            Assert.Equal("Ctrl+Alt+J", json["Panel"]);
            Assert.Equal(5, json.Count);
            using (new FileStream(file, FileMode.Open, FileAccess.Read, FileShare.Read))
                Assert.True(Record.Exception(() => pot.Save(StudioShortcuts.Defaults)) is UnauthorizedAccessException or IOException);
            Assert.Equal(custom, mpv.Load());
            Assert.Empty(folder.GetFiles("*.tmp"));
            pot.Save(StudioShortcuts.Defaults);
            Assert.Equal(StudioShortcuts.Defaults, mpv.Load());
            File.WriteAllText(file, "{");
            Assert.Equal(StudioShortcuts.Defaults, mpv.Load());
            File.WriteAllText(file, """{"Original":"Alt+F4"}""");
            Assert.Equal(StudioShortcuts.Defaults, pot.Load());
            Assert.Equal(settings, File.ReadAllText(path));
        }
        finally { folder.Delete(true); }
    }

    [Fact]
    public void ComparisonChecksTheActualChordIncludingWindowsKeys()
    {
        var chord = StudioChord.Parse("Ctrl+Win+Shift+F9");
        var pressed = new HashSet<int> { 0x11, 0x5c, 0x10, 0x78 };
        Assert.True(chord.IsDown(pressed.Contains));
        foreach (int key in pressed.ToArray())
        {
            pressed.Remove(key);
            Assert.False(chord.IsDown(pressed.Contains));
            pressed.Add(key);
        }
        pressed.Remove(0x5c);
        pressed.Add(0x5b);
        Assert.True(chord.IsDown(pressed.Contains));
    }

    [Fact]
    public void OnlyThePlayerAndThePanelAcceptCommands()
    {
        var keys = new PreviewKeys();
        Assert.Equal(PreviewAction.None, keys.Press(PreviewAction.Panel));
        Assert.Equal(PreviewAction.None, keys.Press(PreviewAction.Toggle));
        Assert.Equal(PreviewAction.None, keys.Press(PreviewAction.Original));
        keys.Update(true, false);
        Assert.Equal(PreviewAction.Panel, keys.Press(PreviewAction.Panel));
        Assert.Equal(PreviewAction.Toggle, keys.Press(PreviewAction.Toggle));
        Assert.Equal(PreviewAction.None, keys.Press(PreviewAction.None));
        keys.Update(false, false);
        Assert.Equal(PreviewAction.None, keys.Press(PreviewAction.Panel));
    }

    [Fact]
    public void HoldOriginalStopsOnAnyKeyReleaseOrOnFocusLoss()
    {
        var keys = new PreviewKeys();
        keys.Update(true, false);
        Assert.Equal(PreviewAction.Original, keys.Press(PreviewAction.Original));
        Assert.Equal(PreviewAction.None, keys.Press(PreviewAction.Original));
        Assert.Equal(PreviewAction.None, keys.Update(true, true));
        Assert.Equal(PreviewAction.Restore, keys.Update(true, false));
        Assert.Equal(PreviewAction.None, keys.Update(true, false));
        Assert.Equal(PreviewAction.Original, keys.Press(PreviewAction.Original));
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
