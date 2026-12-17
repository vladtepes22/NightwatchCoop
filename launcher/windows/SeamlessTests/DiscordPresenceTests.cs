using BloodborneLauncher.Core;

/// <summary>The Discord status (Core/DiscordPresence, Core/LiveGame): the game's status line parsed ("none" and anything else
/// give no game), the one line for each place ("Hunting in ...", "Fighting ..."), the chalice from the party status, and the
/// activity Discord gets (that line and the timer, nothing else).</summary>
internal static class DiscordPresenceTests
{
    private static void Check(bool condition, string message)
    {
        if (!condition) throw new InvalidOperationException("discord status: " + message);
    }

    internal static void Run()
    {
        // The game's line.
        var g = LiveGame.Parse("Game status: map 18010000, boss 502000, level 62, echoes 300, insight 0");
        Check(g == new LiveGameInfo(0x18010000, 502000) && g.BossName == "Vicar Amelia", "line " + g);
        var named = LiveGame.Parse("Game status: map 18000000, boss 502000, level 62, echoes 300, insight 0, name Vicar Amelia, the Renamed");
        Check(named is { Boss: 502000, Name: "Vicar Amelia, the Renamed", BossName: "Vicar Amelia, the Renamed" }, "the game's own name " + named);
        Check(new LiveGameInfo(0x18000000, 999999, "Mod Boss").BossName == "Mod Boss", "a mod's new boss by the game's name");
        Check(new LiveGameInfo(0x18000000, -1, "stale").BossName == "", "no bar, no name");
        Check(LiveGame.Parse("Game status: none") == null && LiveGame.Parse("Game status: map zz") == null, "none / garbage");
        Check(!LiveGame.Take("Engine: Game status: area, boss") && LiveGame.Current == null, "a log line that only mentions it");
        Check(LiveGame.Take("Game status: none") && LiveGame.Current == null, "none is taken out of the log");

        string Line(LiveGameInfo? game, uint chalice = 0, bool place = true) => DiscordPresence.Build(place, game, chalice).Details;
        LiveGameInfo At(uint map, int boss = -1) => new(map, boss);

        Check(Line(null) == "In the menus", "no world");
        Check(Line(At(0x18010000)) == "Hunting in Central Yharnam", "area");
        Check(Line(At(0x15000000)) == "Resting in the Hunter's Dream", "dream");
        Check(Line(At(0x15010000)) == "Hunting in Abandoned Old Workshop", "workshop");
        Check(Line(At(0x18000000, 502000)) == "Fighting Vicar Amelia", "boss");
        Check(Line(At(0x18000000, 999999)) == "Fighting a boss", "unknown boss");
        Check(Line(At(0x1d020100)) == "Hunting in Chalice Dungeons", "dungeon, chalice unknown");
        Check(Line(At(0x1d020100), 6209) == "Hunting in Central Pthumeru Chalice", "dungeon with its chalice");
        Check(Line(At(0x18000000), 6209) == "Hunting in Cathedral Ward", "a chalice id outside a dungeon is ignored");
        Check(Line(At(0x63000000)) == "Hunting", "unknown map");
        Check(Line(At(0x18000000, 502000), place: false) == "Hunting", "place hidden");

        // The chalice from party_status.json: the local member's.
        SeamlessSession.Member M(string name, bool local, uint chalice) => new(name, true, true, local, 20, "", "", chalice);
        var status = new SeamlessSession.Status("host", "hosting", "", "", "", "", "", new[] { M("Guest", false, 6100), M("Host", true, 6209) });
        Check(DiscordPresence.ChaliceOf(status) == 6209 && DiscordPresence.ChaliceOf(null) == 0, "chalice of the local member");

        // The activity Discord gets: the line and the timer only.
        var act = DiscordPresence.ToActivity(new DiscordPresence.Look("Hunting in Cathedral Ward"),
            new DateTime(2026, 12, 17, 12, 0, 0, DateTimeKind.Utc));
        Check(act["details"]!.GetValue<string>() == "Hunting in Cathedral Ward" && act["timestamps"]!["start"]!.GetValue<long>() == 1797508800 &&
              act["state"] == null && act["party"] == null && act["assets"] == null && act["buttons"] == null, "activity " + act.ToJsonString());
        Console.WriteLine("discord status: ok");
    }
}
