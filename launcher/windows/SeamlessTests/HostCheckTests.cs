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
        Console.WriteLine("PASS: Host check (NAT verdicts, questions, STUN parser and fuzz, network records)");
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

        Check(HostCheck.Applies(true, false, "auto", "", 0, true), "an Internet host is checked");
        Check(HostCheck.Applies(true, false, "off", " ", 0, true), "Internet route pinned is checked");
        Check(!HostCheck.Applies(false, false, "auto", "", 0, true), "a guest is not");
        Check(!HostCheck.Applies(true, true, "auto", "", 0, true), "the Nightwatch VPN type is not");
        Check(!HostCheck.Applies(true, false, "Radmin VPN", "", 0, true), "a route pinned to a VPN is not");
        Check(!HostCheck.Applies(true, false, "auto", "203.0.113.5", 0, true), "a public address by hand is not");
        Check(!HostCheck.Applies(true, false, "auto", "", 1, true), "another VPN up is not");
        Check(!HostCheck.Applies(true, false, "auto", "", 0, false), "no Nightwatch VPN to offer: not");

        var now = new DateTime(2026, 12, 10, 12, 0, 0, DateTimeKind.Utc);
        var fresh = new NetworkRecord { Kind = "Blocked", Checked = now.AddMinutes(-2) };
        Check(HostCheck.Cached(fresh, now) == NatKind.Blocked, "a fresh result is reused");
        Check(HostCheck.Cached(fresh with { Checked = now.AddHours(-1) }, now) == null, "an old one is not");
        Check(HostCheck.Cached(fresh with { Checked = now.AddMinutes(5) }, now) == null, "nor one from the future");
        Check(HostCheck.Cached(fresh with { Kind = "nonsense" }, now) == null && HostCheck.Cached(null, now) == null, "nor a bad one");

        var lines = HostCheck.Lines(new NatReport(NatKind.Symmetric, 50000, false, E("203.0.113.5", 40001), 2, 2),
            new UpnpReport(UpnpState.Mapped, "203.0.113.5"), RouterOutside.ProviderNat, remembered: true, failedHere: false);
        Check(lines.Count >= 4 && lines.All(l => !l.Contains("203.0.113")), "the check's lines name no address");
        Check(lines[^1] == "Verdict: host directly.", "symmetric hosts directly");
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
