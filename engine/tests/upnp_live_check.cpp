// SPDX-License-Identifier: GPL-3.0-or-later
// A check of the UPnP port mapping (party/upnp_win.h) against the real router of this network. Not
// part of ctest: it needs a router with UPnP on, and it maps a port for a few seconds.
//   1. finds the gateway and says from which adapter;
//   2. maps a test port (UDP + TCP) with UpnpMapper as the game does, reads both mappings back;
//   3. stops the mapper and checks that both are gone;
//   4. leaves a mapping as a crashed session would, lets remove_leftover() clear it;
//   5. for comparison, sends the same search from a socket bound to no adapter (what Windows picks).
// A port the router already forwards is never touched: the check stops there.
// Build and run: ninja -C out/gpu upnp-live-check && out/gpu/upnp-live-check.exe [port]
//   --show-addresses prints the external address in full (default: first number only).
#include "party/upnp_win.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

#include "party/party_sock.h"

using namespace party;

static bool g_show = false;
static int g_fail = 0;

static void check(bool ok, const char* what) {
    std::printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_fail;
}

static std::string masked(const std::string& ip) {
    if (g_show || ip.empty()) return ip;
    return ip.substr(0, ip.find('.')) + ".x.x.x";
}

static std::string hide(std::string text, const std::string& ip) {
    if (g_show || ip.empty()) return text;
    for (std::size_t at; (at = text.find(ip)) != std::string::npos;) text.replace(at, ip.size(), masked(ip));
    return text;
}

static void show_entry(const upnp::Gateway& gw, std::uint16_t port, const char* protocol) {
    upnp::MappingEntry e;
    const int rc = upnp::get_mapping(gw, port, protocol, &e);
    if (rc == 0)
        std::printf("  %s %u -> %s:%u \"%s\" enabled %d lease %u s\n", protocol, port, e.internal_client.c_str(),
                    e.internal_port, e.description.c_str(), e.enabled ? 1 : 0, e.lease_seconds);
    else
        std::printf("  %s %u: %s\n", protocol, port, upnp::error_text(rc).c_str());
}

static bool mapped(const upnp::Gateway& gw, std::uint16_t port, const char* protocol) {
    upnp::MappingEntry e;
    return upnp::get_mapping(gw, port, protocol, &e) == 0;
}

#if defined(_WIN32)
// The search as a socket bound to no adapter sends it: true when a gateway answers within 3 s.
static bool unbound_search_answered() {
    const sock::Socket s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == sock::kInvalid) return false;
    sockaddr_in group{};
    group.sin_family = AF_INET;
    group.sin_port = htons(upnp::kSsdpPort);
    inet_pton(AF_INET, upnp::kSsdpAddress, &group.sin_addr);
    bool answered = false;
    for (int round = 0; round < 3 && !answered; ++round) {
        for (const char* target : upnp::kSearchTargets) {
            const std::string m = upnp::build_msearch(target, 1);
            ::sendto(s, m.data(), static_cast<int>(m.size()), 0, reinterpret_cast<sockaddr*>(&group), sizeof group);
        }
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
        while (!answered && std::chrono::steady_clock::now() < until) {
            fd_set ready;
            FD_ZERO(&ready);
            FD_SET(s, &ready);
            timeval tv{0, 100 * 1000};
            if (::select(0, &ready, nullptr, nullptr, &tv) <= 0) continue;
            char buf[2048];
            const int n = ::recvfrom(s, buf, sizeof buf, 0, nullptr, nullptr);
            std::string location;
            if (n > 0 && upnp::parse_ssdp_answer(std::string_view(buf, static_cast<std::size_t>(n)), &location))
                answered = true;
        }
    }
    sock::close(s);
    return answered;
}
#endif

int main(int argc, char** argv) {
    std::uint16_t port = 39307;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--show-addresses") == 0)
            g_show = true;
        else
            port = static_cast<std::uint16_t>(std::atoi(argv[i]));
    }
    if (port < 1024 || !UpnpMapper::enabled_by_env()) {
        std::printf("usage: upnp-live-check [port >= 1024] [--show-addresses]   (BB_PARTY_UPNP must not be 0)\n");
        return 2;
    }
    sock::startup();

    std::printf("1. search\n");
    upnp::Gateway gw;
    upnp::Search search;
    const auto t0 = std::chrono::steady_clock::now();
    const bool found = upnp::discover({}, 4000, &gw, &search);
    const long long ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    std::printf("  searched from:");
    for (const std::string& a : search.adapters) std::printf(" %s", a.c_str());
    std::printf("\n  answered on: %s (%lld ms)\n", search.answered_on.empty() ? "none" : search.answered_on.c_str(), ms);
    if (!found) {
        std::printf("  %s\n", search.answered_on.empty() ? "no UPnP router answered" : "the router gave no usable answer");
        return 1;
    }
    std::printf("  description: %s\n  control: http://%s:%u%s\n  service: %s\n  this PC towards the router: %s\n"
                "  external address: %s\n",
                search.location.c_str(), gw.control.host.c_str(), gw.control.port, gw.control.path.c_str(),
                gw.service_type.c_str(), gw.local_ip.c_str(), gw.external_ip.empty() ? "none" : masked(gw.external_ip).c_str());

    std::printf("2. before\n");
    show_entry(gw, port, "UDP");
    show_entry(gw, port, "TCP");
    if (mapped(gw, port, "UDP") || mapped(gw, port, "TCP")) {
        std::printf("  port %u is already forwarded in the router: not touched, pick another port\n", port);
        return 1;
    }

    std::printf("3. map with UpnpMapper\n");
    {
        UpnpMapper mapper;
        mapper.start(port);
        const UpnpResult r = mapper.wait(10000);
        std::printf("  outcome %s, error %d, permanent %d\n  line: UPnP: %s\n", upnp::outcome_name(r.outcome), r.error,
                    r.permanent ? 1 : 0,
                    hide(r.message.rfind("UPnP: ", 0) == 0 ? r.message.substr(6) : r.message, r.external_ip).c_str());
        check(r.done && r.ok && r.outcome == upnp::Outcome::Mapped, "the mapper reports both mappings");
        show_entry(gw, port, "UDP");
        show_entry(gw, port, "TCP");
        upnp::MappingEntry e;
        check(upnp::get_mapping(gw, port, "UDP", &e) == 0 && e.internal_client == gw.local_ip && e.internal_port == port,
              "UDP reads back as mapped to this PC");
        check(upnp::get_mapping(gw, port, "TCP", &e) == 0 && e.internal_client == gw.local_ip && e.internal_port == port,
              "TCP reads back as mapped to this PC");
        std::printf("4. stop\n");
        mapper.stop(8000);
    }
    show_entry(gw, port, "UDP");
    show_entry(gw, port, "TCP");
    check(!mapped(gw, port, "UDP") && !mapped(gw, port, "TCP"), "both mappings are gone after stop()");

    std::printf("5. a mapping left by an earlier session\n");
    std::uint32_t lease = 120;
    int rc = upnp::add_mapping(gw, port, "UDP", upnp::kDescription, lease);
    if (upnp::retry_permanent(rc, lease)) rc = upnp::add_mapping(gw, port, "UDP", upnp::kDescription, lease = 0);
    std::printf("  AddPortMapping UDP (lease %u s): %s\n", lease, rc == 0 ? "done" : upnp::error_text(rc).c_str());
    int rc_tcp = upnp::add_mapping(gw, port, "TCP", upnp::kDescription, lease);
    std::printf("  AddPortMapping TCP (lease %u s): %s\n", lease, rc_tcp == 0 ? "done" : upnp::error_text(rc_tcp).c_str());
    check(rc == 0 && rc_tcp == 0 && mapped(gw, port, "UDP") && mapped(gw, port, "TCP"), "left in the router");
    std::mutex mu;
    std::string line;
    UpnpMapper::remove_leftover(port, [&](const std::string& l) {
        std::lock_guard<std::mutex> lk(mu);
        line = l;
    });
    for (int i = 0; i < 100; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        std::lock_guard<std::mutex> lk(mu);
        if (!line.empty()) break;
    }
    {
        std::lock_guard<std::mutex> lk(mu);
        std::printf("  line: UPnP: %s\n", line.empty() ? "(none)" : line.c_str());
    }
    show_entry(gw, port, "UDP");
    show_entry(gw, port, "TCP");
    check(!mapped(gw, port, "UDP") && !mapped(gw, port, "TCP"), "remove_leftover() cleared it");
    // Whatever went wrong above, the test port is not left open.
    for (const char* protocol : {"UDP", "TCP"}) {
        upnp::MappingEntry e;
        if (upnp::get_mapping(gw, port, protocol, &e) == 0 && upnp::mapping_is_ours(e, gw.local_ip, port))
            upnp::delete_mapping(gw, port, protocol);
    }

#if defined(_WIN32)
    std::printf("6. the same search from a socket bound to no adapter\n");
    std::printf("  %s\n", unbound_search_answered() ? "answered (Windows picked the router's adapter this time)"
                                                    : "no answer (Windows sent it out of another adapter)");
#endif
    if (g_fail) {
        std::printf("upnp-live-check: %d FAILED\n", g_fail);
        return 1;
    }
    std::printf("upnp-live-check: all passed\n");
    return 0;
}
