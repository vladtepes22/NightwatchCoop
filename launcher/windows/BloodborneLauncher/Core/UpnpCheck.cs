using System.Diagnostics;
using System.IO;
using System.Net;
using System.Net.Http;
using System.Net.Http.Headers;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Text;

namespace BloodborneLauncher.Core;

public enum UpnpState
{
    /// <summary>Not run (the game holds the port and its own mapping, or no local address).</summary>
    Skipped,
    /// <summary>No network socket could be opened for the search: no UPnP, not an error.</summary>
    NoUpnp,
    /// <summary>No UPnP router answered (or UPnP is off on it).</summary>
    NoRouter,
    /// <summary>The router refused the mapping.</summary>
    Refused,
    /// <summary>A temporary mapping was made and removed again.</summary>
    Mapped,
    /// <summary>The port already had a UDP mapping (the game's, another PC's): read, never replaced or removed.</summary>
    AlreadyMapped,
    /// <summary>The router did not answer in time; the background thread still removes what it made.</summary>
    TimedOut,
}

/// <summary>External IP shown on this PC only and never stored or sent.</summary>
public sealed record UpnpReport(UpnpState State, string ExternalIp)
{
    public bool Works => State is UpnpState.Mapped or UpnpState.AlreadyMapped;
}

/// <summary>The router found by a search: its WAN connection service and this PC's address towards it.</summary>
internal sealed record UpnpGateway(UpnpUrl Control, string ServiceType, string LocalIp, string ExternalIp);

/// <summary>What a search did, for the checks' output: the local addresses searched from and the one that got the answer.</summary>
internal sealed record UpnpSearch(List<string> Adapters, string AnsweredOn, string Location);

/// <summary>UPnP from the launcher, spoken directly to the router the way the game does (party/upnp_win.cpp; the text side is
/// <see cref="UpnpRules"/>), not through Windows' UPnP service: that one finds nothing on a network Windows marks Public, and
/// its search leaves by whichever adapter Windows picks, often a VPN's. The search goes out of the default route's adapter,
/// the given local address and every other up adapter with a LAN address, each from a socket bound to it. Then a temporary
/// UDP mapping of the party port to this PC (a short lease, in case the launcher dies), the router's external IP, and the
/// mapping removed in <c>finally</c>. Only our port and UDP; a mapping that was there before is never touched, unless it is
/// an earlier check's own. Runs on a background thread (a router can take seconds) and is waited for with a timeout. No
/// admin rights, no Windows setting changed.</summary>
public static class UpnpCheck
{
    /// <summary>The mapping's description on the router (no game names; the engine's own says its own).</summary>
    public const string Description = "Nightwatch party check";

    /// <summary>The check's mapping lives for seconds; this is how long the router keeps it if the launcher dies meanwhile.</summary>
    internal const long LeaseSeconds = 120;

    private const int SearchMs = 3000, SearchResendMs = 1000, SearchSends = 3, SearchSettleMs = 150, MaxAdapters = 8, MaxBody = 512 * 1024;

    private static readonly HttpClient Http = new(new SocketsHttpHandler
    {
        UseProxy = false,  // the router is on the LAN: never through a system proxy
        AllowAutoRedirect = false,
        ConnectTimeout = TimeSpan.FromSeconds(3),
        PooledConnectionLifetime = TimeSpan.Zero,
    }) { Timeout = TimeSpan.FromSeconds(3) };

    private static Task _inFlight = Task.CompletedTask;

    /// <summary>Waits (bounded) until no check thread may still hold or remove a mapping, so the game's own mapping of the
    /// port is never removed by a late check.</summary>
    public static Task WaitIdleAsync(TimeSpan max) => Task.WhenAny(_inFlight, Task.Delay(max));

    public static async Task<UpnpReport> RunAsync(int port, string localIp, TimeSpan timeout)
    {
        if (port is < 1 or > 65535 || localIp.Length == 0) return new UpnpReport(UpnpState.Skipped, "");
        // One at a time: a second Add of the same port would replace the first, and its Remove would end both.
        if (await Task.WhenAny(_inFlight, Task.Delay(timeout)).ConfigureAwait(false) != _inFlight) return new UpnpReport(UpnpState.TimedOut, "");
        var done = new TaskCompletionSource<UpnpReport>(TaskCreationOptions.RunContinuationsAsynchronously);
        var thread = new Thread(() =>
        {
            try { done.TrySetResult(MapOnce(port, localIp)); }
            catch (Exception e) when (e is SocketException or HttpRequestException or IOException or ObjectDisposedException
                                          or InvalidOperationException or NetworkInformationException)
            {
                done.TrySetResult(new UpnpReport(UpnpState.NoUpnp, ""));
            }
        }) { IsBackground = true, Name = "UPnP check" };
        _inFlight = done.Task;
        thread.Start();
        return await Task.WhenAny(done.Task, Task.Delay(timeout)).ConfigureAwait(false) == done.Task
            ? done.Task.Result : new UpnpReport(UpnpState.TimedOut, "");
    }

    private static UpnpReport MapOnce(int port, string localIp)
    {
        var gateway = Discover(localIp, out var search);
        if (gateway == null) return new UpnpReport(search.AnsweredOn.Length == 0 ? UpnpState.NoRouter : UpnpState.TimedOut, "");
        var (found, existing) = GetMapping(gateway, port, "UDP");
        // An earlier check's own mapping (the launcher died before removing it) is ours to replace; anything else stays.
        if (found == 0 && existing != null && !UpnpRules.IsOurs(existing, gateway.LocalIp, port, Description))
            return new UpnpReport(UpnpState.AlreadyMapped, gateway.ExternalIp);
        var added = false;
        try
        {
            var result = AddMapping(gateway, port, "UDP", Description, LeaseSeconds);
            if (UpnpRules.RetryPermanent(result, LeaseSeconds)) result = AddMapping(gateway, port, "UDP", Description, 0);
            if (result == UpnpRules.NoAnswer) return new UpnpReport(UpnpState.TimedOut, gateway.ExternalIp);
            if (result != 0) return new UpnpReport(UpnpState.Refused, gateway.ExternalIp);
            added = true;
            return new UpnpReport(UpnpState.Mapped, gateway.ExternalIp);
        }
        finally
        {
            if (added) RemoveOurs(gateway, port, "UDP", Description);
        }
    }

    /// <summary>Removes the mapping when the router still shows it as ours (this PC, our description); true when it did.</summary>
    internal static bool RemoveOurs(UpnpGateway gateway, int port, string protocol, string description)
    {
        var (found, entry) = GetMapping(gateway, port, protocol);
        return found == 0 && entry != null && UpnpRules.IsOurs(entry, gateway.LocalIp, port, description) &&
               DeleteMapping(gateway, port, protocol) == 0;
    }

    // ---- The router conversation (blocking; each step bounded) ----

    /// <summary>Finds the gateway: the first WAN connection service that reports an external address, else the first that
    /// answers SOAP at all. Null when no router answered the search (<c>search.AnsweredOn</c> empty) or the one that did gave
    /// no usable description or SOAP answer.</summary>
    internal static UpnpGateway? Discover(string gameIp, out UpnpSearch search)
    {
        var adapters = UpnpRules.SearchOrder(DefaultRouteIp(), gameIp, LanAdapterIps()).Take(MaxAdapters).ToList();
        var answers = Search(adapters);
        search = new UpnpSearch(adapters, answers.Count > 0 ? adapters[answers[0].Adapter] : "", "");
        UpnpGateway? fallback = null;
        foreach (var (locationText, adapter) in answers)
        {
            if (UpnpRules.ParseUrl(locationText) is not { } location) continue;
            var (status, page) = Request(new HttpRequestMessage(HttpMethod.Get, location.ToString()));
            if (status != 200) continue;
            var (services, urlBase) = UpnpRules.ParseDescription(page);
            foreach (var (type, controlText) in services)
            {
                if (UpnpRules.ControlUrl(location, urlBase, controlText) is not { } control) continue;
                var gateway = new UpnpGateway(control, type, LocalIpTowards(control.Host), "");
                var (result, body) = Soap(gateway, "GetExternalIPAddress", []);
                if (result == UpnpRules.NoAnswer) continue;
                var external = result == 0 ? UpnpRules.SoapValue(body, "NewExternalIPAddress") : "";
                if (UpnpRules.ExternalIpOk(external))
                {
                    search = search with { AnsweredOn = adapters[adapter], Location = locationText };
                    return gateway with { ExternalIp = external };
                }
                if (fallback == null)
                {
                    fallback = gateway;
                    search = search with { AnsweredOn = adapters[adapter], Location = locationText };
                }
            }
        }
        return fallback;
    }

    /// <summary>0 with the entry, the router's UPnP error code (714: no such mapping) or <see cref="UpnpRules.NoAnswer"/>.</summary>
    internal static (int Result, UpnpEntry? Entry) GetMapping(UpnpGateway gateway, int port, string protocol)
    {
        var (result, body) = Soap(gateway, "GetSpecificPortMappingEntry", UpnpRules.PortArgs(port, protocol));
        if (result != 0) return (result, null);
        var entry = UpnpRules.ParseMappingEntry(body);
        return (entry == null ? UpnpRules.NoAnswer : 0, entry);
    }

    internal static int AddMapping(UpnpGateway gateway, int port, string protocol, string description, long leaseSeconds) =>
        Soap(gateway, "AddPortMapping", UpnpRules.AddMappingArgs(port, protocol, gateway.LocalIp, description, leaseSeconds)).Result;

    internal static int DeleteMapping(UpnpGateway gateway, int port, string protocol) =>
        Soap(gateway, "DeletePortMapping", UpnpRules.PortArgs(port, protocol)).Result;

    private static (int Result, string Body) Soap(UpnpGateway gateway, string action, (string, string)[] args)
    {
        var request = new HttpRequestMessage(HttpMethod.Post, gateway.Control.ToString())
        {
            Content = new StringContent(UpnpRules.SoapBody(gateway.ServiceType, action, args), new UTF8Encoding(false)),
        };
        request.Content.Headers.ContentType = MediaTypeHeaderValue.Parse("text/xml; charset=\"utf-8\"");
        request.Headers.TryAddWithoutValidation("SOAPAction", $"\"{gateway.ServiceType}#{action}\"");
        var (status, body) = Request(request);
        return (UpnpRules.SoapResult(status, body), body);
    }

    /// <summary>One request to the router: (HTTP status, body), or (0, "") when it did not answer.</summary>
    private static (int Status, string Body) Request(HttpRequestMessage request)
    {
        request.Headers.ConnectionClose = true;
        try
        {
            using (request)
            using (var response = Http.Send(request, HttpCompletionOption.ResponseHeadersRead))
            using (var stream = response.Content.ReadAsStream())
            {
                var bytes = new MemoryStream();
                var buffer = new byte[4096];
                for (int n; bytes.Length <= MaxBody && (n = stream.Read(buffer, 0, buffer.Length)) > 0;) bytes.Write(buffer, 0, n);
                return bytes.Length > MaxBody ? (0, "") : ((int)response.StatusCode, Encoding.UTF8.GetString(bytes.GetBuffer(), 0, (int)bytes.Length));
            }
        }
        catch (Exception e) when (e is HttpRequestException or IOException or OperationCanceledException or SocketException or InvalidOperationException)
        {
            return (0, "");
        }
    }

    /// <summary>The address the default route sends from ("" without one). Connect on a UDP socket sends nothing.</summary>
    private static string DefaultRouteIp() => LocalIpTowards("192.0.2.1");

    private static string LocalIpTowards(string host)
    {
        try
        {
            using var socket = new Socket(AddressFamily.InterNetwork, SocketType.Dgram, ProtocolType.Udp);
            socket.Connect(IPAddress.Parse(host), 9);
            return (socket.LocalEndPoint as IPEndPoint)?.Address.ToString() ?? "";
        }
        catch (SocketException) { return ""; }
    }

    /// <summary>The LAN addresses (10/8, 172.16/12, 192.168/16) of every adapter that is up.</summary>
    private static List<string> LanAdapterIps()
    {
        var ips = new List<string>();
        foreach (var adapter in NetworkInterface.GetAllNetworkInterfaces())
        {
            if (adapter.OperationalStatus != OperationalStatus.Up || adapter.NetworkInterfaceType == NetworkInterfaceType.Loopback) continue;
            foreach (var address in adapter.GetIPProperties().UnicastAddresses)
            {
                if (address.Address.AddressFamily != AddressFamily.InterNetwork) continue;
                var ip = address.Address.ToString();
                if (UpnpRules.IsLanIPv4(ip) && !ip.StartsWith("169.254.", StringComparison.Ordinal)) ips.Add(ip);
            }
        }
        return ips;
    }

    /// <summary>M-SEARCH out of every address at once; the answers' LOCATIONs with the adapter they came in on, best adapter first.</summary>
    private static List<(string Location, int Adapter)> Search(List<string> from)
    {
        var answers = new List<(string Location, int Adapter)>();
        var sockets = new List<(Socket Socket, int Adapter)>();
        try
        {
            for (var i = 0; i < from.Count; i++)
            {
                var address = IPAddress.Parse(from[i]);
                var socket = new Socket(AddressFamily.InterNetwork, SocketType.Dgram, ProtocolType.Udp);
                try
                {
                    // Bound to the adapter's address and sent out of that adapter: Windows otherwise picks one by metric,
                    // and with VPN adapters installed that is often not the one the router is on.
                    socket.Bind(new IPEndPoint(address, 0));
                    socket.SetSocketOption(SocketOptionLevel.IP, SocketOptionName.MulticastInterface, address.GetAddressBytes());
                    socket.SetSocketOption(SocketOptionLevel.IP, SocketOptionName.MulticastTimeToLive, 2);
                    socket.Blocking = false;
                    sockets.Add((socket, i));
                }
                catch (SocketException) { socket.Dispose(); }
            }
            if (sockets.Count == 0) return answers;
            var group = new IPEndPoint(IPAddress.Parse(UpnpRules.SsdpAddress), UpnpRules.SsdpPort);
            var clock = Stopwatch.StartNew();
            long nextSend = 0, settle = long.MaxValue;
            var sends = 0;
            var buffer = new byte[2048];
            while (clock.ElapsedMilliseconds < SearchMs && clock.ElapsedMilliseconds < settle)
            {
                if (sends < SearchSends && clock.ElapsedMilliseconds >= nextSend)
                {
                    foreach (var (socket, _) in sockets)
                        foreach (var target in UpnpRules.SearchTargets)
                            try { socket.SendTo(Encoding.ASCII.GetBytes(UpnpRules.BuildMSearch(target, 1)), group); }
                            catch (SocketException) { }
                    sends++;
                    nextSend = clock.ElapsedMilliseconds + SearchResendMs;  // each resend reopens Windows Firewall's 3 s window for the answer
                }
                var ready = sockets.Select(s => s.Socket).ToList();
                Socket.Select(ready, null, null, 50_000);
                foreach (var socket in ready)
                {
                    var adapter = sockets.First(s => s.Socket == socket).Adapter;
                    while (true)
                    {
                        int n;
                        EndPoint sender = new IPEndPoint(IPAddress.Any, 0);
                        try { n = socket.ReceiveFrom(buffer, ref sender); }
                        catch (SocketException) { break; }
                        if (n <= 0) break;
                        var location = UpnpRules.ParseSsdpAnswer(Encoding.ASCII.GetString(buffer, 0, n));
                        if (location == null || UpnpRules.ParseUrl(location) == null || answers.Any(a => a.Location == location)) continue;
                        answers.Add((location, adapter));
                        if (settle == long.MaxValue) settle = clock.ElapsedMilliseconds + SearchSettleMs;
                    }
                }
            }
        }
        finally
        {
            foreach (var (socket, _) in sockets) socket.Dispose();
        }
        return answers.OrderBy(a => a.Adapter).ToList();
    }
}
