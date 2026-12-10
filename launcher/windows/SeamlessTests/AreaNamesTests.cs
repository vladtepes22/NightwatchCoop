using BloodborneLauncher.Core.Online;
using BloodborneLauncher.Core.Online.Friends;

/// <summary>The area table behind every status line (Core/Online/AreaNames): known map ids -> names, the chalice dungeons
/// generic, unknown / 0 / text that is no map id -> no area (never a raw id), and the own status carrying the name.</summary>
internal static class AreaNamesTests
{
    private static void Check(bool condition, string message)
    {
        if (!condition) throw new InvalidOperationException("area names: " + message);
    }

    internal static void Run()
    {
        var known = new (string Text, string Name)[]
        {
            ("m21_00_00_00", "Hunter's Dream"), ("m21_01_00_00", "Abandoned Old Workshop"), ("m22_00_00_00", "Hemwick Charnel Lane"),
            ("m23_00_00_00", "Old Yharnam"), ("m24_00_00_00", "Cathedral Ward"), ("m24_01_00_00", "Central Yharnam"),
            ("m24_02_00_00", "Upper Cathedral Ward"), ("m25_00_00_00", "Forsaken Cainhurst Castle"), ("m26_00_00_00", "Nightmare of Mensis"),
            ("m27_00_00_00", "Forbidden Woods"), ("m28_00_00_00", "Yahar'gul, Unseen Village"), ("m32_00_00_00", "Byrgenwerth"),
            ("m33_00_00_00", "Nightmare Frontier"), ("m34_00_00_00", "Hunter's Nightmare"), ("m35_00_00_00", "Research Hall"),
            ("m36_00_00_00", "Fishing Hamlet"),
        };
        foreach (var (text, name) in known)
        {
            Check(AreaNames.Name(text) == name, text + " -> " + AreaNames.Name(text));
            var packed = Convert.ToUInt32(text[1..3]) << 24 | Convert.ToUInt32(text[4..6]) << 16 | Convert.ToUInt32(text[7..9]) << 8 | Convert.ToUInt32(text[10..12]);
            Check(AreaNames.Name(packed) == name, "packed " + text);
        }
        Check(AreaNames.Name("m24_01_00_00 (prologue)") == "Central Yharnam", "a suffix after the id is ignored");
        Check(AreaNames.Name("m21_00_00_00 (prologue)") == "Hunter's Dream", "the Dream in its prologue");
        Check(AreaNames.Name("m29_10_90_00") == "Chalice Dungeons" && AreaNames.Name(0x1d0a5a00) == "Chalice Dungeons", "chalice dungeons are generic");
        foreach (var bad in new[] { null, "", "prologue", "m24_01", "m24-01-00-00", "m99_00_00_00", "m10_00_00_00", "m24_09_00_00", "mxx_yy_zz_ww", "m24_01_00_0x", "Old Town", "m300_1_00_00" })
            Check(AreaNames.Name(bad) == "", "no area for " + (bad ?? "null"));
        Check(AreaNames.Name(0u) == "" && AreaNames.Name(0xFFFFFFFFu) == "" && AreaNames.Name(0x18050000u) == "", "no area for 0 and unknown ids");
        // the friend status line: a known id shows its name, an unknown one leaves the area out (no dangling separator)
        var hosting = new FriendStatus { State = FriendState.Hosting, Area = AreaNames.Name("m24_01_00_00"), Players = 2, Max = 4, Ng = 1 };
        Check(FriendRows.Line(hosting) == "Central Yharnam - 2/4 - NG+1", "friend line: " + FriendRows.Line(hosting));
        var unnamed = hosting with { Area = AreaNames.Name("m99_00_00_00") };
        Check(!FriendRows.Line(unnamed).Contains("m99") && FriendRows.Line(unnamed).EndsWith("2/4 - NG+1", StringComparison.Ordinal) && !FriendRows.Line(unnamed).StartsWith(" ", StringComparison.Ordinal),
            "friend line without an area: " + FriendRows.Line(unnamed));
    }
}
