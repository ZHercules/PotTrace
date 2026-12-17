global using L = PotTrace.Localization.UiLanguage;
using System.ComponentModel;
using System.Globalization;
using System.IO;
using System.Text.Json;
using System.Windows.Data;
using System.Windows.Markup;

namespace PotTrace.Localization;

public sealed class UiLanguage : INotifyPropertyChanged
{
    public static UiLanguage Current { get; } = new();
    private static readonly CultureInfo SystemLanguage = CultureInfo.CurrentUICulture;
    private static readonly Lazy<Dictionary<string, string>> English = new(() =>
    {
        using var stream = typeof(UiLanguage).Assembly.GetManifestResourceStream("PotTrace.English.json")!;
        return JsonSerializer.Deserialize<Dictionary<string, string>>(stream)!;
    });

    public string Code { get; private set; } = "zh-CN";
    public event PropertyChangedEventHandler? PropertyChanged;

    public static string Resolve(string? preference, CultureInfo system) =>
        preference is "zh-CN" or "en-US" ? preference :
        system.TwoLetterISOLanguageName == "zh" ? "zh-CN" : "en-US";

    public static void SetLanguage(string? preference)
    {
        var code = Resolve(preference, SystemLanguage);
        CultureInfo.CurrentUICulture = CultureInfo.GetCultureInfo(code);
        if (code == Current.Code) return;
        Current.Code = code;
        Current.PropertyChanged?.Invoke(Current, new(nameof(Code)));
    }

    // Preview only reads this property. Only the statistics process owns settings writes.
    public static string? ReadPreference(string path)
    {
        try
        {
            using var file = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
            using var document = JsonDocument.Parse(file);
            return document.RootElement.TryGetProperty("Language", out var value) ? value.GetString() : "auto";
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or JsonException or InvalidOperationException)
        {
            return null;
        }
    }

    public static string T(string key) =>
        Current.Code == "en-US" && English.Value.TryGetValue(key, out var text) ? text : key;

    public static string F(FormattableString message) =>
        string.Format(CultureInfo.CurrentCulture, T(message.Format), message.GetArguments());
}

// Bind directly to the language so column headers and context menus work without a DataContext.
[MarkupExtensionReturnType(typeof(string))]
public sealed class TrExtension(string key) : MarkupExtension, IValueConverter
{
    public override object ProvideValue(IServiceProvider serviceProvider) =>
        new System.Windows.Data.Binding(nameof(UiLanguage.Code))
        {
            Source = UiLanguage.Current, Mode = BindingMode.OneWay, Converter = this
        }.ProvideValue(serviceProvider);

    public object Convert(object value, Type targetType, object parameter, CultureInfo culture) => UiLanguage.T(key);
    public object ConvertBack(object value, Type targetType, object parameter, CultureInfo culture) =>
        throw new NotSupportedException();
}
