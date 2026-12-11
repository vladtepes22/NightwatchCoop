using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online.Move;

/// <summary>A kicked guest (engine party_link.cpp ban until the host hosts again): the launcher tells every kind of join once
/// per game run (KickWatch); the mailbox join's own refusal notice leaves the kick to it.</summary>
internal static class KickTests
{
    private static void Check(bool ok, string what)
    {
        if (!ok) throw new InvalidOperationException("Kick: " + what);
    }

    internal static void Run()
    {
        static SeamlessSession.Status S(string role, string state, string detail) =>
            new(role, state, detail, "", "", "", "", Array.Empty<SeamlessSession.Member>());
        var w = new KickWatch();
        Check(!w.Observe(null) && !w.Observe(S("guest", "connecting", "")), "nothing before the kick");
        Check(!w.Observe(S("guest", "error", "the party is full")), "another refusal is not a kick");
        Check(!w.Observe(S("host", "error", "kicked by the host")), "only a guest");
        Check(w.Observe(S("guest", "error", "kicked by the host")), "the kick is told");
        Check(!w.Observe(S("guest", "error", "kicked by the host")), "once per run");
        w.Reset();
        Check(w.Observe(S("guest", "error", "kicked by the host")), "a new run that hits the ban is told again");
        Check(JoinFailure.Refusal("guest", "error", "kicked by the host", false) == null, "the mailbox notice leaves the kick to KickWatch");
        Check(JoinFailure.Refusal("guest", "error", "the party is full", false) == "the party is full", "other refusals stay");
        Console.WriteLine("PASS: kicked guest (told once per run for every kind of join; no double notice)");
    }
}

/// <summary>Invade on an Internet lobby row (11 Dec): the host's row says it takes invaders (rule id 8, from bbport.ini
/// party_invaders); the button is offered only without a password (an invader cannot pass the password gate to get the code).</summary>
internal static class InvadeTests
{
    private static void Check(bool ok, string what)
    {
        if (!ok) throw new InvalidOperationException("Invade: " + what);
    }

    internal static void Run()
    {
        var on = BloodborneLauncher.Core.Online.Lobby.LobbyRows.RuleIdsOf(k => k == "party_invaders" ? "1" : "");
        var off = BloodborneLauncher.Core.Online.Lobby.LobbyRows.RuleIdsOf(k => k == "party_invaders" ? "0" : "");
        Check(on.Contains(BloodborneLauncher.Core.Online.Lobby.LobbyRows.RuleInvasions) && !off.Contains(8), "the host's row carries rule 8 while it allows invasions");
        Check(BloodborneLauncher.Core.Online.Lobby.LobbyRows.RulesEnv(new[] { 8 }).SequenceEqual(BloodborneLauncher.Core.Online.Lobby.LobbyRows.RulesEnv(Array.Empty<int>())),
            "rule 8 is not a start-up rule (no launch variable)");
        BloodborneLauncher.Core.Online.Lobby.LobbyRow Row(bool password, params int[] rules) => new(new byte[16], password, password ? new byte[16] : null, 2, 6,
            "nightwatch-coop-test", "", "Grove", false, rules, 0, 0, 0, new byte[65], new byte[64], new byte[16], new byte[65], "ABCD", 0);
        Check(BloodborneLauncher.Core.Online.Lobby.LobbyRows.Invadable(Row(false, 1, 8)), "no password, invasions allowed: Invade");
        Check(BloodborneLauncher.Core.Online.Lobby.LobbyRows.Invadable(Row(true, 8)), "a password: Invade too (an invade request, not the code)");
        Check(!BloodborneLauncher.Core.Online.Lobby.LobbyRows.Invadable(Row(false, 1)), "invasions not allowed: no Invade");
        Console.WriteLine("PASS: invade from the Internet lobby (rule 8 on the host's row, with or without a password)");
    }
}
