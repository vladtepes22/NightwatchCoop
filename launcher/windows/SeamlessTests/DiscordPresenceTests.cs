using BloodborneLauncher.Core;

/// <summary>The Discord status (Core/DiscordPresence, Core/LiveGame): the game's status line parsed (old and new form, "none"),
/// the lines for each place, the stats, the party size from the party status, and the activity Discord gets.</summary>
internal static class DiscordPresenceTests
{
    private static void Check(bool condition, string message)
    {
        if (!condition) throw new InvalidOperationException("discord status: " + message);
    }

    private static SeamlessSession.Member M(string name, bool connected = true, bool local = false, uint chalice = 0) =>
        new(name, connected, true, local, 20, "", "", chalice);

    internal static void Run()
    {
        // The game's line: the engine's form, the form before deaths / ng, "none" and anything else.
        var g = LiveGame.Parse("Game status: map 18010000, boss -1, level 62, echoes 300, insight 0, deaths 3, ng 1");
        Check(g == new LiveGameInfo(0x18010000, -1, 62, 300, 0, 3, 1), "full line " + g);
        var old = LiveGame.Parse("Game status: map 18000000, boss 502000, level 52, echoes 12480, insight 9");
        Check(old is { Deaths: -1, Ng: -1, BossName: "Vicar Amelia" }, "line without deaths " + old);
        Check(LiveGame.Parse("Game status: none") == null && LiveGame.Parse("Game status: map zz") == null, "none / garbage");
        Check(!LiveGame.Take("Engine: Game status: area, boss") && LiveGame.Current == null, "a log line that only mentions it");
        Check(LiveGame.Take("Game status: none") && LiveGame.Current == null, "none is taken out of the log");

        var all = new DiscordPresence.Options(true, true, true);
        DiscordPresence.Look Look(LiveGameInfo? game, DiscordPresence.PartyInfo? party = null, DiscordPresence.Options? o = null) =>
            DiscordPresence.Build(o ?? all, game, party);
        LiveGameInfo At(uint map, int boss = -1, int deaths = 0, int ng = 0) => new(map, boss, 40, 0, 0, deaths, ng);

        // Places.
        Check(Look(null).Details == "In the menus", "no world");
        Check(Look(At(0x18010000)).Details == "Exploring Central Yharnam", "area");
        Check(Look(At(0x15000000)).Details == "In the Hunter's Dream", "dream");
        Check(Look(At(0x15010000)).Details == "Exploring Abandoned Old Workshop", "workshop");
        Check(Look(At(0x18000000, 502000)).Details == "Fighting Vicar Amelia", "boss");
        Check(Look(At(0x18000000, 999999)).Details == "Fighting a boss", "unknown boss");
        Check(Look(At(0x1d020100)).Details == "Delving a Chalice Dungeon", "dungeon, chalice unknown");
        var dungeon = new DiscordPresence.PartyInfo("host", 2, 4, 6209, "p");
        Check(Look(At(0x1d020100), dungeon).Details == "Delving the Central Pthumeru Chalice", "dungeon with its chalice");
        Check(Look(At(0x63000000)).Details == "On the hunt", "unknown map");
        Check(Look(At(0x18000000, 502000), o: new(false, true, true)).Details == "On the hunt", "place hidden");

        // Stats.
        Check(Look(At(0x18000000, deaths: 37, ng: 0)).State == "Level 40 \u00b7 37 deaths", "stats " + Look(At(0x18000000, deaths: 37)).State);
        Check(Look(At(0x18000000, deaths: 1, ng: 2)).State == "Level 40 \u00b7 NG+2 \u00b7 1 death", "ng and one death");
        Check(Look(At(0x18000000, deaths: -1, ng: -1)).State == "Level 40", "counters unknown");
        Check(Look(At(0x18000000), o: new(true, false, false)).State == "", "stats hidden");

        // Party.
        var host = new DiscordPresence.PartyInfo("host", 2, 4, 0, "abc");
        var withParty = Look(At(0x18000000, deaths: 5), host);
        Check(withParty is { PartySize: 2, PartyMax: 4, PartyId: "abc", State: "Level 40 \u00b7 5 deaths" }, "party " + withParty);
        Check(Look(At(0x18000000), host, new(true, false, true)).State == "Hosting a party", "party line without stats");
        Check(Look(At(0x18000000), host with { Role = "guest" }, new(true, false, true)).State == "In a party", "guest line");
        Check(Look(At(0x18000000), host, new(true, true, false)).PartyMax == 0, "party hidden");
        Check(Look(At(0x18000000), host with { Max = 0 }).PartyMax == 0, "size limit unknown: no party line");

        // The party from party_status.json.
        SeamlessSession.Status S(string role, string state, int max, params SeamlessSession.Member[] m) =>
            new(role, state, "", "", "", "", "", m, max: max);
        Check(DiscordPresence.PartyOf(null) == null && DiscordPresence.PartyOf(S("off", "off", 4)) == null, "no party");
        Check(DiscordPresence.PartyOf(S("guest", "connecting", 4, M("A"))) == null, "not in the party yet");
        var p = DiscordPresence.PartyOf(S("host", "hosting", 4, M("Host", local: true, chalice: 6209), M("Guest"), M("Gone", connected: false)));
        Check(p is { Role: "host", Connected: 2, Max: 4, Chalice: 6209 }, "host party " + p);
        var q = DiscordPresence.PartyOf(S("guest", "joined", 4, M("Guest", local: true), M("Gone", connected: false), M("Host")));
        Check(q != null && q.Id == p!.Id && q.Id.Length == 24 && !q.Id.Contains("Host"), "one id for the whole party, no names");

        // The activity Discord gets.
        var act = DiscordPresence.ToActivity(withParty, new DateTime(2026, 12, 17, 12, 0, 0, DateTimeKind.Utc));
        Check(act["details"]!.GetValue<string>() == "Exploring Cathedral Ward" && act["state"]!.GetValue<string>() == "Level 40 \u00b7 5 deaths" &&
              act["party"]!["size"]!.ToJsonString() == "[2,4]" && act["timestamps"]!["start"]!.GetValue<long>() == 1797508800 &&
              act["assets"] == null && act["buttons"] == null, "activity " + act.ToJsonString());
        var bare = DiscordPresence.ToActivity(Look(null, o: new(true, false, false)), DateTime.UtcNow);
        Check(bare["state"] == null && bare["party"] == null, "no empty lines or party " + bare.ToJsonString());
        Console.WriteLine("discord status: ok");
    }
}
