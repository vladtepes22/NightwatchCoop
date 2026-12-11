using System.Globalization;
using System.Text;

namespace BloodborneLauncher.Core;

/// <summary>A router's address for a description or control request: plain http to a LAN address only.</summary>
internal readonly record struct UpnpUrl(string Host, int Port, string Path)
{
    public override string ToString() => $"http://{Host}:{Port}{Path}";
}

/// <summary>One port mapping as the router reports it (GetSpecificPortMappingEntry).</summary>
internal sealed record UpnpEntry(string InternalClient, int InternalPort, string Description, long LeaseSeconds);

/// <summary>The text side of UPnP port mapping, the launcher's copy of the game's rules (engine/gpu/shim/party/upnp_rules.h;
/// keep the two alike): the SSDP search and its answer, URLs, the device description, the SOAP actions and their answers,
/// which mapping is ours. No sockets here; <see cref="UpnpCheck"/> does those.</summary>
internal static class UpnpRules
{
    public const string SsdpAddress = "239.255.255.250";
    public const int SsdpPort = 1900;

    /// <summary>What a search asks for: the gateway device or one of its WAN connection services.</summary>
    public static readonly string[] SearchTargets =
    [
        "urn:schemas-upnp-org:device:InternetGatewayDevice:1",
        "urn:schemas-upnp-org:device:InternetGatewayDevice:2",
        "urn:schemas-upnp-org:service:WANIPConnection:1",
        "urn:schemas-upnp-org:service:WANIPConnection:2",
        "urn:schemas-upnp-org:service:WANPPPConnection:1",
    ];

    public const int NoAnswer = -1, ErrInvalidArgs = 402, ErrActionFailed = 501, ErrNotAuthorized = 606, ErrNoSuchEntry = 714,
        ErrConflict = 718, ErrOnlyPermanentLeases = 725;

    public static string BuildMSearch(string target, int mx) =>
        $"M-SEARCH * HTTP/1.1\r\nHOST: {SsdpAddress}:{SsdpPort}\r\nMAN: \"ssdp:discover\"\r\nMX: {mx}\r\nST: {target}\r\n\r\n";

    /// <summary>The LOCATION of an answer to our search ("HTTP/1.1 200 OK" with one of <see cref="SearchTargets"/> as ST);
    /// null for anything else (NOTIFY, another device type, no LOCATION).</summary>
    public static string? ParseSsdpAnswer(string datagram)
    {
        var lines = datagram.Split('\n');
        if (lines.Length < 2 || StatusOf(lines[0]) != 200) return null;
        string st = "", location = "";
        foreach (var line in lines.Skip(1))
        {
            var colon = line.IndexOf(':');
            if (colon < 0) continue;
            var name = line[..colon].Trim();
            if (st.Length == 0 && name.Equals("ST", StringComparison.OrdinalIgnoreCase)) st = line[(colon + 1)..].Trim();
            else if (location.Length == 0 && name.Equals("LOCATION", StringComparison.OrdinalIgnoreCase)) location = line[(colon + 1)..].Trim();
        }
        return location.Length > 0 && SearchTargets.Any(t => t.Equals(st, StringComparison.OrdinalIgnoreCase)) ? location : null;
    }

    private static int StatusOf(string firstLine)
    {
        if (!firstLine.StartsWith("HTTP/1.", StringComparison.OrdinalIgnoreCase)) return 0;
        var space = firstLine.IndexOf(' ');
        if (space < 0) return 0;
        var rest = firstLine[(space + 1)..].Trim();
        return rest.Length >= 3 && Number(rest[..3], 999) is { } code ? code : 0;
    }

    /// <summary>Decimal digits only, at most <paramref name="max"/>.</summary>
    private static int? Number(string text, long max)
    {
        if (text.Length is 0 or > 10 || text.Any(c => c is < '0' or > '9')) return null;
        var value = long.Parse(text, CultureInfo.InvariantCulture);
        return value <= max && value <= int.MaxValue ? (int)value : null;
    }

    private static byte[]? Ipv4(string dotted)
    {
        var parts = dotted.Split('.');
        if (parts.Length != 4) return null;
        var bytes = new byte[4];
        for (var i = 0; i < 4; i++)
        {
            if (parts[i].Length > 3 || Number(parts[i], 255) is not { } value) return null;
            bytes[i] = (byte)value;
        }
        return bytes;
    }

    /// <summary>10/8, 172.16/12, 192.168/16 or 169.254/16: where a home router's LAN side lives.</summary>
    public static bool IsLanIPv4(string dotted) =>
        Ipv4(dotted) is { } a && (a[0] == 10 || (a[0] == 172 && (a[1] & 0xF0) == 16) || (a[0] == 192 && a[1] == 168) || (a[0] == 169 && a[1] == 254));

    private static bool CleanPath(string path) => path.All(c => c > 0x20 && c != 0x7f);

    /// <summary>"http://a.b.c.d[:port][/path]" with a LAN address: a description or control URL is only ever fetched from
    /// the local network, whatever an answer claims.</summary>
    public static UpnpUrl? ParseUrl(string text)
    {
        text = text.Trim();
        if (!text.StartsWith("http://", StringComparison.OrdinalIgnoreCase)) return null;
        text = text[7..];
        var slash = text.IndexOf('/');
        var authority = slash < 0 ? text : text[..slash];
        var path = slash < 0 ? "/" : text[slash..];
        var port = 80;
        var colon = authority.IndexOf(':');
        if (colon >= 0)
        {
            if (Number(authority[(colon + 1)..], 65535) is not { } p || p == 0) return null;
            port = p;
            authority = authority[..colon];
        }
        return IsLanIPv4(authority) && CleanPath(path) ? new UpnpUrl(authority, port, path) : null;
    }

    /// <summary>A controlURL (absolute URL, absolute path or relative path) against <paramref name="baseUrl"/>. An absolute
    /// URL must name the base's host.</summary>
    public static UpnpUrl? JoinUrl(UpnpUrl baseUrl, string reference)
    {
        reference = reference.Trim();
        if (reference.Length == 0 || !CleanPath(reference)) return null;
        if (reference.StartsWith("http://", StringComparison.OrdinalIgnoreCase))
            return ParseUrl(reference) is { } absolute && absolute.Host == baseUrl.Host ? absolute : null;
        if (reference.Contains("://")) return null;
        if (reference[0] == '/') return baseUrl with { Path = reference };
        var query = baseUrl.Path.IndexOf('?');
        var directory = query < 0 ? baseUrl.Path : baseUrl.Path[..query];
        return baseUrl with { Path = directory[..(directory.LastIndexOf('/') + 1)] + reference };
    }

    // ---- XML (just enough for a description and a SOAP answer) ----

    /// <summary>The content of the next element called <paramref name="name"/> (a namespace prefix is ignored) at or after
    /// <paramref name="pos"/>, which moves past it; null when there is none.</summary>
    public static string? XmlNext(string xml, string name, ref int pos)
    {
        var i = pos;
        while (i < xml.Length && (i = xml.IndexOf('<', i)) >= 0)
        {
            var s = i + 1;
            if (string.CompareOrdinal(xml, s, "!--", 0, 3) == 0)
            {
                var end = xml.IndexOf("-->", s, StringComparison.Ordinal);
                if (end < 0) break;
                i = end + 3;
                continue;
            }
            if (string.CompareOrdinal(xml, s, "![CDATA[", 0, 8) == 0)
            {
                var end = xml.IndexOf("]]>", s, StringComparison.Ordinal);
                if (end < 0) break;
                i = end + 3;
                continue;
            }
            var e = s;
            while (e < xml.Length && !char.IsWhiteSpace(xml[e]) && xml[e] != '>' && xml[e] != '/') e++;
            var qualified = xml[s..e];
            var colon = qualified.IndexOf(':');
            if (qualified.Length == 0 || (colon < 0 ? qualified : qualified[(colon + 1)..]) != name)
            {
                i = s;
                continue;
            }
            var close = xml.IndexOf('>', e);
            if (close < 0) break;
            if (xml[close - 1] == '/')
            {
                pos = close + 1;
                return "";
            }
            var endTag = "</" + qualified;
            var k = close + 1;
            while ((k = xml.IndexOf(endTag, k, StringComparison.Ordinal)) >= 0)
            {
                var a = k + endTag.Length;
                while (a < xml.Length && char.IsWhiteSpace(xml[a])) a++;
                if (a < xml.Length && xml[a] == '>')
                {
                    pos = a + 1;
                    return xml[(close + 1)..k];
                }
                k = a;
            }
            break;
        }
        pos = xml.Length;
        return null;
    }

    /// <summary>An element's text: trimmed, CDATA unwrapped, the five XML entities decoded.</summary>
    public static string XmlText(string inner)
    {
        inner = inner.Trim();
        if (inner.Length >= 12 && inner.StartsWith("<![CDATA[", StringComparison.Ordinal) && inner.EndsWith("]]>", StringComparison.Ordinal))
            return inner[9..^3];
        var text = new StringBuilder(inner.Length);
        for (var i = 0; i < inner.Length;)
        {
            var decoded = false;
            if (inner[i] == '&')
                foreach (var (entity, ch) in Entities)
                    if (string.CompareOrdinal(inner, i, entity, 0, entity.Length) == 0)
                    {
                        text.Append(ch);
                        i += entity.Length;
                        decoded = true;
                        break;
                    }
            if (!decoded) text.Append(inner[i++]);
        }
        return text.ToString();
    }

    private static readonly (string, char)[] Entities = [("&amp;", '&'), ("&lt;", '<'), ("&gt;", '>'), ("&quot;", '"'), ("&apos;", '\'')];

    public static string XmlEscape(string text) =>
        text.Replace("&", "&amp;").Replace("<", "&lt;").Replace(">", "&gt;").Replace("\"", "&quot;").Replace("'", "&apos;");

    // ---- The device description ----

    private static bool IsWanService(string type) => type is "urn:schemas-upnp-org:service:WANIPConnection:1"
        or "urn:schemas-upnp-org:service:WANIPConnection:2" or "urn:schemas-upnp-org:service:WANPPPConnection:1";

    /// <summary>The WAN connection services (type, control URL as written) in document order and the URLBase ("" without one).</summary>
    public static (List<(string Type, string ControlUrl)> Services, string UrlBase) ParseDescription(string xml)
    {
        var pos = 0;
        var urlBase = XmlNext(xml, "URLBase", ref pos) is { } b ? XmlText(b) : "";
        var services = new List<(string, string)>();
        pos = 0;
        while (XmlNext(xml, "service", ref pos) is { } inner)
        {
            int p = 0, q = 0;
            var type = XmlNext(inner, "serviceType", ref p) is { } t ? XmlText(t) : "";
            var control = XmlNext(inner, "controlURL", ref q) is { } c ? XmlText(c) : "";
            if (IsWanService(type) && control.Length > 0) services.Add((type, control));
        }
        return (services, urlBase);
    }

    /// <summary>A service's control URL in a description fetched from <paramref name="location"/>: joined with the URLBase
    /// when that names the same host, else with the location.</summary>
    public static UpnpUrl? ControlUrl(UpnpUrl location, string urlBase, string controlUrl) =>
        JoinUrl(urlBase.Length > 0 && ParseUrl(urlBase) is { } b && b.Host == location.Host ? b : location, controlUrl);

    // ---- SOAP actions and answers ----

    public static string SoapBody(string serviceType, string action, IEnumerable<(string Name, string Value)> args) =>
        "<?xml version=\"1.0\"?>\r\n<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" " +
        "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:" + action + " xmlns:u=\"" + serviceType + "\">" +
        string.Concat(args.Select(a => $"<{a.Name}>{XmlEscape(a.Value)}</{a.Name}>")) +
        "</u:" + action + "></s:Body></s:Envelope>\r\n";

    public static (string, string)[] AddMappingArgs(int port, string protocol, string internalClient, string description, long leaseSeconds) =>
    [
        ("NewRemoteHost", ""), ("NewExternalPort", port.ToString(CultureInfo.InvariantCulture)), ("NewProtocol", protocol),
        ("NewInternalPort", port.ToString(CultureInfo.InvariantCulture)), ("NewInternalClient", internalClient), ("NewEnabled", "1"),
        ("NewPortMappingDescription", description), ("NewLeaseDuration", leaseSeconds.ToString(CultureInfo.InvariantCulture)),
    ];

    public static (string, string)[] PortArgs(int port, string protocol) =>
        [("NewRemoteHost", ""), ("NewExternalPort", port.ToString(CultureInfo.InvariantCulture)), ("NewProtocol", protocol)];

    /// <summary>A SOAP answer's verdict: 0 = done (HTTP 200), the router's UPnP error code from a fault, or
    /// <see cref="NoAnswer"/> for anything else.</summary>
    public static int SoapResult(int status, string body)
    {
        if (status == 200) return 0;
        var pos = 0;
        return status != 0 && XmlNext(body, "errorCode", ref pos) is { } code && Number(XmlText(code), 99999) is > 0 and var n ? n : NoAnswer;
    }

    public static string SoapValue(string body, string name)
    {
        var pos = 0;
        return XmlNext(body, name, ref pos) is { } inner ? XmlText(inner) : "";
    }

    public static UpnpEntry? ParseMappingEntry(string body)
    {
        var client = SoapValue(body, "NewInternalClient");
        if (client.Length == 0) return null;
        var lease = SoapValue(body, "NewLeaseDuration");
        return new UpnpEntry(client, Number(SoapValue(body, "NewInternalPort"), 65535) ?? 0, SoapValue(body, "NewPortMappingDescription"),
            lease.Length is > 0 and <= 10 && lease.All(char.IsAsciiDigit) ? long.Parse(lease, CultureInfo.InvariantCulture) : 0);
    }

    /// <summary>Whether a router's copy of a mapping's description is ours. Routers rewrite it (one turns the space into a
    /// dot) or cut it short, so only letters and digits count, in any case, and the stored text may end early once it has 8.</summary>
    public static bool SameDescription(string stored, string ours)
    {
        if (stored == ours) return true;
        static string Letters(string text) => string.Concat(text.Where(char.IsAsciiLetterOrDigit).Select(char.ToLowerInvariant));
        string a = Letters(stored), b = Letters(ours);
        return a == b || (a.Length >= 8 && b.StartsWith(a, StringComparison.Ordinal));
    }

    /// <summary>Ours: mapped to this PC on the same port under our description. Only such a mapping is ever deleted.</summary>
    public static bool IsOurs(UpnpEntry entry, string localIp, int port, string description) =>
        localIp.Length > 0 && entry.InternalClient == localIp && entry.InternalPort == port && SameDescription(entry.Description, description);

    /// <summary>A usable external address from GetExternalIPAddress: dotted IPv4, not 0.0.0.0.</summary>
    public static bool ExternalIpOk(string dotted) => Ipv4(dotted) is { } a && (a[0] | a[1] | a[2] | a[3]) != 0;

    /// <summary>Whether to ask again for a permanent mapping (lease 0) after this error for one with a lease.</summary>
    public static bool RetryPermanent(int soapCode, long leaseSeconds) =>
        leaseSeconds != 0 && soapCode is ErrOnlyPermanentLeases or ErrInvalidArgs or ErrActionFailed;

    /// <summary>The local addresses a search goes out from, best first: the default route's adapter (where the router is,
    /// whatever VPN adapters exist), the address the game would use, then every other up adapter with a LAN address.</summary>
    public static List<string> SearchOrder(string defaultRouteIp, string gameIp, IEnumerable<string> lanIps)
    {
        var order = new List<string>();
        foreach (var ip in new[] { defaultRouteIp, gameIp }.Concat(lanIps))
            if (Ipv4(ip) is { } a && a[0] != 127 && a[0] != 0 && !order.Contains(ip)) order.Add(ip);
        return order;
    }
}
