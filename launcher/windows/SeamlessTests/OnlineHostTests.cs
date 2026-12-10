using System.Security.Cryptography;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online;
using BloodborneLauncher.Core.Online.Friends;
using BloodborneLauncher.Core.Online.Lobby;

/// <summary>Who can join an Online party (user, 10 Dec 2026, DECISIONS "replaces the same day's Who can join selector"):
/// always listed and open to friends whatever the old switches say; a password is the one gate, the lobby row shows a lock
/// and friends type it too (the status carries the lock, never the code or the password); only an invite skips it. VPN / LAN
/// keeps its two switches; settings_rev 8 moves its lobby switch out of bbport.ini once; the game start repairs the ini.</summary>
internal static class OnlineHostTests
{
    private static void Check(bool ok, string what)
    {
        if (!ok) throw new InvalidOperationException("Online host: " + what);
    }

    internal static void Run()
    {
        Switches();
        Repair();
        Migration();
        Status();
        Join();
        LobbyRows_();
        Console.WriteLine("PASS: Online host (always listed and open to friends, lock rows, friends type the password, invites skip it, VPN / LAN unchanged, rev 8 step)");
    }

    private static LauncherSettings Settings(string type, string? lanListed = null, bool? friendsOpen = null)
    {
        var s = new LauncherSettings();
        s.Set(HostTypes.TypeKey, type);
        if (lanListed != null) s.Set(CoopHostMode.LanListedKey, lanListed);
        if (friendsOpen is { } f) s.Set(CoopHostMode.FriendsOpenKey, f);
        return s;
    }

    private static void Switches()
    {
        // Online: listed and open to friends, whatever the old keys say.
        foreach (var lan in new string?[] { null, "0", "1" })
        foreach (var friends in new bool?[] { null, false, true })
        {
            var online = Settings(HostTypes.Online, lan, friends);
            Check(CoopHostMode.Listed(online) && CoopHostMode.FriendsOpen(online), $"Online is listed and open to friends (lan {lan}, friends {friends})");
            Check(CoopHostMode.Listed(Settings("", lan, friends)), "the default type (Online) is listed");
        }
        Check(LobbyHostRules.RouteFor(true, true, true, CoopHostMode.Listed(Settings(HostTypes.Online, "0")), false, false, false, null, false) == LobbyRoute.Internet,
            "an Online host whose old lobby switch was off gets an Internet row");
        // VPN / LAN: its own switches, as before.
        Check(!CoopHostMode.Listed(Settings(HostTypes.Lan, "0")) && CoopHostMode.Listed(Settings(HostTypes.Lan, "1")) && CoopHostMode.Listed(Settings(HostTypes.Lan)),
            "VPN / LAN: Show my party follows its switch (on when never set)");
        Check(!CoopHostMode.FriendsOpen(Settings(HostTypes.Lan, friendsOpen: false)) && CoopHostMode.FriendsOpen(Settings(HostTypes.Lan, friendsOpen: true)) &&
              CoopHostMode.FriendsOpen(Settings(HostTypes.Lan)), "VPN / LAN: Friends can see and join follows its switch (on when never set)");
        Check(LobbyHostRules.RouteFor(true, true, true, CoopHostMode.Listed(Settings(HostTypes.Lan, "1")), false, false, true, null, false) == null,
            "a VPN / LAN party is never in the Internet lobby");
    }

    private static void Repair()
    {
        Dictionary<string, string> Ini(string discovery, string open, string lobby, string? invaders = null)
        {
            var d = new Dictionary<string, string> { ["party_discovery"] = discovery, ["party_open"] = open, ["party_vpn_lobby"] = lobby, ["party_vpn"] = "auto" };
            if (invaders != null) d["party_invaders"] = invaders;
            return d;
        }
        bool Run(LauncherSettings s, Dictionary<string, string> ini) =>
            CoopHostMode.Repair(HostTypes.OnVpnRoute(s.Str(HostTypes.TypeKey), s.Str(HostTypes.RouteKey)), CoopHostMode.Listed(s),
                (k, d) => ini.TryGetValue(k, out var v) ? v : d, (k, v) => ini[k] = v);
        // An Online host whose install still has the old "Show my party" off: listed at the game start; invaders untouched.
        var online = Settings(HostTypes.Online, "0", false);
        var hidden = Ini("0", "0", "0", invaders: "1");
        Check(Run(online, hidden) && hidden["party_discovery"] == "1" && hidden["party_open"] == "1" && hidden["party_invaders"] == "1",
            "Online: the game start lists the party (discovery and open on), the in-game invaders switch stays");
        var none = Ini("0", "0", "0");
        Run(online, none);
        Check(!none.ContainsKey("party_invaders"), "the repair never writes party_invaders");
        Check(!Run(online, Ini("1", "1", "0")), "Online, already listed: nothing to repair");
        // On the Nightwatch VPN route the VPN lobby follows too.
        var route = Settings(HostTypes.Online, "0");
        route.Set(HostTypes.RouteKey, "1");
        var vpn = Ini("1", "1", "0");
        Check(HostTypes.OnVpnRoute(route.Str(HostTypes.TypeKey), route.Str(HostTypes.RouteKey)) && Run(route, vpn) && vpn["party_vpn_lobby"] == "1",
            "Online on the VPN route: in the VPN lobby too");
        // VPN / LAN unchanged: its switch off keeps the party out of the lists, on lists it.
        var lanOff = Ini("1", "1", "0");
        Check(Run(Settings(HostTypes.Lan, "0"), lanOff) && lanOff["party_discovery"] == "0" && lanOff["party_open"] == "0", "VPN / LAN, switch off: not listed");
        Check(!Run(Settings(HostTypes.Lan, "0"), Ini("0", "0", "0")), "VPN / LAN, switch off and the ini agrees: nothing to repair");
        Check(!Run(Settings(HostTypes.Lan, "1"), Ini("1", "1", "0")), "VPN / LAN, switch on: listed, never in the VPN lobby");
    }

    private static void Migration()
    {
        Check(IniFile.SettingsRev == 8 && HostTypes.Rev == 8, "the step is part of settings_rev 8 (no rev 9)");
        foreach (var (ini, want) in new[] { ("0", "0"), ("1", "1"), ("", "1") })
        {
            var s = new LauncherSettings();
            Check(CoopHostMode.MigrateLanListed(s, ini) && s.Str(CoopHostMode.LanListedKey) == want, $"party_discovery '{ini}' -> VPN / LAN switch {want}");
        }
        // Once per player: a value already there (another install's launcher, the player's own pick) stays.
        var done = Settings(HostTypes.Lan, "0");
        Check(!CoopHostMode.MigrateLanListed(done, "1") && done.Str(CoopHostMode.LanListedKey) == "0", "a second run changes nothing");
        // A player who switched the old lobby switch off while hosting Online: listed now (Online has no switch), and the
        // switch is kept for VPN / LAN.
        var old = Settings(HostTypes.Online);
        CoopHostMode.MigrateLanListed(old, "0");
        Check(CoopHostMode.Listed(old) && !CoopHostMode.LanListed(old), "Online listed; the old off kept for VPN / LAN");
    }

    private static void Status()
    {
        var code = DemoFriendsTransport.DemoCode(1, true);
        OwnState Host(string password, bool open = true) =>
            new(true, "host", "Old Town", 1, 4, -1, "nightwatch-coop-9.9.9-x", "", "", PartyRoute.Direct, code, password, open, "", "Me");
        var locked = OwnStatus.Build(Host("hunter")) with { T = 1700000000000, Seq = 1 };  // as published
        var json = System.Text.Encoding.UTF8.GetString(locked.ToJson());
        Check(locked is { Locked: true, Code: "", Password: "" } && json.Contains("\"lock\":true") && !json.Contains("code") && !json.Contains("hunter"),
            "a passworded party's status: the lock, never the code or the password");
        Check(FriendStatus.Parse(locked.ToJson()) is { Locked: true, Code: "", Password: "", Open: true }, "the lock is read back (open to friends)");
        var open = OwnStatus.Build(Host("")) with { T = 1700000000000, Seq = 1 };
        Check(open is { Locked: false, Password: "" } && open.Code == code && FriendStatus.Parse(open.ToJson()) is { Locked: false } back && back.Code == code,
            "no password: the code, no lock");
        Check(OwnStatus.Build(Host("hunter", open: false)) is { Locked: false, Code: "" }, "VPN / LAN with friends off: neither");
        // A status with both a code and a lock (not one we send): the code wins, no lock.
        var both = System.Text.Encoding.UTF8.GetBytes(System.Text.Encoding.UTF8.GetString(open.ToJson()).Replace("}", ",\"lock\":true}"));
        Check(FriendStatus.Parse(both) is { Locked: false } mixed && mixed.Code == code, "a lock beside a code is ignored");
        // The strict reader's rules (review T4) hold for "lock" too: a repeated key drops the status, a lock that is not the
        // literal true is no lock.
        byte[] Tweak(string from, string to) => System.Text.Encoding.UTF8.GetBytes(json.Replace(from, to));
        Check(FriendStatus.Parse(Tweak("\"lock\":true", "\"lock\":true,\"lock\":true")) == null, "a repeated lock key: no status");
        Check(FriendStatus.Parse(Tweak("\"lock\":true", "\"lock\":\"true\"")) is { Locked: false } &&
              FriendStatus.Parse(Tweak("\"lock\":true", "\"lock\":1")) is { Locked: false }, "a lock that is not true: no lock");
        var invite = OwnStatus.BuildInvite(Host("hunter"));
        Check(invite is { Password: "hunter", Locked: false } && invite.Code == code && Invite.Parse(Invite.Create(invite, 1700000000000).ToJson()) is { } i &&
              i.Party.Password == "hunter" && i.Party.Code == code, "an invite carries the code and the password");
    }

    private static void Join()
    {
        const string prefix = "nightwatch-coop-9.9.9-";
        var locked = new FriendStatus { State = FriendState.Hosting, Players = 1, Max = 4, Build = prefix + "x", Locked = true, T = 1, Seq = 1 };
        var verdict = JoinGate.Decide(locked, prefix);
        Check(verdict is { Kind: FriendJoin.Join, Code: null, Password: true, Label: "Join" } && verdict.CanJoin, "a friend's passworded party: Join asks the password");
        Check(JoinGate.Decide(locked with { Route = PartyRoute.Vpn }, prefix) is { Password: true, Vpn: true, Label: "Connect and play" }, "on the VPN route: Connect and play");
        Check(JoinGate.Decide(locked with { Players = 4 }, prefix) is { Kind: FriendJoin.Blocked, Label: "Full" }, "a full passworded party blocks");
        Check(JoinGate.Decide(locked with { Build = "nightwatch-coop-0.0.1-x" }, prefix).Kind == FriendJoin.Blocked, "another version blocks");
        Check(JoinGate.Decide(locked with { Locked = false }, prefix).Kind == FriendJoin.Closed, "neither code nor lock: closed");
        var code = DemoFriendsTransport.DemoCode(1, true);
        Check(JoinGate.Decide(locked with { Locked = false, Code = code, Password = "hunter" }, prefix) is { Password: false } invited && invited.Code == code,
            "an invite's party joins with its code, no password asked");
    }

    private static LobbyRow Row(byte[] host, bool password = true) =>
        new(RandomNumberGenerator.GetBytes(16), LobbyRoute.Internet, password, null, 1, 4, "b", "", "Party", false, Array.Empty<int>(), 0, 0, 0,
            Array.Empty<byte>(), Array.Empty<byte>(), host, Array.Empty<byte>(), "ABCD", 1);

    private static void LobbyRows_()
    {
        var friend = RandomNumberGenerator.GetBytes(16);
        var other = RandomNumberGenerator.GetBytes(16);
        var mine = Row(friend);
        Check(LobbyList.OfHost(new[] { Row(other), mine }, friend) == mine, "a friend's passworded party is found by its host key");
        Check(LobbyList.OfHost(new[] { Row(other) }, friend) == null, "no row of the friend: none (ask for an invite)");
        Check(LobbyList.OfHost(new[] { Row(friend), Row(friend) }, friend) == null, "two rows of one key: none, never a guess");
        Check(LobbyList.OfHost(new[] { mine }, null) == null && LobbyList.OfHost(new[] { mine }, FriendCrypto.KeyIdOf(Convert.ToHexString(friend).ToLowerInvariant())) == mine,
            "the friend's hex key id finds the row; none without a key");
        // A password makes the Online party's own row a lock row (pw true, its gate salt): the Join list draws the padlock.
        var saved = P256.Override;
        P256.Override = P256.Cng;
        try
        {
            var me = OnlineIdentity.New();
            var rowId = RandomNumberGenerator.GetBytes(16);
            var (_, sessPub) = P256.Current.NewKeyPair();
            LobbyOffer Offer(string password) => new(LobbyRoute.Internet,
                PartyCodes.Encode(false, password.Length > 0, DemoLobbyTransport.RandomPublic(), GuestCodes.DefaultPort, RandomNumberGenerator.GetBytes(6)),
                password, null, 1, 4, "nightwatch-coop-9.9.9", "", "Me", new[] { 1 }, 0, 0, 0);
            var withPassword = LobbyRows.BuildOwn(Offer("hunter"), rowId, RandomNumberGenerator.GetBytes(16), sessPub, LobbyRows.SignSession(me, rowId, sessPub), me);
            var without = LobbyRows.BuildOwn(Offer(""), rowId, null, sessPub, LobbyRows.SignSession(me, rowId, sessPub), me);
            Check(withPassword?["pw"]?.GetValue<bool>() == true && without?["pw"]?.GetValue<bool>() == false && !withPassword.ToJsonString().Contains("hunter"),
                "a password: the row says pw (a lock), without the password itself; none: open");
        }
        finally { P256.Override = saved; }
    }
}
