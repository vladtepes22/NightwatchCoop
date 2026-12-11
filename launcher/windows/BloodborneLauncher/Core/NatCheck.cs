using System.Net;
using System.Net.Http;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Security.Cryptography;

namespace BloodborneLauncher.Core;

/// <summary>What UDP from the party port looks like from the internet (the Host connection check, friends.md E).</summary>
public enum NatKind
{
    /// <summary>Not enough to say: STUN off, names not resolved, fewer than two silent servers, or online state unknown.</summary>
    Unclear,
    /// <summary>No STUN answer and the HTTPS request failed too: this PC is offline, which is not a block.</summary>
    Offline,
    /// <summary>No answer from at least two STUN servers on different addresses while HTTPS works: UDP is blocked.</summary>
    Blocked,
    /// <summary>The internet sees one of this PC's own addresses: no NAT in between.</summary>
    Open,
    /// <summary>The same public address and port towards every server (endpoint-independent mapping): punching works.</summary>
    Cone,
    /// <summary>Another public port (or address) per server: hole punching needs the other side's open port or IPv6.</summary>
    Symmetric,
    /// <summary>One server answered, the others were silent: UDP works, the NAT type is unknown.</summary>
    UdpWorks,
}

/// <summary>One STUN server asked from the check's socket: where it was sent (null: the name did not resolve, so it was not
/// asked) and the public endpoint it saw (null: no valid answer).</summary>
public sealed record StunProbe(IPEndPoint? Server, IPEndPoint? Mapped);

/// <summary>A check's outcome. <see cref="Public"/> is shown on this PC only and never stored or sent.</summary>
public sealed record NatReport(NatKind Kind, int LocalPort, bool PartyPort, IPEndPoint? Public, int Answered, int Asked)
{
    public static readonly NatReport None = new(NatKind.Unclear, 0, false, null, 0, 0);
    /// <summary>The internet sees the socket's port as another port (the NAT rewrites it).</summary>
    public bool PortChanged => Public != null && Public.Port != LocalPort;
}

/// <summary>Where the router's own outside address (UPnP's external IP) sits: party_nat.h classify_outside, ported.</summary>
public enum RouterOutside { Unknown, Public, ProviderNat, PrivateNat, Mismatch }

/// <summary>The Host connection check: STUN Binding requests to at least two servers from ONE UDP socket on the party port
/// (an ephemeral port when the party port is busy, said in the report), then the NAT type as the engine's
/// party_nat classify does it (<see cref="Classify"/>, pure). "Blocked" only when certain: two servers on different
/// addresses silent while an HTTPS request works; offline when HTTPS fails too.</summary>
public static class NatCheck
{
    /// <summary>The second server, as the engine's BB_PARTY_STUN2 default (party_traversal.cpp detect).</summary>
    public const string SecondStun = "stun.cloudflare.com:3478";
    /// <summary>Asked only when the player's own STUN server is the second one, so there are still two operators.</summary>
    private const string ThirdStun = PartyCodes.DefaultStun;
    /// <summary>Any HTTPS answer (any status) proves the PC is online; the launcher talks to GitHub for updates anyway.</summary>
    private const string OnlineProbe = "https://api.github.com/";

    private static readonly SemaphoreSlim Gate = new(1, 1);

    /// <summary>The NAT type from the probes of one socket. Pure: party_nat.cpp classify with the certainty rules of the
    /// Host check. <paramref name="online"/>: the HTTPS request worked (true), failed (false) or was not made / timed out.</summary>
    public static NatKind Classify(IReadOnlyList<StunProbe> probes, IReadOnlyCollection<IPAddress> local, bool? online)
    {
        var answers = probes.Where(p => p.Server != null && p.Mapped != null).ToList();
        if (answers.Count == 0)
        {
            if (online == false) return NatKind.Offline;
            var silent = probes.Where(p => p.Server != null).Select(p => p.Server!.Address).Distinct().Count();
            return online == true && silent >= 2 ? NatKind.Blocked : NatKind.Unclear;
        }
        if (answers.Any(a => local.Contains(a.Mapped!.Address))) return NatKind.Open;
        var first = answers[0].Mapped!;
        if (answers.Any(a => !a.Mapped!.Equals(first))) return NatKind.Symmetric;
        return answers.Select(a => a.Server!).Distinct().Count() >= 2 ? NatKind.Cone : NatKind.UdpWorks;
    }

    /// <summary>The servers to ask: the player's STUN setting (empty: the default) and a second operator. Empty when STUN
    /// is off.</summary>
    public static IReadOnlyList<string> Servers(string partyStun)
    {
        partyStun = partyStun.Trim();
        if (partyStun is "off" or "0") return Array.Empty<string>();
        var first = partyStun.Length == 0 ? PartyCodes.DefaultStun : partyStun;
        var second = string.Equals(first, SecondStun, StringComparison.OrdinalIgnoreCase) ? ThirdStun : SecondStun;
        return new[] { first, second };
    }

    /// <summary>party_nat.cpp classify_outside: the router's UPnP external address against the address STUN saw.</summary>
    public static RouterOutside ClassifyOutside(string upnpExternal, string stunPublic)
    {
        if (!IPAddress.TryParse(upnpExternal, out var u) || u.AddressFamily != AddressFamily.InterNetwork) return RouterOutside.Unknown;
        var b = u.GetAddressBytes();
        if (b.All(x => x == 0)) return RouterOutside.Unknown;
        if (b[0] == 100 && (b[1] & 0xC0) == 64) return RouterOutside.ProviderNat;
        if (b[0] == 10 || b[0] == 172 && (b[1] & 0xF0) == 16 || b[0] == 192 && b[1] == 168) return RouterOutside.PrivateNat;
        if (IPAddress.TryParse(stunPublic, out var s) && s.AddressFamily == AddressFamily.InterNetwork && !s.Equals(u)) return RouterOutside.Mismatch;
        return RouterOutside.Public;
    }

    /// <summary>Waits (bounded) until no check holds a socket, so the game can bind the party port.</summary>
    public static async Task WaitIdleAsync(TimeSpan max)
    {
        if (await Gate.WaitAsync(max).ConfigureAwait(false)) Gate.Release();
    }

    /// <summary>The whole check (~1.5 s; ~4 s more when nothing answers, for the HTTPS request). Never throws for network
    /// trouble: what it cannot tell is <see cref="NatKind.Unclear"/>.</summary>
    public static async Task<NatReport> RunAsync(int partyPort, string partyStun, bool tryPartyPort, CancellationToken cancel = default)
    {
        var servers = Servers(partyStun);
        if (servers.Count == 0) return NatReport.None;
        await Gate.WaitAsync(cancel).ConfigureAwait(false);
        try
        {
            var (probes, localPort, onParty) = await ProbeAsync(tryPartyPort ? partyPort : 0, servers, TimeSpan.FromMilliseconds(1500), cancel).ConfigureAwait(false);
            var answered = probes.Count(p => p.Mapped != null);
            bool? online = answered > 0 ? true : await OnlineAsync(TimeSpan.FromSeconds(4)).ConfigureAwait(false);
            var kind = Classify(probes, LocalAddresses(), online);
            return new NatReport(kind, localPort, onParty, probes.FirstOrDefault(p => p.Mapped != null)?.Mapped, answered, probes.Count(p => p.Server != null));
        }
        finally { Gate.Release(); }
    }

    /// <summary>Asks every server from one socket: port <paramref name="port"/> (0 or busy: an ephemeral one), each request
    /// with its own random transaction id, re-sent at 0.4 s and 0.9 s to those that have not answered.</summary>
    public static async Task<(List<StunProbe> Probes, int LocalPort, bool PartyPort)> ProbeAsync(int port, IReadOnlyList<string> servers, TimeSpan wait, CancellationToken cancel)
    {
        var targets = await Task.WhenAll(servers.Select(ResolveAsync)).ConfigureAwait(false);
        UdpClient udp;
        var onParty = port > 0;
        try { udp = new UdpClient(new IPEndPoint(IPAddress.Any, port)); }
        catch (SocketException) { udp = new UdpClient(new IPEndPoint(IPAddress.Any, 0)); onParty = false; }
        using (udp)
        {
            try { udp.Client.IOControl(unchecked((int)0x9800000C), new byte[4], null); }  // SIO_UDP_CONNRESET off: an ICMP error is no answer
            catch (Exception e) when (e is SocketException or PlatformNotSupportedException or NotSupportedException) { }
            var localPort = ((IPEndPoint)udp.Client.LocalEndPoint!).Port;
            var ids = targets.Select(_ => RandomNumberGenerator.GetBytes(12)).ToArray();
            var mapped = new IPEndPoint?[targets.Length];
            var started = DateTime.UtcNow;
            var sends = new[] { TimeSpan.Zero, TimeSpan.FromMilliseconds(400), TimeSpan.FromMilliseconds(900) };
            var next = 0;
            while (!cancel.IsCancellationRequested && Enumerable.Range(0, targets.Length).Any(i => targets[i] != null && mapped[i] == null))
            {
                var now = DateTime.UtcNow - started;
                if (now >= wait) break;
                if (next < sends.Length && now >= sends[next])
                {
                    for (var i = 0; i < targets.Length; i++)
                        if (targets[i] is { } target && mapped[i] == null)
                            try { await udp.SendAsync(Request(ids[i]), target, cancel).ConfigureAwait(false); }
                            catch (SocketException) { }
                    next++;
                    continue;
                }
                var until = next < sends.Length ? sends[next] : wait;
                using var timer = CancellationTokenSource.CreateLinkedTokenSource(cancel);
                timer.CancelAfter(until - now);
                try
                {
                    var reply = await udp.ReceiveAsync(timer.Token).ConfigureAwait(false);
                    for (var i = 0; i < targets.Length; i++)
                        if (mapped[i] == null && PartyCodes.ParseBindingEndpoint(reply.Buffer, ids[i]) is { } found) { mapped[i] = found; break; }
                }
                catch (OperationCanceledException) { }
                catch (SocketException) { }
            }
            return (targets.Select((t, i) => new StunProbe(t, mapped[i])).ToList(), localPort, onParty);
        }
    }

    private static byte[] Request(byte[] transaction)
    {
        var request = new byte[20];
        request[1] = 1;  // Binding request, no attributes
        request[4] = 0x21; request[5] = 0x12; request[6] = 0xA4; request[7] = 0x42;
        transaction.CopyTo(request, 8);
        return request;
    }

    /// <summary>"name:port" (default 3478) to an IPv4 endpoint; null when it does not resolve.</summary>
    private static async Task<IPEndPoint?> ResolveAsync(string server)
    {
        var name = server;
        var port = 3478;
        if (server.LastIndexOf(':') is var colon and > 0 && int.TryParse(server[(colon + 1)..], out var parsed))
        {
            name = server[..colon];
            port = parsed;
        }
        if (port is < 1 or > 65535) return null;
        if (IPAddress.TryParse(name, out var literal)) return literal.AddressFamily == AddressFamily.InterNetwork ? new IPEndPoint(literal, port) : null;
        try
        {
            using var timer = new CancellationTokenSource(TimeSpan.FromSeconds(3));
            var all = await Dns.GetHostAddressesAsync(name, AddressFamily.InterNetwork, timer.Token).ConfigureAwait(false);
            return all.Length > 0 ? new IPEndPoint(all[0], port) : null;
        }
        catch (Exception e) when (e is SocketException or OperationCanceledException or ArgumentException) { return null; }
    }

    /// <summary>True when an HTTPS request gets any answer, false when it fails, null when it timed out.</summary>
    public static async Task<bool?> OnlineAsync(TimeSpan timeout)
    {
        try
        {
            using var http = new HttpClient { Timeout = timeout };
            using var request = new HttpRequestMessage(HttpMethod.Head, OnlineProbe);
            request.Headers.UserAgent.ParseAdd("NightwatchLauncher");
            using var response = await http.SendAsync(request).ConfigureAwait(false);
            return true;
        }
        catch (HttpRequestException) { return false; }
        catch (TaskCanceledException) { return null; }
    }

    /// <summary>This PC's IPv4 addresses (for "no NAT": STUN sees one of them).</summary>
    public static IReadOnlyCollection<IPAddress> LocalAddresses()
    {
        try
        {
            return NetworkInterface.GetAllNetworkInterfaces()
                .Where(n => n.OperationalStatus == OperationalStatus.Up)
                .SelectMany(n => n.GetIPProperties().UnicastAddresses)
                .Select(u => u.Address).Where(a => a.AddressFamily == AddressFamily.InterNetwork).ToList();
        }
        catch (Exception e) when (e is NetworkInformationException or InvalidOperationException) { return Array.Empty<IPAddress>(); }
    }

    /// <summary>The local IPv4 address the default route leaves from (a connected UDP socket sends nothing).</summary>
    public static string LocalAddressToward(IPAddress remote)
    {
        try
        {
            using var socket = new Socket(AddressFamily.InterNetwork, SocketType.Dgram, ProtocolType.Udp);
            socket.Connect(remote, 9);
            return ((IPEndPoint)socket.LocalEndPoint!).Address.ToString();
        }
        catch (SocketException) { return ""; }
    }
}
