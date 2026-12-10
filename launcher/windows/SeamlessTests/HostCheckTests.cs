using System.IO;
using System.Net;
using BloodborneLauncher.Core;

/// <summary>The Host connection check (friends.md E): the NAT verdict table, the hardened STUN parser under fuzz, the
/// per-network record and the questions. No network: every probe here is made up (documentation addresses only).</summary>
internal static class HostCheckTests
{
    private static void Check(bool ok, string what)
    {
        if (!ok) throw new InvalidOperationException("Host check: " + what);
    }

    private static IPEndPoint E(string address, int port) => new(IPAddress.Parse(address), port);

    internal static void Run()
    {
        Verdicts();
        Questions();
        Parser();
        Fuzz();
        Records();
        Banner();
        GameMeasurement();
        Advice();
        Console.WriteLine("PASS: Host check (NAT verdicts, questions, STUN parser and fuzz, network records, the game's measurement, advice order and router tip)");
    }

    private static void Verdicts()
    {
        var local = new[] { IPAddress.Parse("192.0.2.10") };
        var a = E("198.51.100.1", 19302);
        var b = E("198.51.100.2", 3478);
        var mapped = E("203.0.113.5", 9307);
        NatKind K(bool? online, params StunProbe[] probes) => NatCheck.Classify(probes, local, online);

        Check(K(true, new(a, null), new(b, null)) == NatKind.Blocked, "two silent servers while HTTPS works = blocked");
        Check(K(false, new(a, null), new(b, null)) == NatKind.Offline, "HTTPS fails too = offline, not blocked");
        Check(K(null, new(a, null), new(b, null)) == NatKind.Unclear, "HTTPS timed out = unclear");
        Check(K(true, new(a, null), new(null, null)) == NatKind.Unclear, "one server asked only (the other did not resolve) = unclear");
        Check(K(true, new(a, null), new(E("198.51.100.1", 3478), null)) == NatKind.Unclear, "two ports of one address are one server = unclear");
        Check(K(true) == NatKind.Unclear && K(false) == NatKind.Offline, "nothing asked");
        Check(K(true, new(a, mapped), new(b, mapped)) == NatKind.Cone, "same endpoint from both = cone");
        Check(K(true, new(a, mapped), new(b, E("203.0.113.5", 40001))) == NatKind.Symmetric, "another port per server = symmetric");
        Check(K(true, new(a, mapped), new(b, E("203.0.113.6", 9307))) == NatKind.Symmetric, "another address per server = symmetric");
        Check(K(true, new(a, mapped), new(b, null)) == NatKind.UdpWorks, "one answer only = UDP works, type unknown");
        Check(K(null, new(a, mapped), new(b, null)) == NatKind.UdpWorks, "an answer needs no HTTPS");
        Check(K(true, new(a, E("192.0.2.10", 9307)), new(b, E("192.0.2.10", 9307))) == NatKind.Open, "our own address = no NAT");

        Check(NatCheck.Servers("off").Count == 0 && NatCheck.Servers("0").Count == 0, "STUN off asks nobody");
        var servers = NatCheck.Servers("");
        Check(servers.Count == 2 && servers[0] == PartyCodes.DefaultStun && servers[1] != servers[0], "the default and a second operator");
        var own = NatCheck.Servers(NatCheck.SecondStun);
        Check(own.Count == 2 && own[0] != own[1], "a player STUN equal to the second server still gives two servers");

        Check(NatCheck.ClassifyOutside("", "") == RouterOutside.Unknown, "no UPnP external address");
        Check(NatCheck.ClassifyOutside("100.70.0.1", "203.0.113.5") == RouterOutside.ProviderNat, "100.64/10 = provider NAT");
        Check(NatCheck.ClassifyOutside("192.168.0.2", "") == RouterOutside.PrivateNat && NatCheck.ClassifyOutside("172.20.0.2", "") == RouterOutside.PrivateNat
            && NatCheck.ClassifyOutside("10.1.2.3", "") == RouterOutside.PrivateNat, "private = another router");
        Check(NatCheck.ClassifyOutside("203.0.113.5", "203.0.113.9") == RouterOutside.Mismatch, "public, but STUN sees another");
        Check(NatCheck.ClassifyOutside("203.0.113.5", "203.0.113.5") == RouterOutside.Public
            && NatCheck.ClassifyOutside("203.0.113.5", "") == RouterOutside.Public, "public");

        var report = new NatReport(NatKind.Cone, 9307, true, E("203.0.113.5", 40001), 2, 2);
        Check(report.PortChanged && !(report with { Public = mapped }).PortChanged, "port change seen");
        Check(ConnectionCheck.InternetOf(NatKind.Blocked) == true && ConnectionCheck.InternetOf(NatKind.Offline) == false
            && ConnectionCheck.InternetOf(NatKind.Unclear) == null, "internet from the verdict");
    }

    private static void Questions()
    {
        foreach (var kind in Enum.GetValues<NatKind>())
        {
            var q = HostCheck.Question(kind, failedHere: false, localProblem: false);
            Check((q != null) == (kind == NatKind.Blocked), "only a certain block asks: " + kind);
        }
        var blocked = HostCheck.Question(NatKind.Blocked, false, false)!;
        Check(blocked.Text == "Friends can't reach you directly from this connection. Use the Nightwatch VPN?" && !blocked.Remembered
            && blocked.Yes == "Yes" && blocked.No == "No", "the blocked question's text");
        var remembered = HostCheck.Question(NatKind.Cone, failedHere: true, localProblem: false)!;
        Check(remembered.Remembered && remembered.Text == "Last time, your game did not work without the VPN. Switch to the Nightwatch VPN?",
            "the remembered question's text");
        Check(HostCheck.Question(NatKind.Unclear, true, false)!.Remembered && HostCheck.Question(NatKind.Blocked, true, false)!.Remembered,
            "a failed network asks whatever the check says");
        Check(HostCheck.Question(NatKind.Offline, true, false) == null, "offline: no VPN offer");
        Check(HostCheck.Question(NatKind.Blocked, true, localProblem: true) == null, "firewall / port / clock first");

        // Only the party type and the player's own settings count: no adapter of the PC is asked.
        Check(HostCheck.Applies(true, false, "auto", "", true), "an Internet host is checked");
        Check(HostCheck.Applies(true, false, "off", " ", true), "Internet route pinned is checked");
        Check(!HostCheck.Applies(false, false, "auto", "", true), "a guest is not");
        Check(!HostCheck.Applies(true, true, "auto", "", true), "the Nightwatch VPN route and the VPN / LAN type are not");
        Check(!HostCheck.Applies(true, false, "Radmin VPN", "", true), "a route pinned to a VPN is not");
        Check(!HostCheck.Applies(true, false, "auto", "203.0.113.5", true), "a public address by hand is not");
        Check(!HostCheck.Applies(true, false, "auto", "", false), "no Nightwatch VPN to offer: not");

        var now = new DateTime(2026, 12, 10, 12, 0, 0, DateTimeKind.Utc);
        var fresh = new NetworkRecord { Kind = "Blocked", Checked = now.AddMinutes(-2) };
        Check(HostCheck.Cached(fresh, now) == NatKind.Blocked, "a fresh result is reused");
        Check(HostCheck.Cached(fresh with { Checked = now.AddHours(-1) }, now) == null, "an old one is not");
        Check(HostCheck.Cached(fresh with { Checked = now.AddMinutes(5) }, now) == null, "nor one from the future");
        Check(HostCheck.Cached(fresh with { Kind = "nonsense" }, now) == null && HostCheck.Cached(null, now) == null, "nor a bad one");

        var lines = HostCheck.Lines(new NatReport(NatKind.Symmetric, 50000, false, E("203.0.113.5", 40001), 2, 2),
            new UpnpReport(UpnpState.Mapped, "203.0.113.5"), RouterOutside.ProviderNat, remembered: true, failedHere: false);
        Check(lines.Count >= 4 && lines.All(l => !l.Contains("203.0.113")), "the check's lines name no address");
        Check(lines.Contains("Verdict: host directly."), "symmetric hosts directly");
    }

    /// <summary>The engine's rule (party_nat.cpp classify): no first answer = unknown; the first at an own address = open;
    /// no second = cone (assumed); another endpoint per server = symmetric; else cone.</summary>
    private static string GameClassify(IPAddress local, IPEndPoint? a, IPEndPoint? b) =>
        a == null ? "unknown" : a.Address.Equals(local) ? "open" : b == null ? "cone" : !a.Equals(b) ? "symmetric" : "cone";

    /// <summary>The check and the game: one rule for the NAT type (the mapping per destination, from one socket to two
    /// servers), and the check follows what the hosting game measured from the party port itself.</summary>
    private static void GameMeasurement()
    {
        var local = IPAddress.Parse("192.0.2.10");
        var s1 = E("198.51.100.1", 19302);
        var s2 = E("198.51.100.2", 3478);
        IPEndPoint?[] answers = { null, E("192.0.2.10", 9307), E("203.0.113.5", 9307), E("203.0.113.5", 40001), E("203.0.113.6", 9307) };
        foreach (var a in answers)
        foreach (var b in answers)
        {
            var game = GameClassify(local, a, b);
            var check = NatCheck.Classify(new StunProbe[] { new(s1, a), new(s2, b) }, new[] { local }, online: true);
            // The check is the game's rule where both servers answered; with one answer the game assumes a cone and the
            // check says "works, type unknown"; with none the check tells blocked from offline, which the game cannot.
            var same = (a, b) switch
            {
                (null, null) => check == NatKind.Blocked && game == "unknown",
                (null, _) => check is NatKind.UdpWorks or NatKind.Open && game == "unknown",
                (_, null) => game == "open" ? check == NatKind.Open : check == NatKind.UdpWorks && game == "cone",
                _ => check == (game switch { "open" => NatKind.Open, "symmetric" => NatKind.Symmetric, _ => NatKind.Cone }) ||
                     (check == NatKind.Open && b!.Address.Equals(local)),
            };
            Check(same, $"the check's NAT type against the game's rule for {a} / {b}: {check} vs {game}");
        }
        Check(NatCheck.Servers("")[0] == "stun.l.google.com:19302" && NatCheck.SecondStun == "stun.cloudflare.com:3478",
            "the check asks the game's two servers (BB_PARTY_STUN, BB_PARTY_STUN2 defaults)");

        // The game's word (party_status.json "reach") over the check's.
        Check(HostCheck.Follow(NatKind.Cone, "hard") == NatKind.Symmetric && HostCheck.Follow(NatKind.Symmetric, "cone") == NatKind.Cone &&
              HostCheck.Follow(NatKind.UdpWorks, "hard") == NatKind.Symmetric && HostCheck.Follow(NatKind.Blocked, "cone") == NatKind.Cone,
            "the game's NAT type counts where the two differ");
        Check(HostCheck.Follow(NatKind.Blocked, "open") == NatKind.UdpWorks && HostCheck.Follow(NatKind.Unclear, "open") == NatKind.UdpWorks &&
              HostCheck.Follow(NatKind.Cone, "open") == NatKind.Cone && HostCheck.Follow(NatKind.Symmetric, "open") == NatKind.Symmetric,
            "an open port at the game: no block; the NAT type stays the check's");
        foreach (var kind in Enum.GetValues<NatKind>())
            Check(HostCheck.Follow(kind, "blocked") == kind && HostCheck.Follow(kind, null) == kind && HostCheck.Follow(kind, "") == kind &&
                  HostCheck.Follow(kind, "nonsense") == kind, "the game's blocked (not certain), no word or a bad word change nothing: " + kind);
        foreach (var reach in new[] { "open", "cone", "hard", "blocked", null })
        foreach (var kind in Enum.GetValues<NatKind>())
            Check(HostCheck.Follow(kind, reach) != NatKind.Blocked || (kind == NatKind.Blocked && reach is null or "blocked"),
                "only the check's own certain block stays a block (the VPN question): " + kind + " / " + reach);

        var now = new DateTime(2026, 12, 10, 12, 0, 0, DateTimeKind.Utc);
        var record = new NetworkRecord { Kind = "Cone", Checked = now.AddMinutes(-2), Game = "hard", GameAt = now.AddMinutes(-5) };
        Check(HostCheck.GameReach(record, now) == "hard" && HostCheck.GameReach(record with { GameAt = now.AddHours(-1) }, now) == null &&
              HostCheck.GameReach(record with { GameAt = now.AddMinutes(1) }, now) == null && HostCheck.GameReach(record with { Game = "" }, now) == null &&
              HostCheck.GameReach(null, now) == null, "the game's measurement counts for 30 minutes");
        Check(HostCheck.Cached(record, now) == NatKind.Symmetric && HostCheck.Effective(record, now) == NatKind.Symmetric, "a fresh check follows the game's measurement");
        Check(HostCheck.Cached(record with { GameAt = now.AddHours(-1) }, now) == NatKind.Cone, "an old measurement of the game no longer counts");
        Check(HostCheck.Cached(record with { Checked = now.AddHours(-1) }, now) == NatKind.Symmetric, "the game's fresh NAT type stands in for an old check");
        Check(HostCheck.Cached(record with { Checked = now.AddHours(-1), Game = "open" }, now) == null &&
              HostCheck.Cached(record with { Checked = null, Kind = "", Game = "blocked" }, now) == null, "open or blocked alone: check now");
        Check(HostCheck.Effective(new NetworkRecord { Kind = "Blocked", Checked = now.AddDays(-1), Game = "cone", GameAt = now.AddMinutes(-1) }, now) == NatKind.Cone,
            "a host the game reaches the internet from is listed although an old check said blocked");
        Check(HostCheck.Effective(new NetworkRecord { Kind = "Blocked", Checked = now.AddDays(-1), Game = "blocked", GameAt = now }, now) == NatKind.Blocked &&
              HostCheck.Effective(new NetworkRecord { Game = "blocked", GameAt = now }, now) == null && HostCheck.Effective(null, now) == null &&
              HostCheck.Effective(new NetworkRecord { Game = "hard", GameAt = now }, now) == NatKind.Symmetric, "the lobby's view of the record");
        Check(HostCheck.Question(HostCheck.Follow(NatKind.Blocked, "cone"), false, false) == null &&
              HostCheck.Question(HostCheck.Follow(NatKind.Blocked, "blocked"), false, false) != null &&
              HostCheck.Question(HostCheck.Follow(NatKind.Cone, "hard"), false, false) == null, "symmetric still hosts directly; only a certain block asks");

        SeamlessSession.Status Status(string role, string reach) => new(role, "hosting", "", "", "", "", "", Array.Empty<SeamlessSession.Member>(), reach);
        Check(NetworkMemory.ReachOf(Status("host", "cone")) == "cone" && NetworkMemory.ReachOf(Status("host", "hard")) == "hard" &&
              NetworkMemory.ReachOf(Status("guest", "cone")) == null && NetworkMemory.ReachOf(Status("host", "")) == null &&
              NetworkMemory.ReachOf(Status("host", "<b>")) == null && NetworkMemory.ReachOf(null) == null, "only a hosting game's known word is taken");

        // The lines: the game's type is shown, and said to be the game's.
        var cone = new NatReport(NatKind.Cone, 50000, false, E("203.0.113.5", 50000), 2, 2);
        var followed = HostCheck.Lines(cone, new UpnpReport(UpnpState.Skipped, ""), RouterOutside.Unknown, true, false, "hard");
        Check(followed[0].Contains("symmetric") && followed[1].Contains("the game's own measurement") && followed.Contains("Verdict: host directly."),
            "the check shows the game's symmetric over its own cone, and still hosts directly");
        var agreed = HostCheck.Lines(cone, new UpnpReport(UpnpState.Skipped, ""), RouterOutside.Unknown, true, false, "cone");
        Check(agreed[0].Contains("cone") && agreed.All(l => !l.Contains("the game's own measurement")), "no note when the two agree");
        var open = HostCheck.Lines(new NatReport(NatKind.Blocked, 50000, false, null, 0, 2), null, RouterOutside.Unknown, true, false, "open");
        Check(open[0] == "UDP: works." && open[1].Contains("open port") && open.Contains("Verdict: host directly."), "the game's open port over a silent check");
        var blocked = HostCheck.Lines(new NatReport(NatKind.Blocked, 9307, true, null, 0, 2), null, RouterOutside.Unknown, true, false, "blocked");
        Check(blocked[0].StartsWith("UDP: blocked") && blocked[^1].Contains("the Nightwatch VPN is suggested"), "a certain block still suggests the VPN");
    }

    /// <summary>The order of advice: what needs no router change first, the router last and as an option.</summary>
    private static void Advice()
    {
        var sym = new NatReport(NatKind.Symmetric, 9307, true, E("203.0.113.5", 40001), 2, 2);
        var cone = new NatReport(NatKind.Cone, 9307, true, E("203.0.113.5", 9307), 2, 2);
        foreach (var state in new[] { UpnpState.NoRouter, UpnpState.Refused })
        {
            var lines = HostCheck.Lines(sym, new UpnpReport(state, ""), RouterOutside.Unknown, true, false, null, 9400);
            var verdict = lines.IndexOf("Verdict: host directly.");
            var friend = lines.FindIndex(l => l.Contains("let that friend host"));
            var tip = lines.FindIndex(l => l.StartsWith("Optional tip"));
            var fritz = lines.FindIndex(l => l.StartsWith("FRITZ!Box") && l.Contains("Permit independent port sharing for this device"));
            var other = lines.FindIndex(l => l.StartsWith("Other routers") && l.Contains("9400"));
            Check(verdict > 0 && friend == verdict + 1 && tip > friend && fritz == tip + 1 && other == fritz + 1 && other == lines.Count - 1,
                $"{state}: the verdict, a friend hosting, then the router tip last: " + string.Join(" | ", lines));
            var coneLines = HostCheck.Lines(cone, new UpnpReport(state, ""), RouterOutside.Unknown, true, false);
            Check(coneLines[^1].StartsWith("Other routers") && coneLines[^1].Contains("9307") && coneLines.All(l => !l.Contains("let that friend host")),
                $"{state} behind a cone NAT: the tip alone, last");
            Check(HostCheck.RouterTip(NatKind.Cone, state, RouterOutside.Unknown, portOpen: false, 9307).Count == 4, "the tip: a gap and three lines");
            Check(HostCheck.RouterTip(NatKind.Cone, state, RouterOutside.Unknown, portOpen: true, 9307).Count == 0, "no tip with an open port");
            Check(HostCheck.RouterTip(NatKind.Blocked, state, RouterOutside.Unknown, false, 9307).Count == 0 &&
                  HostCheck.RouterTip(NatKind.Offline, state, RouterOutside.Unknown, false, 9307).Count == 0, "no router tip when UDP is blocked or the PC is offline");
            foreach (var outside in new[] { RouterOutside.ProviderNat, RouterOutside.PrivateNat, RouterOutside.Mismatch })
                Check(HostCheck.RouterTip(NatKind.Cone, state, outside, false, 9307).Count == 0, "no router tip when an open port on this router reaches nobody: " + outside);
        }
        foreach (var state in Enum.GetValues<UpnpState>().Where(u => u is not (UpnpState.NoRouter or UpnpState.Refused)))
            Check(HostCheck.RouterTip(NatKind.Symmetric, state, RouterOutside.Unknown, false, 9307).Count == 0, "the tip only for no router / refused: " + state);
        Check(HostCheck.RouterTip(NatKind.Symmetric, null, RouterOutside.Unknown, false, 9307).Count == 0, "no UPnP result, no tip");
        var works = HostCheck.Lines(sym, new UpnpReport(UpnpState.Mapped, "203.0.113.5"), RouterOutside.Public, true, false);
        Check(works[^1] == "Verdict: host directly.", "UPnP works: nothing after the verdict");
        var gameOpen = HostCheck.Lines(sym, new UpnpReport(UpnpState.NoRouter, ""), RouterOutside.Unknown, true, false, "open");
        Check(gameOpen[^1] == "Verdict: host directly.", "the game's port is open: no advice needed");
        var blocked = HostCheck.Lines(new NatReport(NatKind.Blocked, 9307, true, null, 0, 2), new UpnpReport(UpnpState.NoRouter, ""), RouterOutside.Unknown, true, false);
        Check(blocked[^1].StartsWith("Verdict: the Nightwatch VPN"), "UDP blocked: the VPN, and no router tip");
        Check(HostCheck.Lines(sym, new UpnpReport(UpnpState.Refused, "203.0.113.5"), RouterOutside.Unknown, true, false).All(l => !l.Contains("203.0.113")),
            "the tip names no address");
    }

    private static readonly byte[] Tx = Enumerable.Range(1, 12).Select(i => (byte)i).ToArray();
    private static readonly byte[] Cookie = { 0x21, 0x12, 0xA4, 0x42 };

    private static byte[] Attribute(int type, byte[] value, int? length = null) =>
        new byte[] { (byte)(type >> 8), (byte)type, (byte)((length ?? value.Length) >> 8), (byte)(length ?? value.Length) }
            .Concat(value).Concat(new byte[(4 - value.Length % 4) % 4]).ToArray();

    private static byte[] Xor(byte[] ip, int port) =>
        new byte[] { 0, 1, (byte)((port ^ 0x2112) >> 8), (byte)(port ^ 0x2112) }.Concat(ip.Select((b, i) => (byte)(b ^ Cookie[i]))).ToArray();

    private static byte[] Message(params byte[][] attributes)
    {
        var body = attributes.SelectMany(a => a).ToArray();
        return new byte[] { 1, 1, (byte)(body.Length >> 8), (byte)body.Length }.Concat(Cookie).Concat(Tx).Concat(body).ToArray();
    }

    private static void Parser()
    {
        var ip = new byte[] { 198, 51, 100, 23 };
        var good = Message(Attribute(0x0020, Xor(ip, 40001)));
        Check(PartyCodes.ParseBindingEndpoint(good, Tx) is { Port: 40001 } e && e.Address.ToString() == "198.51.100.23", "XOR-MAPPED-ADDRESS with its port");
        var wrongCookie = (byte[])good.Clone(); wrongCookie[4] ^= 1;
        Check(PartyCodes.ParseBindingEndpoint(wrongCookie, Tx) == null, "a wrong magic cookie is refused");
        Check(PartyCodes.ParseBindingEndpoint(good, Tx.Reverse().ToArray()) == null, "another transaction is refused");
        Check(PartyCodes.ParseBindingEndpoint(good, Tx.AsSpan(0, 8)) == null, "a short transaction id is refused");
        var odd = (byte[])good.Clone(); odd[3] = 10;
        Check(PartyCodes.ParseBindingEndpoint(odd, Tx) == null, "a message length that is no multiple of 4 is refused");
        var longer = (byte[])good.Clone(); longer[3] = 16;
        Check(PartyCodes.ParseBindingEndpoint(longer, Tx) == null, "a message length past the packet is refused");
        Check(PartyCodes.ParseBindingEndpoint(Message(Attribute(0x0020, Xor(ip, 1), length: 40)), Tx) == null, "an attribute past the message is refused");
        Check(PartyCodes.ParseBindingEndpoint(Message(Attribute(0x0020, Xor(ip, 1).Concat(new byte[4]).ToArray())), Tx) == null, "an IPv4 address of 12 bytes is refused");
        var v6 = new byte[] { 0, 2, 0, 1 }.Concat(new byte[16]).ToArray();
        Check(PartyCodes.ParseBindingEndpoint(Message(Attribute(0x0020, v6), Attribute(0x0001, new byte[] { 0, 1, 0x1F, 0x90 }.Concat(ip).ToArray())), Tx)
            is { Port: 8080 } plain && plain.Address.ToString() == "198.51.100.23", "IPv6 is skipped and the plain IPv4 read");
        Check(PartyCodes.ParseBindingEndpoint(Message(Attribute(0x8022, new byte[] { 65, 66, 67 }), Attribute(0x0020, Xor(ip, 9307))), Tx) is { Port: 9307 },
            "an unknown attribute with padding is stepped over");
        Check(PartyCodes.ParseBindingEndpoint(Message(), Tx) == null, "no attribute = no address");
        var request = (byte[])good.Clone(); request[1] = 0x11;
        Check(PartyCodes.ParseBindingEndpoint(request, Tx) == null, "an error response is refused");
    }

    /// <summary>Random packets, truncations and byte flips of a good one: never an exception, and a cut packet never gives
    /// another address than the whole one.</summary>
    private static void Fuzz()
    {
        var random = new Random(20261210);
        var ip = new byte[] { 203, 0, 113, 77 };
        var good = Message(Attribute(0x8022, new byte[] { 1, 2, 3, 4, 5 }), Attribute(0x0001, new byte[] { 0, 1, 0, 80 }.Concat(ip).ToArray()),
            Attribute(0x0020, Xor(ip, 9307)));
        var whole = PartyCodes.ParseBindingEndpoint(good, Tx);
        Check(whole is { Port: 9307 }, "the fuzz seed parses");
        var runs = 0;
        void Try(byte[] data, int offset, int count)
        {
            runs++;
            IPEndPoint? found;
            try { found = PartyCodes.ParseBindingEndpoint(data.AsSpan(offset, count), Tx); }
            catch (Exception e) { throw new InvalidOperationException($"Host check: the STUN parser threw {e.GetType().Name} on fuzz run {runs}"); }
            if (found != null) Check(found.Port is >= 0 and <= 65535, "a port out of range");
        }
        for (var cut = 0; cut <= good.Length; cut++)
        {
            Try(good, 0, cut);
            var part = PartyCodes.ParseBindingEndpoint(good.AsSpan(0, cut), Tx);
            Check(part == null || part.Equals(whole) || part.Address.Equals(whole!.Address), "a cut packet gave another address");
        }
        // The packet inside a bigger buffer whose tail looks like more attributes: nothing past the slice is read.
        var padded = good.Concat(Attribute(0x0020, Xor(new byte[] { 198, 51, 100, 1 }, 1))).ToArray();
        for (var cut = 0; cut <= good.Length; cut++) Try(padded, 0, cut);
        for (var i = 0; i < 20000; i++)
        {
            var data = (byte[])good.Clone();
            for (var flips = random.Next(1, 6); flips > 0; flips--) data[random.Next(data.Length)] = (byte)random.Next(256);
            Try(data, 0, random.Next(data.Length + 1));
        }
        for (var i = 0; i < 20000; i++)
        {
            var data = new byte[random.Next(0, 200)];
            random.NextBytes(data);
            if (data.Length >= 20 && random.Next(2) == 0)
            {
                data[0] = 1; data[1] = 1; Cookie.CopyTo(data, 4); Tx.CopyTo(data, 8);
                var length = random.Next(3) == 0 ? random.Next(0, 65536) : data.Length - 20 & ~3;
                data[2] = (byte)(length >> 8); data[3] = (byte)length;
            }
            Try(data, 0, data.Length);
        }
    }

    private static void Records()
    {
        var root = Path.Combine(Path.GetTempPath(), "nw-networks-" + Guid.NewGuid().ToString("N"));
        try
        {
            string one = Path.Combine(root, "one"), two = Path.Combine(root, "two");
            var mac = new byte[] { 0x02, 0x00, 0x5E, 0x10, 0x00, 0x01 };  // a locally administered example address
            var first = NetworkBook.Load(one);
            var key = first.Key(mac);
            Check(key.Length == 32 && key.All(c => char.IsAsciiHexDigitLower(c) || char.IsAsciiDigit(c)), "a key is 32 hex digits");
            Check(File.Exists(Path.Combine(one, NetworkBook.FileName)), "the salt is saved at once");
            Check(NetworkBook.Load(one).Key(mac) == key, "the salted key is stable across loads");
            Check(NetworkBook.Load(two).Key(mac) != key, "two config dirs give two keys for one network");
            Check(first.Key(new byte[] { 0x02, 0x00, 0x5E, 0x10, 0x00, 0x02 }) != key, "another gateway, another key");

            first.Put(key, new NetworkRecord { Kind = nameof(NatKind.Blocked), Checked = DateTime.UtcNow });
            Check(first.Save(), "saved");
            var again = NetworkBook.Load(one);
            Check(again.Get(key) is { Kind: "Blocked", FailedJoin: false }, "the record is read back");
            again.Put(key, again.Get(key)! with { FailedJoin = true, FailedAt = DateTime.UtcNow });
            again.Save();
            var marked = NetworkBook.Load(one).Get(key);
            Check(marked is { FailedJoin: true }, "the failed mark is kept");
            again.Put(key, marked! with { Game = "hard", GameAt = DateTime.UtcNow });
            again.Save();
            Check(NetworkBook.Load(one).Get(key) is { Game: "hard", GameAt: not null, FailedJoin: true, Kind: "Blocked" }, "the game's measurement is kept beside the check's");
            Check(HostCheck.Question(NatKind.Cone, marked!.FailedJoin, false)?.Remembered == true, "a marked network asks the remembered question");

            var text = File.ReadAllText(Path.Combine(one, NetworkBook.FileName));
            Check(!text.Contains("02005e100001", StringComparison.OrdinalIgnoreCase) && !text.Contains("02-00-5E", StringComparison.OrdinalIgnoreCase), "no MAC in the file");

            for (var i = 0; i < 80; i++) again.Put(i.ToString("x32"), new NetworkRecord { Checked = DateTime.UtcNow.AddMinutes(-i) });
            again.Save();
            Check(NetworkBook.Load(one).Get(key) != null && NetworkBook.Load(one).Get(79.ToString("x32")) == null, "the book is bounded, oldest out");

            File.WriteAllText(Path.Combine(two, NetworkBook.FileName), "{ not json");
            var repaired = NetworkBook.Load(two);
            Check(repaired.Get(key) == null && repaired.Key(mac).Length == 32, "a damaged file starts over without an exception");
        }
        finally { if (Directory.Exists(root)) Directory.Delete(root, true); }
    }

    private static void Banner()
    {
        string[] Ids(CheckFacts f) => ConnectionCheck.Detect(f).Select(p => p.Id).ToArray();
        var blocked = new NatReport(NatKind.Blocked, 9307, true, null, 0, 2);
        var host = new CheckFacts { Hosting = true, Nat = blocked };
        Check(Ids(host).Contains("udp"), "a certain block is a banner line for an Internet host");
        Check(ConnectionCheck.Detect(host).Single(p => p.Id == "udp").Text.Contains("the Nightwatch VPN"), "the line names the Nightwatch VPN");
        Check(!Ids(host with { PublicParty = true }).Contains("udp"), "not on the Nightwatch VPN type");
        Check(!Ids(host with { Hosting = false }).Contains("udp"), "not for a guest");
        Check(!Ids(host with { FirewallBlock = true }).Contains("udp") && !Ids(host with { ClockSkew = TimeSpan.FromHours(3) }).Contains("udp")
            && !Ids(host with { PortBusy = true }).Contains("udp"), "firewall, port and clock come first");
        foreach (var kind in new[] { NatKind.Symmetric, NatKind.Cone, NatKind.Unclear, NatKind.Offline, NatKind.UdpWorks })
            Check(!Ids(host with { Nat = blocked with { Kind = kind } }).Contains("udp"), "no line for " + kind);
    }
}
