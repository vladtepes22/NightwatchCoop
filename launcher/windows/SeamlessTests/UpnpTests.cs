using BloodborneLauncher.Core;

/// <summary>The launcher's UPnP check: the text side (UpnpRules, the same cases as the game's party-upnp-rules-test) with
/// made-up router answers and documentation addresses, no network. <see cref="Live"/> is the same against the real router
/// of this network, run by hand (--upnp-live).</summary>
internal static class UpnpTests
{
    private static void Check(bool ok, string what)
    {
        if (!ok) throw new InvalidOperationException("UPnP: " + what);
    }

    private const string WanIp1 = "urn:schemas-upnp-org:service:WANIPConnection:1";

    private const string Description1 = """
        <?xml version="1.0"?>
        <root xmlns="urn:schemas-upnp-org:device-1-0">
         <device>
          <deviceType>urn:schemas-upnp-org:device:InternetGatewayDevice:1</deviceType>
          <friendlyName>Home &amp; Office Router</friendlyName>
          <serviceList><service><serviceType>urn:schemas-any-com:service:Any:1</serviceType>
           <controlURL>/igdupnp/control/any</controlURL></service></serviceList>
          <deviceList><device>
           <serviceList><service>
            <serviceType>urn:schemas-upnp-org:service:WANCommonInterfaceConfig:1</serviceType>
            <controlURL>/igdupnp/control/WANCommonIFC1</controlURL>
           </service></serviceList>
           <deviceList><device>
            <serviceList>
             <service>
              <serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType>
              <controlURL>/igdupnp/control/WANIPConn1</controlURL>
              <eventSubURL>/igdupnp/control/WANIPConn1</eventSubURL>
             </service>
            </serviceList>
           </device></deviceList>
          </device></deviceList>
         </device>
        </root>
        """;

    private const string Description2 =
        "<root><URLBase>http://192.168.1.1:5431/</URLBase><device><serviceList>" +
        "<service><serviceType>urn:schemas-upnp-org:service:WANPPPConnection:1</serviceType>" +
        "<controlURL>uuid:0000/WANPPPConnection:1</controlURL></service>" +
        "<service><serviceType><![CDATA[urn:schemas-upnp-org:service:WANIPConnection:2]]></serviceType>" +
        "<controlURL>http://192.168.1.1:5431/ctl/IPConn?a=1&amp;b=2</controlURL></service>" +
        "<service><serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType></service>" +
        "</serviceList></device></root>";

    internal static void Run()
    {
        Ssdp();
        Urls();
        Xml();
        Soap();
        Ours();
        Console.WriteLine("PASS: UPnP check rules (SSDP, URLs, description, SOAP, which mapping is ours)");
    }

    private static void Ssdp()
    {
        Check(UpnpRules.BuildMSearch(UpnpRules.SearchTargets[0], 1) ==
              "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 1\r\n" +
              "ST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n\r\n", "the search request");
        Check(UpnpRules.ParseSsdpAnswer("HTTP/1.1 200 OK\r\nLOCATION: http://192.168.1.1:49000/igddesc.xml\r\nSERVER: Router UPnP/1.0\r\n" +
                  "EXT:\r\nST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\nUSN: uuid:0000\r\n\r\n") ==
              "http://192.168.1.1:49000/igddesc.xml", "a gateway's answer");
        Check(UpnpRules.ParseSsdpAnswer("HTTP/1.1 200 OK\r\nst:urn:schemas-upnp-org:service:WANIPConnection:2\r\nLocation:http://10.0.0.138:80/desc.xml \r\n\r\n") ==
              "http://10.0.0.138:80/desc.xml", "header names in any case");
        foreach (var notOurs in new[]
                 {
                     "NOTIFY * HTTP/1.1\r\nNT: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\nLOCATION: http://192.168.1.1/d.xml\r\n\r\n",
                     "HTTP/1.1 200 OK\r\nST: urn:schemas-upnp-org:device:MediaServer:1\r\nLOCATION: http://192.168.1.9/d.xml\r\n\r\n",
                     "HTTP/1.1 200 OK\r\nST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n\r\n",
                     "HTTP/1.1 404 Not Found\r\nST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\nLOCATION: http://192.168.1.1/d.xml\r\n\r\n",
                     "", "HTTP/1.1 200 OK",
                 })
            Check(UpnpRules.ParseSsdpAnswer(notOurs) == null, "not an answer to our search: " + notOurs.Split('\r')[0]);
    }

    private static void Urls()
    {
        foreach (var lan in new[] { "192.168.1.1", "10.0.0.138", "172.16.0.1", "172.31.255.254", "169.254.1.1" })
            Check(UpnpRules.IsLanIPv4(lan), "a LAN address: " + lan);
        foreach (var other in new[] { "172.32.0.1", "8.8.8.8", "26.1.2.3", "100.64.0.1", "127.0.0.1", "192.168.1", "192.168.1.256", "192.168.1.1.1", "192.168.1.1 ", "", "router.local" })
            Check(!UpnpRules.IsLanIPv4(other), "not a LAN address: " + other);

        Check(UpnpRules.ParseUrl("http://192.168.1.1:49000/igddesc.xml") == new UpnpUrl("192.168.1.1", 49000, "/igddesc.xml"), "a description URL");
        Check(UpnpRules.ParseUrl("HTTP://10.0.0.1") == new UpnpUrl("10.0.0.1", 80, "/"), "no port, no path");
        Check(UpnpRules.ParseUrl(" http://192.168.1.1:5431/a/b?c=d\r\n") == new UpnpUrl("192.168.1.1", 5431, "/a/b?c=d"), "trimmed, with a query");
        foreach (var refused in new[]
                 {
                     "https://192.168.1.1/d.xml", "http://router.example/d.xml", "http://203.0.113.7:80/d.xml", "http://user@192.168.1.1/d.xml",
                     "http://192.168.1.1:0/d.xml", "http://192.168.1.1:70000/d.xml", "http://192.168.1.1:/d.xml", "http://192.168.1.1/a b",
                     "http://192.168.1.1/a\r\nHost: x", "",
                 })
            Check(UpnpRules.ParseUrl(refused) == null, "refused URL: " + refused.Split('\r')[0]);

        var baseUrl = new UpnpUrl("192.168.1.1", 5431, "/dyn/desc.xml?x=1/2");
        Check(UpnpRules.JoinUrl(baseUrl, "/ctl/IPConn") == new UpnpUrl("192.168.1.1", 5431, "/ctl/IPConn"), "an absolute path");
        Check(UpnpRules.JoinUrl(baseUrl, "ctl/IPConn") == new UpnpUrl("192.168.1.1", 5431, "/dyn/ctl/IPConn"), "a relative path");
        Check(UpnpRules.JoinUrl(new UpnpUrl("192.168.1.1", 80, "/"), "ctl") == new UpnpUrl("192.168.1.1", 80, "/ctl"), "relative to the root");
        Check(UpnpRules.JoinUrl(baseUrl, "http://192.168.1.1:49152/ctl") == new UpnpUrl("192.168.1.1", 49152, "/ctl"), "an absolute URL on the same host");
        foreach (var refused in new[] { "http://192.168.1.2/ctl", "http://203.0.113.7/ctl", "https://192.168.1.1/ctl", "", "/ctl x" })
            Check(UpnpRules.JoinUrl(baseUrl, refused) == null, "refused control URL: " + refused);
    }

    private static void Xml()
    {
        const string xml = "<a><!-- <b>no</b> --><x:b at=\"1\"> one </x:b><b/><bb>no</bb><b>two</b ></a>";
        var pos = 0;
        Check(UpnpRules.XmlNext(xml, "b", ref pos) is { } one && UpnpRules.XmlText(one) == "one", "a prefixed element");
        Check(UpnpRules.XmlNext(xml, "b", ref pos) == "", "an empty element");
        Check(UpnpRules.XmlNext(xml, "b", ref pos) == "two", "the end tag with a space");
        Check(UpnpRules.XmlNext(xml, "b", ref pos) == null && pos == xml.Length, "no more");
        pos = 0;
        Check(UpnpRules.XmlNext("<b>never closed", "b", ref pos) == null, "never closed");
        pos = 0;
        Check(UpnpRules.XmlNext("<b", "b", ref pos) == null, "cut off");
        Check(UpnpRules.XmlText(" a &amp; b &lt;c&gt; &quot;d&quot; &apos;e&apos; &unknown; ") == "a & b <c> \"d\" 'e' &unknown;", "entities");
        Check(UpnpRules.XmlText("<![CDATA[a & <b>]]>") == "a & <b>", "CDATA");
        Check(UpnpRules.XmlEscape("a & <b> \"c\" 'd'") == "a &amp; &lt;b&gt; &quot;c&quot; &apos;d&apos;", "escape");

        var (services, urlBase) = UpnpRules.ParseDescription(Description1);
        var location = new UpnpUrl("192.168.1.1", 49000, "/igddesc.xml");
        Check(urlBase == "" && services.Count == 1 && services[0].Type == WanIp1 &&
              UpnpRules.ControlUrl(location, urlBase, services[0].ControlUrl) == new UpnpUrl("192.168.1.1", 49000, "/igdupnp/control/WANIPConn1"),
              "a nested description's WAN connection service");
        (services, urlBase) = UpnpRules.ParseDescription(Description2);
        var location2 = new UpnpUrl("192.168.1.1", 1900, "/gatedesc.xml");
        Check(urlBase == "http://192.168.1.1:5431/" && services.Count == 2, "the service without a control URL is left out");
        Check(services[0].Type == "urn:schemas-upnp-org:service:WANPPPConnection:1" &&
              UpnpRules.ControlUrl(location2, urlBase, services[0].ControlUrl) == new UpnpUrl("192.168.1.1", 5431, "/uuid:0000/WANPPPConnection:1"),
              "a relative control URL against the URLBase");
        Check(services[1].Type == "urn:schemas-upnp-org:service:WANIPConnection:2" &&
              UpnpRules.ControlUrl(location2, urlBase, services[1].ControlUrl) == new UpnpUrl("192.168.1.1", 5431, "/ctl/IPConn?a=1&b=2"),
              "CDATA type, absolute control URL with entities");
        Check(UpnpRules.ControlUrl(location2, "http://192.168.1.77:5431/", services[0].ControlUrl) == new UpnpUrl("192.168.1.1", 1900, "/uuid:0000/WANPPPConnection:1") &&
              UpnpRules.ControlUrl(location2, "http://0.0.0.0/", services[0].ControlUrl) is { Port: 1900 },
              "a URLBase on another host is ignored");
        Check(UpnpRules.ParseDescription("").Services.Count == 0 && UpnpRules.ParseDescription("<root><service><serviceType>").Services.Count == 0, "broken descriptions");
    }

    private static string Fault(int code) =>
        "<s:Envelope><s:Body><s:Fault><faultcode>s:Client</faultcode><faultstring>UPnPError</faultstring><detail>" +
        "<UPnPError xmlns=\"urn:schemas-upnp-org:control-1-0\"><errorCode>" + code + "</errorCode><errorDescription>x</errorDescription>" +
        "</UPnPError></detail></s:Fault></s:Body></s:Envelope>";

    private static void Soap()
    {
        var body = UpnpRules.SoapBody(WanIp1, "AddPortMapping", UpnpRules.AddMappingArgs(9307, "UDP", "192.168.1.20", "A <b> & c", 120));
        Check(body.Contains("<u:AddPortMapping xmlns:u=\"urn:schemas-upnp-org:service:WANIPConnection:1\">" +
                            "<NewRemoteHost></NewRemoteHost><NewExternalPort>9307</NewExternalPort><NewProtocol>UDP</NewProtocol>" +
                            "<NewInternalPort>9307</NewInternalPort><NewInternalClient>192.168.1.20</NewInternalClient><NewEnabled>1</NewEnabled>" +
                            "<NewPortMappingDescription>A &lt;b&gt; &amp; c</NewPortMappingDescription><NewLeaseDuration>120</NewLeaseDuration>" +
                            "</u:AddPortMapping>"), "the AddPortMapping body");
        Check(UpnpRules.SoapValue(body, "NewPortMappingDescription") == "A <b> & c", "what we send reads back as meant");
        Check(UpnpRules.SoapBody(WanIp1, "DeletePortMapping", UpnpRules.PortArgs(9307, "TCP")).Contains(
                  "<NewRemoteHost></NewRemoteHost><NewExternalPort>9307</NewExternalPort><NewProtocol>TCP</NewProtocol></u:DeletePortMapping>"),
              "the DeletePortMapping body");

        const string ok = "<s:Envelope><s:Body><u:GetExternalIPAddressResponse xmlns:u=\"urn:schemas-upnp-org:service:WANIPConnection:1\">" +
                          "<NewExternalIPAddress>203.0.113.7</NewExternalIPAddress></u:GetExternalIPAddressResponse></s:Body></s:Envelope>";
        Check(UpnpRules.SoapResult(200, ok) == 0 && UpnpRules.SoapValue(ok, "NewExternalIPAddress") == "203.0.113.7" &&
              UpnpRules.SoapValue(ok, "NewInternalClient") == "", "an answer's value");
        Check(UpnpRules.ExternalIpOk("203.0.113.7") && UpnpRules.ExternalIpOk("100.64.0.9") && !UpnpRules.ExternalIpOk("0.0.0.0") &&
              !UpnpRules.ExternalIpOk("") && !UpnpRules.ExternalIpOk("2001:db8::1"), "external addresses");
        Check(UpnpRules.SoapResult(500, Fault(718)) == UpnpRules.ErrConflict && UpnpRules.SoapResult(500, Fault(606)) == UpnpRules.ErrNotAuthorized &&
              UpnpRules.SoapResult(500, Fault(714)) == UpnpRules.ErrNoSuchEntry, "the router's error codes");
        Check(UpnpRules.SoapResult(500, "<html>Internal error</html>") == UpnpRules.NoAnswer && UpnpRules.SoapResult(404, "") == UpnpRules.NoAnswer &&
              UpnpRules.SoapResult(0, "") == UpnpRules.NoAnswer && UpnpRules.SoapResult(500, Fault(0)) == UpnpRules.NoAnswer, "no usable answer");
        Check(UpnpRules.RetryPermanent(725, 120) && UpnpRules.RetryPermanent(402, 120) && UpnpRules.RetryPermanent(501, 120) &&
              !UpnpRules.RetryPermanent(725, 0) && !UpnpRules.RetryPermanent(718, 120) && !UpnpRules.RetryPermanent(606, 120) &&
              !UpnpRules.RetryPermanent(UpnpRules.NoAnswer, 120) && !UpnpRules.RetryPermanent(0, 120), "permanent mappings only");
    }

    private static void Ours()
    {
        const string answer =
            "<s:Envelope><s:Body><u:GetSpecificPortMappingEntryResponse xmlns:u=\"urn:schemas-upnp-org:service:WANIPConnection:1\">" +
            "<NewInternalPort>9307</NewInternalPort><NewInternalClient>192.168.1.20</NewInternalClient><NewEnabled>1</NewEnabled>" +
            "<NewPortMappingDescription>Nightwatch.party.check</NewPortMappingDescription><NewLeaseDuration>118</NewLeaseDuration>" +
            "</u:GetSpecificPortMappingEntryResponse></s:Body></s:Envelope>";
        var entry = UpnpRules.ParseMappingEntry(answer);
        Check(entry is { InternalClient: "192.168.1.20", InternalPort: 9307, Description: "Nightwatch.party.check", LeaseSeconds: 118 }, "a mapping entry");
        Check(UpnpRules.ParseMappingEntry("<a/>") == null, "not an entry");
        // The router rewrote the description (dots for spaces): still the check's own. Another PC, port or program is not.
        Check(UpnpRules.IsOurs(entry!, "192.168.1.20", 9307, UpnpCheck.Description), "ours");
        Check(!UpnpRules.IsOurs(entry!, "192.168.1.21", 9307, UpnpCheck.Description) && !UpnpRules.IsOurs(entry!, "", 9307, UpnpCheck.Description) &&
              !UpnpRules.IsOurs(entry!, "192.168.1.20", 9308, UpnpCheck.Description) &&
              !UpnpRules.IsOurs(entry! with { Description = "Bloodborne.party" }, "192.168.1.20", 9307, UpnpCheck.Description) &&
              !UpnpRules.IsOurs(entry! with { InternalPort = 80 }, "192.168.1.20", 9307, UpnpCheck.Description), "not ours");
        Check(UpnpRules.SameDescription("NIGHTWATCH_PARTY_CHECK", UpnpCheck.Description) && UpnpRules.SameDescription("Nightwatch party", UpnpCheck.Description) &&
              UpnpRules.SameDescription("", "") && !UpnpRules.SameDescription("Night", UpnpCheck.Description) &&
              !UpnpRules.SameDescription("", UpnpCheck.Description) && !UpnpRules.SameDescription("Nightwatch party check 2", UpnpCheck.Description),
              "descriptions as routers store them");

        Check(UpnpRules.SearchOrder("192.168.1.20", "192.168.1.20", ["192.168.1.20", "10.20.0.6"]).SequenceEqual(["192.168.1.20", "10.20.0.6"]),
              "the default route's adapter first, once");
        Check(UpnpRules.SearchOrder("10.20.0.6", "26.1.2.3", ["192.168.1.20", "10.20.0.6"]).SequenceEqual(["10.20.0.6", "26.1.2.3", "192.168.1.20"]),
              "a VPN holds the default route: the LAN adapters are searched as well");
        Check(UpnpRules.SearchOrder("", "127.0.0.1", ["192.168.1.5"]).SequenceEqual(["192.168.1.5"]) &&
              UpnpRules.SearchOrder("", "", []).Count == 0 && UpnpRules.SearchOrder("0.0.0.0", "x", ["bad"]).Count == 0, "no loopback, nothing unusable");
    }

    /// <summary>--upnp-live &lt;port&gt;: against this network's router. Finds it and says from which adapter, maps the test port
    /// by hand and reads it back, removes it, then runs the launcher's check itself (once on a free port, once over a
    /// mapping an earlier check left). A port the router already forwards is not touched. Prints no full public address.</summary>
    internal static async Task<int> Live(int port)
    {
        var failed = 0;
        void Say(bool ok, string what)
        {
            Console.WriteLine($"  {(ok ? "ok  " : "FAIL")} {what}");
            if (!ok) failed++;
        }
        static string Masked(string ip) => ip.Length == 0 ? "none" : ip[..ip.IndexOf('.')] + ".x.x.x";
        string Show(UpnpGateway g) =>
            UpnpCheck.GetMapping(g, port, "UDP") is (0, { } e) ? $"UDP {port} -> {e.InternalClient}:{e.InternalPort} \"{e.Description}\" lease {e.LeaseSeconds} s"
                : $"UDP {port}: error {UpnpCheck.GetMapping(g, port, "UDP").Result}";

        Console.WriteLine("1. search");
        var clock = System.Diagnostics.Stopwatch.StartNew();
        var gateway = UpnpCheck.Discover("", out var search);
        Console.WriteLine($"  searched from: {string.Join(' ', search.Adapters)}");
        Console.WriteLine($"  answered on: {(search.AnsweredOn.Length == 0 ? "none" : search.AnsweredOn)} ({clock.ElapsedMilliseconds} ms)");
        if (gateway == null)
        {
            Console.WriteLine(search.AnsweredOn.Length == 0 ? "  no UPnP router answered" : "  the router gave no usable answer");
            return 1;
        }
        Console.WriteLine($"  description: {search.Location}\n  control: {gateway.Control}\n  service: {gateway.ServiceType}");
        Console.WriteLine($"  this PC towards the router: {gateway.LocalIp}\n  external address: {Masked(gateway.ExternalIp)}");

        Console.WriteLine("2. before\n  " + Show(gateway));
        if (UpnpCheck.GetMapping(gateway, port, "UDP").Result == 0)
        {
            Console.WriteLine($"  port {port} is already forwarded in the router: not touched, pick another port");
            return 1;
        }

        Console.WriteLine("3. map by hand, read back, remove");
        var add = UpnpCheck.AddMapping(gateway, port, "UDP", UpnpCheck.Description, UpnpCheck.LeaseSeconds);
        Console.WriteLine($"  AddPortMapping: {(add == 0 ? "done" : "error " + add)}\n  " + Show(gateway));
        Say(add == 0 && UpnpCheck.GetMapping(gateway, port, "UDP") is (0, { } made) && made.InternalClient == gateway.LocalIp && made.InternalPort == port,
            "reads back as mapped to this PC");
        Say(UpnpCheck.RemoveOurs(gateway, port, "UDP", UpnpCheck.Description), "recognised as the check's own and removed");
        Console.WriteLine("  " + Show(gateway));
        Say(UpnpCheck.GetMapping(gateway, port, "UDP").Result == UpnpRules.ErrNoSuchEntry, "gone (714)");

        Console.WriteLine("4. the check itself");
        var report = await UpnpCheck.RunAsync(port, gateway.LocalIp, TimeSpan.FromSeconds(8));
        Console.WriteLine($"  state {report.State}, external {Masked(report.ExternalIp)}");
        Say(report.State == UpnpState.Mapped && report.Works, "Mapped");
        await UpnpCheck.WaitIdleAsync(TimeSpan.FromSeconds(10));
        Say(UpnpCheck.GetMapping(gateway, port, "UDP").Result == UpnpRules.ErrNoSuchEntry, "nothing left behind");

        Console.WriteLine("5. the check over a mapping an earlier check left");
        Say(UpnpCheck.AddMapping(gateway, port, "UDP", UpnpCheck.Description, UpnpCheck.LeaseSeconds) == 0, "left in the router");
        report = await UpnpCheck.RunAsync(port, gateway.LocalIp, TimeSpan.FromSeconds(8));
        await UpnpCheck.WaitIdleAsync(TimeSpan.FromSeconds(10));
        Say(report.State == UpnpState.Mapped, "Mapped (not AlreadyMapped): state " + report.State);
        Say(UpnpCheck.GetMapping(gateway, port, "UDP").Result == UpnpRules.ErrNoSuchEntry, "nothing left behind");

        UpnpCheck.RemoveOurs(gateway, port, "UDP", UpnpCheck.Description);  // whatever failed above, the test port is not left open
        Console.WriteLine(failed == 0 ? "upnp-live: all passed" : $"upnp-live: {failed} FAILED");
        return failed == 0 ? 0 : 1;
    }
}
