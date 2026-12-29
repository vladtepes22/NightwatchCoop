using System.Globalization;
using System.IO;
using System.Reflection;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Windows.Markup;

namespace BloodborneLauncher.Core;

/// <summary>Presentation-only translations; configuration keys and values remain unchanged.</summary>
public static class Localization
{
    /// <summary>The launcher languages, as saved in ui_language, with their own names. Every one but English
    /// is Localization/&lt;code&gt;.json (English text to translation); the settings pages list them in this order.</summary>
    public static readonly IReadOnlyList<(string Code, string Name)> Languages = new[]
    {
        ("en", "English"), ("de", "Deutsch"), ("es", "Español"), ("fr", "Français"), ("it", "Italiano"),
        ("pl", "Polski"), ("pt-BR", "Português (Brasil)"), ("tr", "Türkçe"), ("ru", "Русский"), ("uk", "Українська"),
        ("ja", "日本語"), ("ko", "한국어"), ("zh-CN", "简体中文"), ("zh-TW", "繁體中文"),
    };

    private static IReadOnlyDictionary<string, string> _strings = new Dictionary<string, string>();
    public static string Language { get; private set; } = "en";

    /// <summary>A language's translations, or null for English and for codes not in <see cref="Languages"/>.</summary>
    public static IReadOnlyDictionary<string, string>? Catalog(string language)
    {
        if (language == "en" || !Languages.Any(l => l.Code == language)) return null;
        using var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream($"BloodborneLauncher.Localization.{language}.json")
            ?? throw new InvalidOperationException($"Missing {language} translation resource.");
        return JsonSerializer.Deserialize<Dictionary<string, string>>(stream)!;
    }

    /// <summary>Called before constructing the UI. English is the default, and the fallback for unknown
    /// languages and for any string a language file lacks.</summary>
    public static void Initialize(string language)
    {
        var catalog = Catalog(language);
        _strings = catalog ?? new Dictionary<string, string>();
        Language = catalog == null ? "en" : language;
    }

    public static void Initialize() => InitializeFrom(Paths.ConfigFile);

    /// <summary>The language <paramref name="file"/> (settings.json) names; English when it cannot be read. Runs before
    /// anything can report a fault, so nothing in the file may stop the start.</summary>
    public static void InitializeFrom(string file)
    {
        Initialize("en");
        try
        {
            if (SettingsFile.ReadText(file, out _) is { } text && SettingsFile.IsJsonObject(text) &&
                JsonNode.Parse(text)!["ui_language"] is JsonValue value && value.TryGetValue<string>(out var language))
                Initialize(language);
        }
        catch (Exception)
        {
            // The regular settings loader handles missing or damaged files; do not migrate or save here.
        }
    }

    public static string T(string text) => _strings.TryGetValue(text, out var translated) ? translated : text;
    public static string F(FormattableString text) => string.Format(CultureInfo.CurrentCulture, T(text.Format), text.GetArguments());
}

[MarkupExtensionReturnType(typeof(string))]
public sealed class TrExtension(string text) : MarkupExtension
{
    public override object ProvideValue(IServiceProvider serviceProvider) => Localization.T(text);
}
