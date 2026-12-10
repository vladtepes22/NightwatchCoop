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
    /// id says "a dungeon", not which). The status carries no chalice id, so they all read like this.</summary>
    public const string ChaliceDungeons = "Chalice Dungeons";

    /// <summary>The name of a packed map id; "Chalice Dungeons" for area 29; "" when the id is 0 or unknown.</summary>
    public static string Name(uint map)
    {
        if (map == 0) return "";
        if (map >> 24 == 29) return ChaliceDungeons;
        return Maps.TryGetValue((int)((map >> 24) & 0xFF) * 100 + (int)((map >> 16) & 0xFF), out var name) ? name : "";
    }

    /// <summary>The name of a map written "mAA_BB_CC_DD" (as the party status carries it), "" for anything else
    /// ("prologue", an empty string, a suffix like " (prologue)" after the id is ignored).</summary>
    public static string Name(string? text)
    {
        if (text is null || text.Length < 12 || text[0] != 'm') return "";
        var parts = text[1..12].Split('_');
        if (parts.Length != 4 || parts.Any(p => p.Length != 2)) return "";
        uint map = 0;
        foreach (var p in parts)
        {
            if (!byte.TryParse(p, NumberStyles.None, CultureInfo.InvariantCulture, out var b)) return "";
            map = map << 8 | b;
        }
        return Name(map);
    }
}
