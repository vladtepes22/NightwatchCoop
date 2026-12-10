using BloodborneLauncher.Core;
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
        // chalice names: the dungeon's chalice when the status carries its goods id, else the generic line
        Check(AreaNames.Name("m29_10_90_00", 6109) == "Pthumeru Chalice" && AreaNames.Name("m29_10_90_00", 6539) == "Great Isz Chalice" &&
              AreaNames.Name("m29_10_90_00", 6532) == "Sinister Isz Root Chalice", "named chalices");
        Check(AreaNames.Name("m29_10_90_00", 0) == "Chalice Dungeons" && AreaNames.Name("m29_10_90_00", 6110) == "Chalice Dungeons" &&
              AreaNames.Name("m29_10_90_00", 7000) == "Chalice Dungeons", "unknown chalice: generic");
        Check(AreaNames.Name("m24_01_00_00", 6109) == "Central Yharnam" && AreaNames.Name("prologue", 6109) == "", "a chalice id outside a dungeon is ignored");
        Check(AreaNames.AllChalices.Count() == 25 && AreaNames.AllChalices.All(c => c.Key is >= 6100 and <= 6539 && c.Value.EndsWith(" Chalice", StringComparison.Ordinal) &&
              c.Value.Length <= NameRules.MaxAreaElements), "the table: ids 6100..6539, all names fit the area line");
        var longest = AreaNames.AllChalices.MaxBy(c => c.Value.Length).Value;
        Check(longest.Length == 36 && NameRules.CleanArea(longest) == longest && NameRules.CleanLabel(longest) != longest, "the longest name survives the area cleaning");
        // the lobby row: area 29 with the goods id in the low bits; plain maps keep area and part; no name -> 0
        Check(AreaNames.PackedArea("m29_10_90_00", 6209) == 0x1d001841u && AreaNames.Name(AreaNames.PackedArea("m29_10_90_00", 6209)) == "Central Pthumeru Chalice", "chalice area");
        Check(AreaNames.PackedArea("m29_10_90_00") == 0x1d000000u && AreaNames.PackedArea("m29_10_90_00", 123) == 0x1d000000u, "dungeon without a known chalice");
        Check(AreaNames.PackedArea("m24_01_00_00") == 0x18010000u && AreaNames.PackedArea("prologue") == 0 && AreaNames.PackedArea("m99_00_00_00") == 0 && AreaNames.PackedArea(null) == 0,
            "plain maps and unnamed ones");
        var inDungeon = new SeamlessSession.Member("Me", true, true, true, 20, "m29_10_90_00", "", 6309);
        var other = new SeamlessSession.Member("Ash", true, true, false, 40, "m24_01_00_00", "", 0);
        var game = new SeamlessSession.Status("host", "hosting", "", "", "", "", "", new[] { other, inDungeon });
        Check(BloodborneLauncher.Core.Online.Lobby.LobbyHostFeed.AreaOf(game) == 0x1d0018a5u && BloodborneLauncher.Core.Online.Lobby.LobbyHostFeed.AreaOf(null) == 0 &&
              BloodborneLauncher.Core.Online.Lobby.LobbyHostFeed.AreaOf(game with { members = new[] { other } }) == 0, "the lobby offer's area is the local member's");
        var own = OwnStateReader.From(new OwnInputs(true, game, "", false, null, 9307, "", true, 4, "b", "", "Me"));
        Check(own.Area == "Lower Pthumeru Chalice", "the own state names the chalice: " + own.Area);
        var wire = OwnStatus.Build(own);
        Check(wire.Area == "Lower Pthumeru Chalice" && System.Text.Encoding.UTF8.GetString(wire.ToJson()).Contains("\"area\":\"Lower Pthumeru Chalice\""), "the friend status carries the chalice name");
        var json = System.Text.Json.JsonSerializer.Deserialize<SeamlessSession.Status>("{\"role\":\"host\",\"state\":\"hosting\",\"detail\":\"\",\"network\":\"\",\"event\":\"\",\"alert\":\"\",\"guest_code\":\"\",\"members\":[{\"name\":\"Me\",\"connected\":true,\"in_world\":true,\"local\":true,\"ping_ms\":-1,\"area\":\"m29_10_90_00\",\"addr\":\"\",\"chalice\":6109}]}");
        Check(json?.members[0].chalice == 6109, "party_status.json's chalice member field is read");
        // the friend status line: a known id shows its name, an unknown one leaves the area out (no dangling separator)
        var hosting = new FriendStatus { State = FriendState.Hosting, Area = AreaNames.Name("m24_01_00_00"), Players = 2, Max = 4, Ng = 1 };
        Check(FriendRows.Line(hosting) == "Central Yharnam - 2/4 - NG+1", "friend line: " + FriendRows.Line(hosting));
        var unnamed = hosting with { Area = AreaNames.Name("m99_00_00_00") };
        Check(!FriendRows.Line(unnamed).Contains("m99") && FriendRows.Line(unnamed).EndsWith("2/4 - NG+1", StringComparison.Ordinal) && !FriendRows.Line(unnamed).StartsWith(" ", StringComparison.Ordinal),
            "friend line without an area: " + FriendRows.Line(unnamed));
    }
}
