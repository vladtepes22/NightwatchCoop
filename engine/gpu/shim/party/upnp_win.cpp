// SPDX-License-Identifier: GPL-3.0-or-later
#include "upnp_win.h"

#include "party_code.h"
#include "party_sock.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>

#if defined(_WIN32)
#include <iphlpapi.h>
#endif

namespace party {

#if defined(_WIN32)
namespace upnp {

namespace {

using Clock = std::chrono::steady_clock;

constexpr int kHttpTimeoutMs = 3000;            // one description fetch or SOAP action
constexpr std::size_t kMaxResponse = 512 * 1024;
constexpr std::size_t kMaxAdapters = 8;
constexpr int kSearchMx = 1;                    // the router answers a search within a second
constexpr int kSearchResendMs = 1000;           // and each resend reopens Windows Firewall's 3 s window for the answer
constexpr int kSearchSends = 3;
constexpr int kSearchSettleMs = 150;            // after the first answer: the same router's other answers

int ms_until(Clock::time_point t) {
    const auto d = std::chrono::duration_cast<std::chrono::milliseconds>(t - Clock::now()).count();
    return d > 0 ? static_cast<int>(d) : 0;
}

bool make_addr(const std::string& ip, std::uint16_t port, sockaddr_in* out) {
    std::memset(out, 0, sizeof *out);
    out->sin_family = AF_INET;
    out->sin_port = htons(port);
    return inet_pton(AF_INET, ip.c_str(), &out->sin_addr) == 1;
}

std::string addr_text(const sockaddr_in& a) {
    std::array<std::uint8_t, 4> b;
    std::memcpy(b.data(), &a.sin_addr, 4);
    return format_ipv4(b);
}

// One socket ready within timeout_ms (select: it reports a failed connect on every Windows).
bool wait_socket(sock::Socket s, bool for_write, int timeout_ms) {
    fd_set ready, failed;
    FD_ZERO(&ready);
    FD_ZERO(&failed);
    FD_SET(s, &ready);
    FD_SET(s, &failed);
    timeval tv{timeout_ms / 1000, (timeout_ms % 1000) * 1000};
    const int n = ::select(0, for_write ? nullptr : &ready, for_write ? &ready : nullptr, &failed, &tv);
    return n > 0 && FD_ISSET(s, &ready);
}

// The address the default route sends from ("" without one). connect() on a UDP socket sends nothing.
std::string default_route_ip() {
    const sock::Socket s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == sock::kInvalid) return {};
    std::string ip;
    sockaddr_in to, me{};
    sock::socklen n = sizeof me;
    if (make_addr("192.0.2.1", 9, &to) && ::connect(s, reinterpret_cast<sockaddr*>(&to), sizeof to) == 0 &&
        ::getsockname(s, reinterpret_cast<sockaddr*>(&me), &n) == 0)
        ip = addr_text(me);
    sock::close(s);
    return ip;
}

// The LAN addresses (10/8, 172.16/12, 192.168/16) of every adapter that is up.
std::vector<std::string> lan_adapter_ips() {
    std::vector<std::string> ips;
    ULONG size = 16 * 1024;
    std::vector<std::uint8_t> buf;
    ULONG rc = ERROR_BUFFER_OVERFLOW;
    for (int tries = 0; tries < 4 && rc == ERROR_BUFFER_OVERFLOW; ++tries) {
        buf.resize(size);
        rc = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                  nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()), &size);
    }
    if (rc != NO_ERROR) return ips;
    for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()); a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
            if (!u->Address.lpSockaddr || u->Address.lpSockaddr->sa_family != AF_INET) continue;
            const std::string ip = addr_text(*reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr));
            if (is_lan_ipv4(ip) && ip.rfind("169.254.", 0) != 0) ips.push_back(ip);
        }
    }
    return ips;
}

// One request to the router and its whole response. *local_ip: our end of the connection.
bool http(const Url& url, const std::string& request, HttpResponse* out, std::string* local_ip = nullptr) {
    sockaddr_in to;
    if (!sock::startup() || !make_addr(url.host, url.port, &to)) return false;
    const sock::Socket s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == sock::kInvalid) return false;
    const auto deadline = Clock::now() + std::chrono::milliseconds(kHttpTimeoutMs);
    auto exchange = [&] {
        sock::set_nonblocking(s);
        if (::connect(s, reinterpret_cast<sockaddr*>(&to), sizeof to) != 0 &&
            (!sock::would_block(sock::last_error()) || !wait_socket(s, true, ms_until(deadline))))
            return false;
        if (local_ip) {
            sockaddr_in me{};
            sock::socklen n = sizeof me;
            if (::getsockname(s, reinterpret_cast<sockaddr*>(&me), &n) == 0) *local_ip = addr_text(me);
        }
        for (std::size_t sent = 0; sent < request.size();) {
            const long n = sock::send_some(s, request.data() + sent, request.size() - sent);
            if (n > 0)
                sent += static_cast<std::size_t>(n);
            else if (!sock::would_block(sock::last_error()) || !wait_socket(s, true, ms_until(deadline)))
                return false;
        }
        std::string raw;
        char buf[4096];
        for (;;) {
            const HttpParse p = parse_http_response(raw, false, out);
            if (p == HttpParse::Complete) return true;
            if (p == HttpParse::Bad || raw.size() > kMaxResponse) return false;
            if (!wait_socket(s, false, ms_until(deadline))) return false;
            const long n = sock::recv_some(s, buf, sizeof buf);
            if (n > 0)
                raw.append(buf, static_cast<std::size_t>(n));
            else if (n == 0 || !sock::would_block(sock::last_error()))  // closed (or reset after the last byte)
                return parse_http_response(raw, true, out) == HttpParse::Complete;
        }
    };
    const bool ok = exchange();
    sock::close(s);
    return ok;
}

int soap(const Gateway& gw, const char* action, const SoapArgs& args, std::string* body = nullptr) {
    HttpResponse r;
    if (!http(gw.control, build_soap(gw.control, gw.service_type, action, args), &r)) return kNoAnswer;
    const int rc = soap_result(r);
    if (body) *body = std::move(r.body);
    return rc;
}

struct Answer {
    std::string location;
    std::size_t adapter;  // index into the search order
};

// M-SEARCH out of every address in `from` at once; the answers by adapter, best adapter first.
std::vector<Answer> search(const std::vector<std::string>& from, int timeout_ms, const std::atomic<bool>* cancel) {
    std::vector<Answer> answers;
    std::vector<sock::Socket> socks(from.size(), sock::kInvalid);
    for (std::size_t i = 0; i < from.size(); ++i) {
        sockaddr_in me;
        if (!make_addr(from[i], 0, &me)) continue;
        const sock::Socket s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s == sock::kInvalid) continue;
        const DWORD ttl = 2;
        // Bound to the adapter's address and sent out of that adapter: Windows otherwise picks one
        // by metric, and with VPN adapters installed that is often not the one the router is on.
        if (::bind(s, reinterpret_cast<sockaddr*>(&me), sizeof me) != 0 ||
            ::setsockopt(s, IPPROTO_IP, IP_MULTICAST_IF, reinterpret_cast<const char*>(&me.sin_addr),
                         sizeof me.sin_addr) != 0) {
            sock::close(s);
            continue;
        }
        ::setsockopt(s, IPPROTO_IP, IP_MULTICAST_TTL, reinterpret_cast<const char*>(&ttl), sizeof ttl);
        sock::set_nonblocking(s);
        socks[i] = s;
    }
    sockaddr_in group;
    make_addr(kSsdpAddress, kSsdpPort, &group);
    const auto deadline = Clock::now() + std::chrono::milliseconds(timeout_ms);
    auto next_send = Clock::now();
    auto settle = Clock::time_point::max();
    int sends = 0;
    while (!(cancel && cancel->load()) && Clock::now() < deadline && Clock::now() < settle) {
        if (sends < kSearchSends && Clock::now() >= next_send) {
            for (const sock::Socket s : socks) {
                if (s == sock::kInvalid) continue;
                for (const char* target : kSearchTargets) {
                    const std::string m = build_msearch(target, kSearchMx);
                    ::sendto(s, m.data(), static_cast<int>(m.size()), 0, reinterpret_cast<sockaddr*>(&group),
                             sizeof group);
                }
            }
            ++sends;
            next_send = Clock::now() + std::chrono::milliseconds(kSearchResendMs);
        }
        fd_set ready;
        FD_ZERO(&ready);
        int open = 0;
        for (const sock::Socket s : socks) {
            if (s == sock::kInvalid) continue;
            FD_SET(s, &ready);
            ++open;
        }
        if (open == 0) break;
        timeval tv{0, 50 * 1000};
        if (::select(0, &ready, nullptr, nullptr, &tv) <= 0) continue;
        for (std::size_t i = 0; i < socks.size(); ++i) {
            if (socks[i] == sock::kInvalid || !FD_ISSET(socks[i], &ready)) continue;
            char buf[2048];
            for (;;) {
                const int n = ::recvfrom(socks[i], buf, sizeof buf, 0, nullptr, nullptr);
                if (n <= 0) break;
                std::string location;
                Url url;
                if (!parse_ssdp_answer(std::string_view(buf, static_cast<std::size_t>(n)), &location) ||
                    !parse_url(location, &url))
                    continue;
                bool known = false;
                for (const Answer& a : answers) known = known || a.location == location;
                if (known) continue;
                answers.push_back({location, i});
                if (settle == Clock::time_point::max())
                    settle = Clock::now() + std::chrono::milliseconds(kSearchSettleMs);
            }
        }
    }
    for (const sock::Socket s : socks)
        if (s != sock::kInvalid) sock::close(s);
    std::stable_sort(answers.begin(), answers.end(),
                     [](const Answer& a, const Answer& b) { return a.adapter < b.adapter; });
    return answers;
}

}  // namespace

bool discover(const std::string& game_ip, int timeout_ms, Gateway* out, Search* search_out,
              const std::atomic<bool>* cancel) {
    Search local;
    Search& found = search_out ? *search_out : local;
    found = {};
    if (!sock::startup()) return false;
    found.adapters = search_order(default_route_ip(), game_ip, lan_adapter_ips());
    if (found.adapters.size() > kMaxAdapters) found.adapters.resize(kMaxAdapters);
    if (found.adapters.empty()) return false;
    const std::vector<Answer> answers = search(found.adapters, timeout_ms, cancel);
    if (answers.empty()) return false;
    found.answered_on = found.adapters[answers.front().adapter];

    // The first WAN connection service that reports an external address; else the first that
    // answers SOAP at all (a router without an uplink still takes a mapping).
    Gateway fallback;
    bool have_fallback = false;
    for (const Answer& a : answers) {
        if (cancel && cancel->load()) return false;
        Url location;
        HttpResponse page;
        std::string local_ip, url_base;
        if (!parse_url(a.location, &location) || !http(location, build_get(location), &page, &local_ip) ||
            page.status != 200)
            continue;
        for (const Service& service : parse_description(page.body, &url_base)) {
            Gateway gw;
            if (!control_url(location, url_base, service, &gw.control)) continue;
            gw.service_type = service.type;
            gw.local_ip = local_ip;
            std::string body;
            const int rc = soap(gw, "GetExternalIPAddress", {}, &body);
            if (rc == kNoAnswer) continue;
            const std::string external = rc == 0 ? soap_value(body, "NewExternalIPAddress") : std::string();
            if (external_ip_ok(external)) {
                gw.external_ip = external;
                found.answered_on = found.adapters[a.adapter];
                found.location = a.location;
                *out = std::move(gw);
                return true;
            }
            if (!have_fallback) {
                fallback = std::move(gw);
                have_fallback = true;
                found.answered_on = found.adapters[a.adapter];
                found.location = a.location;
            }
        }
    }
    if (have_fallback) *out = std::move(fallback);
    return have_fallback;
}

int get_mapping(const Gateway& gw, std::uint16_t port, const char* protocol, MappingEntry* out) {
    std::string body;
    const int rc = soap(gw, "GetSpecificPortMappingEntry", port_args(port, protocol), &body);
    if (rc != 0) return rc;
    return parse_mapping_entry(body, out) ? 0 : kNoAnswer;
}

int add_mapping(const Gateway& gw, std::uint16_t port, const char* protocol, const std::string& description,
                std::uint32_t lease_seconds) {
    return soap(gw, "AddPortMapping", add_mapping_args(port, protocol, gw.local_ip, description, lease_seconds));
}

int delete_mapping(const Gateway& gw, std::uint16_t port, const char* protocol) {
    return soap(gw, "DeletePortMapping", port_args(port, protocol));
}

}  // namespace upnp
#else
namespace upnp {
bool discover(const std::string&, int, Gateway*, Search* search, const std::atomic<bool>*) {
    if (search) *search = {};
    return false;
}
int get_mapping(const Gateway&, std::uint16_t, const char*, MappingEntry*) { return kNoAnswer; }
int add_mapping(const Gateway&, std::uint16_t, const char*, const std::string&, std::uint32_t) { return kNoAnswer; }
int delete_mapping(const Gateway&, std::uint16_t, const char*) { return kNoAnswer; }
}  // namespace upnp
#endif

struct UpnpMapper::State {
    std::mutex mu;
    std::condition_variable cv;
    UpnpResult result;
    bool started = false;
    bool stop_requested = false;
    std::atomic<bool> cancel{false};  // stop_requested, readable inside a router call
    bool finished = false;            // the thread has removed the mappings and exited
    std::uint16_t port = 0;
    std::string local_ip;
};

UpnpMapper::UpnpMapper() : state_(std::make_shared<State>()) {}
UpnpMapper::~UpnpMapper() { stop(); }

bool UpnpMapper::enabled_by_env() {
    const char* v = std::getenv("BB_PARTY_UPNP");
    return !(v && (std::strcmp(v, "0") == 0 || std::strcmp(v, "off") == 0 || std::strcmp(v, "false") == 0));
}

std::string UpnpMapper::manual_hint(std::uint16_t port) {
    return "UPnP unavailable: forward UDP+TCP port " + std::to_string(port) +
           " to this PC in your router (or share the LAN code / use a VPN like Tailscale)";
}

#if defined(_WIN32)
static void upnp_thread(std::shared_ptr<UpnpMapper::State> st);
#endif

void UpnpMapper::start(std::uint16_t port, const std::string& local_ip) {
    std::lock_guard<std::mutex> lk(state_->mu);
    if (state_->started) return;
    state_->started = true;
    state_->port = port;
    state_->local_ip = local_ip;
    if (!enabled_by_env()) {
        state_->result.done = true;
        state_->result.disabled = true;
        state_->result.outcome = upnp::Outcome::Disabled;
        state_->result.message = "UPnP disabled (BB_PARTY_UPNP=0); forward UDP+TCP port " + std::to_string(port) +
                                 " to this PC manually";
        state_->finished = true;
        return;
    }
#if defined(_WIN32)
    if (state_->local_ip.empty()) {
        std::array<std::uint8_t, 4> ip{};
        if (best_local_ipv4(&ip)) state_->local_ip = format_ipv4(ip);
    }
    if (state_->local_ip.empty()) {
        state_->result.done = true;
        state_->result.outcome = upnp::Outcome::NoAddress;
        state_->result.message = "no local IPv4 address for UPnP; " + manual_hint(port);
        state_->finished = true;
        return;
    }
    state_->result.message = "UPnP: still waiting for the router; " + manual_hint(port);
    std::thread(upnp_thread, state_).detach();
#else
    state_->result.done = true;
    state_->result.outcome = upnp::Outcome::NoRouter;
    state_->result.message = manual_hint(port);
    state_->finished = true;
#endif
}

UpnpResult UpnpMapper::wait(int timeout_ms) {
    std::unique_lock<std::mutex> lk(state_->mu);
    state_->cv.wait_for(lk, std::chrono::milliseconds(timeout_ms), [&] { return state_->result.done; });
    return state_->result;
}

UpnpResult UpnpMapper::result() const {
    std::lock_guard<std::mutex> lk(state_->mu);
    return state_->result;
}

void UpnpMapper::stop(int timeout_ms) {
    std::unique_lock<std::mutex> lk(state_->mu);
    if (!state_->started || state_->finished) return;
    state_->stop_requested = true;
    state_->cancel.store(true);
    state_->cv.notify_all();
    // A hung router call: the detached thread keeps its own reference to the state and exits
    // whenever the call returns.
    state_->cv.wait_for(lk, std::chrono::milliseconds(timeout_ms), [&] { return state_->finished; });
}

#if defined(_WIN32)
namespace {

constexpr int kDiscoverTimeoutMs = 4000;

// The gateway's SOAP actions as the mapping steps (upnp_rules.h) use them.
struct SoapRouter final : upnp::Router {
    explicit SoapRouter(const upnp::Gateway& g) : gw(g) {}
    int get(std::uint16_t port, const char* protocol, upnp::MappingEntry* out) override {
        return upnp::get_mapping(gw, port, protocol, out);
    }
    int add(std::uint16_t port, const char* protocol, const std::string&, const std::string& description,
            std::uint32_t lease_seconds) override {
        return upnp::add_mapping(gw, port, protocol, description, lease_seconds);
    }
    int remove(std::uint16_t port, const char* protocol) override { return upnp::delete_mapping(gw, port, protocol); }
    const upnp::Gateway& gw;
};

}  // namespace

static void upnp_thread(std::shared_ptr<UpnpMapper::State> st) {
    using upnp::Outcome;
    std::uint16_t port;
    std::string game_ip;
    {
        std::lock_guard<std::mutex> lk(st->mu);
        port = st->port;
        game_ip = st->local_ip;
    }
    upnp::Gateway gw;
    upnp::Search search;
    upnp::Mapped mapped;
    upnp::MapResult map;
    SoapRouter router(gw);
    if (upnp::discover(game_ip, kDiscoverTimeoutMs, &gw, &search, &st->cancel))
        map = upnp::map_port(router, port, gw.local_ip, &mapped);
    else
        map.outcome = search.answered_on.empty() ? Outcome::NoRouter : Outcome::NoAnswer;
    {
        std::lock_guard<std::mutex> lk(st->mu);
        st->result.done = true;
        st->result.ok = map.outcome == Outcome::Mapped;
        st->result.outcome = map.outcome;
        st->result.error = map.error;
        st->result.external_ip = gw.external_ip;
        st->result.local_ip = gw.local_ip;
        st->result.router = gw.control.host;
        st->result.permanent = st->result.ok && mapped.lease_seconds == 0;
        st->result.message = upnp::result_text(map, port, gw.local_ip, gw.external_ip);
        if (!st->result.ok) st->result.message += "; " + UpnpMapper::manual_hint(port);
        st->cv.notify_all();
    }

    // Until stop(): a mapping with a lease is asked for again well before the lease runs out.
    {
        std::unique_lock<std::mutex> lk(st->mu);
        const bool renews = map.outcome == Outcome::Mapped && mapped.lease_seconds != 0;
        while (!st->stop_requested) {
            if (!renews) {
                st->cv.wait(lk, [&] { return st->stop_requested; });
            } else if (!st->cv.wait_for(lk, std::chrono::seconds(upnp::kRenewSeconds),
                                        [&] { return st->stop_requested; })) {
                lk.unlock();
                upnp::renew(router, port, gw.local_ip, mapped);
                lk.lock();
            }
        }
    }
    upnp::unmap(router, port, gw.local_ip, &mapped);
    std::lock_guard<std::mutex> lk(st->mu);
    st->finished = true;
    st->cv.notify_all();
}
#endif

void UpnpMapper::remove_leftover(std::uint16_t port, std::function<void(const std::string&)> log) {
#if defined(_WIN32)
    std::array<std::uint8_t, 4> ip{};
    if (!best_local_ipv4(&ip) || ip[0] == 127) return;
    std::thread([port, game_ip = format_ipv4(ip), log = std::move(log)] {
        upnp::Gateway gw;
        if (!upnp::discover(game_ip, kDiscoverTimeoutMs, &gw)) return;
        SoapRouter router(gw);
        const int removed = upnp::remove_leftover(router, port, gw.local_ip);
        if (!log || removed == 0) return;
        log(removed < 0
                ? "the router did not remove the mapping of port " + std::to_string(port) + " an earlier session left"
                : "removed the mapping of port " + std::to_string(port) + " an earlier session left in the router");
    }).detach();
#else
    (void)port;
    (void)log;
#endif
}

}  // namespace party
