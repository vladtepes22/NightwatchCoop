using System.Globalization;
using System.Text;

namespace BloodborneLauncher.Core.Online;

/// <summary>Names that came from another player (friends, invites, lobby rows; friends-security.md 4 D), cleaned before they
/// are shown. The result is plain text for a TextBlock with an explicit FlowDirection; it is never parsed as markup or links.
/// Steps: lone surrogates dropped; NFC; control and format characters dropped (Cc, Cf: bidi embeddings / overrides /
/// isolates, LRM / RLM, zero-width space / joiners, BOM) along with unassigned, private-use and the invisible fillers that
/// are letters by category (Hangul fillers); line breaks and tabs become spaces; combining marks after the second in a row
/// dropped (zalgo); white space collapsed and trimmed; at most N text elements (grapheme clusters), each at most
/// 12 UTF-16 units; empty after all that = the fallback.</summary>
public static class NameRules
{
    public const int MaxNameElements = 24, MaxLabelElements = 32, MaxAreaElements = 40;
    private const int MaxCombiningRun = 2, MaxElementUnits = 12;
    public const string Fallback = "Player";

    /// <summary>A player name: at most 24 text elements, "Player" when nothing is left.</summary>
    public static string Clean(string? text) => Clean(text, MaxNameElements, Fallback);

    /// <summary>A mod label (lobby rows): at most 32 text elements, "" when nothing is left.</summary>
    public static string CleanLabel(string? text) => Clean(text, MaxLabelElements, "");

    /// <summary>An area line of a friend's status (a map or chalice name): at most 40 text elements (the longest chalice name has 36), "" when nothing is left.</summary>
    public static string CleanArea(string? text) => Clean(text, MaxAreaElements, "");

    public static string Clean(string? text, int maxElements, string fallback)
    {
        if (string.IsNullOrEmpty(text)) return fallback;
        // Bound the work before anything else: nothing longer than this can survive the element cap anyway.
        if (text.Length > maxElements * MaxElementUnits * 4) text = text[..(maxElements * MaxElementUnits * 4)];

        var valid = new StringBuilder(text.Length);
        foreach (var rune in Runes(text)) valid.Append(rune.ToString());
        string normal;
        try { normal = valid.ToString().Normalize(NormalizationForm.FormC); }
        catch (ArgumentException) { return fallback; }

        var kept = new StringBuilder(normal.Length);
        var combining = 0;
        var space = false;
        foreach (var rune in Runes(normal))
        {
            if (IsSpace(rune))
            {
                space = kept.Length > 0;
                combining = 0;
                continue;
            }
            var category = Rune.GetUnicodeCategory(rune);
            if (Dropped(rune, category)) continue;
            if (category is UnicodeCategory.NonSpacingMark or UnicodeCategory.SpacingCombiningMark or UnicodeCategory.EnclosingMark)
            {
                if (++combining > MaxCombiningRun) continue;
            }
            else combining = 0;
            if (space)
            {
                kept.Append(' ');
                space = false;
            }
            kept.Append(rune.ToString());
        }

        var result = new StringBuilder();
        var elements = 0;
        var parts = StringInfo.GetTextElementEnumerator(kept.ToString());
        while (parts.MoveNext() && elements < maxElements)
        {
            var element = parts.GetTextElement();
            if (element.Length > MaxElementUnits) continue;
            result.Append(element);
            elements++;
        }
        var cleaned = result.ToString().Trim(' ');
        return cleaned.Length == 0 ? fallback : cleaned;
    }

    private static IEnumerable<Rune> Runes(string text)
    {
        for (var i = 0; i < text.Length;)
        {
            if (Rune.DecodeFromUtf16(text.AsSpan(i), out var rune, out var used) == System.Buffers.OperationStatus.Done)
                yield return rune;
            i += Math.Max(used, 1);
        }
    }

    private static bool IsSpace(Rune rune) =>
        rune.Value is '\t' or '\n' or '\r' or 0x0B or 0x0C or 0x85 or 0x2800 || Rune.GetUnicodeCategory(rune) is
            UnicodeCategory.SpaceSeparator or UnicodeCategory.LineSeparator or UnicodeCategory.ParagraphSeparator;

    private static bool Dropped(Rune rune, UnicodeCategory category) =>
        category is UnicodeCategory.Control or UnicodeCategory.Format or UnicodeCategory.PrivateUse or UnicodeCategory.OtherNotAssigned
            or UnicodeCategory.Surrogate ||
        // invisible but Lo / Mn: Hangul fillers, the combining grapheme joiner, Mongolian variation selectors
        rune.Value is 0x115F or 0x1160 or 0x3164 or 0xFFA0 or 0x034F or (>= 0x180B and <= 0x180F) ||
        // noncharacters
        (rune.Value & 0xFFFE) == 0xFFFE || rune.Value is >= 0xFDD0 and <= 0xFDEF;
}
