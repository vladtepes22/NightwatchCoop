using System.IO;
using System.Text;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online;
using BloodborneLauncher.Core.Online.Friends;

/// <summary>The friends logic (Core/Online/Friends): groups and counts, status lines and markers, the status schema and its
/// freshness rule, the Join gate, invites (expiry, replace, mute, block) and their routing, the friend and request caps, the
/// service's publish-on-change, the friends crypto, and the two game files byte for byte.</summary>
internal static class FriendsTests
{
    private const string Prefix = "nightwatch-coop-9.9.9-";

    private static void Check(bool condition, string message)
    {
        if (!condition) throw new InvalidOperationException("friends: " + message);
    }

    internal static void Run()
    {
        StatusSchema();
        Freshness();
        Lines();
        Groups();
        Gate();
        InviteBookRules();
        Routing();
        Caps();
        Service().GetAwaiter().GetResult();
        Names().GetAwaiter().GetResult();
        AppearOffline().GetAwaiter().GetResult();
        Crypto();
        GameFiles();
        Commands();
        RowNames();
        Demo();
        Console.WriteLine("PASS: friends: groups, lines, status schema and freshness, Join gate, invites and routing, caps, service, appear offline (invisible host), crypto, game files");
    }

    private static Friend F(string name, FriendStatus? status, string? code = null)
    {
        var (id, fake) = DemoFriendsTransport.Fake(name);
        return new Friend { KeyId = id, Code = code ?? fake, NoteName = name, Status = status };
    }

    private static FriendStatus Hosting(string area = "Old Town", int players = 2, int max = 4, int ng = 1) => new()
    {
        State = FriendState.Hosting, Area = area, Players = players, Max = max, Ng = ng, Build = Prefix + "abc",
        Code = DemoFriendsTransport.DemoCode(1, false), T = 1, Seq = 1,
    };

    // ---------------------------------------------------------------- the status

    private static void StatusSchema()
    {
        var world = WorldCode.Encode(7, WorldCode.Defaults())!;
        var s = Hosting() with { Name = "Ashwyn", Mods = "nocturne@1.2", World = world, Password = "pw", Route = PartyRoute.Direct, T = 1700000000000, Seq = 5 };
        var back = FriendStatus.Parse(s.ToJson());
        Check(back == s, "a hosting status round-trips");
        var id = new byte[16];
        Check(Encoding.UTF8.GetString((s with { World = "" }).ToJson(id)) ==
              "{\"v\":1,\"t\":1700000000000,\"id\":\"AAAAAAAAAAAAAAAAAAAAAA\",\"seq\":5,\"state\":\"hosting\",\"name\":\"Ashwyn\",\"area\":\"Old Town\"," +
              "\"players\":2,\"max\":4,\"ng\":1,\"build\":\"" + Prefix + "abc\",\"mods\":\"nocturne@1.2\",\"route\":\"direct\",\"code\":\"" + s.Code + "\",\"password\":\"pw\"}",
            "the status JSON, key for key");
        // Not hosting: no party fields leak into the JSON.
        var guest = new FriendStatus { State = FriendState.InParty, Host = "Ashwyn", Name = "Pell", T = 2, Seq = 3, Code = "x", Password = "y", Area = "z" };
        var json = Encoding.UTF8.GetString(guest.ToJson(id));
        Check(!json.Contains("code") && !json.Contains("password") && !json.Contains("area") && json.Contains("\"host\":\"Ashwyn\""), "in a party carries only the host");
        Check(FriendStatus.Parse(guest.ToJson()) is { State: FriendState.InParty, Host: "Ashwyn", Code: "" }, "in a party parses");
        // Refused or cleaned fields.
        Check(FriendStatus.Parse("{\"t\":1,\"seq\":1}"u8) == null, "a status needs a state");
        Check(FriendStatus.Parse("{\"t\":1,\"state\":\"launcher\"}"u8) == null, "a status needs a seq");
        Check(FriendStatus.Parse("{\"v\":2,\"t\":1,\"seq\":1,\"state\":\"launcher\"}"u8) == null, "another version is refused");
        Check(FriendStatus.Parse("{\"t\":1,\"seq\":1,\"state\":\"dancing\"}"u8) == null, "an unknown state is refused");
        Check(FriendStatus.Parse("[1]"u8) == null && FriendStatus.Parse("not json"u8) == null, "not an object");
        var odd = FriendStatus.Parse(Encoding.UTF8.GetBytes(
            "{\"t\":1,\"seq\":1,\"state\":\"hosting\",\"players\":9,\"max\":0,\"ng\":\"1\",\"mods\":\"<b>\",\"world\":\"R2-NOPE\",\"build\":\"a b\",\"code\":\"BBP3\\u0007\",\"extra\":{\"x\":1}}"))!;
        Check(odd.Players == 0 && odd.Max == 0 && odd.Ng == -1 && odd.Mods == "" && odd.World == "" && odd.Build == "" && odd.Code == "",
            "out-of-range or wrong-type fields are dropped, unknown keys ignored");
        Check(FriendStatus.Parse("{\"t\":1,\"seq\":1,\"state\":\"hosting\",\"players\":5,\"max\":3}"u8)!.Players == 3, "players never above max");
        // The join code: strict BBP3 with a public address, or a tunnel address on the VPN route.
        Check(FriendStatus.AcceptJoinCode(DemoFriendsTransport.DemoCode(1, false), PartyRoute.Direct) != null, "a public party code is accepted");
        Check(FriendStatus.AcceptJoinCode(DemoFriendsTransport.DemoCode(1, false), PartyRoute.Vpn) == null, "a public code on the VPN route is refused");
        var tunnel = NetworkRoute.HostAddress(NetworkRoute.Text((10u << 24) | (8u << 16) | 12u), 9307);
        Check(FriendStatus.AcceptJoinCode(tunnel, PartyRoute.Vpn) == tunnel, "a tunnel address on the VPN route");
        Check(FriendStatus.AcceptJoinCode(tunnel, PartyRoute.Direct) == null, "a tunnel address is not an Internet code");
        var lan = NetworkRoute.HostAddress(NetworkRoute.Text((192u << 24) | (168u << 16) | 5u), 9307);
        Check(FriendStatus.AcceptJoinCode(lan, PartyRoute.Vpn) == null && FriendStatus.AcceptJoinCode("x:1", PartyRoute.Vpn) == null, "other addresses are refused");
    }

    private static void Freshness()
    {
        var f = new StatusFreshness();
        Check(f.Accept("a", 5, 100), "first status");
        Check(!f.Accept("a", 5, 100), "the same (seq, t) again is not newer");
        Check(!f.Accept("a", 4, 999), "a lower seq is old whatever its t");
        Check(f.Accept("a", 5, 101), "same seq, later t");
        Check(f.Accept("a", 6, 1), "a higher seq wins over an earlier t");
        Check(f.Accept("b", 1, 1), "senders are separate");
        f.Forget("a");
        Check(f.Accept("a", 1, 1), "a new friendship starts over");
        var seq = new StatusSequencer();
        var one = seq.Next(1000);
        var two = seq.Next(1000);
        var three = seq.Next(500);
        Check(one == 1000 && two == 1001 && three == 1002 && seq.Next(5000) == 5000, "own seq grows with the clock, never back");
    }

    private static void Lines()
    {
        Check(FriendRows.Line(Hosting()) == "Old Town - 2/4 - NG+1", "hosting line");
        Check(FriendRows.Line(Hosting(ng: 0)) == "Old Town - 2/4 - NG", "NG on the first journey (checklist A5)");
        Check(FriendRows.Line(Hosting(area: "", ng: -1)) == "Hosting - 2/4", "no area: Hosting");
        Check(FriendRows.Line(new FriendStatus { State = FriendState.InParty, Host = "Ashwyn" }) == "with Ashwyn", "in a party");
        Check(FriendRows.Line(new FriendStatus { State = FriendState.InParty }) == "In a party", "in a party, host unknown");
        Check(FriendRows.Line(new FriendStatus { State = FriendState.Launcher }) == "In the launcher", "launcher");
        Check(FriendRows.Line(new FriendStatus { State = FriendState.Alone }) == "Playing alone", "alone");
        Check(FriendRows.Line(null) == "Offline", "offline");
        var world = WorldCode.Encode(7, WorldCode.Defaults())!;
        Check(FriendRows.Markers(Hosting() with { Mods = "nocturne@1.2" }).SequenceEqual(new[] { "Nocturne" }), "Nocturne marker");
        Check(FriendRows.Markers(Hosting() with { World = world }).SequenceEqual(new[] { "Randomizer" }), "Randomizer marker");
        Check(FriendRows.Markers(Hosting() with { Route = PartyRoute.Vpn }).SequenceEqual(new[] { "VPN" }), "VPN marker (Open 6)");
        Check(FriendRows.Markers(Hosting() with { Route = PartyRoute.Vpn, Mods = "nocturne@1.2" }).SequenceEqual(new[] { "Nocturne", "VPN" }), "mode then VPN");
        Check(FriendRows.Markers(new FriendStatus { State = FriendState.Alone }).Count == 0, "no marker when not hosting");
        Check(FriendRows.Tail("NWF-0123-4567-89AB-CDEF") == "89AB-CDEF", "code tail: the last two groups (8 symbols)");
        Check(new Friend { KeyId = new string('a', 32), Code = "NWF-0123-4567-89AB-CDEF" }.Tail == "89AB-CDEF", "a friend added before this rule shows the 8-symbol tag from its stored code (nothing stored holds a tag)");
        Check(FriendRows.Tail("NWF-0123-4567-89AB-CDEF").Length == 9 && FriendRows.TagSymbols == 8, "the tag is 8 symbols and a dash");
        Check(FriendRows.TagSymbolsOf("#89ab-cdef") == "89ABCDEF" && FriendRows.TagSymbolsOf(FriendRows.Tail("NWF-0123-4567-89AB-CDEF")) == "89ABCDEF", "a typed tag, with or without # and dash, reads the same");
        Check(FriendRows.Tail("NWF-0123-4567-89AB-CDEF") != FriendRows.Tail("NWF-0123-4567-89AB-CDE0") && FriendRows.Tail("NWF-0123-4567-01AB-CDEF") != FriendRows.Tail("NWF-0123-4567-89AB-CDEF"), "a look-alike differing in the 5th..8th symbol from the end has another tag");
    }

    private static void Groups()
    {
        var friends = new List<Friend>
        {
            F("Ashwyn", Hosting()), F("Corvane", Hosting() with { Route = PartyRoute.Vpn }),
            F("Brannoch", new FriendStatus { State = FriendState.InParty, Host = "Ashwyn" }),
            F("Sefa", new FriendStatus { State = FriendState.Launcher }), F("Odric", new FriendStatus { State = FriendState.Alone }),
            F("Wrenna", null), F("Garrick", null), F("Linnet", null),
        };
        var groups = FriendRows.Groups(friends, Prefix, selfHosting: false);
        Check(groups.Select(g => g.Title).SequenceEqual(new[] { "Hosting - 2", "In a party - 1", "Online - 2", "Offline - 3/8" }),
            "group titles and counts: " + string.Join(" | ", groups.Select(g => g.Title)));
        Check(groups[0].Rows.Select(r => r.Name).SequenceEqual(new[] { "Ashwyn", "Corvane" }), "rows by name");
        Check(groups[3].Rows.Select(r => r.Name).SequenceEqual(new[] { "Garrick", "Linnet", "Wrenna" }), "offline by name");
        var found = FriendRows.Groups(friends, Prefix, false, "ash");
        Check(found.Count == 2 && found[0].Title == "Hosting - 1" && found[1].Title == "Offline - 0/1", "search filters and recounts");
        var tail = friends[5].Tail;
        Check(FriendRows.Groups(friends, Prefix, false, tail.ToLowerInvariant()).SelectMany(g => g.Rows).Any(r => r.Name == "Wrenna"), "search by code tail");
        Check(FriendRows.Groups(Array.Empty<Friend>(), Prefix, false).Count == 0, "no friends, no groups");
        Check(FriendRows.Groups(new[] { F("Sefa", new FriendStatus { State = FriendState.Launcher }) }, Prefix, false)
            .Select(g => g.Title).SequenceEqual(new[] { "Online - 1", "Offline - 0/1" }), "Offline stays with a count of 0");
        // Invite: only while I host, to an online friend not in a party.
        var hostingRows = FriendRows.Groups(friends, Prefix, selfHosting: true).SelectMany(g => g.Rows).ToDictionary(r => r.Name);
        Check(hostingRows["Sefa"].CanInvite && hostingRows["Odric"].CanInvite && hostingRows["Ashwyn"].CanInvite, "invite online friends");
        Check(!hostingRows["Wrenna"].CanInvite && !hostingRows["Brannoch"].CanInvite, "no invite to offline or in-party friends");
        Check(!FriendRows.Groups(friends, Prefix, false).SelectMany(g => g.Rows).Any(r => r.CanInvite), "no invite when not hosting");
    }

    private static void Gate()
    {
        var ok = JoinGate.Decide(Hosting(), Prefix);
        Check(ok.Kind == FriendJoin.Join && ok.Label == "Join" && ok.Code == DemoFriendsTransport.DemoCode(1, false), "a plain join");
        var tunnel = NetworkRoute.HostAddress(NetworkRoute.Text((10u << 24) | (8u << 16) | 12u), 9307);
        var vpn = JoinGate.Decide(Hosting() with { Route = PartyRoute.Vpn, Code = tunnel }, Prefix);
        Check(vpn.Kind == FriendJoin.Join && vpn.Vpn && vpn.Label == "Connect and play", "VPN route: Connect and play");
        Check(JoinGate.Decide(Hosting() with { Code = "" }, Prefix).Kind == FriendJoin.Closed, "not open to friends: no Join");
        Check(JoinGate.Decide(new FriendStatus { State = FriendState.Launcher }, Prefix).Kind == FriendJoin.None, "not hosting: no Join");
        Check(JoinGate.Decide(null, Prefix).Kind == FriendJoin.None, "offline: no Join");
        // Guaranteed failures block.
        var other = JoinGate.Decide(Hosting() with { Build = "nightwatch-coop-0.0.1-x" }, Prefix);
        Check(other.Kind == FriendJoin.Blocked && other.Label == "Different version" && !other.CanJoin, "another version blocks");
        Check(JoinGate.Decide(Hosting() with { Build = Prefix + "beta.1-x" }, Prefix).Kind == FriendJoin.Blocked, "a beta of the version blocks a stable");
        Check(JoinGate.Decide(Hosting(players: 4, max: 4), Prefix) is { Kind: FriendJoin.Blocked, Label: "Full" }, "a full party blocks");
        Check(JoinGate.Decide(Hosting() with { Code = "BBP3-NOPE" }, Prefix) is { Kind: FriendJoin.Blocked, Code: null }, "a code that does not decode blocks");
        // Doubt offers Join anyway.
        var unknown = JoinGate.Decide(Hosting() with { Build = "" }, Prefix);
        Check(unknown.Kind == FriendJoin.JoinAnyway && unknown.Label == "Join anyway" && unknown.Why != null && unknown.CanJoin, "unknown version: Join anyway");
        var mods = JoinGate.Decide(Hosting() with { Mods = "mods:12345678" }, Prefix, s => s.Mods.Length > 0 ? "Other mods" : null);
        Check(mods.Kind == FriendJoin.JoinAnyway && mods.Why == "Other mods", "mods that may differ: Join anyway");
        var vpnDoubt = JoinGate.Decide(Hosting() with { Route = PartyRoute.Vpn, Code = tunnel, Build = "" }, Prefix);
        Check(vpnDoubt.Kind == FriendJoin.JoinAnyway && vpnDoubt.Vpn, "a doubtful VPN party still connects first");
    }

    // ---------------------------------------------------------------- invites

    private static Invite Inv(long t, string id = "AAAAAAAAAAAAAAAAAAAAAA") => new(id, t, Hosting() with { T = t, Seq = 0 });

    private static void InviteBookRules()
    {
        var now = DateTimeOffset.FromUnixTimeMilliseconds(1_800_000_000_000);
        var ms = now.ToUnixTimeMilliseconds();
        var book = new InviteBook();
        var a = book.Receive("a", "Ashwyn", Inv(ms), now, InviteRoute.Popup, out var replaced);
        Check(a != null && replaced == null && a.Expires == now.AddMinutes(5) && book.Current == a, "an invite waits 5 minutes");
        Check(book.Receive("a", "Ashwyn", Inv(ms), now, InviteRoute.Popup, out _) == null, "the same id is taken once");
        Check(book.Expire(now.AddMinutes(4.9)) == null && book.Current == a, "not expired yet");
        Check(book.Expire(now.AddMinutes(5)) == a && book.Current == null, "expired after 5 minutes");
        // Newer replaces older.
        var b = book.Receive("b", "Corvane", Inv(ms, "AQAAAAAAAAAAAAAAAAAAAA"), now, InviteRoute.Popup, out _)!;
        var c = book.Receive("c", "Mireth", Inv(ms, "AgAAAAAAAAAAAAAAAAAAAA"), now, InviteRoute.Popup, out replaced)!;
        Check(replaced == b && book.Current == c, "a newer invite replaces the older");
        // Host stopped hosting.
        Check(book.HostStopped("b") == null && book.HostStopped("c") == c && book.Current == null, "the invite goes when its host stops");
        // Ignore = mute 1 minute.
        var d = book.Receive("d", "Odric", Inv(ms, "AwAAAAAAAAAAAAAAAAAAAA"), now, InviteRoute.Popup, out _)!;
        book.Ignore(d, now);
        Check(book.Current == null && book.IsMuted("d", now.AddSeconds(59)) && !book.IsMuted("d", now.AddSeconds(60)), "Ignore mutes for exactly a minute");
        Check(book.Receive("d", "Odric", Inv(ms + 1000, "BAAAAAAAAAAAAAAAAAAAAA"), now.AddSeconds(30), InviteRoute.Popup, out _) == null, "muted inviter dropped");
        Check(book.Receive("d", "Odric", Inv(ms + 61000, "BQAAAAAAAAAAAAAAAAAAAA"), now.AddSeconds(61), InviteRoute.Popup, out _) != null, "after the minute it comes through");
        Check(book.IsMuted("e", now) == false, "others are not muted");
        // Block = permanent.
        book.Block("d");
        Check(book.Current == null && book.IsBlocked("d"), "block drops the current invite");
        Check(book.Receive("d", "Odric", Inv(ms + 3_600_000, "BgAAAAAAAAAAAAAAAAAAAA"), now.AddHours(1), InviteRoute.Popup, out _) == null, "blocked for good");
        book.Unblock("d");
        Check(!book.IsBlocked("d"), "unblock");
        // Age rules of kind 8.
        Check(book.Receive("f", "Sefa", Inv(ms - 301_000, "BwAAAAAAAAAAAAAAAAAAAA"), now, InviteRoute.Popup, out _) == null, "older than 300 s is dropped");
        Check(book.Receive("f", "Sefa", Inv(ms + 121_000, "CAAAAAAAAAAAAAAAAAAAAA"), now, InviteRoute.Popup, out _) == null, "more than 120 s ahead is dropped");
        var late = book.Receive("f", "Sefa", Inv(ms - 60_000, "CQAAAAAAAAAAAAAAAAAAAA"), now, InviteRoute.Popup, out _)!;
        Check(late.Expires == now.AddMinutes(4), "the 5 minutes count from the invite's time");
        // Names in invites are cleaned.
        var bidi = book.Receive("g", "Ev‮il‬", Inv(ms, "CgAAAAAAAAAAAAAAAAAAAA"), now, InviteRoute.Popup, out _)!;
        Check(bidi.FromName == "Evil", "an inviter's name is cleaned");
        Check(bidi.AskId.Length == 32 && PartyCommandWriter.ValidAskId(bidi.AskId), "the ask id is 32 hex");
        // An invite plaintext round-trips and needs a code.
        var inv = Invite.Create(Hosting(), ms);
        Check(Invite.Parse(inv.ToJson()) is { } parsed && parsed.Id == inv.Id && parsed.T == ms && parsed.Party.Code == inv.Party.Code, "invite JSON round trip");
        Check(Invite.Parse((Hosting() with { Code = "" }).ToJson()) == null, "an invite without a code is refused");
        Check(Invite.Parse(new FriendStatus { State = FriendState.Launcher, T = 1 }.ToJson()) == null, "an invite is a hosting status");
    }

    private static void Routing()
    {
        Check(InviteRouting.Route(true, "host", LauncherView.Visible) == InviteRoute.InGame, "game hosting, launcher visible: in game only");
        Check(InviteRouting.Route(true, "guest", LauncherView.Minimized) == InviteRoute.InGame, "game in a party, minimized: in game");
        Check(InviteRouting.Route(true, "host", LauncherView.Hidden) == InviteRoute.InGame, "game hosting, hidden: in game");
        Check(InviteRouting.Route(false, null, LauncherView.Visible) == InviteRoute.Popup, "launcher visible: pop-up");
        Check(InviteRouting.Route(false, null, LauncherView.Minimized) == InviteRoute.Notification, "minimized: Windows notification");
        Check(InviteRouting.Route(false, null, LauncherView.Hidden) == InviteRoute.Notification, "hidden: Windows notification");
        // T3: a game that is not in a party never reads the question (no status, a stale one, or role off): the launcher's prompts
        Check(InviteRouting.Route(true, null, LauncherView.Visible) == InviteRoute.Popup, "solo game (no fresh status), visible: pop-up");
        Check(InviteRouting.Route(true, null, LauncherView.Hidden) == InviteRoute.Notification, "solo game, hidden: notification");
        Check(InviteRouting.Route(true, "off", LauncherView.Minimized) == InviteRoute.Notification, "party off, minimized: notification");
        Check(InviteRouting.Route(false, "host", LauncherView.Visible) == InviteRoute.Popup, "a status left by a closed game: pop-up");
        // How a pop-up comes up (dialogs and invites): never behind other windows, never taking a game's input.
        Check(PopupFront.Plan(launcherActive: true, gameRunning: false, launcherHidden: false) == PopupPlan.InPlace, "in the launcher: in place");
        Check(PopupFront.Plan(true, true, false) == PopupPlan.InPlace, "in the launcher beside a game (a second screen): in place");
        Check(PopupFront.Plan(false, false, false) == PopupPlan.LauncherToFront, "launcher minimized or behind, no game: the launcher comes to the front");
        Check(PopupFront.Plan(false, true, false) == PopupPlan.AloneOnTop && PopupFront.Plan(false, true, true) == PopupPlan.AloneOnTop, "a game runs: alone above it");
        Check(PopupFront.Plan(false, false, true) == PopupPlan.AloneOnTop, "launcher hidden (--play): alone, the hidden window stays hidden");
        Check(!PopupFront.TakesFocus(PopupPlan.AloneOnTop, gameRunning: true), "above a game: the game keeps the focus");
        Check(PopupFront.TakesFocus(PopupPlan.AloneOnTop, false) && PopupFront.TakesFocus(PopupPlan.LauncherToFront, false) && PopupFront.TakesFocus(PopupPlan.InPlace, true),
            "otherwise it asks for the focus");
    }

    private static void Caps()
    {
        Check(FriendLimits.CanAdd(199) && !FriendLimits.CanAdd(200), "200 friends at most");
        var now = DateTimeOffset.UtcNow;
        Check(FriendLimits.RequestCap(Enumerable.Repeat(now.AddMinutes(-5), 9), now) == null, "9 requests this hour: one more fits");
        Check(FriendLimits.RequestCap(Enumerable.Repeat(now.AddMinutes(-5), 10), now) == "request_limit", "10 an hour");
        Check(FriendLimits.RequestCap(Enumerable.Repeat(now.AddHours(-2), 49), now) == null, "49 today: one more fits");
        Check(FriendLimits.RequestCap(Enumerable.Repeat(now.AddHours(-2), 50), now) == "request_limit", "50 a day");
        Check(FriendLimits.RequestCap(Enumerable.Repeat(now.AddHours(-25), 50), now) == null, "yesterday's do not count");
    }

    // ---------------------------------------------------------------- the service

    private sealed class Recording : IFriendsTransport
    {
        public readonly List<FriendStatus> Published = new();
        public int Hidden;
        public FriendListSnapshot List = new(Array.Empty<FriendIdentity>(), Array.Empty<FriendIdentity>(), Array.Empty<FriendIdentity>(), Array.Empty<string>());
        public readonly List<string> Calls = new();
        public string OwnCode => "NWF-0000-0000-0000-0000";
        public string OwnKeyId => new('0', 32);
        public bool Connected { get; set; } = true;
        public event Action<string, FriendStatus>? StatusReceived;
        public event Action<string>? FriendOffline;
        public event Action<string, Invite>? InviteReceived;
        public event Action? FriendsChanged;
        public event Action<bool>? ConnectionChanged;
        public event Action<int>? SocketsChanged;
        public event Action<int?>? OnlinePlayersChanged;
        public int? OnlinePlayers { get; private set; }
        public void Online(int? n) { OnlinePlayers = n; OnlinePlayersChanged?.Invoke(n); }
        public void Status(string from, FriendStatus s) => StatusReceived?.Invoke(from, s);
        public void Offline(string from) => FriendOffline?.Invoke(from);
        public void Invite(string from, Invite i) => InviteReceived?.Invoke(from, i);
        public void Touch() { FriendsChanged?.Invoke(); ConnectionChanged?.Invoke(true); SocketsChanged?.Invoke(2); }
        public void Start() { }
        public void Stop() { }
        public void Dispose() { }
        public Task RegisterAsync(CancellationToken ct = default) => Task.CompletedTask;
        public Task<FriendIdentity> LookupAsync(string friendCode, CancellationToken ct = default)
        {
            Calls.Add("lookup");
            var (id, code) = DemoFriendsTransport.Fake(friendCode);
            return Task.FromResult(new FriendIdentity(id, code, ""));
        }
        public Task<FriendListSnapshot> ListAsync(CancellationToken ct = default) => Task.FromResult(List);
        public Task<bool> RequestAsync(FriendIdentity to, string myName, CancellationToken ct = default) { Calls.Add("request"); return Task.FromResult(false); }
        public Task AcceptAsync(FriendIdentity from, string myName, CancellationToken ct = default) { Calls.Add("accept"); return Task.CompletedTask; }
        public readonly List<(string Name, string[] To)> Notes = new();
        public string? NotesError;
        public int NotesCut = int.MaxValue;
        public Task<IReadOnlyList<string>> SendNotesAsync(IReadOnlyList<string> keyIds, string myName, CancellationToken ct = default)
        {
            if (NotesError != null) throw new FriendsException(NotesError);
            var sent = keyIds.Take(NotesCut).ToArray();
            Notes.Add((myName, sent));
            return Task.FromResult<IReadOnlyList<string>>(sent);
        }
        public Task DeclineAsync(string keyId, CancellationToken ct = default) => Task.CompletedTask;
        public Task RemoveAsync(string keyId, CancellationToken ct = default) { Calls.Add("remove"); return Task.CompletedTask; }
        public Task BlockAsync(string keyId, CancellationToken ct = default) { Calls.Add("block"); return Task.CompletedTask; }
        public Task UnblockAsync(string keyId, CancellationToken ct = default) => Task.CompletedTask;
        public Task PublishStatusAsync(FriendStatus status, CancellationToken ct = default) { Published.Add(status); return Task.CompletedTask; }
        public Task PublishHiddenAsync(CancellationToken ct = default) { Hidden++; return Task.CompletedTask; }
        public Invite? LastInvite;
        public Task SendInviteAsync(string keyId, Invite invite, CancellationToken ct = default) { Calls.Add("invite"); LastInvite = invite; return Task.CompletedTask; }
    }

    /// <summary>Appear offline = invisible host (user, 10 Dec): saved across restarts, nothing but the hidden state goes out,
    /// no invite comes in, and the host's own invites still carry the code and the password.</summary>
    private static async Task AppearOffline()
    {
        var clock = DateTimeOffset.FromUnixTimeMilliseconds(1_800_000_000_000);
        var t = new Recording();
        var saved = new List<bool>();
        // a launcher that starts with the saved "appear offline"
        var s = new FriendsService(t, () => clock, hidden: true);
        s.HiddenChanged += saved.Add;
        var sefa = DemoFriendsTransport.Fake("Sefa");
        t.List = new FriendListSnapshot(new[] { new FriendIdentity(sefa.KeyId, sefa.Code, "Sefa") }, Array.Empty<FriendIdentity>(), Array.Empty<FriendIdentity>(), Array.Empty<string>());
        Check(s.Hidden, "the saved state is there before anything is sent");
        await s.RefreshAsync();
        await s.UpdateOwnAsync(Own(running: true, role: "host"));
        await s.UpdateOwnAsync(Own(running: true, role: "host", password: ""));
        Check(t.Published.Count == 0 && t.Hidden >= 1, "started hidden: only the hidden state goes out, never a status (no code, no lock)");
        // friends are still seen, and an invite to one carries what it needs: the code and the password
        t.Status(sefa.KeyId, new FriendStatus { State = FriendState.Launcher, Seq = 1, T = 1 });
        Check(s.Find(sefa.KeyId) is { Online: true }, "a hidden player still sees its friends online");
        var hosting = Own(running: true, role: "host");
        var party = OwnStatus.BuildInvite(hosting);
        Check(await s.InviteAsync(sefa.KeyId, party) == null && t.LastInvite is { Party: { State: FriendState.Hosting, Password: "pw", Locked: false, Max: 4 } sent } &&
              sent.Code == hosting.Code, "a hidden host's invite goes out with the code, the password and the player limit");
        Check(JoinGate.Decide(t.LastInvite!.Party, Prefix) is { CanJoin: true, Password: false } gate && gate.Code == hosting.Code,
            "the invited player joins at once: the password is not asked");
        PendingInvite? shown = null;
        s.InviteArrived += p => shown = p;
        t.Invite(sefa.KeyId, Invite.Create(Hosting(), clock.ToUnixTimeMilliseconds()));
        Check(shown == null, "no invite reaches a hidden player");
        Check(saved.Count == 0, "nothing to save until the player switches");
        // back online: the status goes out at once, and the switch is reported for saving
        await s.SetHiddenAsync(false);
        Check(saved.SequenceEqual(new[] { false }) && t.Published.Count == 1 && t.Published[^1].State == FriendState.Hosting, "online again: saved, and the hosting status goes out");
        await s.SetHiddenAsync(false);
        Check(saved.Count == 1, "the same state again saves nothing");
        await s.SetHiddenAsync(true);
        var count = t.Published.Count;
        await s.UpdateOwnAsync(Own(running: true, role: "host", password: ""));
        Check(saved.SequenceEqual(new[] { false, true }) && t.Published.Count == count, "appear offline: saved, and no status goes out");

        // the setting: read back by the next launcher, and what the game is told at a host's start
        var settings = new LauncherSettings();
        Check(!CoopHostMode.AppearOffline(settings) && !CoopHostMode.HiddenHost(settings), "a new player is online");
        settings.Set(CoopHostMode.AppearOfflineKey, "1");
        Check(CoopHostMode.AppearOffline(settings) && !CoopHostMode.HiddenHost(settings), "appear offline without online features hides nothing (there is nothing to hide from)");
        settings.Set(BloodborneLauncher.Core.Online.OnlineService.SettingKey, true);
        Check(CoopHostMode.HiddenHost(settings), "a hidden host");
        settings.Set(CoopHostMode.AppearOfflineKey, "0");
        Check(!CoopHostMode.AppearOffline(settings), "online again");
        var ini = new Dictionary<string, string>();
        CoopHostMode.Apply(isPublic: true, show: true, "auto", (k, v) => ini[k] = v, vpnLobby: false);
        Check(ini["party_vpn_lobby"] == "0" && ini["party_discovery"] == "1" && ini["party_open"] == "1", "a hidden host on the VPN route: not in the VPN's lobby");
        Check(CoopHostMode.Repair(true, true, (k, d) => ini.GetValueOrDefault(k, d), (k, v) => ini[k] = v) && ini["party_vpn_lobby"] == "1",
            "online again at the next start: in the VPN's lobby again");
        Check(!CoopHostMode.Repair(true, true, (k, d) => ini.GetValueOrDefault(k, d), (k, v) => ini[k] = v), "and nothing left to repair");
        Check(CoopHostMode.Repair(true, true, (k, d) => ini.GetValueOrDefault(k, d), (k, v) => ini[k] = v, vpnLobby: false) && ini["party_vpn_lobby"] == "0",
            "hidden at the next start: out of it");
    }

    private static OwnState Own(bool running = false, string role = "", bool open = true, string password = "pw") =>
        new(running, role, "Old Town", 2, 4, 1, Prefix + "x", "", "", PartyRoute.Direct, DemoFriendsTransport.DemoCode(1, password.Length > 0), password, open, "Ashwyn", "Me");

    private static async Task Service()
    {
        var clock = DateTimeOffset.FromUnixTimeMilliseconds(1_800_000_000_000);
        var t = new Recording();
        var s = new FriendsService(t, () => clock);
        var onlineSeen = new List<int?>();
        void Shown(int? n) => onlineSeen.Add(n);
        FriendsService.OnlinePlayersShown += Shown;
        t.Online(DemoFriendsTransport.DemoOnlinePlayers);
        Check(s.OnlinePlayers == 42 && onlineSeen.SequenceEqual(new int?[] { 42 }), "the service exposes the online players");
        t.Online(null);
        Check(s.OnlinePlayers == null && onlineSeen[^1] == null, "and clears them with the socket");
        FriendsService.OnlinePlayersShown -= Shown;
        var ash = DemoFriendsTransport.Fake("Ashwyn");
        var sefa = DemoFriendsTransport.Fake("Sefa");
        t.List = new FriendListSnapshot(new[] { new FriendIdentity(ash.KeyId, ash.Code, "Ash‮wyn"), new FriendIdentity(sefa.KeyId, sefa.Code, "Sefa") },
            new[] { new FriendIdentity(DemoFriendsTransport.Fake("Quillan").KeyId, DemoFriendsTransport.Fake("Quillan").Code, "Quillan") },
            Array.Empty<FriendIdentity>(), Array.Empty<string>());
        await s.RefreshAsync();
        Check(s.Friends.Count == 2 && s.Incoming.Count == 1 && s.Find(ash.KeyId)!.Name == "Ashwyn", "list applied, note names cleaned");
        // My status: published on change only.
        var before = t.Published.Count;
        await s.UpdateOwnAsync(Own());
        await s.UpdateOwnAsync(Own());
        clock = clock.AddSeconds(5);
        await s.UpdateOwnAsync(Own());
        Check(t.Published.Count == before + 1 && t.Published[^1].State == FriendState.Launcher, "same content is not sent again");
        await s.UpdateOwnAsync(Own(running: true, role: "host"));
        var hosting = t.Published[^1];
        // A password (user, 10 Dec): friends type it too, so the status carries the lock, never the code or the password.
        Check(hosting is { State: FriendState.Hosting, Code: "", Password: "", Locked: true } && hosting.Seq > t.Published[^2].Seq, "hosting with a password: the lock only");
        await s.UpdateOwnAsync(Own(running: true, role: "host", password: ""));
        Check(t.Published[^1] is { State: FriendState.Hosting, Password: "", Locked: false, Code.Length: > 0 }, "hosting without a password: the code");
        await s.UpdateOwnAsync(Own(running: true, role: "host", open: false));
        Check(t.Published[^1] is { Code: "", Password: "", Locked: false, State: FriendState.Hosting }, "VPN / LAN's Friends can see and join my party off: no code, no lock");
        await s.UpdateOwnAsync(Own(running: true, role: "guest"));
        Check(t.Published[^1] is { State: FriendState.InParty, Host: "Ashwyn" }, "in a party");
        await s.UpdateOwnAsync(Own(running: true));
        Check(t.Published[^1].State == FriendState.Alone, "playing alone");
        // Appear offline.
        await s.SetHiddenAsync(true);
        var count = t.Published.Count;
        await s.UpdateOwnAsync(Own());
        Check(t.Hidden == 1 && t.Published.Count == count, "hidden: no status goes out");
        await s.SetHiddenAsync(false);
        Check(t.Published.Count == count + 1, "back online: the status goes out at once");
        // Statuses with the freshness rule.
        t.Status(ash.KeyId, Hosting() with { Seq = 10, T = 10 });
        t.Status(ash.KeyId, Hosting(area: "Older") with { Seq = 9, T = 99 });
        Check(s.Find(ash.KeyId)!.Status!.Area == "Old Town", "an older status is ignored");
        t.Status("ffffffffffffffffffffffffffffffff", Hosting());
        Check(s.Find("ffffffffffffffffffffffffffffffff") == null, "a status from a stranger is ignored");
        // Invites: arrive, are dropped when the host stops, and hidden players get none.
        PendingInvite? shown = null, gone = null;
        s.InviteArrived += p => shown = p;
        s.InviteGone += p => gone = p;
        s.RouteNow = () => InviteRoute.Notification;
        t.Invite(ash.KeyId, Invite.Create(Hosting(), clock.ToUnixTimeMilliseconds()));
        Check(shown is { Route: InviteRoute.Notification, FromName: "Ashwyn" }, "an invite arrives on its route");
        t.Status(ash.KeyId, new FriendStatus { State = FriendState.Launcher, Seq = 11, T = 11 });
        Check(gone == shown && s.Invites.Current == null, "the invite goes when the host stops hosting");
        shown = null;
        t.Invite(sefa.KeyId, Invite.Create(Hosting(), clock.ToUnixTimeMilliseconds()));
        clock = clock.AddMinutes(5);
        s.Tick();
        Check(shown != null && gone == shown, "an invite expires on the tick after 5 minutes");
        await s.SetHiddenAsync(true);
        shown = null;
        t.Invite(sefa.KeyId, Invite.Create(Hosting(), clock.ToUnixTimeMilliseconds()));
        Check(shown == null, "appear offline: no invites");
        await s.SetHiddenAsync(false);
        // Sending an invite.
        Check(await s.InviteAsync(sefa.KeyId, new FriendStatus { State = FriendState.Launcher }) != null, "invite only while hosting");
        t.Status(sefa.KeyId, new FriendStatus { State = FriendState.Launcher, Seq = 1, T = 1 });
        Check(await s.InviteAsync(sefa.KeyId, Hosting()) == null && t.Calls.Contains("invite"), "invite an online friend");
        // Remove / block renew the party secret.
        var renewals = 0;
        s.SecretRenewalNeeded += () => renewals++;
        await s.RemoveAsync(DemoFriendsTransport.Fake("Dovemere").KeyId);
        Check(renewals == 0, "cancelling my own request renews nothing");
        t.List = t.List with { Friends = t.List.Friends.Where(f => f.KeyId != sefa.KeyId).ToList() };
        await s.RemoveAsync(sefa.KeyId);
        Check(renewals == 1 && s.Find(sefa.KeyId) == null, "remove: gone, secret renewed");
        t.List = t.List with { Friends = Array.Empty<FriendIdentity>(), Blocked = new[] { ash.KeyId } };
        await s.BlockAsync(ash.KeyId);
        Check(renewals == 2 && s.Invites.IsBlocked(ash.KeyId), "block: secret renewed, invites stop");
        // Add friend: strict code first, self, cap.
        Check((await s.AddAsync("hello", "Me")).Error != null && !t.Calls.Contains("lookup"), "a bad code is refused before any call");
        Check((await s.AddAsync(t.OwnCode, "Me")).Error == "That is your own friend code.", "own code");
        var full = new List<FriendIdentity>();
        for (var i = 0; i < FriendLimits.MaxFriends; i++)
        {
            var (id, code) = DemoFriendsTransport.Fake("cap" + i);
            full.Add(new FriendIdentity(id, code, "F" + i));
        }
        t.List = t.List with { Friends = full };
        await s.RefreshAsync();
        Check(s.Friends.Count == FriendLimits.MaxFriends, "200 friends kept");
        Check((await s.AddAsync(DemoFriendsTransport.Fake("new").Code, "Me")).Error!.Contains("200"), "the 201st friend is refused");
        Check((await s.AcceptAsync(t.List.Incoming[0], "Me"))!.Contains("200"), "accepting at the cap is refused");
        t.List = t.List with { Friends = full.Concat(new[] { new FriendIdentity(DemoFriendsTransport.Fake("over").KeyId, DemoFriendsTransport.Fake("over").Code, "Over") }).ToList() };
        await s.RefreshAsync();
        Check(s.Friends.Count == FriendLimits.MaxFriends, "a list above the cap is cut at 200");
        t.List = t.List with { Friends = Array.Empty<FriendIdentity>() };
        await s.RefreshAsync();
        var fresh = DemoFriendsTransport.Fake("fresh").Code;
        Check((await s.AddAsync(fresh, "Me")).Error == null && t.Calls.Contains("request"), "add friend sends a request");
        t.Touch();
        Check(s.OtherWindows == 1, "also open elsewhere");
    }

    // ---------------------------------------------------------------- names

    /// <summary>A friend's row keeps the last name the friend set: offline, after a launcher restart, and after a rename made
    /// while this player was away; my own renames reach my friends' lists as new notes.</summary>
    private static async Task Names()
    {
        var dir = Path.Combine(Path.GetTempPath(), "nw-friend-names-" + Guid.NewGuid().ToString("N")[..8]);
        var file = Path.Combine(dir, "online-friend-names.json");
        try
        {
            var clock = DateTimeOffset.FromUnixTimeMilliseconds(1_800_000_000_000);
            var odric = DemoFriendsTransport.Fake("Odric");
            var mireth = DemoFriendsTransport.Fake("Mireth");
            // Both were added under the names their launchers picked for them.
            var list = new FriendListSnapshot(new[] { new FriendIdentity(odric.KeyId, odric.Code, "Hunter-b4e3", 1000), new FriendIdentity(mireth.KeyId, mireth.Code, "Hunter-77aa", 1000) },
                Array.Empty<FriendIdentity>(), Array.Empty<FriendIdentity>(), Array.Empty<string>());
            FriendStatus Online(string name, long t) => new() { State = FriendState.Launcher, Name = name, T = t, Seq = t };
            string Row(FriendsService service, string keyId) =>
                service.Groups(Prefix, false).SelectMany(g => g.Rows).Single(r => r.KeyId == keyId) is var row ? row.Name + "|" + row.Line : "";

            var t = new Recording { List = list };
            var s = new FriendsService(t, () => clock) { Names = new FriendNames(file) };
            await s.RefreshAsync();
            Check(Row(s, odric.KeyId) == "Hunter-b4e3|Offline", "never seen online: the note's name");
            t.Status(odric.KeyId, Online("Hunter-b4e3", 2000));
            t.Status(odric.KeyId, Online("Odric", 3000));
            Check(Row(s, odric.KeyId) == "Odric|In the launcher", "a rename shows at once");
            t.Offline(odric.KeyId);
            Check(Row(s, odric.KeyId) == "Odric|Offline", "offline: the last name he set, not the one he was added under");
            t.Status(odric.KeyId, Online("Odric", 3500));
            t.Offline(odric.KeyId);
            Check(Row(s, odric.KeyId) == "Odric|Offline", "appear offline after a rename: the same");
            t.Connected = false;
            t.Touch();  // the list again
            Check(Row(s, odric.KeyId) == "Odric|Offline" && Row(s, mireth.KeyId) == "Hunter-77aa|Offline", "a list refresh keeps it");
            Check(GameBridge.Rows(s.Friends, false).Any(r => r.Name == "Odric"), "the game's Friends page gets the same name");
            s.Dispose();

            // A launcher restart: the friend is offline, the list still holds the note of the day he was added.
            var t2 = new Recording { List = list };
            var s2 = new FriendsService(t2, () => clock) { Names = new FriendNames(file) };
            await s2.RefreshAsync();
            Check(Row(s2, odric.KeyId) == "Odric|Offline", "after a restart: the last name he set");
            // He renamed while this launcher was closed and is online now: his status says it.
            t2.Status(odric.KeyId, Online("Odric-II", 9000));
            t2.Offline(odric.KeyId);
            Check(Row(s2, odric.KeyId) == "Odric-II|Offline", "renamed while I was away, seen online since: the new name stays");
            // He renamed while this launcher was closed and is offline now: his launcher sent a new note, newer than what was seen.
            t2.List = list with { Friends = new[] { new FriendIdentity(odric.KeyId, odric.Code, "Odric-III", 12_000), list.Friends[1] } };
            await s2.RefreshAsync();
            Check(Row(s2, odric.KeyId) == "Odric-III|Offline", "renamed while I was away and offline now: the newer note's name");
            // An older note never wins over a newer status name (a server that kept the first note).
            t2.Status(mireth.KeyId, Online("Mireth", 5000));
            t2.Offline(mireth.KeyId);
            await s2.RefreshAsync();
            Check(Row(s2, mireth.KeyId) == "Mireth|Offline", "the first note is older than the name seen: the name seen");
            // Back to a name seen before the note: the status is newer than the note, and that is remembered.
            t2.Status(odric.KeyId, Online("Odric-II", 15_000));
            t2.Offline(odric.KeyId);
            Check(Row(s2, odric.KeyId) == "Odric-II|Offline", "a status newer than the note wins again");
            s2.Dispose();
            var s3 = new FriendsService(new Recording { List = t2.List }, () => clock) { Names = new FriendNames(file) };
            await s3.RefreshAsync();
            Check(Row(s3, odric.KeyId) == "Odric-II|Offline" && Row(s3, mireth.KeyId) == "Mireth|Offline", "and after the next restart");
            // A removed friend leaves the file.
            await s3.RemoveAsync(odric.KeyId);
            Check(!File.ReadAllText(file).Contains(odric.KeyId) && File.ReadAllText(file).Contains(mireth.KeyId), "a removed friend's name is forgotten");
            s3.Dispose();
            File.WriteAllText(file, "{\"" + mireth.KeyId + "\":[\"x\",");
            Check(new FriendNames(file).Seen(mireth.KeyId) == null, "a damaged file reads as nothing remembered");
            File.WriteAllText(file, "{\"" + mireth.KeyId + "\":[\"Mi\u202Ereth\",7,\"\"],\"nokey\":[\"a\",1,\"\"]}");
            Check(new FriendNames(file).Seen(mireth.KeyId) is ("Mireth", 7) && new FriendNames(file).Seen("nokey") == null, "names read from the file are cleaned, other keys skipped");

            // My own renames: each friend gets a new note once, and again after the next rename.
            File.Delete(file);
            var t4 = new Recording { List = list };
            var s4 = new FriendsService(t4, () => clock) { Names = new FriendNames(file) };
            await s4.RefreshAsync();
            Check(t4.Notes.Count == 0, "no name yet: no notes");
            await s4.UpdateOwnAsync(Own());
            Check(t4.Notes.Count == 1 && t4.Notes[0].Name == "Me" && t4.Notes[0].To.Length == 2, "the notes of friends made before carry my name now");
            await s4.UpdateOwnAsync(Own());
            await s4.RefreshAsync();
            Check(t4.Notes.Count == 1, "current notes are not sent again");
            await s4.UpdateOwnAsync(Own() with { Name = "Me-too" });
            Check(t4.Notes.Count == 2 && t4.Notes[1] is { Name: "Me-too", To.Length: 2 }, "a rename: a new note for every friend");
            await s4.SetHiddenAsync(true);
            await s4.UpdateOwnAsync(Own() with { Name = "Unseen" });
            Check(t4.Notes.Count == 3 && t4.Notes[2].Name == "Unseen", "a rename while appearing offline reaches the friends' lists too");
            await s4.SetHiddenAsync(false);
            // A failure waits five minutes; what went out is not sent twice.
            t4.NotesError = "offline";
            await s4.UpdateOwnAsync(Own() with { Name = "Later" });
            t4.NotesError = null;
            await s4.UpdateOwnAsync(Own() with { Name = "Later" });
            Check(t4.Notes.Count == 3, "after a failure the next try waits");
            clock += FriendsService.NotesRetry;
            t4.NotesCut = 1;
            await s4.UpdateOwnAsync(Own() with { Name = "Later" });
            t4.NotesCut = int.MaxValue;
            clock += FriendsService.NotesRetry;
            await s4.UpdateOwnAsync(Own() with { Name = "Later" });
            Check(t4.Notes.Count == 5 && t4.Notes[3].To.Length == 1 && t4.Notes[4].To.Length == 1 && t4.Notes[3].To[0] != t4.Notes[4].To[0],
                "a part that went out is kept: only the rest is sent again");
            s4.Dispose();
            // A restart knows which notes are current; an accepted request's note carries the name it was accepted under.
            var quillan = DemoFriendsTransport.Fake("Quillan");
            var t5 = new Recording { List = list with { Incoming = new[] { new FriendIdentity(quillan.KeyId, quillan.Code, "Quillan") } } };
            var s5 = new FriendsService(t5, () => clock) { Names = new FriendNames(file) };
            await s5.RefreshAsync();
            await s5.UpdateOwnAsync(Own() with { Name = "Later" });
            Check(t5.Notes.Count == 0, "after a restart nothing is sent while the notes are current");
            t5.List = t5.List with { Friends = list.Friends.Append(t5.List.Incoming[0]).ToList(), Incoming = Array.Empty<FriendIdentity>() };
            Check(await s5.AcceptAsync(new FriendIdentity(quillan.KeyId, quillan.Code, "Quillan"), "Later") == null && s5.Friends.Count == 3 && t5.Notes.Count == 0,
                "an accept's own note is current");
            // A server without the route: asked once.
            t5.NotesError = "not_found";
            await s5.UpdateOwnAsync(Own() with { Name = "Old-server" });
            t5.NotesError = null;
            clock += FriendsService.NotesRetry + FriendsService.NotesRetry;
            await s5.UpdateOwnAsync(Own() with { Name = "Old-server" });
            Check(t5.Notes.Count == 0, "a server without notes is not asked again");
            s5.Dispose();
        }
        finally
        {
            try { Directory.Delete(dir, true); } catch (IOException) { }
        }
    }

    // ---------------------------------------------------------------- crypto

    private static void Crypto()
    {
        var a = OnlineIdentity.New();
        var b = OnlineIdentity.New();
        var bAtA = FriendCrypto.Check(a, B64u.Encode(b.KeyId), B64u.Encode(b.SignPub), B64u.Encode(b.DhPub), B64u.Encode(b.DhSig), b.FriendCode)!;
        var aAtB = FriendCrypto.Check(b, B64u.Encode(a.KeyId), B64u.Encode(a.SignPub), B64u.Encode(a.DhPub), B64u.Encode(a.DhSig))!;
        Check(bAtA.ChannelKey.AsSpan().SequenceEqual(aAtB.ChannelKey), "both sides get one channel key");
        Check(bAtA.KeyIdHex == FriendCrypto.Hex(b.KeyId) && bAtA.Code == b.FriendCode, "key id and code");
        Check(FriendCrypto.Check(a, B64u.Encode(b.KeyId), B64u.Encode(b.SignPub), B64u.Encode(b.DhPub), B64u.Encode(b.DhSig), a.FriendCode) == null, "another code is refused");
        Check(FriendCrypto.Check(a, B64u.Encode(a.KeyId), B64u.Encode(b.SignPub), B64u.Encode(b.DhPub), B64u.Encode(b.DhSig)) == null, "a key id that is not the key's is refused");
        Check(FriendCrypto.Check(a, B64u.Encode(b.KeyId), B64u.Encode(b.SignPub), B64u.Encode(a.DhPub), B64u.Encode(b.DhSig)) == null, "a dh key not signed by it is refused");
        // Notes.
        var note = FriendCrypto.SealNote(a, bAtA, "Ash‮wyn", 1);
        Check(FriendCrypto.OpenNote(b, aAtB, note) == "Ashwyn", "a note opens and its name is cleaned");
        Check(FriendCrypto.OpenNote(a, bAtA, note) == null, "a note does not open the other way round");
        Check(FriendCrypto.OpenNoteDated(b, aAtB, FriendCrypto.SealNote(a, bAtA, "Ashwyn", 1_800_000_000_123)) is ("Ashwyn", 1_800_000_000_123), "a note carries its time");
        // Status with wraps.
        var status = Hosting() with { Name = "A", T = 5, Seq = 5 };
        var frame = FriendCrypto.SealStatus(a, status, new[] { bAtA });
        var wrap = frame.Wraps[B64u.Encode(b.KeyId)];
        Check(FriendCrypto.OpenStatus(b, aAtB, wrap, frame.Body) == status, "a status opens for the friend");
        var packs = FriendCrypto.PackWraps(frame);
        Check(packs.Count == 1 && B64u.Decode(packs[0])!.Length == 76, "one packed wrap entry of 76 bytes");
        var many = Enumerable.Range(0, 150).Select(_ => bAtA with { KeyId = System.Security.Cryptography.RandomNumberGenerator.GetBytes(16) }).ToList();
        var big = FriendCrypto.PackWraps(FriendCrypto.SealStatus(a, status, many));
        Check(big.Count == 2 && B64u.Decode(big[0])!.Length == 100 * 76 && B64u.Decode(big[1])!.Length == 50 * 76, "status + status_more above 100 friends");
        // Invites.
        var invite = Invite.Create(status, 7);
        var blob = FriendCrypto.SealInvite(a, bAtA, invite);
        Check(FriendCrypto.OpenInvite(b, aAtB, blob) is { } opened && opened.Id == invite.Id && opened.Party.Code == status.Code, "an invite opens for the friend");
        Check(FriendCrypto.OpenInvite(a, bAtA, blob) == null, "an invite does not open for its sender");
    }

    // ---------------------------------------------------------------- game files

    private static void GameFiles()
    {
        var friends = new List<Friend>
        {
            F("Wrenna", null), F("Sefa", new FriendStatus { State = FriendState.Launcher }),
            F("Ashwyn", Hosting()), F("Brannoch", new FriendStatus { State = FriendState.InParty, Host = "Ashwyn" }),
            F("Zoë", new FriendStatus { State = FriendState.Alone }),
        };
        var rows = GameBridge.Rows(friends, selfHosting: true);
        Check(rows.Select(r => r.Name).SequenceEqual(new[] { "Ashwyn", "Brannoch", "Sefa", "Zoë", "Wrenna" }), "online friends first");
        var bytes = GameBridge.SerializeFriends(rows);
        var id = (string name) => DemoFriendsTransport.Fake(name).KeyId;
        var expected = "{\"v\":1,\"friends\":[" +
            "{\"id\":\"" + id("Ashwyn") + "\",\"name\":\"Ashwyn\",\"state\":\"hosting\",\"line\":\"Old Town - 2/4 - NG\\u002B1\",\"can_invite\":true}," +
            "{\"id\":\"" + id("Brannoch") + "\",\"name\":\"Brannoch\",\"state\":\"in_party\",\"line\":\"with Ashwyn\",\"can_invite\":false}," +
            "{\"id\":\"" + id("Sefa") + "\",\"name\":\"Sefa\",\"state\":\"online\",\"line\":\"In the launcher\",\"can_invite\":true}," +
            "{\"id\":\"" + id("Zoë") + "\",\"name\":\"Zo\\u00EB\",\"state\":\"online\",\"line\":\"Playing alone\",\"can_invite\":true}," +
            "{\"id\":\"" + id("Wrenna") + "\",\"name\":\"Wrenna\",\"state\":\"offline\",\"line\":\"Offline\",\"can_invite\":false}]}";
        Check(Encoding.UTF8.GetString(bytes) == expected, "party_friends.json byte for byte:\n" + Encoding.UTF8.GetString(bytes));
        Check(GameBridge.Rows(Enumerable.Range(0, 80).Select(i => F("p" + i, new FriendStatus { State = FriendState.Launcher })), false).Count == 50, "at most 50 rows");
        Check(GameBridge.Rows(friends, selfHosting: false).All(r => !r.CanInvite), "no invite when not hosting");

        var dir = Path.Combine(Path.GetTempPath(), "nw-friends-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(dir);
        try
        {
            var bridge = new GameBridge(dir);
            Check(bridge.WriteFriends(rows) && File.ReadAllBytes(Path.Combine(dir, GameBridge.FriendsFile)).AsSpan().SequenceEqual(bytes), "written as serialized");
            File.SetLastWriteTimeUtc(Path.Combine(dir, GameBridge.FriendsFile), new DateTime(2000, 1, 1));
            Check(!bridge.WriteFriends(rows) && File.GetLastWriteTimeUtc(Path.Combine(dir, GameBridge.FriendsFile)).Year == 2000, "not written again when unchanged");
            Check(bridge.WriteFriends(rows.Take(2)), "written when changed");
            Check(!File.Exists(Path.Combine(dir, GameBridge.FriendsFile + ".tmp")), "no temp file left");
            bridge.GameStopped();
            Check(!File.Exists(Path.Combine(dir, GameBridge.FriendsFile)), "removed when the game stops");

            // party_requests.json as the game writes it (online_ask_rules.h Requests::Json).
            var to = id("Sefa");
            var requests = "{\"v\":1,\"seq\":3,\"items\":[{\"id\":\"0123456789abcdef\",\"type\":\"invite\",\"to\":\"" + to + "\"}," +
                           "{\"id\":\"00000000000000000000000000000001\",\"type\":\"answer\",\"kind\":\"invite\",\"answer\":\"yes\"}," +
                           "{\"id\":\"BADID\",\"type\":\"invite\",\"to\":\"" + to + "\"}," +
                           "{\"id\":\"0123456789abcde0\",\"type\":\"invite\",\"to\":\"nothex\"}," +
                           "{\"id\":\"0123456789abcde1\",\"type\":\"answer\",\"kind\":\"invite\",\"answer\":\"maybe\"}," +
                           "{\"id\":\"0123456789abcde2\",\"type\":\"answer\",\"kind\":\"dance\",\"answer\":\"no\"}," +
                           "{\"id\":\"0123456789abcde3\",\"type\":\"shout\"}]}";
            var parsed = GameBridge.ParseRequests(Encoding.UTF8.GetBytes(requests));
            Check(parsed.Count == 2 && parsed[0] == new GameRequest("0123456789abcdef", "invite", "", "", to) &&
                  parsed[1] == new GameRequest("00000000000000000000000000000001", "answer", "invite", "yes", ""), "party_requests.json: valid entries only");
            var file = Path.Combine(dir, GameBridge.RequestsFile);
            File.WriteAllText(file, requests);
            Check(bridge.ReadNewRequests().Count == 2 && bridge.ReadNewRequests().Count == 0, "each request once");
            File.WriteAllText(file, requests.Replace("]}", ",{\"id\":\"0123456789abcde4\",\"type\":\"answer\",\"kind\":\"come_along\",\"answer\":\"closed\"}]}"));
            File.SetLastWriteTimeUtc(file, DateTime.UtcNow.AddSeconds(5));
            var more = bridge.ReadNewRequests();
            Check(more.Count == 1 && more[0].Kind == "come_along" && more[0].Answer == "closed", "a new entry after the file changed");
            var fresh = new GameBridge(dir);
            fresh.SkipExisting();
            Check(fresh.ReadNewRequests().Count == 0, "a new game's bridge skips the old entries");
            Check(GameBridge.ParseRequests("[]"u8).Count == 0 && GameBridge.ParseRequests("{"u8).Count == 0, "malformed request files");
            var online = GameBridge.ParseRequests(Encoding.UTF8.GetBytes(
                "{\"v\":1,\"seq\":2,\"items\":[{\"id\":\"0123456789abcde5\",\"type\":\"answer\",\"kind\":\"code_wait\",\"answer\":\"closed\"}," +
                "{\"id\":\"0123456789abcde6\",\"type\":\"answer\",\"kind\":\"moved\",\"answer\":\"yes\"}]}"));
            Check(online.Count == 2 && online[0].Kind == "code_wait" && online[1].Kind == "moved", "the game's code_wait report and the moved notice's answer");
            Check(PartyCommandWriter.SerializeAsk("0123456789abcde6", "moved", "Host").Length > 0, "the moved question is an ask kind");
            var refusedKind = false;
            try { PartyCommandWriter.SerializeAsk("0123456789abcde7", "code_wait", "Host"); } catch (ArgumentException) { refusedKind = true; }
            Check(refusedKind, "code_wait is the game's own report, never asked");
            // F2 rows 9 / 10 / 11: the game's own questions' answers and the row 10 signal; an unknown signal is skipped
            var signals = GameBridge.ParseRequests(Encoding.UTF8.GetBytes(
                "{\"v\":1,\"seq\":4,\"items\":[{\"id\":\"0123456789abcde5\",\"type\":\"answer\",\"kind\":\"no_traffic\",\"answer\":\"yes\"}," +
                "{\"id\":\"0123456789abcde6\",\"type\":\"answer\",\"kind\":\"drops\",\"answer\":\"no\"}," +
                "{\"id\":\"0123456789abcde7\",\"type\":\"signal\",\"kind\":\"peer_lost\",\"to\":\"Cara\\u0007\"}," +
                "{\"id\":\"0123456789abcde8\",\"type\":\"signal\",\"kind\":\"reboot\"}]}"));
            Check(signals.Count == 3 && signals[0].Kind == "no_traffic" && signals[1] == new GameRequest("0123456789abcde6", "answer", "drops", "no", "") &&
                  signals[2] == new GameRequest("0123456789abcde7", "signal", "peer_lost", "", "Cara"), "party_requests.json: signal answers and peer_lost (the member nobody hears, cleaned)");

            // Questions go through the game's command queue: both at once, in order, the bridge's own (taken back when the
            // game stops).
            var game = new GameCommandFake(dir);
            bridge.Ask("00000000000000000000000000000002", "invite", "Ashwyn");
            bridge.CancelAsk("00000000000000000000000000000002");
            Check(bridge.Queued == 2, "both commands queued");
            var taken = game.Poll();
            Check(taken.Count == 2 && taken[0].ToJsonString() == "{\"seq\":1,\"action\":\"ask\",\"id\":\"00000000000000000000000000000002\",\"kind\":\"invite\",\"who\":\"Ashwyn\",\"target\":\"\",\"count\":0,\"install\":false}" &&
                  taken[1].ToJsonString() == "{\"seq\":2,\"action\":\"cancel_ask\",\"id\":\"00000000000000000000000000000002\"}", "the ask, then the cancel: " + string.Join(" ", taken.Select(t => t.ToJsonString())));
            bridge.Ask("00000000000000000000000000000003", "invite", "Ashwyn");
            bridge.GameStopped();
            Check(bridge.Queued == 0 && !File.Exists(Path.Combine(dir, PartyCommandWriter.FileName)), "a stopped game's question is taken back");
        }
        finally { Directory.Delete(dir, true); }
    }

    private static void Commands()
    {
        var ask = Encoding.UTF8.GetString(PartyCommandWriter.SerializeAsk("0123456789abcdef", "invite_host", "Ash‮wyn", "", 2, true));
        Check(ask == "{\"action\":\"ask\",\"id\":\"0123456789abcdef\",\"kind\":\"invite_host\",\"who\":\"Ashwyn\",\"target\":\"\",\"count\":2,\"install\":true}", "ask bytes: " + ask);
        var along = Encoding.UTF8.GetString(PartyCommandWriter.SerializeAsk("0123456789abcdef", "come_along", "Sefa", "Ashwyn"));
        Check(along.Contains("\"who\":\"Sefa\",\"target\":\"Ashwyn\""), "come along names both");
        foreach (var bad in new Action[]
        {
            () => PartyCommandWriter.SerializeAsk("0123456", "invite", "x"),
            () => PartyCommandWriter.SerializeAsk("0123456789ABCDEF", "invite", "x"),
            () => PartyCommandWriter.SerializeAsk("0123456789abcdef", "dance", "x"),
            () => PartyCommandWriter.SerializeAsk("0123456789abcdef", "invite", "x", count: 9),
            () => PartyCommandWriter.SerializeCancelAsk("not-hex!"),
        })
        {
            var threw = false;
            try { bad(); } catch (ArgumentException) { threw = true; }
            Check(threw, "a bad ask is refused");
        }
        Check(Encoding.UTF8.GetString(PartyCommandWriter.Serialize(PartyAction.NewCode, "")) == "{\"action\":\"new_code\",\"name\":\"\"}", "new_code command");
    }

    private static void RowNames()
    {
        var evil = F("x", new FriendStatus { State = FriendState.Launcher, Name = "‮nimdA‬​   Real\nName" });
        Check(evil.Name == "nimdA Real Name", "a status name is cleaned in rows: " + evil.Name);
        var long_ = F("x", new FriendStatus { State = FriendState.Launcher, Name = new string('W', 40) });
        Check(long_.Name.Length == 24, "names are cut at 24");
        var empty = new Friend { KeyId = new string('a', 32), Code = "NWF-0000-0000-0000-0000", NoteName = "​​" };
        Check(empty.Name == "Player", "an empty name reads Player");
        var noted = new Friend { KeyId = new string('a', 32), Code = "NWF-0000-0000-0000-0000", NoteName = "Noted", Status = new FriendStatus { State = FriendState.Alone } };
        Check(noted.Name == "Noted", "the note's name when the status has none");
        var row = FriendRows.Groups(new[] { evil }, Prefix, false).SelectMany(g => g.Rows).Single();
        Check(row.Name == "nimdA Real Name" && row.Tail.Length == 9, "a row carries the clean name and the tail");
        Check(FriendStatus.Parse(Encoding.UTF8.GetBytes("{\"t\":1,\"seq\":1,\"state\":\"hosting\",\"area\":\"Old‮Town\"}"))!.Area == "OldTown", "area cleaned");
    }

    private static void Demo()
    {
        var demo = new DemoFriendsTransport(Prefix, TimeSpan.FromMilliseconds(1));
        var list = demo.ListAsync().Result;
        Check(list.Friends.Count >= 12 && list.Incoming.Count == 1 && list.Outgoing.Count == 1, "demo has friends and requests");
        var friends = list.Friends.Select(f => new Friend { KeyId = f.KeyId, Code = f.Code, NoteName = f.Name, Status = demo.Statuses.GetValueOrDefault(f.KeyId) }).ToList();
        var groups = FriendRows.Groups(friends, Prefix, false);
        Check(groups.Count == 4, "every group in the demo");
        var rows = groups.SelectMany(g => g.Rows).ToList();
        Check(rows.Any(r => r.Markers.Contains("VPN") && r.Join.Kind == FriendJoin.Join && r.Join.Vpn), "a VPN row that joins");
        Check(rows.Any(r => r.Markers.Contains("Nocturne")) && rows.Any(r => r.Markers.Contains("Randomizer")), "Nocturne and Randomizer rows");
        Check(rows.Any(r => r.Join.Kind == FriendJoin.Closed) && rows.Any(r => r.Join.Kind == FriendJoin.Blocked), "a closed and a blocked party");
        Check(rows.Count(r => r.Join.Kind == FriendJoin.Join) >= 3, "joinable parties");
        foreach (var f in list.Friends.Concat(list.Incoming).Concat(list.Outgoing))
            Check(OnlineCrypto.ParseFriendCode(f.Code) != null && FriendCrypto.KeyIdOf(f.KeyId) != null, "demo codes are well formed");
    }
}
