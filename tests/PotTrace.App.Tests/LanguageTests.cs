using System.Globalization;
using PotTrace.App.Settings;
using PotTrace.Localization;

namespace PotTrace.App.Tests;

[CollectionDefinition("UI language", DisableParallelization = true)]
public sealed class LanguageCollection { }

[Collection("UI language")]
public sealed class LanguageTests
{
    [Theory]
    [InlineData("auto", "zh-TW", "zh-CN")]
    [InlineData("auto", "fr-FR", "en-US")]
    [InlineData("en-US", "zh-CN", "en-US")]
    [InlineData("zh-CN", "en-US", "zh-CN")]
    [InlineData("invalid", "en-GB", "en-US")]
    public void LanguageOverrideAndSystemFallback(string preference, string system, string expected)
        => Assert.Equal(expected, UiLanguage.Resolve(preference, CultureInfo.GetCultureInfo(system)));

    [Fact]
    public void EnglishTemplatesRetainEveryFormatArgument()
    {
        using var stream = typeof(UiLanguage).Assembly.GetManifestResourceStream("PotTrace.English.json");
        Assert.NotNull(stream);
        using var document = System.Text.Json.JsonDocument.Parse(stream);
        var keys = new HashSet<string>();
        static string[] Arguments(string text) =>
            System.Text.RegularExpressions.Regex.Matches(text, @"\{\d+[^}]*\}")
                .Select(m => m.Value).Order().ToArray();

        foreach (var entry in document.RootElement.EnumerateObject())
        {
            Assert.True(keys.Add(entry.Name), entry.Name);
            var value = entry.Value.GetString();
            Assert.False(string.IsNullOrWhiteSpace(value), entry.Name);
            Assert.Equal(Arguments(entry.Name), Arguments(value));
        }
    }

    [Fact]
    public async Task LegacySettingsAndPreviewShareOnePreference()
    {
        using var directory = new TempFolder();
        var path = Path.Combine(directory.Root, "settings.json");
        var store = new SettingsStore(path);
        await File.WriteAllTextAsync(path, "{\"CompactHeat\":false}");
        var legacy = await store.LoadAsync(default);
        Assert.Equal("auto", legacy.Language);
        await store.SaveAsync(legacy with { Language = "en-US" }, default);
        Assert.Equal("en-US", UiLanguage.ReadPreference(path));
        Assert.False((await store.LoadAsync(default)).CompactHeat);
        await File.WriteAllTextAsync(path, "{");
        Assert.Null(UiLanguage.ReadPreference(path));
    }

    [Fact]
    public void SwitchUpdatesBindingsWithoutTranslatingUserValues()
    {
        var previousCulture = CultureInfo.CurrentUICulture;
        int notifications = 0;
        System.ComponentModel.PropertyChangedEventHandler changed = (_, e) =>
        {
            if(e.PropertyName == nameof(UiLanguage.Code)) notifications++;
        };
        UiLanguage.SetLanguage("zh-CN");
        UiLanguage.Current.PropertyChanged += changed;
        try
        {
            UiLanguage.SetLanguage("en-US");
            Assert.Equal("Settings", UiLanguage.T("设置"));
            var name = "设置 {0}.mp4";
            Assert.Equal("Could not finish: 设置 {0}.mp4", UiLanguage.F($"操作未完成：{name}"));
            UiLanguage.SetLanguage("zh-CN");
            Assert.Equal("设置", UiLanguage.T("设置"));
            Assert.Equal(2, notifications);
        }
        finally
        {
            UiLanguage.Current.PropertyChanged -= changed;
            UiLanguage.SetLanguage("zh-CN");
            CultureInfo.CurrentUICulture = previousCulture;
        }
    }

    private sealed class TempFolder : IDisposable
    {
        public string Root { get; } = Directory.CreateTempSubdirectory().FullName;
        public void Dispose() => Directory.Delete(Root, true);
    }
}
