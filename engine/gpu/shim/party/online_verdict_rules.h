// Nightwatch online features, game side: the verdict of a failed direct join. One plain line for both games' logs and a
// short text for the guest's screen: what stopped the join (as far as this side can know it), what the relay of last
// resort did (online_relay.h: carried the join, tried and failed, not available, off), what works without a router change
// (the other player hosts), a router setting last as an optional tip. Pure rules for online_ask.cpp (the guest's title)
// and party_runtime.cpp (the host's punch towards a guest), with the native test party-online-verdict-test.
//
// What each side knows: the guest its own NAT type (STUN), whether it has IPv6, whether the host's code carries IPv6,
// that no path to the host's port answered and whether the launcher sees the host live; the host its own NAT type,
// whether its port is open (UPnP, a forward, a public address) and, with the guest's connection code, the guest's NAT
// type and whether it has IPv6 (the code's "@<nat>[+6]" suffix, GuestTag).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace party::online::verdict {

/// A side's NAT as its game measured it: Unknown (not measured or not told), Blocked (no STUN answer at all: UDP to the
/// Internet does not get out), Open (a public address), Cone (hole punching can work), Strict (symmetric: every
/// destination sees another port, so the port a STUN server reports is not the one a peer has to use).
enum class Nat : std::uint8_t { Unknown, Blocked, Open, Cone, Strict };
enum class Tri : std::uint8_t { Unknown, No, Yes };
/// The host's UPnP attempt, for the optional tip.
enum class Upnp : std::uint8_t { Unknown, Off, Failed, Mapped };

/// The words of party_status.json "reach" (online_ask_rules.h ReachWord) and of a guest code's suffix.
inline Nat NatOf(const std::string& word) {
    if (word == "open") return Nat::Open;
    if (word == "cone") return Nat::Cone;
    if (word == "hard") return Nat::Strict;
    if (word == "blocked") return Nat::Blocked;
    return Nat::Unknown;
}
inline const char* NatWord(Nat n) {
    switch (n) {
    case Nat::Open: return "open";
    case Nat::Cone: return "cone";
    case Nat::Strict: return "hard";
    case Nat::Blocked: return "blocked";
    default: return "";
    }
}
/// For a log line.
inline const char* NatName(Nat n) {
    switch (n) {
    case Nat::Open: return "open";
    case Nat::Cone: return "cone";
    case Nat::Strict: return "strict";
    case Nat::Blocked: return "UDP blocked";
    default: return "unknown";
    }
}

/// What a guest's connection code tells the host besides the endpoint: "<code>@<nat word>[+6]" (the host's launcher adds
/// the suffix from the guest's mailbox message, which carries the guest's party_status.json "reach"; a code without one
/// is as before).
struct GuestTag {
    std::string code;  // the code itself
    Nat nat = Nat::Unknown;
    bool ipv6 = false;    // the guest also has an IPv6 endpoint
    bool tagged = false;  // the code came with a suffix: through the launchers' online features (their mailbox)
};
inline GuestTag SplitGuestTag(const std::string& token) {
    GuestTag t;
    const std::size_t at = token.find('@');
    t.code = token.substr(0, at);
    while (!t.code.empty() && t.code.back() == ' ') t.code.pop_back();
    if (at == std::string::npos) return t;
    t.tagged = true;
    std::string rest = token.substr(at + 1);
    if (rest.size() >= 2 && rest.compare(rest.size() - 2, 2, "+6") == 0) {
        t.ipv6 = true;
        rest.resize(rest.size() - 2);
    }
    t.nat = NatOf(rest);
    return t;
}
inline std::string JoinGuestTag(const std::string& code, Nat nat, bool ipv6) {
    const std::string word = NatWord(nat);
    if (word.empty() && !ipv6) return code;
    return code + "@" + word + (ipv6 ? "+6" : "");
}

/// What the relay of last resort did for this join (online_relay_rules.h Outcome; on the host's side: Worked = the party
/// is on the relay, NotAvailable = it is not). Only the texts below use it; Judge does not depend on it.
enum class Relay : std::uint8_t { Unknown, Off, NotAvailable, Trying, Worked, Failed };

/// How far the join got.
enum class Stage : std::uint8_t {
    NoLink,      // no path to the host answered (the title's wait ran out; the host's punch ended)
    NoGameData,  // the link is up (TCP) but the game's own data (UDP) does not get through (F2 row 9)
};

struct Facts {
    bool host_side = false;  // whose log / screen
    Stage stage = Stage::NoLink;
    Nat guest_nat = Nat::Unknown, host_nat = Nat::Unknown;
    Tri host_port_open = Tri::Unknown;  // the host's party port answers from the Internet (UPnP, a forward, a public address)
    Tri host_live = Tri::Unknown;       // guest side: the launcher sees the host's party (its hello) for this code
    bool guest_ipv6 = false, host_ipv6 = false;
    Upnp upnp = Upnp::Unknown;  // host side
    Relay relay = Relay::Unknown;
    std::string relay_why;  // Failed: why (party_srelay.h failure_text)
    std::uint16_t port = 9307;  // the host's party port (the optional tip)
};

enum class Cause : std::uint8_t {
    NotHosting,     // guest side: the launcher sees no party for this code (not hosting, an old code)
    GuestBlocked,   // the guest's network lets no UDP out and the host's port is not open
    GuestStrict,    // the guest's NAT is strict and the host's port is not open: punching cannot meet
    HostStrict,     // the host's NAT is strict and its port is not open
    BothStrict,
    PunchFailed,    // no strict NAT known, the host's port is not open, punching still did not get through
    OpenButSilent,  // the host's port should be open, yet nothing arrived (a firewall, a second router)
    NoGameData,
};

/// The other player hosting instead: works (the guest has a public address), may work (its router may open the port by
/// itself), or cannot help (its network lets no UDP out, or UDP is blocked between the two whoever hosts).
enum class Swap : std::uint8_t { No, Maybe, Yes };

struct Verdict {
    Cause cause = Cause::PunchFailed;
    Swap swap = Swap::Maybe;
    bool ipv6_tried = false;  // both sides have IPv6 and that path did not answer either
    bool router_tip = false;  // a port forward / UPnP on the host's router would make direct joins work
};

inline Verdict Judge(const Facts& f) {
    Verdict v;
    v.ipv6_tried = f.guest_ipv6 && f.host_ipv6 && f.stage == Stage::NoLink;
    v.swap = f.guest_nat == Nat::Open ? Swap::Yes : f.guest_nat == Nat::Blocked ? Swap::No : Swap::Maybe;
    if (f.stage == Stage::NoGameData) {
        v.cause = Cause::NoGameData;
        v.swap = Swap::No;
        v.ipv6_tried = false;
        return v;
    }
    if (!f.host_side && f.host_live == Tri::No) {
        v.cause = Cause::NotHosting;
        v.ipv6_tried = false;
        return v;
    }
    const bool host_open = f.host_port_open == Tri::Yes || f.host_nat == Nat::Open;
    if (host_open) v.cause = Cause::OpenButSilent;
    else if (f.guest_nat == Nat::Blocked) v.cause = Cause::GuestBlocked;
    else if (f.guest_nat == Nat::Strict && f.host_nat == Nat::Strict) v.cause = Cause::BothStrict;
    else if (f.guest_nat == Nat::Strict) v.cause = Cause::GuestStrict;
    else if (f.host_nat == Nat::Strict) v.cause = Cause::HostStrict;
    else v.cause = Cause::PunchFailed;
    // A guest whose network lets no UDP out cannot be reached by any port the host opens either.
    v.router_tip = !host_open && f.guest_nat != Nat::Blocked;
    return v;
}

inline const char* CauseName(Cause c) {
    switch (c) {
    case Cause::NotHosting: return "not_hosting";
    case Cause::GuestBlocked: return "guest_blocked";
    case Cause::GuestStrict: return "guest_strict";
    case Cause::HostStrict: return "host_strict";
    case Cause::BothStrict: return "both_strict";
    case Cause::PunchFailed: return "punch_failed";
    case Cause::OpenButSilent: return "open_but_silent";
    case Cause::NoGameData: return "no_game_data";
    }
    return "?";
}

/// The relay of last resort's sentence for the log line ("" when unknown).
inline std::string RelayLine(const Facts& f) {
    if (f.host_side) {
        switch (f.relay) {
        case Relay::Worked: return " This party is on the relay of last resort: a guest whose launcher has one gets in through it.";
        case Relay::Unknown: return "";
        default: return " This party is not on the relay of last resort (it needs the launcher's online features and the relay option).";
        }
    }
    switch (f.relay) {
    case Relay::Off: return " The relay of last resort is off (the launcher's network option \"Relay to Frankfurt server as a last measure\").";
    case Relay::NotAvailable: return " No relay of last resort was available (it needs the launcher's online features and an Internet party code).";
    case Relay::Trying: return " The relay of last resort is being tried.";
    case Relay::Worked: return " The relay of last resort carries the join instead.";
    case Relay::Failed: return " The relay of last resort was tried too and did not get through" + (f.relay_why.empty() ? std::string() : ": " + f.relay_why) + ".";
    default: return "";
    }
}

/// The one line for the log (after "Online: " / the party's own prefix), starting "join failed (<cause>): ". `other`:
/// how this log names the other player (the host's name on the guest's side, "the guest at 203.0.113.7" on the host's).
inline std::string LogLine(const Facts& f, const std::string& other) {
    const Verdict v = Judge(f);
    const std::string o = other.empty() ? std::string(f.host_side ? "the guest" : "the host") : other;
    const std::string host_router = f.host_side ? "your router" : "the host's router";
    const std::string host_port = f.host_side ? "your party port " + std::to_string(f.port) : "the host's party port";
    const std::string guest_router = f.host_side ? "the guest's router" : "your router";
    const char* strict = " gives every connection another port (strict NAT)";
    std::string cause;
    switch (v.cause) {
    case Cause::NotHosting:
        cause = "the launcher sees no party of " + o + " for this code (not hosting now, an old code, or their online features off)";
        break;
    case Cause::GuestBlocked:
        cause = (f.host_side ? std::string("the guest's network") : std::string("your network")) +
                " lets no UDP out to the Internet and " + host_port + " is not open";
        break;
    case Cause::GuestStrict: cause = guest_router + strict + " and " + host_port + " is not open, so hole punching cannot meet"; break;
    case Cause::HostStrict: cause = host_router + strict + " and " + host_port + " is not open, so hole punching cannot meet"; break;
    case Cause::BothStrict:
        cause = "both routers give every connection another port (strict NAT) and " + host_port + " is not open, so hole punching cannot meet";
        break;
    case Cause::PunchFailed:
        cause = host_port + " is not open and hole punching did not get through (a firewall on either side, or a router that changes the port)";
        break;
    case Cause::OpenButSilent:
        cause = host_port + " should be open, but nothing arrived there: a firewall on " + (f.host_side ? "this PC" : "the host's PC") +
                " or a second router in front of " + (f.host_side ? "yours" : "theirs");
        break;
    case Cause::NoGameData:
        cause = "the party link is up, but the game's own data (UDP) does not get through: a firewall or the network blocks UDP";
        break;
    }
    if (v.ipv6_tried) cause += "; IPv6 was tried too and did not answer";
    std::string line = std::string("join failed (") + CauseName(v.cause) + "): " +
                       (f.host_side ? o + " could not reach this party directly: " : "can't reach " + o + " directly: ") + cause + ".";
    if (v.cause == Cause::NotHosting) return line + " What works: check the party with " + o + "; or you host and " + o + " joins you.";
    line += RelayLine(f);
    if (v.swap == Swap::Yes)
        line += std::string(" What works without a router change: ") +
                (f.host_side ? "the guest hosts and you join it (its connection is open)."
                             : "you host and " + o + " joins you (your connection is open).");
    else if (v.swap == Swap::Maybe)
        line += std::string(" What works without a router change: ") +
                (f.host_side ? "the guest hosts and you join it (works if its router opens ports on its own)."
                             : "you host and " + o + " joins you (works if your router opens ports on its own).");
    if (v.router_tip) {
        const char* upnp = f.upnp == Upnp::Off      ? " (UPnP is off for this game)"
                           : f.upnp == Upnp::Failed ? " (UPnP did not open it: see the UPnP line above)"
                                                    : "";
        line += " Optional: UPnP or a port forward of UDP+TCP " + std::to_string(f.port) + " on " + host_router +
                " makes direct joins work" + upnp + "; the launcher's \"Check my connection\" has the router steps.";
    }
    return line;
}

/// The guest's title dialog (OK / CANCEL), English: the cause in one or two short lines, what the relay of last resort
/// did, what works, then the buttons. Five short lines. `host`: its cleaned name ("" unknown).
inline std::string TitleEnglish(const Facts& f, const std::string& host) {
    const Verdict v = Judge(f);
    const std::string h = host.empty() ? std::string("the host") : host;
    std::string s;
    switch (v.cause) {
    case Cause::GuestBlocked: s = "Can't reach " + h + ": this network lets no game data\n(UDP) out, and their port is not open."; break;
    case Cause::GuestStrict: s = "Can't reach " + h + ": your router has a strict NAT\nand their port is not open."; break;
    case Cause::HostStrict: s = "Can't reach " + h + ": their router has a strict NAT\nand their port is not open."; break;
    case Cause::BothStrict: s = "Can't reach " + h + ": both routers have a strict NAT\nand no port is open."; break;
    case Cause::OpenButSilent: s = "Can't reach " + h + ": their port should be open,\nbut nothing answers (a firewall?)."; break;
    case Cause::NoGameData: s = "Connected to " + h + ", but the game's data\ndoes not get through."; break;
    default: s = "Can't reach " + h + ": their port is not open\nand hole punching did not get through."; break;
    }
    switch (f.relay) {
    case Relay::Off: s += "\nThe relay is off (launcher network options)."; break;
    case Relay::NotAvailable: s += "\nNo relay server was available."; break;
    case Relay::Trying: s += "\nTrying the relay server..."; break;
    case Relay::Worked: s += "\nThe relay server is carrying the join."; break;
    case Relay::Failed: s += "\nThe relay server did not get through either."; break;
    default: break;
    }
    if (v.swap != Swap::No) s += "\nWhat works: you host instead.";
    return s + "\nOK: try again.  CANCEL: play offline.";
}

/// The same in Russian (the port's second language).
inline std::string TitleRussian(const Facts& f, const std::string& host) {
    const Verdict v = Judge(f);
    const std::string h = host.empty() ? std::string("хосту") : host;
    std::string s;
    switch (v.cause) {
    case Cause::GuestBlocked: s = "Нет связи с " + h + ": эта сеть не выпускает данные игры\n(UDP), а порт хоста закрыт."; break;
    case Cause::GuestStrict: s = "Нет связи с " + h + ": у вашего роутера строгий NAT,\nа порт хоста закрыт."; break;
    case Cause::HostStrict: s = "Нет связи с " + h + ": у роутера хоста строгий NAT,\nа его порт закрыт."; break;
    case Cause::BothStrict: s = "Нет связи с " + h + ": у обоих роутеров строгий NAT,\nоткрытого порта нет."; break;
    case Cause::OpenButSilent: s = "Нет связи с " + h + ": порт хоста должен быть открыт,\nно ответа нет (брандмауэр?)."; break;
    case Cause::NoGameData: s = "Связь с " + h + " есть, но данные игры\nне проходят."; break;
    default: s = "Нет связи с " + h + ": порт хоста закрыт,\nа пробить соединение не удалось."; break;
    }
    switch (f.relay) {
    case Relay::Off: s += "\nРетранслятор выключен (сетевые настройки лаунчера)."; break;
    case Relay::NotAvailable: s += "\nСервер-ретранслятор недоступен."; break;
    case Relay::Trying: s += "\nПробуем сервер-ретранслятор..."; break;
    case Relay::Worked: s += "\nСвязь идёт через сервер-ретранслятор."; break;
    case Relay::Failed: s += "\nСервер-ретранслятор тоже не помог."; break;
    default: break;
    }
    if (v.swap != Swap::No) s += "\nПоможет: создайте группу сами.";
    return s + "\nOK: ещё раз.  ОТМЕНА: играть офлайн.";
}

/// The host's punch towards a guest (60 s): an entry ends once, when it ran out without a member connected from that
/// guest's address.
class PunchWatch {
public:
    struct Entry {
        std::uint32_t addr = 0;  // the guest's IPv4 address (network order)
        std::uint16_t port = 0;  // its port (network order)
        Nat nat = Nat::Unknown;
        bool ipv6 = false;
        bool tagged = false;  // GuestTag::tagged: the code came through the launchers' online features
        bool joined = false;  // a member connected from that address while the punch ran
        double until = 0;
    };
    /// A punch started (or started again: the newest facts and deadline count).
    void Start(std::uint32_t addr, std::uint16_t port, Nat nat, bool ipv6, bool tagged, double now, double life_s = 60.0) {
        for (Entry& e : entries_)
            if (e.addr == addr && e.port == port) {
                if (nat != Nat::Unknown) e.nat = nat;
                e.ipv6 = e.ipv6 || ipv6;
                e.tagged = e.tagged || tagged;
                e.until = now + life_s;
                return;
            }
        if (entries_.size() >= kMax) entries_.erase(entries_.begin());
        Entry e;
        e.addr = addr;
        e.port = port;
        e.nat = nat;
        e.ipv6 = ipv6;
        e.tagged = tagged;
        e.until = now + life_s;
        entries_.push_back(e);
    }
    /// A member is connected from `addr` now: the punches towards that address worked.
    void Connected(std::uint32_t addr) {
        for (Entry& e : entries_)
            if (e.addr == addr) e.joined = true;
    }
    /// The punches that ran out by `now` without a member from their address (each once); the joined ones go silently.
    std::vector<Entry> Failed(double now) {
        std::vector<Entry> out;
        for (auto it = entries_.begin(); it != entries_.end();) {
            if (now >= it->until) {
                if (!it->joined) out.push_back(*it);
                it = entries_.erase(it);
            } else {
                ++it;
            }
        }
        return out;
    }
    std::size_t Size() const { return entries_.size(); }
    static constexpr std::size_t kMax = 16;

private:
    std::vector<Entry> entries_;
};

}  // namespace party::online::verdict
