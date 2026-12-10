// SPDX-License-Identifier: GPL-3.0-or-later
// The text side of UPnP port mapping (party/upnp_rules.h): SSDP search and answer, URLs, the HTTP
// exchange, the device description, the SOAP actions and their answers, which mapping is ours.
// ninja -C out/gpu party-upnp-rules-test && out/gpu/party-upnp-rules-test
#include "party/upnp_rules.h"

#include <cstdio>
#include <map>
#include <string>
#include <utility>

using namespace party::upnp;

static int g_fail = 0;
#define CHECK(...)                                                             \
    do {                                                                       \
        if (!(__VA_ARGS__)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); \
            ++g_fail;                                                          \
        }                                                                      \
    } while (0)

static const char* kWanIp1 = "urn:schemas-upnp-org:service:WANIPConnection:1";

// A gateway's description as routers write it: nested devices, the WAN connection service last.
static const char* kDescription1 =
    "<?xml version=\"1.0\"?>\n"
    "<root xmlns=\"urn:schemas-upnp-org:device-1-0\">\n"
    " <specVersion><major>1</major><minor>0</minor></specVersion>\n"
    " <device>\n"
    "  <deviceType>urn:schemas-upnp-org:device:InternetGatewayDevice:1</deviceType>\n"
    "  <friendlyName>Home &amp; Office Router</friendlyName>\n"
    "  <serviceList>\n"
    "   <service><serviceType>urn:schemas-any-com:service:Any:1</serviceType>\n"
    "    <controlURL>/igdupnp/control/any</controlURL></service>\n"
    "  </serviceList>\n"
    "  <deviceList><device>\n"
    "   <deviceType>urn:schemas-upnp-org:device:WANDevice:1</deviceType>\n"
    "   <serviceList><service>\n"
    "    <serviceType>urn:schemas-upnp-org:service:WANCommonInterfaceConfig:1</serviceType>\n"
    "    <controlURL>/igdupnp/control/WANCommonIFC1</controlURL>\n"
    "   </service></serviceList>\n"
    "   <deviceList><device>\n"
    "    <deviceType>urn:schemas-upnp-org:device:WANConnectionDevice:1</deviceType>\n"
    "    <serviceList>\n"
    "     <service>\n"
    "      <serviceType>urn:schemas-upnp-org:service:WANDSLLinkConfig:1</serviceType>\n"
    "      <controlURL>/igdupnp/control/WANDSLLinkC1</controlURL>\n"
    "     </service>\n"
    "     <service>\n"
    "      <serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType>\n"
    "      <serviceId>urn:upnp-org:serviceId:WANIPConn1</serviceId>\n"
    "      <controlURL>/igdupnp/control/WANIPConn1</controlURL>\n"
    "      <eventSubURL>/igdupnp/control/WANIPConn1</eventSubURL>\n"
    "      <SCPDURL>/igdconnSCPD.xml</SCPDURL>\n"
    "     </service>\n"
    "    </serviceList>\n"
    "   </device></deviceList>\n"
    "  </device></deviceList>\n"
    " </device>\n"
    "</root>\n";

// Another shape: a URLBase, both a PPP and an IP service, relative and absolute control URLs.
static const char* kDescription2 =
    "<root><URLBase>http://192.168.1.1:5431/</URLBase><device><deviceList><device><deviceList><device>"
    "<serviceList>"
    "<service><serviceType>urn:schemas-upnp-org:service:WANPPPConnection:1</serviceType>"
    "<controlURL>uuid:0000/WANPPPConnection:1</controlURL></service>"
    "<service><serviceType><![CDATA[urn:schemas-upnp-org:service:WANIPConnection:2]]></serviceType>"
    "<controlURL>http://192.168.1.1:5431/ctl/IPConn?a=1&amp;b=2</controlURL></service>"
    "<service><serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType></service>"
    "</serviceList></device></deviceList></device></deviceList></device></root>";

static void test_ssdp() {
    const std::string m = build_msearch(kSearchTargets[0], 1);
    CHECK(m == "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 1\r\n"
               "ST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n\r\n");

    std::string loc;
    CHECK(parse_ssdp_answer("HTTP/1.1 200 OK\r\nLOCATION: http://192.168.1.1:49000/igddesc.xml\r\n"
                            "SERVER: Router UPnP/1.0\r\nCACHE-CONTROL: max-age=1800\r\nEXT:\r\n"
                            "ST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n"
                            "USN: uuid:0000::urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n\r\n",
                            &loc));
    CHECK(loc == "http://192.168.1.1:49000/igddesc.xml");
    // Header names in any case, no space after the colon, a service as the target.
    CHECK(parse_ssdp_answer("HTTP/1.1 200 OK\r\nst:urn:schemas-upnp-org:service:WANIPConnection:2\r\n"
                            "Location:http://10.0.0.138:80/desc.xml \r\n\r\n",
                            &loc));
    CHECK(loc == "http://10.0.0.138:80/desc.xml");
    // Not ours: a NOTIFY, another device type, a search of someone else, no LOCATION, an error.
    CHECK(!parse_ssdp_answer("NOTIFY * HTTP/1.1\r\nNT: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n"
                             "LOCATION: http://192.168.1.1/d.xml\r\n\r\n", &loc));
    CHECK(!parse_ssdp_answer("HTTP/1.1 200 OK\r\nST: urn:schemas-upnp-org:device:MediaServer:1\r\n"
                             "LOCATION: http://192.168.1.9/d.xml\r\n\r\n", &loc));
    CHECK(!parse_ssdp_answer("M-SEARCH * HTTP/1.1\r\nST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n\r\n",
                             &loc));
    CHECK(!parse_ssdp_answer("HTTP/1.1 200 OK\r\nST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n\r\n",
                             &loc));
    CHECK(!parse_ssdp_answer("HTTP/1.1 404 Not Found\r\nST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n"
                             "LOCATION: http://192.168.1.1/d.xml\r\n\r\n", &loc));
    CHECK(!parse_ssdp_answer("", &loc));
    CHECK(!parse_ssdp_answer("HTTP/1.1 200 OK", &loc));
}

static void test_urls() {
    CHECK(is_lan_ipv4("192.168.1.1") && is_lan_ipv4("10.0.0.138") && is_lan_ipv4("172.16.0.1") &&
          is_lan_ipv4("172.31.255.254") && is_lan_ipv4("169.254.1.1"));
    CHECK(!is_lan_ipv4("172.32.0.1") && !is_lan_ipv4("8.8.8.8") && !is_lan_ipv4("26.1.2.3") &&
          !is_lan_ipv4("100.64.0.1") && !is_lan_ipv4("127.0.0.1") && !is_lan_ipv4("192.168.1") &&
          !is_lan_ipv4("192.168.1.256") && !is_lan_ipv4("192.168.1.1.1") && !is_lan_ipv4("192.168.1.1 ") &&
          !is_lan_ipv4("") && !is_lan_ipv4("router.local"));

    Url u;
    CHECK(parse_url("http://192.168.1.1:49000/igddesc.xml", &u) && u.host == "192.168.1.1" && u.port == 49000 &&
          u.path == "/igddesc.xml");
    CHECK(parse_url("HTTP://10.0.0.1", &u) && u.host == "10.0.0.1" && u.port == 80 && u.path == "/");
    CHECK(parse_url(" http://192.168.1.1:5431/a/b?c=d\r\n", &u) && u.port == 5431 && u.path == "/a/b?c=d");
    // Only plain http to an address on the LAN: no names, no public hosts, no other scheme.
    CHECK(!parse_url("https://192.168.1.1/d.xml", &u));
    CHECK(!parse_url("http://router.example/d.xml", &u));
    CHECK(!parse_url("http://203.0.113.7:80/d.xml", &u));
    CHECK(!parse_url("http://user@192.168.1.1/d.xml", &u));
    CHECK(!parse_url("http://192.168.1.1:0/d.xml", &u));
    CHECK(!parse_url("http://192.168.1.1:70000/d.xml", &u));
    CHECK(!parse_url("http://192.168.1.1:/d.xml", &u));
    CHECK(!parse_url("http://192.168.1.1/a b", &u));
    CHECK(!parse_url("http://192.168.1.1/a\r\nHost: x", &u));
    CHECK(!parse_url("", &u));

    const Url base{"192.168.1.1", 5431, "/dyn/desc.xml?x=1/2"};
    CHECK(join_url(base, "/ctl/IPConn", &u) && (u == Url{"192.168.1.1", 5431, "/ctl/IPConn"}));
    CHECK(join_url(base, "ctl/IPConn", &u) && (u == Url{"192.168.1.1", 5431, "/dyn/ctl/IPConn"}));
    CHECK(join_url(Url{"192.168.1.1", 80, "/"}, "ctl", &u) && u.path == "/ctl");
    CHECK(join_url(base, "http://192.168.1.1:49152/ctl", &u) && (u == Url{"192.168.1.1", 49152, "/ctl"}));
    // A control URL on another host is refused, and so is anything that is not http.
    CHECK(!join_url(base, "http://192.168.1.2/ctl", &u));
    CHECK(!join_url(base, "http://203.0.113.7/ctl", &u));
    CHECK(!join_url(base, "https://192.168.1.1/ctl", &u));
    CHECK(!join_url(base, "", &u));
    CHECK(!join_url(base, "/ctl x", &u));
}

static void test_http() {
    const Url u{"192.168.1.1", 49000, "/igddesc.xml"};
    CHECK(build_get(u).rfind("GET /igddesc.xml HTTP/1.1\r\nHost: 192.168.1.1:49000\r\n", 0) == 0);
    CHECK(build_get(u).find("Connection: close\r\n\r\n") != std::string::npos);

    const std::string post = build_soap(Url{"192.168.1.1", 49000, "/igdupnp/control/WANIPConn1"}, kWanIp1,
                                        "AddPortMapping", add_mapping_args(9307, "UDP", "192.168.1.20", "A <b> & c", 3600));
    CHECK(post.rfind("POST /igdupnp/control/WANIPConn1 HTTP/1.1\r\nHost: 192.168.1.1:49000\r\n", 0) == 0);
    CHECK(post.find("SOAPAction: \"urn:schemas-upnp-org:service:WANIPConnection:1#AddPortMapping\"\r\n") !=
          std::string::npos);
    CHECK(post.find("Content-Type: text/xml; charset=\"utf-8\"\r\n") != std::string::npos);
    const std::size_t body_at = post.find("\r\n\r\n") + 4;
    CHECK(post.find("Content-Length: " + std::to_string(post.size() - body_at) + "\r\n") != std::string::npos);
    const std::string body = post.substr(body_at);
    CHECK(body.find("<u:AddPortMapping xmlns:u=\"urn:schemas-upnp-org:service:WANIPConnection:1\">"
                    "<NewRemoteHost></NewRemoteHost><NewExternalPort>9307</NewExternalPort>"
                    "<NewProtocol>UDP</NewProtocol><NewInternalPort>9307</NewInternalPort>"
                    "<NewInternalClient>192.168.1.20</NewInternalClient><NewEnabled>1</NewEnabled>"
                    "<NewPortMappingDescription>A &lt;b&gt; &amp; c</NewPortMappingDescription>"
                    "<NewLeaseDuration>3600</NewLeaseDuration></u:AddPortMapping>") != std::string::npos);
    // What we send reads back as what we meant.
    CHECK(soap_value(body, "NewPortMappingDescription") == "A <b> & c");
    CHECK(soap_value(body, "NewExternalPort") == "9307" && soap_value(body, "NewRemoteHost").empty());
    const std::string del = build_soap(u, kWanIp1, "DeletePortMapping", port_args(9307, "TCP"));
    CHECK(del.find("<u:DeletePortMapping xmlns:u=\"urn:schemas-upnp-org:service:WANIPConnection:1\">"
                   "<NewRemoteHost></NewRemoteHost><NewExternalPort>9307</NewExternalPort>"
                   "<NewProtocol>TCP</NewProtocol></u:DeletePortMapping>") != std::string::npos);

    HttpResponse r;
    // Content-Length: complete once the body is there, however the bytes arrive.
    const std::string full = "HTTP/1.1 200 OK\r\nContent-Type: text/xml\r\ncontent-length: 5\r\n\r\nhello";
    for (std::size_t n = 0; n < full.size(); ++n)
        CHECK(parse_http_response(std::string_view(full).substr(0, n), false, &r) == HttpParse::Incomplete);
    CHECK(parse_http_response(full, false, &r) == HttpParse::Complete && r.status == 200 && r.body == "hello");
    CHECK(parse_http_response(std::string_view(full).substr(0, full.size() - 1), true, &r) == HttpParse::Bad);
    // Chunked, with a chunk extension.
    const std::string chunked = "HTTP/1.1 500 Internal Server Error\r\nTransfer-Encoding: chunked\r\n\r\n"
                                "4\r\nWiki\r\n6;x=y\r\npedia \r\nA\r\nin chunks.\r\n0\r\n\r\n";
    for (std::size_t n = 0; n + 5 < chunked.size(); ++n)
        CHECK(parse_http_response(std::string_view(chunked).substr(0, n), false, &r) == HttpParse::Incomplete);
    CHECK(parse_http_response(chunked, false, &r) == HttpParse::Complete && r.status == 500 &&
          r.body == "Wikipedia in chunks.");
    CHECK(parse_http_response("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n", false, &r) ==
          HttpParse::Bad);
    // No length: the body ends when the router closes.
    const std::string open = "HTTP/1.0 200 OK\r\nServer: x\r\n\r\n<root/>";
    CHECK(parse_http_response(open, false, &r) == HttpParse::Incomplete);
    CHECK(parse_http_response(open, true, &r) == HttpParse::Complete && r.body == "<root/>");
    CHECK(parse_http_response("HTTP/1.1 204 No Content\r\n\r\n", true, &r) == HttpParse::Complete && r.status == 204 &&
          r.body.empty());
    CHECK(parse_http_response("garbage\r\n\r\n", false, &r) == HttpParse::Bad);
    CHECK(parse_http_response("HTTP/1.1 200 OK\r\nContent-Length: x\r\n\r\n", false, &r) == HttpParse::Bad);
    CHECK(parse_http_response("HTTP/1.1 200", true, &r) == HttpParse::Bad);
    CHECK(parse_http_response("", false, &r) == HttpParse::Incomplete);
}

static void test_xml_and_description() {
    std::size_t pos = 0;
    std::string_view inner;
    const std::string_view xml = "<a><!-- <b>no</b> --><x:b at=\"1\"> one </x:b><b/><bb>no</bb><b>two</b ></a>";
    CHECK(xml_next(xml, "b", &pos, &inner) && xml_text(inner) == "one");
    CHECK(xml_next(xml, "b", &pos, &inner) && inner.empty());
    CHECK(xml_next(xml, "b", &pos, &inner) && xml_text(inner) == "two");
    CHECK(!xml_next(xml, "b", &pos, &inner) && pos == xml.size());
    pos = 0;
    CHECK(!xml_next("<b>never closed", "b", &pos, &inner));
    pos = 0;
    CHECK(!xml_next("<b", "b", &pos, &inner));
    CHECK(xml_text(" a &amp; b &lt;c&gt; &quot;d&quot; &apos;e&apos; &unknown; ") == "a & b <c> \"d\" 'e' &unknown;");
    CHECK(xml_text("<![CDATA[a & <b>]]>") == "a & <b>");
    CHECK(xml_escape("a & <b> \"c\" 'd'") == "a &amp; &lt;b&gt; &quot;c&quot; &apos;d&apos;");

    std::string base;
    std::vector<Service> s = parse_description(kDescription1, &base);
    CHECK(base.empty() && s.size() == 1);
    Url control;
    const Url location{"192.168.1.1", 49000, "/igddesc.xml"};
    CHECK(s.size() == 1 && s[0].type == kWanIp1 && control_url(location, base, s[0], &control) &&
          (control == Url{"192.168.1.1", 49000, "/igdupnp/control/WANIPConn1"}));

    s = parse_description(kDescription2, &base);
    CHECK(base == "http://192.168.1.1:5431/" && s.size() == 2);  // the service without a control URL is left out
    const Url location2{"192.168.1.1", 1900, "/gatedesc.xml"};
    CHECK(s.size() == 2 && s[0].type == "urn:schemas-upnp-org:service:WANPPPConnection:1" &&
          control_url(location2, base, s[0], &control) &&
          (control == Url{"192.168.1.1", 5431, "/uuid:0000/WANPPPConnection:1"}));
    CHECK(s.size() == 2 && s[1].type == "urn:schemas-upnp-org:service:WANIPConnection:2" &&
          control_url(location2, base, s[1], &control) && (control == Url{"192.168.1.1", 5431, "/ctl/IPConn?a=1&b=2"}));
    // A URLBase that names another host (or nothing usable) is ignored: the location counts.
    CHECK(s.size() == 2 && control_url(location2, "http://192.168.1.77:5431/", s[0], &control) &&
          (control == Url{"192.168.1.1", 1900, "/uuid:0000/WANPPPConnection:1"}));
    CHECK(s.size() == 2 && control_url(location2, "http://0.0.0.0/", s[0], &control) && control.port == 1900);

    CHECK(parse_description("", &base).empty() && base.empty());
    CHECK(parse_description("<root><service><serviceType>", nullptr).empty());
}

static void test_soap_answers() {
    const std::string ok = "<?xml version=\"1.0\"?><s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\">"
                           "<s:Body><u:GetExternalIPAddressResponse xmlns:u=\"urn:schemas-upnp-org:service:WANIPConnection:1\">"
                           "<NewExternalIPAddress>203.0.113.7</NewExternalIPAddress>"
                           "</u:GetExternalIPAddressResponse></s:Body></s:Envelope>";
    CHECK(soap_result({200, ok}) == 0 && soap_value(ok, "NewExternalIPAddress") == "203.0.113.7");
    CHECK(soap_value(ok, "NewInternalClient").empty());
    CHECK(external_ip_ok("203.0.113.7") && external_ip_ok("100.64.0.9") && !external_ip_ok("0.0.0.0") &&
          !external_ip_ok("") && !external_ip_ok("2001:db8::1"));

    auto fault = [](int code, const char* text) {
        return std::string("<s:Envelope><s:Body><s:Fault><faultcode>s:Client</faultcode><faultstring>UPnPError"
                           "</faultstring><detail><UPnPError xmlns=\"urn:schemas-upnp-org:control-1-0\"><errorCode>") +
               std::to_string(code) + "</errorCode><errorDescription>" + text +
               "</errorDescription></UPnPError></detail></s:Fault></s:Body></s:Envelope>";
    };
    CHECK(soap_result({500, fault(718, "ConflictInMappingEntry")}) == kErrConflict);
    CHECK(soap_result({500, fault(606, "Action Not Authorized")}) == kErrNotAuthorized);
    CHECK(soap_result({500, fault(714, "NoSuchEntryInArray")}) == kErrNoSuchEntry);
    CHECK(soap_result({500, "<html>Internal error</html>"}) == kNoAnswer);
    CHECK(soap_result({404, ""}) == kNoAnswer && soap_result({0, ""}) == kNoAnswer);
    CHECK(soap_result({500, fault(0, "x")}) == kNoAnswer);

    const std::string entry =
        "<s:Envelope><s:Body><u:GetSpecificPortMappingEntryResponse xmlns:u=\"urn:schemas-upnp-org:service:WANIPConnection:1\">"
        "<NewInternalPort>9307</NewInternalPort><NewInternalClient>192.168.1.20</NewInternalClient>"
        "<NewEnabled>1</NewEnabled><NewPortMappingDescription>Bloodborne party</NewPortMappingDescription>"
        "<NewLeaseDuration>3581</NewLeaseDuration></u:GetSpecificPortMappingEntryResponse></s:Body></s:Envelope>";
    MappingEntry e;
    CHECK(parse_mapping_entry(entry, &e) && e.internal_client == "192.168.1.20" && e.internal_port == 9307 &&
          e.enabled && e.description == "Bloodborne party" && e.lease_seconds == 3581);
    CHECK(!parse_mapping_entry(ok, &e));

    // Ours: this PC, the same port, our description. Nothing else is ever removed.
    CHECK(mapping_is_ours(e, "192.168.1.20", 9307));
    CHECK(!mapping_is_ours(e, "192.168.1.21", 9307));  // another PC playing the same game
    CHECK(!mapping_is_ours(e, "", 9307));
    CHECK(!mapping_is_ours(e, "192.168.1.20", 9308));
    MappingEntry other = e;
    other.description = "Some other program";
    CHECK(!mapping_is_ours(other, "192.168.1.20", 9307));
    CHECK(mapping_is_ours(other, "192.168.1.20", 9307, "Some other program"));
    other = e;
    other.internal_port = 80;
    CHECK(!mapping_is_ours(other, "192.168.1.20", 9307));
    // The router's copy of the description: rewritten or cut short, still ours; anything else is not.
    CHECK(same_description("Bloodborne party", kDescription) && same_description("Bloodborne.party", kDescription) &&
          same_description("BLOODBORNE_PARTY", kDescription) && same_description("Bloodborne", kDescription) &&
          same_description("", ""));
    CHECK(!same_description("Blood", kDescription) && !same_description("", kDescription) &&
          !same_description("Bloodborne party 2", kDescription) && !same_description("Another party", kDescription) &&
          !same_description("..", kDescription));
    other = e;
    other.description = "Bloodborne.party";
    CHECK(mapping_is_ours(other, "192.168.1.20", 9307) && !mapping_is_ours(other, "192.168.1.21", 9307));
}

static void test_outcome() {
    CHECK(add_failure(kErrConflict) == Outcome::Conflict && add_failure(kErrConflictOtherMechanism) == Outcome::Conflict);
    CHECK(add_failure(kErrNotAuthorized) == Outcome::Refused && add_failure(kErrActionFailed) == Outcome::Refused &&
          add_failure(799) == Outcome::Refused);
    CHECK(add_failure(kNoAnswer) == Outcome::NoAnswer);
    // A router that takes only permanent mappings is asked once more without a lease.
    CHECK(retry_permanent(kErrOnlyPermanentLeases, kLeaseSeconds) && retry_permanent(kErrInvalidArgs, kLeaseSeconds) &&
          retry_permanent(kErrActionFailed, kLeaseSeconds));
    CHECK(!retry_permanent(kErrOnlyPermanentLeases, 0) && !retry_permanent(kErrConflict, kLeaseSeconds) &&
          !retry_permanent(kErrNotAuthorized, kLeaseSeconds) && !retry_permanent(kNoAnswer, kLeaseSeconds) &&
          !retry_permanent(0, kLeaseSeconds));
    CHECK(kRenewSeconds * 2 < kLeaseSeconds);
    CHECK(error_text(606) == "error 606: not allowed for this device" && error_text(733) == "error 733" &&
          error_text(kNoAnswer) == "no answer");
    CHECK(std::string(outcome_name(Outcome::Mapped)) == "mapped" && std::string(outcome_name(Outcome::NoRouter)) == "no-router");

    // The default route's adapter first, then the game's address, then the other LAN adapters.
    using V = std::vector<std::string>;
    CHECK(search_order("192.168.1.20", "192.168.1.20", {"192.168.1.20", "10.8.0.6"}) ==
          (V{"192.168.1.20", "10.8.0.6"}));
    CHECK(search_order("10.8.0.6", "26.1.2.3", {"192.168.1.20", "10.8.0.6"}) == (V{"10.8.0.6", "26.1.2.3", "192.168.1.20"}));
    CHECK(search_order("", "127.0.0.1", {"192.168.1.5"}) == (V{"192.168.1.5"}));
    CHECK(search_order("", "", {}).empty() && search_order("0.0.0.0", "x", {"bad"}).empty());
}

// A router's port mapping table with the habits real ones have.
struct TableRouter final : Router {
    std::map<std::pair<std::uint16_t, std::string>, MappingEntry> table;
    bool dots = false;            // stores the description with dots for spaces
    bool permanent_only = false;  // 725 for a mapping with a lease
    bool dead = false;            // answers nothing
    bool keeps = false;           // refuses to remove
    int add_error = 0;            // every add fails with this
    int tcp_add_error = 0;        // only TCP adds fail with this
    int adds = 0, removes = 0;

    int get(std::uint16_t port, const char* protocol, MappingEntry* out) override {
        if (dead) return kNoAnswer;
        const auto it = table.find({port, protocol});
        if (it == table.end()) return kErrNoSuchEntry;
        *out = it->second;
        return 0;
    }
    int add(std::uint16_t port, const char* protocol, const std::string& client, const std::string& description,
            std::uint32_t lease_seconds) override {
        ++adds;
        if (dead) return kNoAnswer;
        if (add_error) return add_error;
        if (tcp_add_error && std::string(protocol) == "TCP") return tcp_add_error;
        if (permanent_only && lease_seconds != 0) return kErrOnlyPermanentLeases;
        const auto it = table.find({port, protocol});
        if (it != table.end() && it->second.internal_client != client) return kErrConflict;
        MappingEntry e;
        e.internal_client = client;
        e.internal_port = port;
        e.description = description;
        if (dots)
            for (char& c : e.description)
                if (c == ' ') c = '.';
        e.enabled = true;
        e.lease_seconds = lease_seconds;
        table[{port, protocol}] = e;
        return 0;
    }
    int remove(std::uint16_t port, const char* protocol) override {
        ++removes;
        if (dead) return kNoAnswer;
        if (keeps) return kErrActionFailed;
        return table.erase({port, protocol}) ? 0 : kErrNoSuchEntry;
    }
    void put(std::uint16_t port, const char* protocol, const char* client, const char* description) {
        MappingEntry e;
        e.internal_client = client;
        e.internal_port = port;
        e.description = description;
        e.enabled = true;
        table[{port, protocol}] = e;
    }
};

static void test_mapping_steps() {
    const std::string me = "192.168.1.20";
    // A router that takes it: both protocols, with a lease, gone again after unmap().
    {
        TableRouter r;
        Mapped m;
        const MapResult res = map_port(r, 9307, me, &m);
        CHECK(res.outcome == Outcome::Mapped && res.error == 0 && m.made[0] && m.made[1] && m.lease_seconds == kLeaseSeconds);
        CHECK(r.table.size() == 2 && r.table[{9307, "UDP"}].internal_client == me &&
              r.table[{9307, "TCP"}].lease_seconds == kLeaseSeconds && r.table[{9307, "TCP"}].description == kDescription);
        CHECK(result_text(res, 9307, me, "203.0.113.7") ==
              "UPnP: mapped UDP+TCP port 9307 to 192.168.1.20 (external 203.0.113.7)");
        CHECK(result_text(res, 9307, me, "") == "UPnP: mapped UDP+TCP port 9307 to 192.168.1.20");
        const int adds = r.adds;
        renew(r, 9307, me, m);
        CHECK(r.adds == adds + 2 && r.table.size() == 2);
        unmap(r, 9307, me, &m);
        CHECK(r.table.empty() && !m.made[0] && !m.made[1]);
        unmap(r, 9307, me, &m);  // a second time asks nothing
        CHECK(r.removes == 2);
    }
    // The router rewrites the description: still removed, in this session and as a leftover of an earlier one.
    {
        TableRouter r;
        r.dots = true;
        Mapped m;
        CHECK(map_port(r, 9307, me, &m).outcome == Outcome::Mapped && m.stored[0] == "Bloodborne.party");
        unmap(r, 9307, me, &m);
        CHECK(r.table.empty());
        CHECK(map_port(r, 9307, me, &m).outcome == Outcome::Mapped);  // a session that never got to unmap()
        CHECK(remove_leftover(r, 9307, me) == 2 && r.table.empty());
        CHECK(remove_leftover(r, 9307, me) == 0);
    }
    // Permanent mappings only (725): asked again without a lease, nothing to renew.
    {
        TableRouter r;
        r.permanent_only = true;
        Mapped m;
        CHECK(map_port(r, 9307, me, &m).outcome == Outcome::Mapped && m.lease_seconds == 0 && r.table.size() == 2 &&
              r.table[{9307, "UDP"}].lease_seconds == 0 && r.adds == 3);  // UDP twice, TCP at once without a lease
        unmap(r, 9307, me, &m);
        CHECK(r.table.empty());
    }
    // The port is another device's: reported with its address, nothing added, nothing removed.
    {
        TableRouter r;
        r.put(9307, "UDP", "192.168.1.33", kDescription);  // even with our description: another PC's game
        Mapped m;
        const MapResult res = map_port(r, 9307, me, &m);
        CHECK(res.outcome == Outcome::Conflict && res.other == "192.168.1.33" && r.adds == 0 && r.removes == 0 &&
              r.table.size() == 1 && !m.made[0] && !m.made[1]);
        CHECK(result_text(res, 9307, me, "") == "the router already forwards port 9307 to another device (192.168.1.33)");
        CHECK(remove_leftover(r, 9307, me) == 0 && r.table.size() == 1);
    }
    // TCP is another device's while UDP was free: the UDP mapping just made is taken back.
    {
        TableRouter r;
        r.put(9307, "TCP", "192.168.1.33", "web server");
        Mapped m;
        const MapResult res = map_port(r, 9307, me, &m);
        CHECK(res.outcome == Outcome::Conflict && r.table.size() == 1 && r.table.count({9307, "TCP"}) == 1 &&
              r.table[{9307, "TCP"}].internal_client == "192.168.1.33");
    }
    // The router says 718 itself (its table does not show the other mapping).
    {
        TableRouter r;
        r.tcp_add_error = kErrConflict;
        Mapped m;
        const MapResult res = map_port(r, 9307, me, &m);
        CHECK(res.outcome == Outcome::Conflict && res.error == kErrConflict && res.other.empty() && r.table.empty());
        CHECK(result_text(res, 9307, me, "") == "the router already forwards port 9307 to another device");
    }
    // The router refuses (UPnP changes not allowed for this device).
    {
        TableRouter r;
        r.add_error = kErrNotAuthorized;
        Mapped m;
        const MapResult res = map_port(r, 9307, me, &m);
        CHECK(res.outcome == Outcome::Refused && res.error == kErrNotAuthorized && r.table.empty() && r.adds == 1);
        CHECK(result_text(res, 9307, me, "") == "the router refused the UPnP mapping (error 606: not allowed for this device)");
    }
    // The router stops answering.
    {
        TableRouter r;
        r.dead = true;
        Mapped m;
        const MapResult res = map_port(r, 9307, me, &m);
        CHECK(res.outcome == Outcome::NoAnswer && !m.made[0]);
        CHECK(result_text(res, 9307, me, "") == "the UPnP router did not answer the mapping request");
        CHECK(remove_leftover(r, 9307, me) == 0);
    }
    // A mapping to this PC under another name (a check tool, an older run) is replaced.
    {
        TableRouter r;
        r.put(9307, "UDP", me.c_str(), "Some check");
        Mapped m;
        CHECK(map_port(r, 9307, me, &m).outcome == Outcome::Mapped && r.table[{9307, "UDP"}].description == kDescription);
    }
    // After the mapping changed hands (the router gave the port to another device), unmap() leaves it.
    {
        TableRouter r;
        Mapped m;
        CHECK(map_port(r, 9307, me, &m).outcome == Outcome::Mapped);
        r.put(9307, "UDP", "192.168.1.33", kDescription);
        r.put(9307, "TCP", me.c_str(), "Another program");
        unmap(r, 9307, me, &m);
        CHECK(r.table.size() == 2 && r.removes == 0);
    }
    // Leftovers: only ours by address, port and description; a router that keeps it is reported.
    {
        TableRouter r;
        r.put(9307, "UDP", me.c_str(), kDescription);
        r.put(9307, "TCP", me.c_str(), "Another program");
        r.put(9308, "UDP", me.c_str(), kDescription);
        CHECK(remove_leftover(r, 9307, me) == 1 && r.table.size() == 2 && r.table.count({9307, "TCP"}) == 1 &&
              r.table.count({9308, "UDP"}) == 1);
        r.put(9307, "UDP", me.c_str(), kDescription);
        r.keeps = true;
        CHECK(remove_leftover(r, 9307, me) == -1);
    }
    MapResult none;
    none.outcome = Outcome::NoRouter;
    CHECK(result_text(none, 9307, "", "") == "no UPnP router found (or UPnP disabled on it)");
}

int main() {
    test_mapping_steps();
    test_ssdp();
    test_urls();
    test_http();
    test_xml_and_description();
    test_soap_answers();
    test_outcome();
    if (g_fail) {
        std::printf("party-upnp-rules-test: %d FAILED\n", g_fail);
        return 1;
    }
    std::printf("party-upnp-rules-test: all passed\n");
    return 0;
}
