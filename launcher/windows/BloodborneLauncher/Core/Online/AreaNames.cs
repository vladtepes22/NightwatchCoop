using System.Globalization;

namespace BloodborneLauncher.Core.Online;

/// <summary>The one id -> area name table for status lines (the friends column, the lobby rows). The id is the game's map id
/// as the engine reports it: a packed 0xAABBCCDD, written "mAA_BB_CC_DD" in the party status. A map is named by its AA and BB
/// (the area and its part). The 16 main maps are listed and area 29 is "Chalice Dungeons"; every other id (unknown or 0) has no name, and a
/// line then simply leaves the area out. Names are game text, not translated. Sources: the headstone map groups in
/// engine/gpu/shim/gamedata/derive_flags.cpp (AAB = area * 10 + part), the lamp travel and area check tables, and the
/// place-name rule (map * 100 + part * 10) in the modding notes; the spelling is the randomizer enemy picker's (EnemyCatalog).</summary>
public static class AreaNames
{
    private static readonly Dictionary<int, string> Maps = new()
    {
        [2100] = "Hunter's Dream",
        [2101] = "Abandoned Old Workshop",
        [2200] = "Hemwick Charnel Lane",
        [2300] = "Old Yharnam",
        [2400] = "Cathedral Ward",
        [2401] = "Central Yharnam",
        [2402] = "Upper Cathedral Ward",
        [2500] = "Forsaken Cainhurst Castle",
        [2600] = "Nightmare of Mensis",
        [2700] = "Forbidden Woods",
        [2800] = "Yahar'gul, Unseen Village",
        [3200] = "Byrgenwerth",
        [3300] = "Nightmare Frontier",
        [3400] = "Hunter's Nightmare",
        [3500] = "Research Hall",
        [3600] = "Fishing Hamlet",
    };

    /// <summary>Every dungeon of the Chalice rituals is a map of area 29 (0x1d......, assembled from pieces at load time: the map
    /// id says "a dungeon", not which). Where the status does not name the chalice, they all read like this.</summary>
    public const string ChaliceDungeons = "Chalice Dungeons";

    /// <summary>The chalice goods ids (HolygrailExParam rows, 6100..6539) and their names, as the game's own item texts give
    /// them (read through the save editor's names, saveedit Catalogue "goods": engus). A goods id not listed has no name here
    /// and its dungeon reads "Chalice Dungeons". The longest has 36 characters: the Friends line is cleaned by
    /// <see cref="NameRules.CleanArea"/> (40 text elements, not the 32 of a mods label).</summary>
    private static readonly Dictionary<uint, string> Chalices = new()
    {
        [6100] = "Pthumeru Root Chalice", [6109] = "Pthumeru Chalice",
        [6200] = "Central Pthumeru Root Chalice", [6209] = "Central Pthumeru Chalice",
        [6210] = "Hintertomb Root Chalice", [6219] = "Hintertomb Chalice",
        [6300] = "Lower Pthumeru Root Chalice", [6302] = "Sinister Lower Pthumeru Root Chalice", [6309] = "Lower Pthumeru Chalice",
        [6310] = "Lower Hintertomb Root Chalice", [6312] = "Sinister Hintertomb Root Chalice", [6319] = "Lower Hintertomb Chalice",
        [6401] = "Cursed and Defiled Root Chalice", [6409] = "Defiled Chalice",
        [6420] = "Ailing Loran Root Chalice", [6429] = "Ailing Loran Chalice",
        [6500] = "Pthumeru Ihyll Root Chalice", [6502] = "Sinister Pthumeru Ihyll Root Chalice", [6509] = "Great Pthumeru Ihyll Chalice",
        [6520] = "Lower Ailing Loran Root Chalice", [6522] = "Sinister Lower Loran Root Chalice", [6529] = "Lower Loran Chalice",
        [6530] = "Isz Root Chalice", [6532] = "Sinister Isz Root Chalice", [6539] = "Great Isz Chalice",
    };

    /// <summary>The name of a chalice goods id, "" when the id is 0 or not a known chalice.</summary>
    public static string ChaliceName(uint goods) => Chalices.TryGetValue(goods, out var name) ? name : "";

    /// <summary>Every known chalice name with its goods id (tests, the demo).</summary>
    public static IEnumerable<KeyValuePair<uint, string>> AllChalices => Chalices;

    /// <summary>The packed area a lobby row carries for a dungeon: area 29 with the chalice's goods id in the low 24 bits (no
    /// row field was added: an older launcher reads any area 29 as "Chalice Dungeons"). 0x1d000000 alone: the chalice is not
    /// known. A real dungeon map never has this form here: the launcher builds it, <see cref="PackedArea"/>.</summary>
    public static uint ChaliceArea(uint goods) => 0x1d000000u | (Chalices.ContainsKey(goods) ? goods : 0);

    /// <summary>The name of a packed map id; for area 29 the chalice named in the low 24 bits (<see cref="ChaliceArea"/>), else
    /// "Chalice Dungeons"; "" when the id is 0 or unknown.</summary>
    public static string Name(uint map)
    {
        if (map == 0) return "";
        if (map >> 24 == 29) return ChaliceName(map & 0xffffff) is { Length: > 0 } chalice ? chalice : ChaliceDungeons;
        return Maps.TryGetValue((int)((map >> 24) & 0xFF) * 100 + (int)((map >> 16) & 0xFF), out var name) ? name : "";
    }

    /// <summary>The name of a map written "mAA_BB_CC_DD" (as the party status carries it), "" for anything else
    /// ("prologue", an empty string, a suffix like " (prologue)" after the id is ignored).</summary>
    public static string Name(string? text) => Name(text, 0);

    /// <summary>As <see cref="Name(string?)"/>; in a Chalice Dungeon (area 29) with a known chalice goods id, the chalice's name.</summary>
    public static string Name(string? text, uint chalice) => PackedArea(text, chalice) is var packed && packed != 0 ? Name(packed) : "";

    /// <summary>The packed map id of a status text "mAA_BB_CC_DD" (0 for anything else). A dungeon becomes
    /// <see cref="ChaliceArea"/> (with the chalice, when known); another map keeps its area and part (the lobby row's area).</summary>
    public static uint PackedArea(string? text, uint chalice = 0)
    {
        if (text is null || text.Length < 12 || text[0] != 'm') return 0;
        var parts = text[1..12].Split('_');
        if (parts.Length != 4 || parts.Any(p => p.Length != 2)) return 0;
        uint map = 0;
        foreach (var p in parts)
        {
            if (!byte.TryParse(p, NumberStyles.None, CultureInfo.InvariantCulture, out var b)) return 0;
            map = map << 8 | b;
        }
        if (map >> 24 == 29) return ChaliceArea(chalice);
        return Name(map).Length > 0 ? map & 0xffff0000u : 0;
    }
}
