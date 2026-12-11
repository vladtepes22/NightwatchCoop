// SPDX-License-Identifier: GPL-3.0-or-later
#include "upnp_rules.h"

#include <cctype>
#include <cstdlib>

namespace party::upnp {

namespace {

constexpr std::size_t npos = std::string_view::npos;
constexpr const char* kUserAgent = "Windows/10 UPnP/1.1 party/1";

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

std::string_view trim(std::string_view s) {
    while (!s.empty() && is_space(s.front())) s.remove_prefix(1);
    while (!s.empty() && is_space(s.back())) s.remove_suffix(1);
    return s;
}

bool iequals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    return true;
}

bool istarts_with(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() && iequals(s.substr(0, prefix.size()), prefix);
}

// Decimal digits only, at most `max`.
bool parse_number(std::string_view s, std::uint32_t max, std::uint32_t* out) {
    if (s.empty() || s.size() > 10) return false;
    std::uint64_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + static_cast<unsigned>(c - '0');
    }
    if (v > max) return false;
    *out = static_cast<std::uint32_t>(v);
    return true;
}

bool parse_ipv4(std::string_view s, std::uint8_t out[4]) {
    for (int i = 0; i < 4; ++i) {
        const std::size_t dot = i < 3 ? s.find('.') : s.size();
        std::uint32_t v;
        if (dot == npos || dot > 3 || !parse_number(s.substr(0, dot), 255, &v)) return false;
        out[i] = static_cast<std::uint8_t>(v);
        s.remove_prefix(i < 3 ? dot + 1 : dot);
    }
    return true;
}

// A request line or header value must not carry spaces or control characters.
bool clean_path(std::string_view s) {
    for (char c : s)
        if (static_cast<unsigned char>(c) <= 0x20 || c == 0x7f) return false;
    return true;
}

// The value of header `name` in the header block `head` (lines after the status line); "" when missing.
std::string_view header_value(std::string_view head, std::string_view name) {
    std::size_t i = 0;
    while (i < head.size()) {
        std::size_t e = head.find('\n', i);
        if (e == npos) e = head.size();
        const std::string_view line = head.substr(i, e - i);
        const std::size_t colon = line.find(':');
        if (colon != npos && iequals(trim(line.substr(0, colon)), name)) return trim(line.substr(colon + 1));
        i = e + 1;
    }
    return {};
}

// "HTTP/1.x NNN ..." -> NNN; 0 when the line is something else.
int status_of(std::string_view first_line) {
    if (!istarts_with(first_line, "HTTP/1.")) return 0;
    const std::size_t sp = first_line.find(' ');
    if (sp == npos) return 0;
    const std::string_view rest = trim(first_line.substr(sp + 1));
    std::uint32_t code;
    if (rest.size() < 3 || !parse_number(rest.substr(0, 3), 999, &code)) return 0;
    return static_cast<int>(code);
}

bool is_wan_service(std::string_view type) {
    return type == "urn:schemas-upnp-org:service:WANIPConnection:1" ||
           type == "urn:schemas-upnp-org:service:WANIPConnection:2" ||
           type == "urn:schemas-upnp-org:service:WANPPPConnection:1";
}

}  // namespace

// ---- SSDP ------------------------------------------------------------------------------------

std::string build_msearch(std::string_view target, int mx) {
    std::string s = "M-SEARCH * HTTP/1.1\r\nHOST: ";
    s += kSsdpAddress;
    s += ":" + std::to_string(kSsdpPort) + "\r\nMAN: \"ssdp:discover\"\r\nMX: " + std::to_string(mx) + "\r\nST: ";
    s += target;
    s += "\r\n\r\n";
    return s;
}

bool parse_ssdp_answer(std::string_view datagram, std::string* location) {
    const std::size_t eol = datagram.find('\n');
    if (eol == npos || status_of(datagram.substr(0, eol)) != 200) return false;
    const std::string_view head = datagram.substr(eol + 1);
    const std::string_view st = header_value(head, "ST");
    bool wanted = false;
    for (const char* target : kSearchTargets) wanted = wanted || iequals(st, target);
    if (!wanted) return false;
    const std::string_view loc = header_value(head, "LOCATION");
    if (loc.empty()) return false;
    *location = std::string(loc);
    return true;
}

// ---- URLs ------------------------------------------------------------------------------------

bool is_lan_ipv4(std::string_view dotted) {
    std::uint8_t a[4];
    if (!parse_ipv4(dotted, a)) return false;
    return a[0] == 10 || (a[0] == 172 && (a[1] & 0xF0) == 16) || (a[0] == 192 && a[1] == 168) ||
           (a[0] == 169 && a[1] == 254);
}

bool parse_url(std::string_view text, Url* out) {
    text = trim(text);
    if (!istarts_with(text, "http://")) return false;
    text.remove_prefix(7);
    const std::size_t slash = text.find('/');
    std::string_view authority = text.substr(0, slash);
    const std::string_view path = slash == npos ? std::string_view("/") : text.substr(slash);
    Url u;
    const std::size_t colon = authority.find(':');
    if (colon != npos) {
        std::uint32_t port;
        if (!parse_number(authority.substr(colon + 1), 65535, &port) || port == 0) return false;
        u.port = static_cast<std::uint16_t>(port);
        authority = authority.substr(0, colon);
    }
    if (!is_lan_ipv4(authority) || !clean_path(path)) return false;
    u.host = std::string(authority);
    u.path = std::string(path);
    *out = std::move(u);
    return true;
}

bool join_url(const Url& base, std::string_view ref, Url* out) {
    ref = trim(ref);
    if (ref.empty() || !clean_path(ref)) return false;
    if (istarts_with(ref, "http://")) {
        Url u;
        if (!parse_url(ref, &u) || u.host != base.host) return false;
        *out = std::move(u);
        return true;
    }
    if (ref.find("://") != npos) return false;  // another scheme
    Url u = base;
    if (ref.front() == '/') {
        u.path = std::string(ref);
    } else {
        std::string dir = base.path.substr(0, base.path.find('?'));
        dir.erase(dir.rfind('/') + 1);  // a path always starts with '/'
        u.path = dir + std::string(ref);
    }
    *out = std::move(u);
    return true;
}

// ---- HTTP ------------------------------------------------------------------------------------

std::string build_get(const Url& url) {
    return "GET " + url.path + " HTTP/1.1\r\nHost: " + url.host + ":" + std::to_string(url.port) +
           "\r\nUser-Agent: " + kUserAgent + "\r\nAccept: text/xml, */*\r\nConnection: close\r\n\r\n";
}

std::string build_soap(const Url& control, std::string_view service_type, std::string_view action,
                       const SoapArgs& args) {
    std::string body = "<?xml version=\"1.0\"?>\r\n"
                       "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
                       "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:";
    body += action;
    body += " xmlns:u=\"";
    body += service_type;
    body += "\">";
    for (const auto& [name, value] : args) body += "<" + name + ">" + xml_escape(value) + "</" + name + ">";
    body += "</u:";
    body += action;
    body += "></s:Body></s:Envelope>\r\n";
    std::string s = "POST " + control.path + " HTTP/1.1\r\nHost: " + control.host + ":" + std::to_string(control.port) +
                    "\r\nUser-Agent: " + kUserAgent + "\r\nContent-Type: text/xml; charset=\"utf-8\"\r\nSOAPAction: \"";
    s += service_type;
    s += "#";
    s += action;
    s += "\"\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n";
    return s + body;
}

HttpParse parse_http_response(std::string_view raw, bool closed, HttpResponse* out) {
    const std::size_t head_end = raw.find("\r\n\r\n");
    if (head_end == npos) return closed ? HttpParse::Bad : HttpParse::Incomplete;
    const std::size_t eol = raw.find("\r\n");
    const int status = status_of(raw.substr(0, eol));
    if (status == 0) return HttpParse::Bad;
    const std::string_view head = eol < head_end ? raw.substr(eol + 2, head_end - eol - 2) : std::string_view();
    const std::string_view body = raw.substr(head_end + 4);
    HttpResponse r;
    r.status = status;
    if (iequals(header_value(head, "Transfer-Encoding"), "chunked")) {
        std::size_t i = 0;
        for (;;) {
            const std::size_t line_end = body.find("\r\n", i);
            if (line_end == npos) return closed ? HttpParse::Bad : HttpParse::Incomplete;
            std::string_view size_text = body.substr(i, line_end - i);
            size_text = trim(size_text.substr(0, size_text.find(';')));
            if (size_text.empty() || size_text.size() > 7) return HttpParse::Bad;
            std::size_t size = 0;
            for (char c : size_text) {
                if (!std::isxdigit(static_cast<unsigned char>(c))) return HttpParse::Bad;
                size = size * 16 + static_cast<std::size_t>(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10);
            }
            i = line_end + 2;
            if (size == 0) break;  // the last chunk; trailers are not read
            if (body.size() < i + size + 2) return closed ? HttpParse::Bad : HttpParse::Incomplete;
            r.body.append(body.substr(i, size));
            i += size + 2;
        }
    } else if (const std::string_view length = header_value(head, "Content-Length"); !length.empty()) {
        std::uint32_t n;
        if (!parse_number(length, 16u << 20, &n)) return HttpParse::Bad;
        if (body.size() < n) return closed ? HttpParse::Bad : HttpParse::Incomplete;
        r.body = std::string(body.substr(0, n));
    } else {
        if (!closed) return HttpParse::Incomplete;
        r.body = std::string(body);
    }
    *out = std::move(r);
    return HttpParse::Complete;
}

// ---- XML ---------------------------------------------------------------------------------------

bool xml_next(std::string_view xml, std::string_view name, std::size_t* pos, std::string_view* inner) {
    std::size_t i = *pos;
    while (i < xml.size() && (i = xml.find('<', i)) != npos) {
        const std::size_t s = i + 1;
        if (xml.compare(s, 3, "!--") == 0) {
            const std::size_t end = xml.find("-->", s);
            if (end == npos) break;
            i = end + 3;
            continue;
        }
        if (xml.compare(s, 8, "![CDATA[") == 0) {
            const std::size_t end = xml.find("]]>", s);
            if (end == npos) break;
            i = end + 3;
            continue;
        }
        std::size_t e = s;
        while (e < xml.size() && !is_space(xml[e]) && xml[e] != '>' && xml[e] != '/') ++e;
        const std::string_view qname = xml.substr(s, e - s);
        const std::size_t colon = qname.find(':');
        if (qname.empty() || (colon == npos ? qname : qname.substr(colon + 1)) != name) {
            i = s;
            continue;
        }
        const std::size_t close = xml.find('>', e);
        if (close == npos) break;
        if (xml[close - 1] == '/') {  // <name/>
            *inner = {};
            *pos = close + 1;
            return true;
        }
        const std::string end_tag = "</" + std::string(qname);
        std::size_t k = close + 1;
        while ((k = xml.find(end_tag, k)) != npos) {
            std::size_t a = k + end_tag.size();
            while (a < xml.size() && is_space(xml[a])) ++a;
            if (a < xml.size() && xml[a] == '>') {
                *inner = xml.substr(close + 1, k - close - 1);
                *pos = a + 1;
                return true;
            }
            k = a;
        }
        break;
    }
    *pos = xml.size();
    return false;
}

std::string xml_text(std::string_view inner) {
    inner = trim(inner);
    if (inner.size() >= 12 && inner.substr(0, 9) == "<![CDATA[" && inner.substr(inner.size() - 3) == "]]>")
        return std::string(inner.substr(9, inner.size() - 12));
    static constexpr std::pair<std::string_view, char> kEntities[] = {
        {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};
    std::string out;
    out.reserve(inner.size());
    for (std::size_t i = 0; i < inner.size();) {
        bool decoded = false;
        if (inner[i] == '&') {
            for (const auto& [text, ch] : kEntities) {
                if (inner.compare(i, text.size(), text) == 0) {
                    out += ch;
                    i += text.size();
                    decoded = true;
                    break;
                }
            }
        }
        if (!decoded) out += inner[i++];
    }
    return out;
}

std::string xml_escape(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        case '\'': out += "&apos;"; break;
        default: out += c;
        }
    }
    return out;
}

// ---- The device description --------------------------------------------------------------------

std::vector<Service> parse_description(std::string_view xml, std::string* url_base) {
    std::size_t pos = 0;
    std::string_view inner;
    if (url_base) *url_base = xml_next(xml, "URLBase", &pos, &inner) ? xml_text(inner) : std::string();
    std::vector<Service> services;
    pos = 0;
    while (xml_next(xml, "service", &pos, &inner)) {
        std::size_t p = 0;
        std::string_view field;
        Service s;
        if (xml_next(inner, "serviceType", &p, &field)) s.type = xml_text(field);
        p = 0;
        if (xml_next(inner, "controlURL", &p, &field)) s.control_url = xml_text(field);
        if (is_wan_service(s.type) && !s.control_url.empty()) services.push_back(std::move(s));
    }
    return services;
}

bool control_url(const Url& location, std::string_view url_base, const Service& service, Url* out) {
    Url base;
    if (url_base.empty() || !parse_url(url_base, &base) || base.host != location.host) base = location;
    return join_url(base, service.control_url, out);
}

// ---- SOAP actions and answers ------------------------------------------------------------------

SoapArgs add_mapping_args(std::uint16_t port, std::string_view protocol, std::string_view internal_client,
                          std::string_view description, std::uint32_t lease_seconds) {
    return {{"NewRemoteHost", ""},
            {"NewExternalPort", std::to_string(port)},
            {"NewProtocol", std::string(protocol)},
            {"NewInternalPort", std::to_string(port)},
            {"NewInternalClient", std::string(internal_client)},
            {"NewEnabled", "1"},
            {"NewPortMappingDescription", std::string(description)},
            {"NewLeaseDuration", std::to_string(lease_seconds)}};
}

SoapArgs port_args(std::uint16_t port, std::string_view protocol) {
    return {{"NewRemoteHost", ""}, {"NewExternalPort", std::to_string(port)}, {"NewProtocol", std::string(protocol)}};
}

int soap_result(const HttpResponse& response) {
    if (response.status == 200) return 0;
    std::size_t pos = 0;
    std::string_view inner;
    std::uint32_t code;
    if (response.status != 0 && xml_next(response.body, "errorCode", &pos, &inner) &&
        parse_number(xml_text(inner), 99999, &code) && code != 0)
        return static_cast<int>(code);
    return kNoAnswer;
}

std::string soap_value(std::string_view body, std::string_view name) {
    std::size_t pos = 0;
    std::string_view inner;
    return xml_next(body, name, &pos, &inner) ? xml_text(inner) : std::string();
}

bool parse_mapping_entry(std::string_view body, MappingEntry* out) {
    MappingEntry e;
    e.internal_client = soap_value(body, "NewInternalClient");
    if (e.internal_client.empty()) return false;
    std::uint32_t n;
    if (parse_number(soap_value(body, "NewInternalPort"), 65535, &n)) e.internal_port = static_cast<std::uint16_t>(n);
    e.description = soap_value(body, "NewPortMappingDescription");
    const std::string enabled = soap_value(body, "NewEnabled");
    e.enabled = enabled == "1" || iequals(enabled, "true");
    if (parse_number(soap_value(body, "NewLeaseDuration"), 0xFFFFFFFFu, &n)) e.lease_seconds = n;
    *out = std::move(e);
    return true;
}

bool same_description(std::string_view stored, std::string_view ours) {
    if (stored == ours) return true;
    auto letters = [](std::string_view text) {
        std::string out;
        for (char c : text)
            if (std::isalnum(static_cast<unsigned char>(c)))
                out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return out;
    };
    const std::string a = letters(stored), b = letters(ours);
    return a == b || (a.size() >= 8 && b.compare(0, a.size(), a) == 0);
}

bool mapping_is_ours(const MappingEntry& entry, std::string_view local_ip, std::uint16_t port,
                     std::string_view description) {
    return !local_ip.empty() && entry.internal_client == local_ip && entry.internal_port == port &&
           same_description(entry.description, description);
}

bool external_ip_ok(std::string_view dotted) {
    std::uint8_t a[4];
    return parse_ipv4(dotted, a) && (a[0] | a[1] | a[2] | a[3]) != 0;
}

std::vector<std::string> search_order(std::string_view default_route_ip, std::string_view game_ip,
                                      const std::vector<std::string>& lan_ips) {
    std::vector<std::string> order;
    auto add = [&](std::string_view ip) {
        std::uint8_t a[4];
        if (!parse_ipv4(ip, a) || a[0] == 127 || a[0] == 0) return;
        for (const std::string& have : order)
            if (have == ip) return;
        order.emplace_back(ip);
    };
    add(default_route_ip);
    add(game_ip);
    for (const std::string& ip : lan_ips) add(ip);
    return order;
}

// ---- The outcome ---------------------------------------------------------------------------------

const char* outcome_name(Outcome o) {
    switch (o) {
    case Outcome::Pending: return "pending";
    case Outcome::Disabled: return "disabled";
    case Outcome::NoAddress: return "no-address";
    case Outcome::NoRouter: return "no-router";
    case Outcome::NoAnswer: return "no-answer";
    case Outcome::Refused: return "refused";
    case Outcome::Conflict: return "conflict";
    case Outcome::Mapped: return "mapped";
    }
    return "?";
}

Outcome add_failure(int soap_code) {
    if (soap_code == kErrConflict || soap_code == kErrConflictOtherMechanism) return Outcome::Conflict;
    return soap_code == kNoAnswer ? Outcome::NoAnswer : Outcome::Refused;
}

bool retry_permanent(int soap_code, std::uint32_t lease_seconds) {
    return lease_seconds != 0 &&
           (soap_code == kErrOnlyPermanentLeases || soap_code == kErrInvalidArgs || soap_code == kErrActionFailed);
}

std::string error_text(int soap_code) {
    switch (soap_code) {
    case kNoAnswer: return "no answer";
    case kErrInvalidArgs: return "error 402: invalid arguments";
    case kErrActionFailed: return "error 501: action failed";
    case kErrNotAuthorized: return "error 606: not allowed for this device";
    case kErrNoSuchEntry: return "error 714: no such mapping";
    case kErrConflict: return "error 718: the port is taken by another device";
    case kErrOnlyPermanentLeases: return "error 725: permanent mappings only";
    case kErrConflictOtherMechanism: return "error 729: the port is taken by another rule of the router";
    default: return "error " + std::to_string(soap_code);
    }
}

// ---- The mapping steps ---------------------------------------------------------------------------

MapResult map_port(Router& router, std::uint16_t port, const std::string& local_ip, Mapped* out) {
    MapResult result;
    result.outcome = Outcome::Mapped;
    Mapped mapped;
    for (int i = 0; i < 2; ++i) {
        MappingEntry entry;
        if (router.get(port, kProtocols[i], &entry) == 0 && entry.internal_client != local_ip) {
            result.outcome = Outcome::Conflict;
            result.error = kErrConflict;
            result.other = entry.internal_client;
            break;
        }
        int rc = router.add(port, kProtocols[i], local_ip, kDescription, mapped.lease_seconds);
        if (retry_permanent(rc, mapped.lease_seconds) && router.add(port, kProtocols[i], local_ip, kDescription, 0) == 0) {
            mapped.lease_seconds = 0;
            rc = 0;
        }
        if (rc != 0) {
            result.outcome = add_failure(rc);
            result.error = rc;
            break;
        }
        mapped.made[i] = true;
        // What the router stored: the proof on removal that the mapping is still ours.
        mapped.stored[i] = router.get(port, kProtocols[i], &entry) == 0 && entry.internal_client == local_ip
                               ? entry.description
                               : std::string(kDescription);
    }
    if (result.outcome != Outcome::Mapped) unmap(router, port, local_ip, &mapped);  // never half of it
    *out = std::move(mapped);
    return result;
}

void renew(Router& router, std::uint16_t port, const std::string& local_ip, const Mapped& mapped) {
    for (int i = 0; i < 2; ++i)
        if (mapped.made[i]) router.add(port, kProtocols[i], local_ip, kDescription, mapped.lease_seconds);
}

void unmap(Router& router, std::uint16_t port, const std::string& local_ip, Mapped* mapped) {
    for (int i = 0; i < 2; ++i) {
        if (!mapped->made[i]) continue;
        mapped->made[i] = false;
        MappingEntry entry;
        if (router.get(port, kProtocols[i], &entry) == 0 && mapping_is_ours(entry, local_ip, port, mapped->stored[i]))
            router.remove(port, kProtocols[i]);
    }
}

int remove_leftover(Router& router, std::uint16_t port, const std::string& local_ip) {
    int removed = 0;
    bool kept = false;
    for (const char* protocol : kProtocols) {
        MappingEntry entry;
        if (router.get(port, protocol, &entry) != 0 || !mapping_is_ours(entry, local_ip, port)) continue;
        if (router.remove(port, protocol) == 0)
            ++removed;
        else
            kept = true;
    }
    return kept ? -1 : removed;
}

std::string result_text(const MapResult& result, std::uint16_t port, const std::string& local_ip,
                        const std::string& external_ip) {
    const std::string port_text = std::to_string(port);
    switch (result.outcome) {
    case Outcome::Mapped:
        return "UPnP: mapped UDP+TCP port " + port_text + " to " + local_ip +
               (external_ip.empty() ? std::string() : " (external " + external_ip + ")");
    case Outcome::Conflict:
        return "the router already forwards port " + port_text + " to another device" +
               (result.other.empty() ? std::string() : " (" + result.other + ")");
    case Outcome::Refused: return "the router refused the UPnP mapping (" + error_text(result.error) + ")";
    case Outcome::NoAnswer: return "the UPnP router did not answer the mapping request";
    case Outcome::NoRouter: return "no UPnP router found (or UPnP disabled on it)";
    default: return std::string("UPnP: ") + outcome_name(result.outcome);
    }
}

}  // namespace party::upnp
