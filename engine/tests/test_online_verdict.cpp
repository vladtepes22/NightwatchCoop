// The verdict of a failed direct join (party/online_verdict_rules.h). ninja -C out/gpu party-online-verdict-test
#include "party/online_verdict_rules.h"

#include <cstdio>
#include <cstdlib>
#include <string>

#define CHECK(c)                                                                         \
    do {                                                                                 \
        if (!(c)) {                                                                      \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c);   \
            std::exit(1);                                                                \
        }                                                                                \
    } while (0)

using namespace party::online::verdict;

static bool Has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }
static std::size_t Lines(const std::string& s) {
    std::size_t n = 1;
    for (char c : s) n += c == '\n';
    return n;
}

static void Tags() {
    GuestTag t = SplitGuestTag("BBG1-AAAA-BBBB-CCCC@hard+6");
    CHECK(t.code == "BBG1-AAAA-BBBB-CCCC" && t.nat == Nat::Strict && t.ipv6 && t.tagged);
    t = SplitGuestTag("BBG1-AAAA-BBBB-CCCC");
    CHECK(t.code == "BBG1-AAAA-BBBB-CCCC" && t.nat == Nat::Unknown && !t.ipv6 && !t.tagged);
    t = SplitGuestTag("BBG1-AAAA-BBBB-CCCC@cone");
    CHECK(t.nat == Nat::Cone && !t.ipv6);
    t = SplitGuestTag("BBG1-AAAA-BBBB-CCCC@nonsense");
    CHECK(t.code == "BBG1-AAAA-BBBB-CCCC" && t.nat == Nat::Unknown);
    for (Nat n : {Nat::Unknown, Nat::Blocked, Nat::Open, Nat::Cone, Nat::Strict})
        for (bool six : {false, true}) {
            const GuestTag back = SplitGuestTag(JoinGuestTag("BBG1-X", n, six));
            CHECK(back.code == "BBG1-X" && back.nat == n && back.ipv6 == six);
        }
    CHECK(JoinGuestTag("BBG1-X", Nat::Unknown, false) == "BBG1-X");
    CHECK(NatOf("hard") == Nat::Strict && NatOf("") == Nat::Unknown && std::string(NatWord(Nat::Blocked)) == "blocked");
}

// The cause for every combination the code can know, on both sides; the line names the cause and leads with what needs
// no router change; the router tip comes last and only where a port forward helps.
static void Every() {
    const Nat nats[] = {Nat::Unknown, Nat::Blocked, Nat::Open, Nat::Cone, Nat::Strict};
    const Tri tris[] = {Tri::Unknown, Tri::No, Tri::Yes};
    int combos = 0;
    for (bool host_side : {false, true})
        for (Nat g : nats)
            for (Nat h : nats)
                for (Tri open : tris)
                    for (bool g6 : {false, true})
                        for (bool h6 : {false, true})
                            for (Tri live : tris)
                                for (Relay rl : {Relay::Unknown, Relay::Off, Relay::NotAvailable, Relay::Trying,
                                                 Relay::Worked, Relay::Failed}) {
                                    Facts f;
                                    f.host_side = host_side;
                                    f.guest_nat = g;
                                    f.host_nat = h;
                                    f.host_port_open = open;
                                    f.guest_ipv6 = g6;
                                    f.host_ipv6 = h6;
                                    f.host_live = live;
                                    f.relay = rl;
                                    f.relay_why = rl == Relay::Failed ? "the host is not on the relay server" : "";
                                    const Verdict v = Judge(f);
                                    ++combos;
                                    const bool host_open = open == Tri::Yes || h == Nat::Open;
                                    if (!host_side && live == Tri::No) {
                                        CHECK(v.cause == Cause::NotHosting);
                                    } else if (host_open) {
                                        CHECK(v.cause == Cause::OpenButSilent && !v.router_tip);
                                    } else if (g == Nat::Blocked) {
                                        CHECK(v.cause == Cause::GuestBlocked && !v.router_tip && v.swap == Swap::No);
                                    } else if (g == Nat::Strict && h == Nat::Strict) {
                                        CHECK(v.cause == Cause::BothStrict && v.router_tip);
                                    } else if (g == Nat::Strict) {
                                        CHECK(v.cause == Cause::GuestStrict && v.router_tip);
                                    } else if (h == Nat::Strict) {
                                        CHECK(v.cause == Cause::HostStrict && v.router_tip);
                                    } else {
                                        CHECK(v.cause == Cause::PunchFailed && v.router_tip);
                                    }
                                    CHECK(v.swap == (g == Nat::Open ? Swap::Yes : g == Nat::Blocked ? Swap::No : Swap::Maybe) ||
                                          v.cause == Cause::NotHosting);
                                    CHECK(v.ipv6_tried == (g6 && h6 && v.cause != Cause::NotHosting));
                                    const std::string line = LogLine(f, "");
                                    CHECK(line.rfind(std::string("join failed (") + CauseName(v.cause) + "): ", 0) == 0);
                                    CHECK(line.find('\n') == std::string::npos);
                                    if (v.cause == Cause::NotHosting) continue;
                                    // the relay's sentence, what works, the router tip last; never a VPN
                                    CHECK(!Has(line, "VPN"));
                                    const std::size_t relay_at = line.find("relay of last resort");
                                    CHECK((relay_at != std::string::npos) == (rl != Relay::Unknown));
                                    CHECK(Has(line, "did not get through: the host is not on the relay server.") ==
                                          (rl == Relay::Failed && !host_side));
                                    const std::size_t works = line.find("What works without a router change: ");
                                    CHECK((works != std::string::npos) == (v.swap != Swap::No));
                                    const std::size_t tip = line.find("Optional: UPnP or a port forward");
                                    CHECK((tip != std::string::npos) == v.router_tip);
                                    if (tip != std::string::npos) {
                                        CHECK((works == std::string::npos || tip > works) && Has(line, "Check my connection"));
                                        CHECK(Has(line, host_side ? "on your router" : "on the host's router"));
                                    }
                                    CHECK(Has(line, "hosts and you join it") == (host_side && v.swap != Swap::No));
                                    CHECK(Has(line, "you host and") == (!host_side && v.swap != Swap::No));
                                    CHECK(Has(line, "IPv6 was tried too") == v.ipv6_tried);
                                    if (!host_side) {
                                        // cause (2 lines), the relay (1, when known), what works (1, when a swap helps), the buttons
                                        const std::size_t want = 3u + (rl != Relay::Unknown ? 1u : 0u) + (v.swap != Swap::No ? 1u : 0u);
                                        const std::string en = TitleEnglish(f, "Hunter");
                                        CHECK(Lines(en) == want && Has(en, "Hunter") && Has(en, "OK: try again.  CANCEL: play offline.") &&
                                              !Has(en, "VPN"));
                                        CHECK(Has(en, "you host instead") == (v.swap != Swap::No));
                                        CHECK(Has(en, "relay") == (rl != Relay::Unknown));
                                        const std::string ru = TitleRussian(f, "Hunter");
                                        CHECK(Lines(ru) == want && Has(ru, "Hunter") && !Has(ru, "VPN"));
                                        CHECK(en.size() < 255 && ru.size() < 2 * 255);
                                    }
                                }
    CHECK(combos == 2 * 5 * 5 * 3 * 2 * 2 * 3 * 6);
}

static void Lines() {
    // The case of test 1: the guest measured strict NAT, the host's port closed (UPnP off), host side.
    Facts f;
    f.host_side = true;
    f.guest_nat = Nat::Strict;
    f.host_nat = Nat::Cone;
    f.host_port_open = Tri::No;
    f.upnp = Upnp::Off;
    f.relay = Relay::Worked;  // the host's side: the party is on the relay of last resort
    std::string line = LogLine(f, "the guest at 203.0.113.7");
    CHECK(line ==
          "join failed (guest_strict): the guest at 203.0.113.7 could not reach this party directly: the guest's router gives every "
          "connection another port (strict NAT) and your party port 9307 is not open, so hole punching cannot meet. This party is "
          "on the relay of last resort: a guest whose launcher has one gets in through it. What works without a router change: "
          "the guest hosts and you join it (works if its router opens ports on its own). Optional: UPnP or a port forward of "
          "UDP+TCP 9307 on your router makes direct joins work (UPnP is off for this game); the launcher's \"Check my connection\" "
          "has the router steps.");
    // The same from the guest's title.
    f.host_side = false;
    f.host_live = Tri::Yes;
    f.relay = Relay::Failed;
    f.relay_why = "the host is not on the relay server";
    line = LogLine(f, "Hunter");
    CHECK(Has(line, "can't reach Hunter directly: your router gives every connection another port (strict NAT) and the host's party port"));
    CHECK(Has(line, "The relay of last resort was tried too and did not get through: the host is not on the relay server."));
    CHECK(Has(line, "you host and Hunter joins you"));
    CHECK(TitleEnglish(f, "Hunter") ==
          "Can't reach Hunter: your router has a strict NAT\nand their port is not open.\nThe relay server did not get through either."
          "\nWhat works: you host instead.\nOK: try again.  CANCEL: play offline.");
    f.relay = Relay::NotAvailable;
    CHECK(Has(TitleEnglish(f, "Hunter"), "\nNo relay server was available.\n"));
    CHECK(Has(LogLine(f, "Hunter"), "No relay of last resort was available"));
    f.relay = Relay::Off;
    CHECK(Has(LogLine(f, "Hunter"), "Relay to Frankfurt server as a last measure"));
    // Not hosting: no NAT talk.
    f.host_live = Tri::No;
    line = LogLine(f, "Hunter");
    CHECK(Has(line, "join failed (not_hosting)") && !Has(line, "NAT") && !Has(line, "Optional"));
    // F2 row 9: UDP blocked between the two: nobody hosting instead helps, no router tip.
    Facts d;
    d.stage = Stage::NoGameData;
    d.guest_nat = Nat::Cone;
    line = LogLine(d, "Hunter");
    CHECK(Has(line, "join failed (no_game_data)") && !Has(line, "you host") && !Has(line, "Optional") && !Has(line, "VPN"));
    CHECK(Has(TitleEnglish(d, "Hunter"), "Connected to Hunter"));
    // The upnp words
    Facts u;
    u.host_side = true;
    u.upnp = Upnp::Failed;
    CHECK(Has(LogLine(u, ""), "UPnP did not open it"));
    u.upnp = Upnp::Mapped;
    u.host_port_open = Tri::Yes;
    CHECK(Has(LogLine(u, ""), "open_but_silent") && Has(LogLine(u, ""), "a firewall on this PC"));
}

static void Watch() {
    PunchWatch w;
    w.Start(0x0100007f, 0x1234, Nat::Strict, false, false, 0);
    w.Start(0x0200007f, 0x1234, Nat::Unknown, false, false, 0);
    CHECK(w.Failed(59.9).empty());
    w.Connected(0x0200007f);
    // A repeated code: the newest deadline and the facts it carries
    w.Start(0x0100007f, 0x1234, Nat::Unknown, true, true, 30);
    auto out = w.Failed(60);
    CHECK(out.empty() && w.Size() == 1);  // the joined one ended silently
    out = w.Failed(90);
    CHECK(out.size() == 1 && out[0].nat == Nat::Strict && out[0].ipv6 && out[0].tagged && w.Size() == 0);
    CHECK(w.Failed(200).empty());
    for (std::uint32_t i = 0; i < 40; ++i) w.Start(i + 1, 1, Nat::Cone, false, false, 0);
    CHECK(w.Size() == PunchWatch::kMax);
}

int main() {
    Tags();
    Every();
    Lines();
    Watch();
    std::puts("party-online-verdict-test: ok");
    return 0;
}
