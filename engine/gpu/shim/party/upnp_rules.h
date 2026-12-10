// SPDX-License-Identifier: GPL-3.0-or-later
// The text side of UPnP port mapping (no sockets, no threads; unit-tested by party-upnp-rules-test):
//  - SSDP: the M-SEARCH request for an Internet Gateway Device and the answer's LOCATION;
//  - URLs: http://a.b.c.d[:port]/path only (a router on the LAN), joined with the description's
//    URLBase / controlURL;
//  - HTTP: the GET and SOAP POST requests and the response (Content-Length, chunked, to the close);
//  - the device description: the control URL of WANIPConnection:1 / :2 or WANPPPConnection:1;
//  - SOAP: AddPortMapping, DeletePortMapping, GetSpecificPortMappingEntry, GetExternalIPAddress
//    and their answers, with the router's error code (718 conflict, 725 permanent leases only...);
//  - which mapping is ours (our description and this PC as the internal client): only such a
//    mapping is ever removed.
// upnp_win.cpp does the sockets around this.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace party::upnp {

// ---- SSDP ------------------------------------------------------------------------------------

inline constexpr const char* kSsdpAddress = "239.255.255.250";
inline constexpr std::uint16_t kSsdpPort = 1900;

// What a search asks for: the gateway device or one of its WAN connection services. A router
// answers each target it has; every answer carries the same kind of LOCATION.
inline constexpr const char* kSearchTargets[] = {
    "urn:schemas-upnp-org:device:InternetGatewayDevice:1",
    "urn:schemas-upnp-org:device:InternetGatewayDevice:2",
    "urn:schemas-upnp-org:service:WANIPConnection:1",
    "urn:schemas-upnp-org:service:WANIPConnection:2",
    "urn:schemas-upnp-org:service:WANPPPConnection:1",
};

// One M-SEARCH datagram for `target`; the router answers within `mx` seconds.
std::string build_msearch(std::string_view target, int mx);

// An answer to our search: "HTTP/1.1 200 OK" with one of kSearchTargets as ST and a LOCATION.
// False for anything else (NOTIFY, another device type, no LOCATION).
bool parse_ssdp_answer(std::string_view datagram, std::string* location);

// ---- URLs ------------------------------------------------------------------------------------

struct Url {
    std::string host;  // dotted IPv4
    std::uint16_t port = 80;
    std::string path = "/";  // with the query, never empty
    bool operator==(const Url& o) const { return host == o.host && port == o.port && path == o.path; }
};

// 10/8, 172.16/12, 192.168/16 or 169.254/16: where a home router's LAN side lives.
bool is_lan_ipv4(std::string_view dotted);

// "http://a.b.c.d[:port][/path]" with a LAN address (is_lan_ipv4): a description or control URL is
// only ever fetched from the local network, whatever an answer claims.
bool parse_url(std::string_view text, Url* out);

// `ref` (a controlURL: absolute URL, absolute path or relative path) against `base`. An absolute
// URL must name the base's host (another host is refused).
bool join_url(const Url& base, std::string_view ref, Url* out);

// ---- HTTP ------------------------------------------------------------------------------------

std::string build_get(const Url& url);

using SoapArgs = std::vector<std::pair<std::string, std::string>>;
// The POST of one SOAP action of `service_type` to its control URL.
std::string build_soap(const Url& control, std::string_view service_type, std::string_view action,
                       const SoapArgs& args);

struct HttpResponse {
    int status = 0;
    std::string body;
};
enum class HttpParse { Incomplete, Complete, Bad };
// `raw`: everything received so far; `closed`: the router closed the connection (ends a body
// without a length). Complete fills *out.
HttpParse parse_http_response(std::string_view raw, bool closed, HttpResponse* out);

// ---- XML (just enough for a description and a SOAP answer) -------------------------------------

// The content of the next element called `name` (a namespace prefix is ignored) at or after
// *pos; *pos moves past it. Elements of the same name do not nest in what we read.
bool xml_next(std::string_view xml, std::string_view name, std::size_t* pos, std::string_view* inner);
// An element's text: trimmed, CDATA unwrapped, the five XML entities decoded.
std::string xml_text(std::string_view inner);
// Text for a SOAP argument: & < > " ' escaped.
std::string xml_escape(std::string_view text);

// ---- The device description --------------------------------------------------------------------

struct Service {
    std::string type;         // "urn:schemas-upnp-org:service:WANIPConnection:1"
    std::string control_url;  // as written: absolute or relative
};
// The WAN connection services (WANIPConnection:1 / :2, WANPPPConnection:1) in document order and
// the URLBase ("" when the description has none).
std::vector<Service> parse_description(std::string_view xml, std::string* url_base);

// The control URL of `service` in a description fetched from `location`: joined with the URLBase
// when that names the same host, else with the location.
bool control_url(const Url& location, std::string_view url_base, const Service& service, Url* out);

// ---- SOAP actions and answers ------------------------------------------------------------------

inline constexpr int kErrInvalidArgs = 402;
inline constexpr int kErrActionFailed = 501;
inline constexpr int kErrNotAuthorized = 606;
inline constexpr int kErrNoSuchEntry = 714;
inline constexpr int kErrConflict = 718;
inline constexpr int kErrOnlyPermanentLeases = 725;
inline constexpr int kErrConflictOtherMechanism = 729;

SoapArgs add_mapping_args(std::uint16_t port, std::string_view protocol, std::string_view internal_client,
                          std::string_view description, std::uint32_t lease_seconds);
SoapArgs port_args(std::uint16_t port, std::string_view protocol);  // Delete / GetSpecific

// A SOAP answer's verdict: 0 = done (HTTP 200), the router's UPnP error code from a fault, or
// kNoAnswer for anything else (no / broken response, a fault without a code).
inline constexpr int kNoAnswer = -1;
int soap_result(const HttpResponse& response);
// An out argument of the answer ("NewExternalIPAddress"); "" when missing.
std::string soap_value(std::string_view body, std::string_view name);

struct MappingEntry {
    std::string internal_client;
    std::uint16_t internal_port = 0;
    std::string description;
    bool enabled = false;
    std::uint32_t lease_seconds = 0;  // 0 = permanent
};
bool parse_mapping_entry(std::string_view body, MappingEntry* out);

// The description of the game's mappings in the router.
inline constexpr const char* kDescription = "Bloodborne party";
// Finite, renewed while the game runs: a crash leaves the port open for an hour at most. Routers
// that only take permanent mappings (error 725) get one, removed on exit or by the next start.
inline constexpr std::uint32_t kLeaseSeconds = 3600;
inline constexpr std::uint32_t kRenewSeconds = 1200;

// Whether `stored`, a router's copy of a mapping's description, is `ours`. Routers rewrite it (one
// turns the space into a dot) or cut it short, so only letters and digits count, in any case, and
// the stored text may end early once it has 8 of them.
bool same_description(std::string_view stored, std::string_view ours);

// Ours: mapped to this PC (`local_ip`) on the same port under `description`. Only such a mapping
// is ever deleted.
bool mapping_is_ours(const MappingEntry& entry, std::string_view local_ip, std::uint16_t port,
                     std::string_view description = kDescription);

// A usable external address from GetExternalIPAddress: dotted IPv4, not 0.0.0.0.
bool external_ip_ok(std::string_view dotted);

// The local addresses a search goes out from, best first: the default route's adapter (where the
// router is, whatever VPN adapters exist), the address the game uses, then every other up adapter
// with a LAN address (`lan_ips`; a VPN that took the default route). No loopback, no duplicates.
std::vector<std::string> search_order(std::string_view default_route_ip, std::string_view game_ip,
                                      const std::vector<std::string>& lan_ips);

// ---- The outcome ---------------------------------------------------------------------------------

enum class Outcome : std::uint8_t {
    Pending,   // still trying
    Disabled,  // switched off
    NoAddress, // this PC has no local IPv4 address
    NoRouter,  // no gateway answered the search on any adapter
    NoAnswer,  // a gateway answered the search, but not the description / mapping requests
    Refused,   // the router said no (UPnP off for this device, not authorized, any other error)
    Conflict,  // the port is already mapped to another device (718, or seen in the router's table)
    Mapped,    // both mappings are in place
};
const char* outcome_name(Outcome o);

// ---- The mapping steps ---------------------------------------------------------------------------

inline constexpr const char* kProtocols[2] = {"UDP", "TCP"};

// The router as the steps below see it (upnp_win.cpp: SOAP to the gateway; the tests: a table).
// Each call returns 0, the router's UPnP error code or kNoAnswer.
struct Router {
    virtual ~Router() = default;
    virtual int get(std::uint16_t port, const char* protocol, MappingEntry* out) = 0;
    virtual int add(std::uint16_t port, const char* protocol, const std::string& client,
                    const std::string& description, std::uint32_t lease_seconds) = 0;
    virtual int remove(std::uint16_t port, const char* protocol) = 0;
};

// What map_port() made, kept for renew() and unmap().
struct Mapped {
    bool made[2] = {false, false};                // per kProtocols
    std::string stored[2];                        // the description as the router stores it
    std::uint32_t lease_seconds = kLeaseSeconds;  // 0: the router took only a permanent mapping
};

struct MapResult {
    Outcome outcome = Outcome::Pending;  // Mapped, Conflict, Refused or NoAnswer
    int error = 0;                       // the router's error code when it said no
    std::string other;                   // Conflict: the device the port is forwarded to, when known
};

// Maps UDP and TCP of `port` to `local_ip`, both or neither. A port the router forwards to
// another device is a Conflict and stays as it is; a mapping to this PC is replaced. A router
// that refuses a lease is asked again for a permanent mapping.
MapResult map_port(Router& router, std::uint16_t port, const std::string& local_ip, Mapped* out);
// Asks again for the same mappings, so their lease starts anew.
void renew(Router& router, std::uint16_t port, const std::string& local_ip, const Mapped& mapped);
// Removes what map_port() made, each only while the router still shows it as ours.
void unmap(Router& router, std::uint16_t port, const std::string& local_ip, Mapped* mapped);
// Removes a mapping of `port` an earlier session left (ours by description and address). Returns
// how many were removed, or -1 when the router kept one.
int remove_leftover(Router& router, std::uint16_t port, const std::string& local_ip);

// The one line that says how it went, for the log (the caller adds its port-forward hint to a
// failure): "UPnP: mapped UDP+TCP port 9307 to 192.168.1.20 (external 203.0.113.7)",
// "no UPnP router found (or UPnP disabled on it)",
// "the UPnP router did not answer the mapping request",
// "the router refused the UPnP mapping (error 606: not allowed for this device)",
// "the router already forwards port 9307 to another device (192.168.1.33)".
std::string result_text(const MapResult& result, std::uint16_t port, const std::string& local_ip,
                        const std::string& external_ip);

// What a failed AddPortMapping means: Conflict for 718 / 729, NoAnswer for kNoAnswer, else Refused.
Outcome add_failure(int soap_code);
// Whether to ask again for a permanent mapping (lease 0) after `soap_code` for a finite one: 725,
// and the routers that answer a lease they do not take with 402 / 501.
bool retry_permanent(int soap_code, std::uint32_t lease_seconds);
// The router's error in words for the log line: "error 606: not allowed for this device".
std::string error_text(int soap_code);

}  // namespace party::upnp
