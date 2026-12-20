using System.Net;
using System.Security.Cryptography;
using System.Text.Json.Nodes;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online;
using BloodborneLauncher.Core.Online.Friends;
using BloodborneLauncher.Core.Online.Lobby;

/// <summary>The public lobby (Core/Online/Lobby): row validation, filters, the host's row, the
/// code release and the password gate end to end over the in-memory Worker (LobbyHub), the caps, the release's checks and the
/// list fetched only while the Join page is visible.</summary>
internal static class LobbyTests
{
    private static void Check(bool condition, string message)
    {
        if (!condition) throw new InvalidOperationException("lobby: " + message);
    }

    private sealed class FakeClock : LobbyClock
    {
        public long Now = OnlineEnvelope.NowMs();
        public readonly List<int> Delays = new();
        public override long NowMs => Now;
        public override Task Delay(int ms, CancellationToken cancel)
        {
            Delays.Add(ms);
            Now += ms;
            return Task.CompletedTask;
        }
    }

    /// <summary>A transport that records what it sends and when, around a hub socket.</summary>
    private sealed class Recorder : ILobbyTransport
    {
        private readonly ILobbyTransport _inner;
        private readonly FakeClock? _clock;
        public readonly List<(long At, string Frame)> Sent = new();
        public readonly List<(long At, string Frame)> Heard = new();
        public Recorder(ILobbyTransport inner, FakeClock? clock = null)
        {
            _inner = inner;
            _clock = clock;
            _inner.FrameReceived += f => { Heard.Add((_clock?.Now ?? 0, f)); FrameReceived?.Invoke(f); };
            _inner.Ready += () => Ready?.Invoke();
        }
        public bool Connected => _inner.Connected;
        public event Action? Ready;
        public event Action<string>? FrameReceived;
        public Task<string?> FetchListAsync(CancellationToken cancel) => _inner.FetchListAsync(cancel);
        public Task<bool> SendAsync(string frame, CancellationToken cancel)
        {
            Sent.Add((_clock?.Now ?? 0, frame));
            return _inner.SendAsync(frame, cancel);
        }
        public void Inject(string frame) => FrameReceived?.Invoke(frame);
    }

    private static string Prefix => PartyDiscovery.BuildPrefix(Updater.ReleaseVersion());

    private static string PublicCode(bool password) =>
        PartyCodes.Encode(false, password, DemoLobbyTransport.RandomPublic(), GuestCodes.DefaultPort, RandomNumberGenerator.GetBytes(6));

    private static string PrivateCode(bool password) =>
        PartyCodes.Encode(false, password, new byte[] { 10, 20, 1, 20 }, GuestCodes.DefaultPort, RandomNumberGenerator.GetBytes(6));

    private static LobbyOffer Offer(string password = "", string? world = null, int players = 1,
        int max = 4, string? build = null, string mods = "", string? name = "Tester", uint area = 0x0101) =>
        new(PublicCode(password.Length > 0), password, world, players, max,
            build ?? Prefix + "test", mods, name, new[] { 1, 2, 3, 5 }, area, 3, 1);

    internal static void Run()
    {
        var saved = P256.Override;
        P256.Override = P256.Cng;
        try
        {
            Rows();
            ListAnswer();
            Filters();
            HostRules();
            Release();
            Gate();
            ReleaseEndToEnd().GetAwaiter().GetResult();
            GateEndToEnd().GetAwaiter().GetResult();
            Caps().GetAwaiter().GetResult();
            InvadeRequests().GetAwaiter().GetResult();
            HostRow().GetAwaiter().GetResult();
            Browser().GetAwaiter().GetResult();
            Demo().GetAwaiter().GetResult();
        }
        finally
        {
            P256.Override = saved;
            LobbyService.Reset();
            LobbyText.AreaNames = null;
        }
        Console.WriteLine("lobby: rows, list, merge, filters, host rules, release, gate, caps, invade requests, host row, browser and demo pass");
    }

    // ---------------------------------------------------------------- rows

    /// <summary>A public row as the Worker serves it, for an offer, as a JSON object to mutate.</summary>
    private static (JsonObject Row, OnlineIdentity Host) PublicRow(LobbyOffer? offer = null)
    {
        var host = OnlineIdentity.New();
        offer ??= Offer(password: "pw");
        var rowId = RandomNumberGenerator.GetBytes(16);
        var (_, sessPub) = P256.Current.NewKeyPair();
        var salt = offer.Password.Length > 0 ? RandomNumberGenerator.GetBytes(16) : null;
        var row = LobbyRows.BuildOwn(offer, rowId, salt, sessPub, LobbyRows.SignSession(host, rowId, sessPub), host)!;
        row["host"] = B64u.Encode(host.KeyId);
        row["sign_pub"] = B64u.Encode(host.SignPub);
        row["tail"] = host.FriendCode[^4..];
        row["since"] = 1234;
        return (row, host);
    }

    private static LobbyRow? Parse(JsonObject row) => StrictJson.Parse(row.ToJsonString(), 4096) is { } json ? LobbyRows.ParsePublic(json) : null;

    private static void Rows()
    {
        var (good, host) = PublicRow();
        var parsed = Parse(good);
        Check(parsed is { Password: true, Players: 1, Max: 4, Ng: 1, Phase: 3, Area: 0x0101 } && parsed.Name == "Tester" &&
              parsed.Tail == FriendRows.Tail(host.FriendCode) && parsed.Rules.SequenceEqual(new[] { 1, 2, 3, 5 }), "a good row is read with its fields");

        // a Worker that sends 8 (or all 16) symbols is accepted; the tag shown is still the code's last 8
        var plain = host.FriendCode.Replace("-", "")[^16..];
        Check(Parse(With(good, "tail", plain[^8..]))?.Tail == FriendRows.Tail(host.FriendCode) && Parse(With(good, "tail", plain))?.Tail == FriendRows.Tail(host.FriendCode),
              "a longer tail from the Worker gives the same tag");

        static JsonObject With(JsonObject row, string key, JsonNode? value)
        {
            var copy = (JsonObject)row.DeepClone();
            if (value == null) copy.Remove(key); else copy[key] = value;
            return copy;
        }
        var other = OnlineIdentity.New();
        var badSig = (JsonObject)good.DeepClone();
        badSig["sess_sig"] = B64u.Encode(other.Sign(OnlineCrypto.LobbySessionSignedBytes(B64u.Decode(good["row_id"]!.GetValue<string>())!,
            B64u.Decode(good["sess_pub"]!.GetValue<string>())!)));
        var cases = new (string Why, JsonObject Row)[]
        {
            ("route lan", With(good, "route", "lan")),
            ("route number", With(good, "route", 1)),
            ("pw without salt", With(good, "salt", null)),
            ("salt without pw", With(With(good, "pw", false), "salt", good["salt"]!.DeepClone())),
            ("pw as string", With(good, "pw", "true")),
            ("players 0", With(good, "players", 0)),
            ("players 9", With(good, "players", 9)),
            ("players over max", With(good, "players", 5)),
            ("max 1", With(With(good, "players", 1), "max", 1)),
            ("huge players", With(good, "players", JsonNode.Parse("1e30"))),
            ("players fraction", With(good, "players", JsonNode.Parse("1.5"))),
            ("players as text", With(good, "players", "2")),
            ("area 2^32", With(good, "area", 4294967296L)),
            ("area negative", With(good, "area", -1)),
            ("huge area", With(good, "area", JsonNode.Parse("99999999999999999999999"))),
            ("phase 256", With(good, "phase", 256)),
            ("ng 100", With(good, "ng", 100)),
            ("since negative", With(good, "since", -1)),
            ("build empty", With(good, "build", "")),
            ("build 65", With(good, "build", new string('a', 65))),
            ("build with a space", With(good, "build", "nightwatch coop")),
            ("build non-ASCII", With(good, "build", "nightwatch-coop-é")),
            ("mods 257", With(good, "mods", new string('a', 257))),
            ("name 17", With(good, "name", new string('a', 17))),
            ("name empty", With(good, "name", "")),
            ("name with bidi", With(good, "name", "‮abc")),
            ("name with zero width", With(good, "name", "ab​c")),
            ("name with a space", With(good, "name", "a b")),
            ("name lookalike", With(good, "name", "Tеster")),
            ("rules 33", With(good, "rules", new JsonArray(Enumerable.Range(0, 33).Select(i => (JsonNode)i).ToArray()))),
            ("rule 256", With(good, "rules", new JsonArray(256))),
            ("rule -1", With(good, "rules", new JsonArray(-1))),
            ("rule fraction", With(good, "rules", new JsonArray(JsonNode.Parse("1.5")))),
            ("rule as text", With(good, "rules", new JsonArray("1"))),
            ("rules object", With(good, "rules", new JsonObject())),
            ("rand missing", With(good, "rand", null)),
            ("unknown key", With(good, "extra", 1)),
            ("row id 15 bytes", With(good, "row_id", B64u.Encode(new byte[15]))),
            ("row id padded", With(good, "row_id", good["row_id"]!.GetValue<string>() + "==")),
            ("sess_pub off the curve", With(good, "sess_pub", B64u.Encode(new byte[65]))),
            ("sess_sig by another key", badSig),
            ("tail of another host", With(good, "tail", other.FriendCode[^4..] == host.FriendCode[^4..] ? "0000" : other.FriendCode[^4..])),
            ("tail outside the alphabet", With(good, "tail", "ILOU")),
            ("tail of 3", With(good, "tail", host.FriendCode[^3..])),
            ("tail of 17", With(good, "tail", "0" + host.FriendCode.Replace("-", "")[^16..])),
            ("tail of 8 that does not end the host's code", With(good, "tail", host.FriendCode.Replace("-", "")[^8..^1] + (host.FriendCode[^1] == '0' ? "1" : "0"))),
            ("host of another key", With(good, "host", B64u.Encode(other.KeyId))),
            ("sign_pub of another key", With(good, "sign_pub", B64u.Encode(other.SignPub))),
        };
        foreach (var (why, row) in cases) Check(Parse(row) == null, "accepted a row with " + why);
        Check(StrictJson.Parse("{\"route\":\"x\",\"route\":\"internet\"}", 100) == null, "a repeated key parsed");

        // mods: cleaned (NFC, no bidi / zero-width / control, 32 text elements), never refused for its content
        var label = Parse(With(good, "mods", "‮nocturne@1.3​" + new string('x', 100) + "\u0007"))!.Mods;
        Check(label.StartsWith("nocturne@1.3x", StringComparison.Ordinal) && label.Length == 32 && !label.Any(c => c is '‮' or '​' or '\u0007'),
            "mods label not cleaned to 32 elements: " + label);
        // optional name: a row without one shows "Party" and the tail
        var nameless = Parse(With(good, "name", null))!;
        Check(nameless.Name == null && nameless.Title == Localization.T("Party"), "a row without a name");
        // rule ids round trip to the guest's launch variables
        var env = LobbyRows.RulesEnv(LobbyRows.RuleIds(1 | 4 | 8, 2));
        Check(env["BB_PARTY_GUEST_LAMPS"] == "1" && env["BB_PARTY_GUEST_MARK"] == "0" && env["BB_PARTY_FULL_REWARDS"] == "1" &&
              env["BB_PARTY_START"] == "immediate" && env["BB_PARTY_ITEMS"] == "0" && env["BB_PARTY_GUEST_INSIGHT"] == "0", "rule ids to variables");
        Check(LobbyRows.RulesEnv(new[] { 200, 9 })["BB_PARTY_GUEST_LAMPS"] == "0", "unknown rule ids are ignored");
        var ids = LobbyRows.RuleIdsOf(key => key switch { "party_guest_lamps" => "0", "party_start" => "immediate", "party_guest_insight" => "full", _ => "" });
        Check(ids.SequenceEqual(new[] { 2, 3, 4, 5, 6 }), "host rule ids from settings: " + string.Join(",", ids));
        // the host's own row: an offer out of range is not posted
        var me = OnlineIdentity.New();
        var (_, pub) = P256.Current.NewKeyPair();
        var id = RandomNumberGenerator.GetBytes(16);
        var sig = LobbyRows.SignSession(me, id, pub);
        Check(LobbyRows.BuildOwn(Offer(players: 5, max: 4), id, null, pub, sig, me) == null, "an own row with too many players");
        Check(LobbyRows.BuildOwn(Offer(name: "two words"), id, null, pub, sig, me) == null, "an own row with a bad name");
        Check(LobbyRows.BuildOwn(Offer(build: new string('b', 65)), id, null, pub, sig, me) == null, "an own row with a long build");
        Check(LobbyRows.BuildOwn(Offer(), id, null, pub, sig, me) is { } own && !own.ContainsKey("salt") && !own.ContainsKey("host"), "an own row");
    }

    private static void ListAnswer()
    {
        var (a, _) = PublicRow();
        var (b, _) = PublicRow(Offer());
        var bad = (JsonObject)a.DeepClone();
        bad["players"] = 99;
        var twin = (JsonObject)b.DeepClone();  // the same row id again
        var list = new JsonObject { ["rows"] = new JsonArray(a.DeepClone(), bad, b.DeepClone(), twin, 5), ["server_ms"] = 1 };
        var parsed = LobbyRows.ParseList(list.ToJsonString());
        Check(parsed is { Rows.Count: 2, Dropped: 3 }, "a list keeps its good rows and drops the rest");
        foreach (var garbage in new[] { "", "[]", "{}", "{\"rows\":{}}", "{\"rows\":[],\"rows\":[]}", "{\"rows\":[],\"server_ms\":\"x\"}", "not json",
                     "{\"rows\":[[[[[[]]]]]]}", null })
            Check(LobbyRows.ParseList(garbage) == null, "a garbage list parsed: " + garbage);
        Check(LobbyRows.ParseList("{\"rows\":[],\"server_ms\":1,\"later\":true}") is { Rows.Count: 0 }, "a later answer field is ignored");
        Check(LobbyRows.ParseList("{\"rows\":[\"" + new string('a', LobbyRows.MaxListBytes) + "\"]}") == null, "an oversized list parsed");
    }

    // ---------------------------------------------------------------- merge and filters

    private static LobbyRow Row(LobbyOffer offer) => Parse(PublicRow(offer).Row)!;

    private static void Filters()
    {
        var me = OnlineIdentity.New();
        var open = Row(Offer(name: "Bravo"));
        var full = Row(Offer(players: 4, max: 4, name: "Alpha"));
        var locked = Row(Offer(password: "x", name: "Charlie"));
        var old = Row(Offer(build: "nightwatch-coop-0.0.1-abc", name: "Delta"));
        var exact = Row(Offer(build: Prefix.TrimEnd('-'), name: "Echo"));
        var beta = Row(Offer(build: Prefix + "beta.3-abc", name: "Foxtrot"));
        var all = new[] { open, full, locked, old, exact, beta };
        Check(LobbyList.SameVersion(Prefix.TrimEnd('-'), Prefix) && LobbyList.SameVersion(Prefix + "abc", Prefix) && !LobbyList.SameVersion(old.Build, Prefix),
            "same version: the engine id or the full build id");
        var (rows, total, hidden) = LobbyList.Apply(all, Prefix, false, false, false, "", me.KeyId);
        Check(total == 6 && hidden == 0 && rows[0] == open && rows[1] == exact && rows.IndexOf(old) > 1, "open parties first, then by name");
        Check(LobbyList.Apply(all, Prefix, true, false, false, "", null).Rows.All(r => !r.Full), "hide full");
        (rows, _, hidden) = LobbyList.Apply(all, Prefix, false, true, false, "", null);
        Check(!rows.Contains(old) && !rows.Contains(beta) && rows.Contains(exact) && hidden == 2, "hide different builds (another version, a beta of it)");
        Check(LobbyList.Apply(all, Prefix, false, false, true, "", null).Rows.All(r => !r.Password), "no password");
        Check(LobbyList.Apply(all, Prefix, false, false, false, "char", null).Rows.Single() == locked, "search by name");
        Check(LobbyList.Apply(all, Prefix, false, false, false, "#" + old.Tail.ToLowerInvariant(), null).Rows.Contains(old), "search by friend-code tail");
        var mine = Parse(PublicRowFor(me))!;
        var shown = LobbyList.Apply(all.Append(mine), Prefix, false, false, false, "", me.KeyId);
        Check(!shown.Rows.Contains(mine) && shown.Total == 6, "your own row is not listed");
        Check(LobbyHostRules.GameplayLabel(new("00000000", "d8e32e8a")) == LobbyHostRules.StandardLabel &&
              LobbyHostRules.GameplayLabel(new(null, "d8e32e8a")) == null &&
              LobbyHostRules.GameplayLabel(new("00000000", null)) == null &&
              LobbyHostRules.GameplayLabel(new("00000000", "12345678")) == null &&
              LobbyHostRules.GameplayLabel(new("11223344", "d8e32e8a")) == "mods:11223344", "only a confirmed standard host");
        var standard = Row(Offer(mods: LobbyHostRules.StandardLabel));
        Check(standard.StandardGame && LobbyText.Mods(standard) == "" &&
              !(standard with { Randomized = true }).StandardGame &&
              !(standard with { Mods = "" }).StandardGame &&
              !(standard with { Mods = "mods:12345678+" + LobbyHostRules.StandardLabel }).StandardGame,
              "unknown, randomized and modded rows never offer to disable local settings");
        foreach (var (mods, patches, label) in new[]
        {
            (false, false, "Join"), (true, false, "Turn off mods and join"),
            (false, true, "Turn off patches and join"), (true, true, "Turn off mods/patches and join"),
        })
        {
            var off = new JoinOverrides(mods, patches);
            var env = new Dictionary<string, string> { ["BB_MODS_ENABLED"] = "1", ["BB_PARTY_MODS_LABEL"] = "custom", ["BB_PATCHES_DIR"] = "patches" };
            off.Apply(env);
            Check(LobbyText.JoinLabel(off) == label && env["BB_MODS_ENABLED"] == (mods ? "0" : "1") &&
                  env.ContainsKey("BB_PARTY_MODS_LABEL") == !mods && env["BB_PATCHES_DIR"] == (patches ? "" : "patches"), label);
        }
        // text: mods, NG, the area only when named
        var randoRow = Row(Offer(world: "rando1:x+w:00000000", mods: "nocturne@1.3"));
        var details = LobbyText.Details(randoRow);
        Check(details.StartsWith("1 / 4", StringComparison.Ordinal) && details.Contains("NG+1") && details.Contains(Localization.T("Night")) &&
              !details.Contains(" - ") && !details.Contains(randoRow.Tail) && !details.Contains("NWF-"), "details: " + details);
        Check(LobbyText.Mods(randoRow) == "Randomizer (Nocturne 1.3)" && LobbyText.Mods(Row(Offer(mods: "mods:3f9a12c0"))) == "Modded" &&
              LobbyText.Mods(Row(Offer(mods: "nocturne@1.3"))) == "Nocturne 1.3" && LobbyText.Mods(open) == "", "mods text");
        Check(!LobbyText.Details(open).Contains("VPN"), "a row carries no route mark");
        // area names: the main maps by id, the chalice dungeons generic, anything else (or 0) no area and no stray separator
        var yharnam = LobbyText.Details(Row(Offer(area: 0x18010000)));
        Check(LobbyText.Area(0x18010000) == "Central Yharnam" && yharnam.EndsWith(" · Central Yharnam", StringComparison.Ordinal) && !yharnam.Contains("0x"), "named area in the row: " + yharnam);
        Check(LobbyText.Area(0x1d0a5a00) == "Chalice Dungeons" && LobbyText.Area(0x0a000000) == "-" && LobbyText.Area(0) == "-", "chalice and unknown ids");
        Check(LobbyText.Area(0x1d001841) == "Central Pthumeru Chalice" && LobbyText.Area(0x1d000000) == "Chalice Dungeons" && LobbyText.Area(0x1d001843) == "Chalice Dungeons", "chalice id in the low bits");
        var dungeonRow = Row(Offer(area: AreaNames.ChaliceArea(6539)));
        Check(dungeonRow.Area == 0x1d00198bu && LobbyText.Details(dungeonRow).EndsWith(" · Great Isz Chalice", StringComparison.Ordinal), "a dungeon host row carries and shows its chalice: " + LobbyText.Details(dungeonRow));
        foreach (var unnamed in new uint[] { 0, 0x0101, 0x18050000, 0x0a000000, 0xFFFFFFFF })
        {
            var line = LobbyText.Details(Row(Offer(area: unnamed)));
            Check(!line.Contains("· ·") && !line.Contains("()") && !line.Contains("-  ") && line.Contains("NG+1"), "unnamed area leaves the line clean: " + line);
        }
        Check(LobbyText.Area(0x0101) == "-" && LobbyText.Phase(9) == "-" && LobbyText.Ng(0) == "NG" && LobbyText.Ng(7) == "NG+7", "ids to text");
    }

    private static JsonObject PublicRowFor(OnlineIdentity host)
    {
        var rowId = RandomNumberGenerator.GetBytes(16);
        var (_, sessPub) = P256.Current.NewKeyPair();
        var row = LobbyRows.BuildOwn(Offer(), rowId, null, sessPub, LobbyRows.SignSession(host, rowId, sessPub), host)!;
        row["host"] = B64u.Encode(host.KeyId);
        row["sign_pub"] = B64u.Encode(host.SignPub);
        row["tail"] = host.FriendCode[^4..];
        row["since"] = 0;
        return row;
    }

    private static void HostRules()
    {
        Check(LobbyHostRules.Listed(true, true, true, true, false, NatKind.Cone), "Internet host listed");
        Check(LobbyHostRules.Listed(true, true, true, true, false, null), "unchecked host listed");
        Check(!LobbyHostRules.Listed(true, true, true, true, false, NatKind.Blocked), "UDP blocked: not listed");
        Check(!LobbyHostRules.Listed(true, true, true, true, true, NatKind.Cone), "the Local party type: not listed");
        Check(!LobbyHostRules.Listed(true, true, true, true, false, NatKind.Cone, mailboxSlotTaken: true), "slot taken: not listed");
        // Appear offline (user, 10 Dec): no row; back online, the row is posted again.
        Check(!LobbyHostRules.Listed(true, true, true, true, false, NatKind.Cone, appearOffline: true) &&
              !LobbyHostRules.Listed(true, true, true, true, false, null, appearOffline: true), "appear offline: no lobby row");
        Check(LobbyHostRules.Listed(true, true, true, true, false, NatKind.Cone, appearOffline: false), "online again: listed again");
        // What the running game is: its own word first, then the mode it was started in; the Host tab's setting never.
        Check(LobbyHostRules.GameRole("host", null) == "host" && LobbyHostRules.GameRole("join", null) == "guest" && LobbyHostRules.GameRole(null, null) == "" &&
              LobbyHostRules.GameRole("join", "guest") == "guest" && LobbyHostRules.GameRole("host", "guest") == "guest" &&
              LobbyHostRules.GameRole(null, "host") == "host" && LobbyHostRules.GameRole("join", "") == "guest" && LobbyHostRules.GameRole("host", "solo") == "host",
            "the game's role: its status, else its start mode");
        // The Host tab's lobby line.
        string? Line(bool running, string role, string guestOf = "", bool offline = false, bool listed = false, string? error = null,
            bool gate = false) => LobbyHostRules.HostLine(running, role, guestOf, offline, listed, error, 3, 2, gate);
        Check(Line(true, "guest", "Ashwyn") == "You're in Ashwyn's party.", "a guest's game: the host tab names the host: " + Line(true, "guest", "Ashwyn"));
        Check(Line(true, "guest") == null && Line(true, "guest", listed: true) == null && Line(true, "guest", offline: true) == null,
            "a guest's game with no host name yet: no line at all");
        Check(Line(true, "host") == "Not in the lobby right now (your connection does not list it).", "a host that is not listed");
        Check(Line(false, "") == "Listed in the lobby while your game hosts." && Line(true, "") == "Listed in the lobby while your game hosts.",
            "no game, or a game outside a party");
        Check(Line(false, "guest", "Ashwyn") == "Listed in the lobby while your game hosts.", "a closed game is nobody's guest");
        Check(Line(true, "host", listed: true) == "Listed in the lobby. 3 asked to join, 2 were let in." &&
              Line(true, "host", listed: true, gate: true)!.Contains("\n"), "a listed host with its counts");
        Check(Line(true, "host", error: "row_limit")!.Contains("row_limit"), "a refused row says why");
        Check(Line(true, "host", offline: true) == Line(false, "", offline: true) && Line(true, "host", offline: true)!.StartsWith("You appear offline"),
            "appear offline: the line says only invited players join");
        Check(!LobbyHostRules.Listed(true, true, false, true, false, NatKind.Cone), "master switch off");
        Check(!LobbyHostRules.Listed(true, true, true, false, false, NatKind.Cone), "Show my party off");
        Check(!LobbyHostRules.Listed(false, true, true, true, false, NatKind.Cone), "not hosting");
        Check(!LobbyHostRules.Listed(true, false, true, true, false, NatKind.Cone), "game not running");
        Check(LobbyHostRules.CodeFor(PrivateCode(false)) == null && LobbyHostRules.CodeFor(PublicCode(false)) != null,
            "a row only with a public code (a private address is refused)");
        Check(LobbyHostRules.Labels("nocturne@1.3+rando1:abc+w:0a1b2c3d") == ("nocturne@1.3", "nocturne@1.3+rando1:abc+w:0a1b2c3d") &&
              LobbyHostRules.Labels("rando1:abc+w:0a1b2c3d") == ("", "rando1:abc+w:0a1b2c3d") && LobbyHostRules.Labels("nocturne@1.3") == ("nocturne@1.3", null) &&
              LobbyHostRules.Labels(null) == ("", null), "a world label stays out of the row");
    }

    // ---------------------------------------------------------------- release blob

    private static StrictJson Body(JsonObject fields) => StrictJson.Parse(OnlineEnvelope.Wrap(fields, OnlineEnvelope.NowMs()), 4096)!;

    private static void Release()
    {
        var code = PublicCode(true);
        var r = LobbyPayloads.ReadRelease(Body(LobbyPayloads.Release(code, "pw", null)));
        Check(r != null && r.Code == code && r.Password == "pw" && r.World == null && r.Info.Password, "an Internet release");
        var world = "nocturne@1.3+rando1:abcdefgh+w:0a1b2c3d+g:0123abcd";
        Check(LobbyPayloads.ReadRelease(Body(LobbyPayloads.Release(code, "", world)))?.World == world, "the world label passes untouched");
        var privateCode = PrivateCode(false);
        var lan = PartyCodes.Encode(true, false, new byte[] { 192, 168, 1, 20 }, GuestCodes.DefaultPort, RandomNumberGenerator.GetBytes(6));
        var guest = GuestCodes.EncodeGuest4(new IPAddress(DemoLobbyTransport.RandomPublic()), 9307);
        var refused = new (string Why, JsonObject Body)[]
        {
            ("a private code", LobbyPayloads.Release(privateCode, "", null)),
            ("a LAN code", LobbyPayloads.Release(lan, "", null)),
            ("a guest code", LobbyPayloads.Release(guest, "", null)),
            ("a host:port", LobbyPayloads.Release("example.net:9307", "", null)),
            ("a CRC-bad code", LobbyPayloads.Release(code[..^1] + (code[^1] == '0' ? '1' : '0'), "", null)),
            ("a world of 256", LobbyPayloads.Release(code, "", new string('a', 256))),
            ("a world with capitals", LobbyPayloads.Release(code, "", "RANDO1:X")),
            ("a world with a slash", LobbyPayloads.Release(code, "", "../x")),
            ("an empty world", LobbyPayloads.Release(code, "", "")),
            ("a password of 65", LobbyPayloads.Release(code, new string('p', 65), null)),
            ("a password with a line break", LobbyPayloads.Release(code, "a\nb", null)),
        };
        foreach (var (why, body) in refused) Check(LobbyPayloads.ReadRelease(Body(body)) == null, "accepted " + why);
        var extra = LobbyPayloads.Release(code, "", null);
        extra["path"] = "x";
        Check(LobbyPayloads.ReadRelease(Body(extra)) == null, "a release with an unknown key");
        var max = new string('a', 255);
        Check(LobbyPayloads.ReadRelease(Body(LobbyPayloads.Release(code, "", max)))?.World == max, "a world of 255 passes");
        Check(LobbyPayloads.ReadRefusal(Body(LobbyPayloads.Refuse(LobbyRefusal.WrongPassword, 3))) is { Why: LobbyRefusal.WrongPassword, Left: 3 } &&
              LobbyPayloads.ReadRefusal(Body(new JsonObject { ["refuse"] = "wrong_password", ["left"] = 99 })) == null &&
              LobbyPayloads.ReadRefusal(Body(new JsonObject { ["refuse"] = "nope" })) == null, "refusals");
    }

    // ---------------------------------------------------------------- gate counters

    private static void Gate()
    {
        var gate = new LobbyGate();
        var closed = 0;
        gate.Closed += () => closed++;
        long now = 1_000_000;
        for (var i = 0; i < 10; i++) Check(gate.AdmitAsk("g", now) == LobbyGate.AskVerdict.Ok, "ask " + i);
        Check(gate.AdmitAsk("g", now) == LobbyGate.AskVerdict.GuestLimit, "an 11th ask an hour from one guest");
        Check(gate.AdmitAsk("g", now + LobbyGate.Hour) == LobbyGate.AskVerdict.Ok, "the guest's hour passed");
        var host = new LobbyGate();
        for (var i = 0; i < 60; i++) Check(host.AdmitAsk("g" + i, now) == LobbyGate.AskVerdict.Ok, "host ask " + i);
        Check(host.AdmitAsk("x", now) == LobbyGate.AskVerdict.HostLimit, "a 61st ask an hour for the host");
        for (var i = 4; i >= 0; i--) Check(gate.RecordWrong("w", now) == i, "tries left " + i);
        Check(gate.TriesLeft("w", now) == 0 && gate.GuestWaitSeconds("w", now) == 900, "five wrong: wait 15 min");
        Check(gate.TriesLeft("w", now + LobbyGate.GuestWindow) == 5, "the 15 minutes passed");
        for (var i = 0; i < 25; i++) gate.RecordWrong("p" + i / 5, now);
        Check(gate.IsClosed(now) && closed == 1 && gate.ClosedWaitSeconds(now) == 900, "30 wrong an hour close the gate");
        Check(!gate.IsClosed(now + LobbyGate.CloseFor), "the gate opens after 15 minutes");
    }

    // ---------------------------------------------------------------- end to end over the in-memory Worker

    private sealed class Party : IDisposable
    {
        public readonly FakeClock Clock = new();
        public readonly LobbyHub Hub;
        public readonly OnlineIdentity HostId = OnlineIdentity.New();
        public readonly Recorder HostSocket;
        public readonly LobbyHost Host;
        private int _guests;

        public Party()
        {
            Hub = new LobbyHub(Clock);
            HostSocket = new Recorder(Hub.Connect(HostId, "host-address"), Clock);
            Host = new LobbyHost(HostSocket, HostId, Clock);
        }

        public async Task<LobbyRow> List(LobbyOffer offer)
        {
            await Host.UpdateAsync(offer);
            var rows = LobbyRows.ParseList(await Hub.Connect(OnlineIdentity.New(), "lister").FetchListAsync(default))!.Value.Rows;
            return rows.Single(r => OnlineCrypto.Same(r.Host, HostId.KeyId));
        }

        public (LobbyGuest Guest, Recorder Socket, OnlineIdentity Id) Guest(string? address = null)
        {
            var id = OnlineIdentity.New();
            var socket = new Recorder(Hub.Connect(id, address ?? "guest-address-" + _guests++), Clock);
            return (new LobbyGuest(socket, id, Clock), socket, id);
        }

        public void Dispose() => Host.Dispose();
    }

    private static async Task ReleaseEndToEnd()
    {
        using var party = new Party();
        var world = "nocturne@1.3+rando1:abcdefgh+w:0a1b2c3d";
        var offer = Offer(world: world);
        var row = await party.List(offer);
        Check(row.Randomized && !row.Password && !row.Mods.Contains("rando"), "a randomized row carries the flag, not the world");
        var (guest, _, _) = party.Guest();
        var result = await guest.RequestAsync(row, "");
        Check(result.Release is { } r && r.Code == offer.Code && r.World == world && r.Password == "", "a passwordless release with the world label");
        Check(party.Host.Released == 1 && party.Host.Asks == 1, "the host counts the release");
        // full party: refused
        using var fullParty = new Party();
        var fullRow = await fullParty.List(Offer(players: 3, max: 3));
        Check((await fullParty.Guest().Guest.RequestAsync(fullRow, "")).Refusal == LobbyRefusal.Full, "a full party refuses");
        // host left: the row's socket closed
        using var gone = new Party();
        var goneRow = await gone.List(Offer());
        ((LobbyHub.Socket)typeof(Recorder).GetField("_inner", System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Instance)!
            .GetValue(gone.HostSocket)!).Close();
        Check((await gone.Guest().Guest.RequestAsync(goneRow, "")).Refusal == LobbyRefusal.HostLeft, "a closed host is gone");
        // a reply sealed to another key does not open: failed, nothing used
        Check((await new LobbyGuest(new BadHost(row), OnlineIdentity.New()).RequestAsync(row, "")).Refusal == LobbyRefusal.Failed,
            "a reply that does not open is a failure");
    }

    /// <summary>A Worker that answers every ask with a reply sealed to an unrelated key.</summary>
    private sealed class BadHost : ILobbyTransport
    {
        private readonly LobbyRow _row;
        public BadHost(LobbyRow row) => _row = row;
        public bool Connected => true;
        public event Action? Ready { add { } remove { } }
        public event Action<string>? FrameReceived;
        public Task<string?> FetchListAsync(CancellationToken cancel) => Task.FromResult<string?>(null);
        public Task<bool> SendAsync(string frame, CancellationToken cancel)
        {
            var json = StrictJson.Parse(frame, 16384)!;
            if (json.Str("type") == "ask")
            {
                var (_, pub) = P256.Current.NewKeyPair();
                var blob = OnlineCrypto.Seal(pub, AeadKind.Lobby, _row.RowId, new byte[16], OnlineEnvelope.Wrap(LobbyPayloads.Release(PublicCode(false), "", null), OnlineEnvelope.NowMs()));
                FrameReceived?.Invoke(LobbyPayloads.AskReply(json.Bytes("ask", 16)!, blob, true));
            }
            return Task.FromResult(true);
        }
    }

    private static async Task GateEndToEnd()
    {
        using var party = new Party();
        var offer = Offer(password: "right horse");
        var row = await party.List(offer);
        Check(row.Password && row.Salt != null, "a passworded row carries its salt");

        // right password: released after exactly one second
        var (guest, socket, _) = party.Guest();
        party.Clock.Delays.Clear();
        var right = await guest.RequestAsync(row, "right horse");
        Check(right.Release is { } r && r.Password == "right horse" && r.Code == offer.Code, "the right password releases the code");
        Check(party.Clock.Delays.SequenceEqual(new[] { 1000 }), "the host answers after a fixed second: " + string.Join(",", party.Clock.Delays));
        var answerAt = socket.Sent.Last(f => f.Frame.Contains("\"ask_msg\"")).At;
        var releaseAt = socket.Heard.Last().At;
        Check(releaseAt - answerAt == 1000, "release one second after the answer");

        // wrong 5 times: 4, 3, 2, 1, 0 left, each after one second
        var (bad, badSocket, _) = party.Guest();
        for (var left = 4; left >= 0; left--)
        {
            party.Clock.Delays.Clear();
            var wrong = await bad.RequestAsync(row, "wrong horse");
            Check(wrong.Refusal == LobbyRefusal.WrongPassword && wrong.TriesLeft == left, $"wrong answer, {left} left: {wrong}");
            Check(party.Clock.Delays.SequenceEqual(new[] { 1000 }), "a wrong answer waits the same second");
        }
        // 6th: refused before any answer, even with the right password
        var sixth = await bad.RequestAsync(row, "right horse");
        Check(sixth.Refusal == LobbyRefusal.TooManyTries && sixth.WaitSeconds is > 0 and <= 900, "a 6th try within 15 min: " + sixth);
        party.Clock.Now += LobbyGate.GuestWindow;
        Check((await bad.RequestAsync(row, "right horse")).Release != null, "after 15 minutes the guest may try again");

        // replayed answer: the same ask_msg again finds no ask (the host sends nothing)
        var lastAnswer = badSocket.Sent.Last(f => f.Frame.Contains("\"ask_msg\"")).Frame;
        var sentBefore = party.HostSocket.Sent.Count;
        var askId = StrictJson.Parse(lastAnswer, 16384)!.Str("ask")!;
        await party.Host.HandleAsync("{\"type\":\"ask_msg\",\"ask\":\"" + askId + "\",\"blob\":\"" + StrictJson.Parse(lastAnswer, 16384)!.Str("blob") + "\"}");
        Check(party.HostSocket.Sent.Count == sentBefore, "a replayed answer got a reply");

        // replayed answer inside a new ask, and an answer for another row: both wrong
        var (manual, manualSocket, manualId) = party.Guest();
        var replay = await ManualAnswer(party, row, manualSocket, manualId, (nonce, key) => StrictJson.Parse(lastAnswer, 16384)!.Bytes("blob")!);
        Check(replay?.Why == LobbyRefusal.WrongPassword, "a replayed answer in a new ask: " + replay);
        var otherRow = RandomNumberGenerator.GetBytes(16);
        var cross = await ManualAnswer(party, row, manualSocket, manualId, (nonce, key) =>
            OnlineCrypto.Seal(row.SessPub, AeadKind.Lobby, row.RowId, manualId.KeyId,
                OnlineEnvelope.Wrap(LobbyPayloads.Answer(OnlineCrypto.GateAnswer(key, nonce, manualId.KeyId, otherRow)), party.Clock.Now)));
        Check(cross?.Why == LobbyRefusal.WrongPassword, "an answer for another row: " + cross);
        var sameRow = await ManualAnswer(party, row, manualSocket, manualId, (nonce, key) =>
            OnlineCrypto.Seal(row.SessPub, AeadKind.Lobby, row.RowId, manualId.KeyId,
                OnlineEnvelope.Wrap(LobbyPayloads.Answer(OnlineCrypto.GateAnswer(key, nonce, manualId.KeyId, row.RowId)), party.Clock.Now)));
        Check(sameRow == null, "the manual answer for this row is right (the harness works)");
        _ = manual;

        // 31 wrong for the party within the hour (7 guests): the 30th closes the gate, the host is told once, then even the
        // right password is refused until 15 minutes passed
        using var busy = new Party();
        var told = 0;
        busy.Host.GateClosedNow += () => told++;
        var busyRow = await busy.List(Offer(password: "right horse"));
        var count = 0;
        for (var g = 0; g < 6 && count < 30; g++)
        {
            var (wrongGuest, _, _) = busy.Guest();
            for (var i = 0; i < 5 && count < 30; i++, count++)
                Check((await wrongGuest.RequestAsync(busyRow, "wrong " + g)).Refusal == LobbyRefusal.WrongPassword, "wrong " + count);
        }
        Check(told == 1 && busy.Host.GateClosed && busy.Host.WrongAnswers == 30, "30 wrong close the gate and tell the host");
        var (late, _, _) = busy.Guest();
        var closed = await late.RequestAsync(busyRow, "right horse");
        Check(closed.Refusal == LobbyRefusal.GateClosed && closed.WaitSeconds is > 0 and <= 900, "the 31st try meets a closed gate: " + closed);
        busy.Clock.Now += LobbyGate.CloseFor;
        Check((await late.RequestAsync(busyRow, "right horse")).Release != null, "the gate opens again after 15 minutes");
        Check(told == 1, "the host was told once");
    }

    /// <summary>A guest by hand: ask, open the gate nonce, send <paramref name="answer"/>; the refusal, or null on a release.</summary>
    private static async Task<(LobbyRefusal Why, int? Left, int? Wait)?> ManualAnswer(Party party, LobbyRow row, Recorder socket, OnlineIdentity me,
        Func<byte[], byte[], byte[]> answer)
    {
        var key = OnlineCrypto.GateKey("right horse", row.Salt!);
        var (replyPriv, replyPub) = P256.Current.NewKeyPair();
        var ask = RandomNumberGenerator.GetBytes(16);
        var heard = socket.Heard.Count;
        await socket.SendAsync(LobbyPayloads.AskFrame(ask, row.RowId,
            OnlineCrypto.Seal(row.SessPub, AeadKind.Lobby, row.RowId, me.KeyId, OnlineEnvelope.Wrap(LobbyPayloads.Ask(replyPub), party.Clock.Now))), default);
        StrictJson Open(int index)
        {
            var frame = StrictJson.Parse(socket.Heard[index].Frame, 16384)!;
            var plain = OnlineCrypto.Open(replyPriv, AeadKind.Lobby, row.RowId, me.KeyId, frame.Bytes("blob")!)!;
            return StrictJson.Parse(plain, 4096)!;
        }
        var nonce = LobbyPayloads.ReadGate(Open(heard))!;
        await socket.SendAsync(LobbyPayloads.AskMsg(ask, answer(nonce, key)), default);
        var last = Open(socket.Heard.Count - 1);
        return LobbyPayloads.ReadRefusal(last);
    }

    private static async Task Caps()
    {
        // the Worker's caps: 10 asks an hour per guest, 20 per address
        using var party = new Party();
        var row = await party.List(Offer());
        var (guest, _, _) = party.Guest();
        for (var i = 0; i < 10; i++) Check((await guest.RequestAsync(row, "")).Release != null, "ask " + i);
        Check((await guest.RequestAsync(row, "")).Refusal == LobbyRefusal.Limit, "an 11th ask an hour from one guest");
        for (var i = 0; i < 10; i++) Check((await party.Guest("shared").Guest.RequestAsync(row, "")).Release != null, "address ask " + i);
        for (var i = 0; i < 10; i++) Check((await party.Guest("shared").Guest.RequestAsync(row, "")).Release != null, "address ask " + (10 + i));
        Check((await party.Guest("shared").Guest.RequestAsync(row, "")).Refusal == LobbyRefusal.Limit, "a 21st ask an hour from one address");
        Check(party.Host.Released == 30, "the host counts releases: " + party.Host.Released);
        // the host's own cap (60 an hour), past the Worker: the host refuses busy
        using var host = new Party();
        var hostRow = await host.List(Offer());
        var refusals = 0;
        for (var i = 0; i < 61; i++)
            if ((await host.Guest().Guest.RequestAsync(hostRow, "")).Refusal is { } why) { refusals++; Check(why == LobbyRefusal.Limit, "61st: " + why); }
        Check(refusals == 1, "the 61st ask an hour for one host is refused (the Worker's cap; the host's own is the same, LobbyGate)");
    }

    private static async Task HostRow()
    {
        using var party = new Party();
        var offer = Offer(password: "pw");
        await party.Host.UpdateAsync(offer);
        var sets = party.HostSocket.Sent.Count(f => f.Frame.Contains("\"lobby_set\""));
        await party.Host.UpdateAsync(offer);
        Check(party.HostSocket.Sent.Count(f => f.Frame.Contains("\"lobby_set\"")) == sets, "an unchanged row is not sent again");
        var rowId = party.Host.RowId!;
        await party.Host.UpdateAsync(offer with { Players = 2 });
        Check(party.HostSocket.Sent.Count(f => f.Frame.Contains("\"lobby_set\"")) == sets + 1 && OnlineCrypto.Same(party.Host.RowId, rowId),
            "a change is sent with the same row id");
        await party.Host.UpdateAsync(offer with { Password = "other" });
        Check(!OnlineCrypto.Same(party.Host.RowId, rowId), "a new password starts a new row (new salt and gate key)");
        // the Worker restarts: resync posts the row again
        var before = party.HostSocket.Sent.Count;
        ((LobbyHub.Socket)typeof(Recorder).GetField("_inner", System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Instance)!
            .GetValue(party.HostSocket)!).Resync();
        for (var i = 0; i < 50 && party.HostSocket.Sent.Count == before; i++) await Task.Delay(20);
        Check(party.HostSocket.Sent.Count == before + 1 && party.HostSocket.Sent[^1].Frame.Contains("\"lobby_set\""), "resync re-posts the row");
        await party.Host.UpdateAsync(null);
        Check(party.HostSocket.Sent[^1].Frame == LobbyPayloads.LobbyClear() && !party.Host.Listed, "stopping hosting clears the row");
        var list = LobbyRows.ParseList(await party.Hub.Connect(OnlineIdentity.New(), "x").FetchListAsync(default))!.Value.Rows;
        Check(list.Count == 0, "the cleared row is gone from the list");
        // a third row from one address is refused by the Worker; the host keeps it unlisted and says why
        var hub = new LobbyHub();
        var hosts = Enumerable.Range(0, 3).Select(_ =>
        {
            var id = OnlineIdentity.New();
            return new LobbyHost(hub.Connect(id, "one-address"), id);
        }).ToList();
        foreach (var h in hosts) await h.UpdateAsync(Offer());
        Check(hosts[0].Listed && hosts[1].Listed && !hosts[2].Listed && hosts[2].RowError == "lobby_ip_limit", "two rows per address");
    }

    // ---------------------------------------------------------------- invade requests (a party with a password)

    private static StrictJson Body(string fields) => StrictJson.Parse("{\"t\":1,\"id\":\"x\"," + fields + "}", 4096)!;

    private static async Task InvadeRequests()
    {
        const string address = "8.8.4.4:9307";
        var token = B64u.Encode(new byte[RelayGrant.TokenLength]);
        var key = new string('a', 64);
        // the offer: only while invasions are on, a public address, and a seat for an invader
        var code = PartyCodes.Encode(false, true, new byte[] { 8, 8, 4, 4 }, 9307, RandomNumberGenerator.GetBytes(4));
        Check(LobbyRows.InvadeOfferOf(code, true, 0, "1") is { Address: address, Full: false }, "an invade offer from the party's code");
        Check(LobbyRows.InvadeOfferOf(code, false, 0, "1") == null, "invasions off: no offer");
        Check(LobbyRows.InvadeOfferOf(PrivateCode(true), true, 0, "1") == null, "a private address: no offer");
        Check(LobbyRows.InvadeOfferOf(code, true, 1, "1") is { Full: true } && LobbyRows.InvadeOfferOf(code, true, 1, "2") is { Full: false } &&
              LobbyRows.InvadeOfferOf(code, true, 2, "2") is { Full: true }, "full while as many invaders are in as the host takes");
        // the answer, strictly
        Check(LobbyPayloads.ReadInvade(Body("\"invade\":\"" + address + "\"")) is { Address: address, Relay: null }, "an invade answer");
        Check(LobbyPayloads.ReadInvade(Body($"\"invade\":\"{address}\",\"relay_addr\":\"198.51.100.7:9410\",\"relay_token\":\"{token}\",\"relay_key\":\"{key}\"")) is
              { Relay: { Addr: "198.51.100.7:9410" } pass } && pass.Token == token && pass.Key == key, "an invade answer with a relay pass");
        foreach (var bad in new[]
                 {
                     "\"invade\":\"10.0.0.5:9307\"", "\"invade\":\"example.org:9307\"", "\"invade\":\"8.8.4.4:80\"", "\"invade\":\"8.8.4.4\"",
                     "\"invade\":\"08.8.4.4:9307\"", "\"invade\":\"[2001:db8::1]:9307\"", "\"invade\":7",
                     $"\"invade\":\"{address}\",\"code\":\"x\"", $"\"invade\":\"{address}\",\"pw\":\"x\"",
                     $"\"invade\":\"{address}\",\"relay_addr\":\"198.51.100.7:9410\"",
                     $"\"invade\":\"{address}\",\"relay_addr\":\"relay.example:9410\",\"relay_token\":\"{token}\",\"relay_key\":\"{key}\"",
                     $"\"invade\":\"{address}\",\"relay_addr\":\"198.51.100.7:9410\",\"relay_token\":\"{token[1..]}\",\"relay_key\":\"{key}\"",
                     $"\"invade\":\"{address}\",\"relay_addr\":\"198.51.100.7:9410\",\"relay_token\":\"{token}\",\"relay_key\":\"{key[1..]}g\"",
                 })
            Check(LobbyPayloads.ReadInvade(Body(bad)) == null, "accepted an invade answer with " + bad);
        Check(LobbyPayloads.ReadAsk(Body("\"want\":\"invade\",\"reply_pub\":\"" + B64u.Encode(P256.Current.NewKeyPair().Public) + "\"")) is { Want: LobbyWant.Invade } &&
              LobbyPayloads.ReadAsk(Body("\"want\":\"other\",\"reply_pub\":\"" + B64u.Encode(P256.Current.NewKeyPair().Public) + "\"")) == null, "the ask's want");
        Check(System.Text.Encoding.UTF8.GetString(RelayTokens.InvaderCommand(key)) == "{\"action\":\"relay_invader\",\"key\":\"" + key + "\"}", "the game's command");

        // end to end: a party with a password answers an invade request with its address, never its code or password
        using var party = new Party();
        var offer = Offer(password: "hunter2") with { Rules = new[] { 1, 8 }, Invade = new LobbyInvadeOffer(address, false) };
        var row = await party.List(offer);
        Check(row.Password && LobbyRows.Invadable(row), "a row with a password and rule 8 can be invaded");
        var (invader, socket, _) = party.Guest();
        var got = await invader.InvadeAsync(row);
        Check(got is { Release: null, Refusal: null, Invade: { Address: address, Relay: null } } && party.Host.InvadeAnswers == 1 && party.Host.Released == 0,
            "the address, no code: " + got.Refusal);
        Check(socket.Sent.Count == 1 && !socket.Sent[0].Frame.Contains("hunter2"), "one frame from the invader, no password in it");
        Check(party.HostSocket.Sent.All(f => !f.Frame.Contains(address) && !f.Frame.Contains(offer.Code) && !f.Frame.Contains("hunter2")), "the answer is sealed");
        // a code ask of the same guest still meets the gate
        Check((await invader.RequestAsync(row, "wrong")).Refusal == LobbyRefusal.WrongPassword, "the code stays behind the password");
        // with the host on the relay: a pass per answer (the fake's; RelayTokens.InvaderPassAsync in the launcher)
        var passes = 0;
        party.Host.InvaderRelay = () => Task.FromResult<LobbyRelayPass?>(new LobbyRelayPass("198.51.100.7:9410", token, new string((char)('a' + passes++), 64)));
        var withPass = await invader.InvadeAsync(row);
        Check(withPass.Invade is { Relay: { Addr: "198.51.100.7:9410" } p1 } && p1.Token == token && p1.Key == new string('a', 64) && passes == 1, "a relay pass in the answer");
        party.Host.InvaderRelay = () => throw new System.Net.Http.HttpRequestException("down");
        Check((await invader.InvadeAsync(row)).Invade is { Address: address, Relay: null }, "no pass when the relay's token cannot be had: the address alone");
        // 3 answers per 10 minutes per asking identity
        Check((await invader.InvadeAsync(row)).Refusal == LobbyRefusal.Busy && party.Host.InvadeAnswers == 3, "the fourth request of one identity in 10 minutes is refused");
        var (other, _, _) = party.Guest();
        Check((await other.InvadeAsync(row)).Invade != null, "another identity is answered");
        party.Clock.Now += LobbyGate.InvadeWindow + 1;
        Check((await invader.InvadeAsync(row)).Invade != null, "10 minutes later the first is answered again");
        // invasions off, or the invader seats taken: no address
        await party.Host.UpdateAsync(offer with { Invade = null });
        var (third, _, _) = party.Guest();
        Check((await third.InvadeAsync(row)).Refusal == LobbyRefusal.NoInvasions, "invasions off: refused");
        await party.Host.UpdateAsync(offer with { Invade = new LobbyInvadeOffer(address, true) });
        Check((await third.InvadeAsync(row)).Refusal == LobbyRefusal.Full, "an invader is in already: refused");
        await party.Host.UpdateAsync(offer with { Players = 4 });
        Check((await third.InvadeAsync(row)).Refusal == LobbyRefusal.Full, "a full party: refused");
        // 40 answers an hour for the host, whoever asks
        using var busy = new Party();
        var busyRow = await busy.List(offer);
        var answered = 0;
        LobbyJoinResult last = LobbyJoinResult.Refused(LobbyRefusal.Failed);
        for (var i = 0; i <= LobbyGate.InvadesPerHost; i++)
        {
            last = await busy.Guest().Guest.InvadeAsync(busyRow);
            if (last.Invade != null) answered++;
        }
        Check(answered == LobbyGate.InvadesPerHost && last.Refusal == LobbyRefusal.Busy, $"the host answers {LobbyGate.InvadesPerHost} invade requests an hour: {answered}");
        // a party without a password answers the request the same way (its code is not in it)
        using var open = new Party();
        var openOffer = Offer() with { Rules = new[] { 8 }, Invade = new LobbyInvadeOffer(address, false) };
        Check((await open.Guest().Guest.InvadeAsync(await open.List(openOffer))) is { Invade: { Address: address }, Release: null }, "an open party's invade answer");
    }

    private sealed class Counting : ILobbyTransport
    {
        public int Fetches;
        public bool Connected => true;
        public event Action? Ready { add { } remove { } }
        public event Action<string>? FrameReceived { add { } remove { } }
        public Task<string?> FetchListAsync(CancellationToken cancel)
        {
            Fetches++;
            return Task.FromResult<string?>("{\"rows\":[],\"server_ms\":1}");
        }
        public Task<bool> SendAsync(string frame, CancellationToken cancel) => Task.FromResult(true);
    }

    private static async Task Browser()
    {
        var clock = new FakeClock();
        var transport = new Counting();
        var browser = new LobbyBrowser(() => transport, clock);
        for (var i = 0; i < 100; i++) { browser.Tick(false); clock.Now += 1000; }
        Check(transport.Fetches == 0, "the list is fetched while the page is hidden");
        browser.Tick(true);
        await browser.Pending!;
        Check(transport.Fetches == 1 && browser.Answered, "the first visible tick fetches");
        for (var i = 0; i < 14; i++) { clock.Now += 1000; browser.Tick(true); }
        Check(transport.Fetches == 1, "fetched again before 15 s");
        clock.Now += 1000;
        browser.Tick(true);
        await browser.Pending!;
        Check(transport.Fetches == 2, "fetched every 15 s while visible");
        browser.Forget();
        for (var i = 0; i < 60; i++) { clock.Now += 1000; browser.Tick(false); }
        Check(transport.Fetches == 2 && browser.Rows.Count == 0 && !browser.Answered, "nothing while hidden after leaving");
        var none = new LobbyBrowser(() => null, clock);
        none.Tick(true);
        Check(none.Fetches == 0, "no transport (online features off): nothing fetched");
    }

    private static async Task Demo()
    {
        var demo = DemoLobbyTransport.Create(Prefix);
        var parsed = LobbyRows.ParseList(await demo.FetchListAsync(default))!.Value;
        var rows = parsed.Rows;
        Check(rows.Count == 12 && parsed.Dropped == 0, "the demo lists 12 valid rows: " + rows.Count);
        Check(rows.Any(r => r.Password) &&
              rows.Any(r => r.Full) && rows.Any(r => r.Randomized) && rows.Any(r => r.Mods.StartsWith("nocturne@", StringComparison.Ordinal)) &&
              rows.Any(r => !LobbyList.SameVersion(r.Build, Prefix)) && rows.Select(r => r.Ng).Distinct().Count() >= 4, "the demo covers every kind");
        var guest = new LobbyGuest(demo, demo.Guest);
        var locked = rows.First(r => r.Password && !r.Full);
        Check((await guest.RequestAsync(locked, DemoLobbyTransport.Password)).Release != null, "the demo's password gate releases");
        Check((await guest.RequestAsync(rows.First(r => r.Randomized && !r.Password), "")).Release?.World != null, "the demo's world label");
    }
}
