using System.IO;
using System.Net;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online;
using BloodborneLauncher.Core.Online.Friends;
using BloodborneLauncher.Core.Online.Lobby;
using BloodborneLauncher.Core.Online.Move;

/// <summary>A guest's game starts with the host's player limit on every way of joining (<see cref="JoinOptions"/>): the host
/// here has 6 players, the guest's own setting says 3, and each path must start the game with 6 (and the 6-seat patch set)
/// while the guest's saved setting stays 3. No network, no game.</summary>
internal static class JoinOptionsTests
{
    private static void Check(bool ok, string what)
    {
        if (!ok) throw new InvalidOperationException("Join options: " + what);
    }

    internal static void Run()
    {
        var root = Path.Combine(Path.GetTempPath(), "nw-join-options-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(root);
        try
        {
            Paths(root);
        }
        finally
        {
            SeamlessSettings.PendingJoin = null;
            SeamlessSettings.PendingHostOptions = null;
            SeamlessSettings.PendingEnv = null;
            SeamlessSettings.HeardHostOptions = null;
            WorldRejoin.Forget();
            try { Directory.Delete(root, true); } catch (IOException) { }
        }
        Console.WriteLine("PASS: a join starts with the host's player limit: lobby, friends, invite, come along, VPN lobby, heard party, VPN move restart, rejoin, refused join; the guest's setting stays");
    }

    private const string Code = "203.0.113.20:9307";

    private static LauncherSettings Guest(string root)
    {
        var s = new LauncherSettings();
        s.Set("user_dir", Path.Combine(root, "user"));
        Directory.CreateDirectory(Path.Combine(root, "user"));
        s.Set("party_mode", "join");
        s.Set("party_max", "3");
        return s;
    }

    /// <summary>One game start as a guest of <see cref="Code"/> with the options a path found; the variables it got.</summary>
    private static Dictionary<string, string> Start(LauncherSettings s, Dictionary<string, string>? options, Dictionary<string, string>? extra = null,
        string code = Code, bool forStart = true)
    {
        var env = new Dictionary<string, string>();
        SeamlessSettings.PendingJoin = (code, "pw");
        SeamlessSettings.PendingHostOptions = options;
        SeamlessSettings.PendingEnv = extra;
        try { SeamlessSettings.Apply(s, env, forStart); }
        finally
        {
            SeamlessSettings.PendingJoin = null;
            SeamlessSettings.PendingHostOptions = null;
            SeamlessSettings.PendingEnv = null;
        }
        return env;
    }

    private static void Six(LauncherSettings s, Dictionary<string, string> env, string path)
    {
        Check(env["BB_PARTY_MAX"] == "6" && env["BB_PARTY_LARGE"] == "2", $"{path}: the game starts with the host's 6 players, got {env["BB_PARTY_MAX"]} (large {env["BB_PARTY_LARGE"]})");
        Check(s.Str("party_max") == "3", path + ": the guest's own saved limit is not changed");
    }

    private static void Paths(string root)
    {
        var s = Guest(root);
        var own = Start(s, null);
        Check(own["BB_PARTY_MAX"] == "3" && own["BB_PARTY_LARGE"] == "0", "nothing known about the host: the guest's own limit");

        // The public lobby's Join: the row's limit and rules.
        var row = new LobbyRow(new byte[16], LobbyRoute.Internet, false, null, 2, 6, "nightwatch-coop-test", "", "Grove", false, new[] { 1, 4 }, 0, 0, 0,
            new byte[65], new byte[64], new byte[16], new byte[65], "ABCD", 0);
        var rowEnv = Start(s, JoinOptions.OfRow(row));
        Six(s, rowEnv, "lobby Join");
        Check(LobbyRows.RulesEnv(row.Rules).All(rule => rowEnv[rule.Key] == rule.Value) && LobbyRows.RulesEnv(row.Rules).Count > 0, "lobby Join: the row's start-up rules too");

        // The friends column's Join, an accepted invite, come along / join with guests: a hosting status with its limit.
        var status = new FriendStatus { State = FriendState.Hosting, Name = "Ashwyn", Players = 2, Max = 6, Build = "nightwatch-coop-test", Code = Code, T = 1, Seq = 1 };
        Six(s, Start(s, JoinOptions.OfParty(status)), "friends column Join");
        var nowMs = DateTimeOffset.UtcNow.ToUnixTimeMilliseconds();
        var invite = Invite.Parse(Invite.Create(status with { Password = "pw" }, nowMs).ToJson());
        Check(invite is { Party.Max: 6 }, "an invite carries the host's limit");
        Six(s, Start(s, JoinOptions.OfParty(invite!.Party)), "invite accepted");
        var message = new PartyMessage(PartyMessageType.ComeAlong, new byte[16], "Ashwyn", Target: "Birch", Party: status);
        Check(message.Party is { Max: 6 }, "a come-along message carries the new party's limit");
        Six(s, Start(s, JoinOptions.OfParty(message.Party!)), "come along / join with guests");
        Check(JoinOptions.OfParty(status with { Max = 0 }) == null && JoinOptions.OfParty(status with { Max = 8 }) == null,
            "a status without a limit the launcher has: no options (the guest's own stays)");
        for (var max = 2; max <= 6; max++)
        {
            var env = Start(s, JoinOptions.OfParty(status with { Max = max }));
            Check(env["BB_PARTY_MAX"] == max.ToString() && env["BB_PARTY_LARGE"] == SeamlessSettings.LargeParty(max.ToString()), "every limit a host can have: " + max);
        }

        // The Nightwatch VPN lobby's Join.
        var game = new LobbyGame { Name = "Grove", Players = 2, Max = 6, Password = false, Build = "nightwatch-coop-test", Own = false, Ip = 0x0500080a, Port = 9307 };
        Six(s, Start(s, JoinOptions.OfLobbyGame(game), code: game.JoinCode), "VPN lobby Join");

        // A party heard on the local network: its row's Join, and Play with the code or address it announces from.
        var announce = new PartyAnnounce(7, 9307, 30, 2, 6, false, true, "nightwatch-coop-test", "Grove", "");
        Six(s, Start(s, PartyDiscovery.AdoptEnv(announce)), "heard party's Join");
        var heard = new[] { new FoundParty(announce, "192.168.1.20", 0), new FoundParty(announce with { Id = 8, Max = 4 }, "192.168.1.31", 0) };
        Check(PartyDiscovery.HeardOptions("192.168.1.20:9307", heard)?["BB_PARTY_MAX"] == "6", "a typed address finds its heard party");
        var lanCode = PartyCodes.Encode(true, false, IPAddress.Parse("192.168.1.20").GetAddressBytes(), 9307, new byte[] { 1, 2, 3, 4, 5, 6 });
        Check(GuestCodes.DecodeParty(lanCode) is { Lan: true }, "a LAN party code for the test");
        Check(PartyDiscovery.HeardOptions(lanCode, heard)?["BB_PARTY_MAX"] == "6", "a LAN party code finds its heard party");
        Check(PartyDiscovery.HeardOptions(PartyCodes.Encode(true, false, IPAddress.Parse("192.168.1.31").GetAddressBytes(), 9307, new byte[6]), heard)?["BB_PARTY_MAX"] == "4",
            "another code, another heard party");
        Check(PartyDiscovery.HeardOptions(PartyCodes.Encode(true, false, IPAddress.Parse("192.168.1.99").GetAddressBytes(), 9307, new byte[6]), heard) == null &&
              PartyDiscovery.HeardOptions(PartyCodes.Encode(true, false, IPAddress.Parse("192.168.1.20").GetAddressBytes(), 9400, new byte[6]), heard) == null &&
              PartyDiscovery.HeardOptions("192.168.1.99:9307", heard) == null && PartyDiscovery.HeardOptions("", heard) == null, "no heard party at that address or port: nothing");
        Check(PartyDiscovery.HeardOptions(lanCode, heard.Append(new FoundParty(announce with { Id = 9 }, "10.0.0.20", 0))) == null,
            "two heard parties a LAN code could mean: nothing is guessed");
        s.Set("party_code", lanCode);
        SeamlessSettings.HeardHostOptions = code => PartyDiscovery.HeardOptions(code, heard);
        var typed = new Dictionary<string, string>();
        SeamlessSettings.Apply(s, typed);
        Six(s, typed, "Play with a typed LAN code of a heard party");
        SeamlessSettings.HeardHostOptions = null;
        var unknown = new Dictionary<string, string>();
        SeamlessSettings.Apply(s, unknown);
        Check(unknown["BB_PARTY_MAX"] == "3", "a typed code nothing tells about: the code carries no limit, the guest's own is used");

        // A refused join leaves the host's options (party_adopt.txt): a look at the variables keeps the file, the start uses it once.
        var adopt = Path.Combine(GameEnvironment.UserDir(s), "party_adopt.txt");
        File.WriteAllText(adopt, "BB_PARTY_MAX=6\n");
        var look = new Dictionary<string, string>();
        SeamlessSettings.Apply(s, look, forStart: false);
        Check(look["BB_PARTY_MAX"] == "6" && File.Exists(adopt), "a look at the variables (the party hashes) does not use up the refused join's options");
        var before = WorldRejoin.LastJoin;
        SeamlessSettings.Apply(s, new Dictionary<string, string>(), forStart: false);
        Check(ReferenceEquals(before, WorldRejoin.LastJoin), "nor does it replace the join to repeat");
        Check(!look.ContainsKey("BB_ONLINE_JOIN_ID"), "nor make a question id");
        var adopted = new Dictionary<string, string>();
        SeamlessSettings.Apply(s, adopted);
        Six(s, adopted, "the join after a refusal");
        Check(!File.Exists(adopt), "the start used the file up");
        Check(WorldRejoin.LastJoin is { HostOptions: { } kept } && kept["BB_PARTY_MAX"] == "6", "the options a refusal left go with the join that is repeated");
        var after = new Dictionary<string, string>();
        SeamlessSettings.Apply(s, after);
        Check(after["BB_PARTY_MAX"] == "3", "once only");
        s.Set("party_code", "");

        // The Nightwatch VPN move's restart: the same host on another route, so the options of the join before it.
        Start(s, JoinOptions.OfRow(row));
        var restart = MoveEnv.Restart(Path.Combine(root, "code.txt"), AskIds.New(), 60);
        Six(s, Start(s, SeamlessSettings.HostOptionsOfLastJoin(Code), restart), "the VPN move's restart");
        Six(s, Start(s, SeamlessSettings.HostOptionsOfLastJoin(" " + Code + " "), restart), "the VPN move's restart, a second time");
        Check(SeamlessSettings.HostOptionsOfLastJoin("203.0.113.99:9307") == null, "another host's code: not this host's options");
        // A member that came in by an invite follows the same way.
        Start(s, JoinOptions.OfParty(invite.Party));
        Six(s, Start(s, SeamlessSettings.HostOptionsOfLastJoin(Code), restart), "an invited member's restart for the move");
        // A member whose own limit already was the host's had no options, and needs none.
        Start(s, null);
        Check(SeamlessSettings.HostOptionsOfLastJoin(Code) == null, "a join without host options has none to repeat");

        // The join again after the host's world was built (WorldRejoin): the first join's options.
        Start(s, JoinOptions.OfRow(row));
        var target = WorldRejoin.LastJoin!;
        Six(s, Start(s, target.HostOptions, code: target.Code), "the join again (rejoin)");

        // Hosting afterwards is the player's own setting again.
        s.Set("party_mode", "host");
        var hosting = new Dictionary<string, string>();
        SeamlessSettings.PendingHostOptions = JoinOptions.OfRow(row);
        try { SeamlessSettings.Apply(s, hosting); }
        finally { SeamlessSettings.PendingHostOptions = null; }
        Check(hosting["BB_PARTY_MAX"] == "3", "a host starts with its own limit, whatever a row said");
    }
}
