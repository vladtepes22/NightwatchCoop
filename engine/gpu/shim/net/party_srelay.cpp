// SPDX-License-Identifier: GPL-3.0-or-later
// Nightwatch: the relay of last resort, the game's side (party_srelay.h).
#include "party_srelay.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace bbnet::udp {

namespace {

constexpr std::uint8_t kOpen = 'O', kOpenOk = 'o', kKeep = 'K', kKeepOk = 'k', kData = 'D', kDataIn = 'd', kRefuse = 'x';
constexpr std::uint8_t kCookie = 'c';
constexpr std::size_t kCookieLen = 8;
constexpr std::uint8_t kProbeOut = 'P', kProbeBoth = 'Q', kProbeAck = 'p';
constexpr std::uint8_t kErrBadToken = 1, kErrExpired = 2, kErrNoSession = 3, kErrNoHost = 4, kErrFull = 5,
                       kErrUnknownPeer = 7;
constexpr std::size_t kASize = 1 + 16 + 32, kBSize = 1 + 16 + 32 + 16, kSHeader = 1 + 8 + 16;
constexpr std::size_t kISize = kASize + ServerRelay::kTicketIdLen;
constexpr std::size_t kProbeSize = 2 + 4 + 8 + 16;

void put32(std::vector<std::uint8_t>& v, std::uint32_t x) {
    for (int i = 3; i >= 0; --i) v.push_back(static_cast<std::uint8_t>(x >> (8 * i)));
}
void put64(std::vector<std::uint8_t>& v, std::uint64_t x) {
    for (int i = 7; i >= 0; --i) v.push_back(static_cast<std::uint8_t>(x >> (8 * i)));
}
std::uint32_t get32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) << 24 | static_cast<std::uint32_t>(p[1]) << 16 |
           static_cast<std::uint32_t>(p[2]) << 8 | p[3];
}
std::uint64_t get64(const std::uint8_t* p) { return static_cast<std::uint64_t>(get32(p)) << 32 | get32(p + 4); }
void append(std::vector<std::uint8_t>& v, const char* label) { v.insert(v.end(), label, label + std::strlen(label)); }
bool equal16(const std::uint8_t* a, const std::uint8_t* b) {
    std::uint8_t d = 0;
    for (int i = 0; i < 16; ++i) d |= static_cast<std::uint8_t>(a[i] ^ b[i]);
    return d == 0;
}
void nonce_of(std::uint64_t ctr, std::uint8_t n[24]) {
    std::memset(n, 0, 24);
    for (int i = 0; i < 8; ++i) n[i] = static_cast<std::uint8_t>(ctr >> (8 * i));
}
std::string ep(std::uint32_t a, std::uint16_t p) { return key_text(a, p); }
bool loopback(std::uint32_t a_nbo) { return (a_nbo & 0xff) == 127; }

constexpr const char* kLabelKey = "nightwatch server relay v1";
constexpr const char* kLabelIsk = "nw srelay isk v1";
constexpr const char* kLabelConfirm = "nw srelay confirm v1";
constexpr const char* kLabelG2H = "nw srelay g2h v1";
constexpr const char* kLabelH2G = "nw srelay h2g v1";
constexpr const char* kLabelPG2H = "nw srelay probe g2h v1";
constexpr const char* kLabelPH2G = "nw srelay probe h2g v1";
constexpr const char* kLabelTicketKey = "nw srelay ticket key v1";
constexpr const char* kLabelTicketId = "nw srelay ticket id v1";

}  // namespace

const char* ServerRelay::state_name(State s) {
    switch (s) {
    case State::Off: return "off";
    case State::Idle: return "idle";
    case State::Opening: return "opening";
    case State::Handshake: return "handshake";
    case State::Ready: return "ready";
    case State::Failed: return "failed";
    }
    return "?";
}

const char* ServerRelay::failure_text(Failure f) {
    switch (f) {
    case Failure::None: return "";
    case Failure::NoAnswer: return "the relay server did not answer";
    case Failure::BadToken: return "the relay server refused our token";
    case Failure::Expired: return "our relay token had expired";
    case Failure::Full: return "the relay server is full";
    case Failure::NoHost: return "the host is not on the relay server";
    case Failure::HostSilent: return "the host did not answer through the relay server";
    case Failure::WrongKey: return "the answer through the relay server did not prove the party's key";
    case Failure::Lost: return "the relay server lost our session";
    }
    return "?";
}

bool ServerRelay::Replay::accept(std::uint64_t c) {
    if (c == 0) return false;
    if (!any || c > top) {
        const std::uint64_t shift = any ? c - top : 64;
        mask = shift >= 64 ? 1 : (mask << shift) | 1;
        top = c;
        any = true;
        return true;
    }
    const std::uint64_t back = top - c;
    if (back >= 64 || (mask >> back) & 1) return false;
    mask |= 1ull << back;
    return true;
}

ServerRelay::ServerRelay() = default;

void ServerRelay::note(std::string s) {
    notes_.push_back("server relay: " + std::move(s));
    if (notes_.size() > 64) notes_.erase(notes_.begin());
}

std::vector<std::string> ServerRelay::take_notes() {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<std::string> v;
    v.swap(notes_);
    return v;
}

void ServerRelay::derive_pake_key(const Key& base) {
    // The PAKE's own key: BLAKE2b-256(label || the party's relay key), so its transcripts never match the member relay's.
    std::vector<std::uint8_t> m;
    append(m, kLabelKey);
    m.insert(m.end(), base.begin(), base.end());
    c_.hash(m.data(), m.size(), pake_key_.data());
}

// An invader's one-off secret: the PAKE key of its handshake and the id that names it on the wire, each a hash of its
// own of the secret (neither gives the other, and neither is a party key's).
void ServerRelay::derive_ticket(const Key& secret, Key* key, std::array<std::uint8_t, kTicketIdLen>* id) const {
    std::vector<std::uint8_t> m;
    append(m, kLabelTicketKey);
    m.insert(m.end(), secret.begin(), secret.end());
    c_.hash(m.data(), m.size(), key->data());
    m.clear();
    append(m, kLabelTicketId);
    m.insert(m.end(), secret.begin(), secret.end());
    std::uint8_t h[32];
    c_.hash(m.data(), m.size(), h);
    std::memcpy(id->data(), h, id->size());
}

void ServerRelay::add_ticket(const Key& secret, RClock::time_point now) {
    std::lock_guard<std::mutex> lk(mu_);
    if (role_ != Role::Host) return;
    Ticket t;
    derive_ticket(secret, &t.key, &t.id);
    t.expires = now + kTicketLife;
    for (auto i = tickets_.begin(); i != tickets_.end();)
        i = (now >= i->expires || i->id == t.id) ? tickets_.erase(i) : std::next(i);
    // Full: the oldest one no session has proved goes (the launcher gives out few: its own limits come first).
    if (tickets_.size() >= kMaxTickets) {
        auto victim = tickets_.end();
        for (auto i = tickets_.begin(); i != tickets_.end(); ++i)
            if (!i->used && (victim == tickets_.end() || i->expires < victim->expires)) victim = i;
        tickets_.erase(victim == tickets_.end() ? tickets_.begin() : victim);
    }
    tickets_.push_back(t);
}

// Host: the ticket an I handshake names, while it is good for this relay session (not expired; not another's).
ServerRelay::Ticket* ServerRelay::find_ticket(const std::uint8_t* id, std::uint32_t peer, RClock::time_point now) {
    for (Ticket& t : tickets_)
        if (std::memcmp(t.id.data(), id, t.id.size()) == 0) return now < t.expires && (!t.used || t.peer == peer) ? &t : nullptr;
    return nullptr;
}

void ServerRelay::host(std::uint32_t ra, std::uint16_t rp, std::vector<std::uint8_t> token, const Key& base, Crypto c,
                       RClock::time_point now) {
    std::lock_guard<std::mutex> lk(mu_);
    c_ = std::move(c);
    derive_pake_key(base);
    tickets_.clear();
    role_ = Role::Host;
    relay_addr_ = ra;
    relay_port_ = rp;
    token_ = std::move(token);
    loopback_ok_ = loopback(ra);
    st_ = State::Opening;
    failure_ = Failure::None;
    opened_at_ = now;
    open_sent_ = {};
    sessions_.clear();
    hs_at_ = now;
    note("host: registering with the relay server at " + ep(ra, rp) + " (guests that reach us no other way come through it)");
}

void ServerRelay::guest(std::uint32_t ra, std::uint16_t rp, std::vector<std::uint8_t> token, const Key& base,
                        std::uint32_t ha, std::uint16_t hp, Crypto c, RClock::time_point, bool ticket) {
    std::lock_guard<std::mutex> lk(mu_);
    c_ = std::move(c);
    ticket_ = ticket;
    if (ticket) derive_ticket(base, &pake_key_, &tid_);
    else derive_pake_key(base);
    role_ = Role::Guest;
    relay_addr_ = ra;
    relay_port_ = rp;
    token_ = std::move(token);
    loopback_ok_ = loopback(ra);
    h_addr_ = ha;
    h_port_ = hp;
    st_ = State::Idle;
    engaged_ = false;
    failure_ = Failure::None;
}

void ServerRelay::set_token(std::uint32_t ra, std::uint16_t rp, std::vector<std::uint8_t> token, RClock::time_point now) {
    std::lock_guard<std::mutex> lk(mu_);
    const bool moved = ra != relay_addr_ || rp != relay_port_;
    // The token's party id (bytes 2..17, tools/relay-server/token.js): another one is the party's new code (its new
    // mailbox). The relay keeps our session under the old id until we open again, so a host registers again at once:
    // guests of the new code find it there, and the old code's sessions are gone with the old registration.
    const bool other_party = role_ == Role::Host && token_.size() == kTokenLen && token.size() == kTokenLen &&
                             !std::equal(token_.begin() + 2, token_.begin() + 18, token.begin() + 2);
    token_ = std::move(token);
    if (moved) {
        relay_addr_ = ra;
        relay_port_ = rp;
        loopback_ok_ = loopback(ra);
        note("the relay server moved to " + ep(ra, rp));
    }
    if (other_party) {
        note("host: the party has a new code: registering with the relay server again under it");
        sessions_.clear();
    }
    // A host refused for its token (or moved, or with a new code): register again with the new one at once.
    if (role_ == Role::Host && (moved || other_party || st_ == State::Failed)) {
        st_ = State::Opening;
        opened_at_ = now;
        open_sent_ = {};
    }
}

void ServerRelay::rekey(const Key& base) {
    std::lock_guard<std::mutex> lk(mu_);
    if (role_ != Role::Host) return;
    derive_pake_key(base);
    // Half-open sessions answered under the old key go; confirmed ones keep their own keys until the new registration.
    for (auto i = sessions_.begin(); i != sessions_.end();) i = i->second.confirmed ? std::next(i) : sessions_.erase(i);
}

void ServerRelay::engage(RClock::time_point now) {
    std::lock_guard<std::mutex> lk(mu_);
    if (role_ != Role::Guest || engaged_) return;
    engaged_ = true;
    was_ready_ = false;
    st_ = State::Opening;
    failure_ = Failure::None;
    opened_at_ = now;
    open_sent_ = {};
    saw_no_host_ = false;
    note("guest: the host is out of reach directly; trying the relay server at " + ep(relay_addr_, relay_port_));
}

void ServerRelay::disengage() {
    std::lock_guard<std::mutex> lk(mu_);
    if (role_ != Role::Guest || !engaged_) return;
    engaged_ = false;
    st_ = State::Idle;
    note("guest: not using the relay server any more");
}

void ServerRelay::stop() {
    std::lock_guard<std::mutex> lk(mu_);
    role_ = Role::Off;
    st_ = State::Off;
    engaged_ = false;
    sessions_.clear();
    tickets_.clear();
    token_.clear();
}

void ServerRelay::set_member_check(std::function<bool(std::uint32_t, std::uint16_t)> member) {
    std::lock_guard<std::mutex> lk(mu_);
    member_ = std::move(member);
}

void ServerRelay::fail(Failure f, RClock::time_point now) {
    if (st_ == State::Failed && failure_ == f) return;
    st_ = State::Failed;
    failure_ = f;
    failed_at_ = now;
    note(std::string(role_ == Role::Host ? "host: " : "guest: ") + failure_text(f) +
         (role_ == Role::Guest ? "; the direct paths go on, the relay is tried again in 30 s" : ""));
}

void ServerRelay::relay_wire(std::vector<std::uint8_t> f, std::vector<Wire>* out) const {
    Wire w;
    w.addr = relay_addr_;
    w.port = relay_port_;
    w.data = std::move(f);
    out->push_back(std::move(w));
}

void ServerRelay::data_frame(std::uint32_t peer, const std::vector<std::uint8_t>& inner, std::vector<Wire>* out) const {
    std::vector<std::uint8_t> f{kSRelayMagic, kData};
    f.reserve(6 + inner.size());
    put32(f, peer);
    f.insert(f.end(), inner.begin(), inner.end());
    relay_wire(std::move(f), out);
}

void ServerRelay::send_open(RClock::time_point now, std::vector<Wire>* out) {
    if (token_.size() != kTokenLen) return;
    std::vector<std::uint8_t> f{kSRelayMagic, kOpen};
    f.insert(f.end(), token_.begin(), token_.end());
    if (have_cookie_) f.insert(f.end(), cookie_.begin(), cookie_.end());
    relay_wire(std::move(f), out);
    open_sent_ = now;
}

// Guest: a new handshake (fresh nonce and key share) in the session the relay has for us.
bool ServerRelay::start_handshake(RClock::time_point now) {
    st_ = State::Handshake;
    hs_started_ = now;
    hello_sent_ = {};
    bad_answers_ = 0;
    unanswered_since_ = {};
    c_.random(cn_.data(), cn_.size());
    c_.random(ya_s_.data(), ya_s_.size());
    std::uint8_t g[32];
    c_.generator(pake_key_.data(), cn_.data(), g);
    if (c_.x25519(ya_s_.data(), g, ya_.data())) return true;
    fail(Failure::WrongKey, now);
    return false;
}

void ServerRelay::send_hello(RClock::time_point now, std::vector<Wire>* out) {
    std::vector<std::uint8_t> a{static_cast<std::uint8_t>(ticket_ ? 'I' : 'A')};
    if (ticket_) a.insert(a.end(), tid_.begin(), tid_.end());
    a.insert(a.end(), cn_.begin(), cn_.end());
    a.insert(a.end(), ya_.begin(), ya_.end());
    data_frame(peer_, a, out);
    hello_sent_ = now;
}

void ServerRelay::isk_keys(const std::uint8_t* cn, const std::uint8_t* ya, const std::uint8_t* yb, const std::uint8_t* kk,
                           bool host_side, Keys* keys, std::uint8_t confirm[16]) {
    std::vector<std::uint8_t> m;
    append(m, kLabelIsk);
    m.insert(m.end(), cn, cn + 16);
    m.insert(m.end(), ya, ya + 32);
    m.insert(m.end(), yb, yb + 32);
    m.insert(m.end(), kk, kk + 32);
    std::uint8_t isk[32];
    c_.hash(m.data(), m.size(), isk);
    m.clear();
    append(m, kLabelConfirm);
    m.insert(m.end(), cn, cn + 16);
    m.insert(m.end(), ya, ya + 32);
    m.insert(m.end(), yb, yb + 32);
    c_.mac(isk, m.data(), m.size(), confirm);
    auto derive = [&](const char* label, Key* out) {
        std::vector<std::uint8_t> d;
        append(d, label);
        d.insert(d.end(), isk, isk + 32);
        c_.hash(d.data(), d.size(), out->data());
    };
    Key g2h, h2g, pg2h, ph2g;
    derive(kLabelG2H, &g2h);
    derive(kLabelH2G, &h2g);
    derive(kLabelPG2H, &pg2h);
    derive(kLabelPH2G, &ph2g);
    *keys = Keys{};
    keys->send = host_side ? h2g : g2h;
    keys->recv = host_side ? g2h : h2g;
    keys->psend = host_side ? ph2g : pg2h;
    keys->precv = host_side ? pg2h : ph2g;
    std::memset(isk, 0, sizeof isk);
}

std::vector<std::uint8_t> ServerRelay::seal_s(Keys& k, const std::uint8_t* d, std::size_t n) {
    std::vector<std::uint8_t> f{'S'};
    put64(f, ++k.send_ctr);
    f.resize(kSHeader + n);
    std::uint8_t nonce[24];
    nonce_of(k.send_ctr, nonce);
    c_.seal(k.send.data(), nonce, f.data(), 9, d, n, f.data() + kSHeader, f.data() + 9);
    return f;
}

bool ServerRelay::open_s(Keys& k, const std::uint8_t* f, std::size_t n, std::vector<std::uint8_t>* text) {
    if (n < kSHeader || f[0] != 'S') return false;
    const std::uint64_t ctr = get64(f + 1);
    if (ctr == 0) return false;
    // A counter far behind the window, or one seen: dropped before any work.
    if (k.recv_win.any && ctr + 64 <= k.recv_win.top) return false;
    std::uint8_t nonce[24];
    nonce_of(ctr, nonce);
    text->resize(n - kSHeader);
    if (!c_.open(k.recv.data(), nonce, f, 9, f + kSHeader, n - kSHeader, f + 9, text->data())) return false;
    return k.recv_win.accept(ctr);
}

std::vector<std::uint8_t> ServerRelay::probe_frame(char type, std::uint32_t peer, const Key& key, std::uint64_t ctr) const {
    std::vector<std::uint8_t> f{kSRelayMagic, static_cast<std::uint8_t>(type)};
    put32(f, peer);
    put64(f, ctr);
    std::uint8_t mac[16];
    c_.mac(key.data(), f.data(), f.size(), mac);
    f.insert(f.end(), mac, mac + 16);
    return f;
}

bool ServerRelay::probe_ok(const std::uint8_t* d, std::size_t n, const Key& key, std::uint32_t* peer, std::uint64_t* ctr) const {
    if (n != kProbeSize) return false;
    std::uint8_t mac[16];
    c_.mac(key.data(), d, 14, mac);
    if (!equal16(mac, d + 14)) return false;
    *peer = get32(d + 2);
    *ctr = get64(d + 6);
    return true;
}

bool ServerRelay::key_allowed(std::uint32_t peer, std::uint32_t a, std::uint16_t p, RClock::time_point now) const {
    if (a == 0 || p == 0) return false;
    const std::uint8_t first = static_cast<std::uint8_t>(a & 0xff);
    if (first == 0 || first >= 224) return false;  // this network, multicast, reserved, broadcast
    if (loopback(a) && !loopback_ok_) return false;
    if (a == relay_addr_ && p == relay_port_) return false;
    bool ours = false;
    for (const auto& [id, s] : sessions_) {
        if (s.addr != a || s.port != p) continue;
        ours = true;
        // Another live, confirmed session has this key: a new one takes it over only after it went quiet.
        if (id != peer && s.confirmed && now - s.last < kTakeOverQuiet) return false;
    }
    // A party member's link is at this endpoint (not through us): never redirect its traffic into the relay.
    if (!ours && member_ && member_(a, p)) return false;
    return true;
}

bool ServerRelay::outgoing(std::uint32_t ta, std::uint16_t tp, const std::uint8_t* d, std::size_t n, RClock::time_point now,
                           std::vector<Wire>* out) {
    std::lock_guard<std::mutex> lk(mu_);
    if (role_ == Role::Guest) {
        if (!engaged_ || ta != h_addr_ || tp != h_port_) return false;
        // Until the host proved the key through the relay, datagrams go their usual way: an invader engages from its
        // first dial and its link does not dial again, so holding them back would end a dial that works directly
        // whenever the relay is slow, down, or has no host (the host's relay off). Through the relay once Ready.
        if (st_ != State::Ready || direct_until_ > now) return false;
        data_frame(peer_, seal_s(gk_, d, n), out);
        ++up_;
        if (unanswered_since_ == RClock::time_point{}) unanswered_since_ = now;
        return true;
    }
    if (role_ == Role::Host) {
        for (auto& [peer, s] : sessions_) {
            if (!s.confirmed || s.left || s.addr != ta || s.port != tp) continue;
            if (s.direct_until > now) return false;
            data_frame(peer, seal_s(s.k, d, n), out);
            ++s.down;
            ++up_;
            return true;
        }
    }
    return false;
}

ServerRelay::In ServerRelay::incoming(std::uint32_t fa, std::uint16_t fp, const std::uint8_t* d, std::size_t n,
                                      RClock::time_point now, std::vector<std::uint8_t>* data, std::uint32_t* sa,
                                      std::uint16_t* sp, std::vector<Wire>* out) {
    if (!is_srelay_frame(d, n)) return In::NotOurs;
    std::lock_guard<std::mutex> lk(mu_);
    if (role_ == Role::Off) return In::NotOurs;
    const bool from_relay = fa == relay_addr_ && fp == relay_port_;
    const std::uint8_t type = d[1];
    if (!from_relay) {
        // Direct probes between host and guest.
        if (role_ == Role::Host && (type == kProbeOut || type == kProbeBoth) && n == kProbeSize) {
            const std::uint32_t peer = get32(d + 2);
            auto it = sessions_.find(peer);
            std::uint32_t pp = 0;
            std::uint64_t ctr = 0;
            if (it == sessions_.end() || !it->second.confirmed || it->second.addr != fa || it->second.port != fp ||
                !probe_ok(d, n, it->second.k.precv, &pp, &ctr) || !it->second.probe_win.accept(ctr))
                return In::Consumed;
            Session& s = it->second;
            s.last = now;
            // Q: the guest hears our answers too, so both directions work; on P alone we only answer.
            if (type == kProbeBoth) {
                const bool was = s.direct_until > now;
                s.direct_until = now + kDirectHold;
                if (!was) {
                    s.direct_noted = true;
                    note("host: the relayed guest at " + ep(fa, fp) + " is reached directly now (its probes go both ways)");
                }
            }
            Wire w;
            w.addr = fa;
            w.port = fp;
            w.data = probe_frame(kProbeAck, peer, s.k.psend, ++s.probe_ctr);
            out->push_back(std::move(w));
            return In::Consumed;
        }
        if (role_ == Role::Guest && type == kProbeAck && fa == h_addr_ && fp == h_port_ && st_ == State::Ready) {
            std::uint32_t pp = 0;
            std::uint64_t ctr = 0;
            if (probe_ok(d, n, gk_.precv, &pp, &ctr) && pp == peer_ && probe_win_.accept(ctr)) {
                direct_until_ = now + kDirectHold;
                host_heard_ = now;
                unanswered_since_ = {};
            }
            return In::Consumed;
        }
        return In::NotOurs;  // not from our relay: another party port's frame, or junk; the layers below drop it
    }
    relay_heard_ = now;
    if (type == kCookie && n == 2 + kCookieLen) {
        // The relay's address check: the next open carries the cookie (poll sends it; a repeated cookie changes nothing).
        if (st_ == State::Opening && (!have_cookie_ || std::memcmp(cookie_.data(), d + 2, kCookieLen) != 0)) {
            std::memcpy(cookie_.data(), d + 2, kCookieLen);
            have_cookie_ = true;
            open_sent_ = {};
        }
        return In::Consumed;
    }
    if (type == kOpenOk && n == 7) {
        if (st_ != State::Opening) return In::Consumed;
        open_ok_ = true;
        host_present_ = d[6] & 1;
        if (role_ == Role::Host) {
            st_ = State::Ready;
            failure_ = Failure::None;
            keepalive_sent_ = now;
            note("host: registered with the relay server");
            return In::Consumed;
        }
        peer_ = get32(d + 2);
        if (!start_handshake(now)) return In::Consumed;
        note(std::string("guest: session open at the relay server") +
             (host_present_ ? "; the host is there, proving the party's key" : "; the host is not there yet"));
        return In::Consumed;
    }
    if (type == kKeepOk && n == 3) {
        host_present_ = d[2] & 1;
        return In::Consumed;
    }
    if (type == kRefuse && n >= 3) {
        const std::uint8_t code = d[2];
        if (code == kErrBadToken || code == kErrExpired || code == kErrFull) {
            if (st_ == State::Opening)
                fail(code == kErrBadToken ? Failure::BadToken : code == kErrExpired ? Failure::Expired : Failure::Full, now);
        } else if (code == kErrNoSession) {
            // A refusal is not authenticated: while sealed datagrams or probe answers from the host keep coming, the
            // guest's session is plainly there and a "no session" (a forged source address) changes nothing.
            const bool alive = role_ == Role::Guest && st_ == State::Ready && now - host_heard_ < kRefusalTrust;
            if ((st_ == State::Ready || st_ == State::Handshake) && !alive) {
                note(std::string(role_ == Role::Host ? "host" : "guest") +
                     ": the relay server does not know our session (it restarted?): opening again");
                st_ = State::Opening;
                opened_at_ = now;
                open_sent_ = {};
            }
        } else if (code == kErrNoHost) {
            saw_no_host_ = true;
            host_present_ = false;
        } else if (code == kErrUnknownPeer && n == 7 && role_ == Role::Host) {
            // The session stays until it goes quiet or the guest's next one is confirmed: the guest (still a party
            // member at this endpoint, key_allowed) comes back under a new id after a relay restart.
            auto it = sessions_.find(get32(d + 3));
            if (it != sessions_.end() && !it->second.left) {
                it->second.left = true;
                note("host: the relayed guest at " + ep(it->second.addr, it->second.port) + " left the relay server");
            }
        }
        return In::Consumed;
    }
    if (type != kDataIn || n < 7) return In::Consumed;
    const std::uint32_t peer = get32(d + 2);
    In res = In::Consumed;
    if (role_ == Role::Host) {
        if (n < 13) return In::Consumed;
        std::uint32_t ga = 0;
        std::uint16_t gp = 0;
        std::memcpy(&ga, d + 6, 4);
        std::memcpy(&gp, d + 10, 2);
        host_on_inner(peer, ga, gp, d + 12, n - 12, now, data, sa, sp, out, &res);
        return res;
    }
    // Guest: from its host.
    const std::uint8_t* in = d + 6;
    const std::size_t m = n - 6;
    if (in[0] == 'B' && m == kBSize && st_ == State::Handshake && std::memcmp(in + 1, cn_.data(), 16) == 0) {
        std::uint8_t kk[32], confirm[16];
        Keys keys;
        if (!c_.x25519(ya_s_.data(), in + 17, kk)) return In::Consumed;
        isk_keys(cn_.data(), ya_.data(), in + 17, kk, false, &keys, confirm);
        std::memset(kk, 0, sizeof kk);
        if (!equal16(confirm, in + 49)) {
            // Each wrong answer is one guess at the party's key by whoever sent it: a few, then this handshake is over.
            if (++bad_answers_ >= kMaxBadAnswers) fail(Failure::WrongKey, now);
            else failure_ = Failure::WrongKey;  // reported if no good answer follows (the give-up below)
            return In::Consumed;
        }
        gk_ = keys;
        st_ = State::Ready;
        failure_ = Failure::None;
        ever_ready_ = true;
        was_ready_ = true;
        keepalive_sent_ = now;
        probe_sent_ = now;
        direct_until_ = {};
        was_direct_ = false;
        probe_ctr_ = 0;  // new probe keys: their counters and the window start again (the host's session is new too)
        probe_win_ = Replay{};
        host_heard_ = now;
        unanswered_since_ = {};
        note(std::string("guest: the host proved ") + (ticket_ ? "this invasion's one-off key" : "the party's key") +
             " through the relay server: the party link goes through it now "
             "(sealed end to end)");
        return In::Consumed;
    }
    if (in[0] == 'S' && st_ == State::Ready) {
        if (!open_s(gk_, in, m, data)) return In::Consumed;
        host_heard_ = now;
        unanswered_since_ = {};
        *sa = h_addr_;
        *sp = h_port_;
        ++down_;
        return In::Deliver;
    }
    return In::Consumed;
}

void ServerRelay::host_on_inner(std::uint32_t peer, std::uint32_t ga, std::uint16_t gp, const std::uint8_t* in, std::size_t m,
                                RClock::time_point now, std::vector<std::uint8_t>* data, std::uint32_t* sa,
                                std::uint16_t* sp, std::vector<Wire>* out, In* res) {
    if (m < 1) return;
    const bool by_ticket = in[0] == 'I' && m == kISize;
    if ((in[0] == 'A' && m == kASize) || by_ticket) {
        const std::uint8_t* cn = in + (by_ticket ? 1 + kTicketIdLen : 1);
        const std::uint8_t* ya = cn + 16;
        auto it = sessions_.find(peer);
        if (it != sessions_.end() && it->second.ticket == by_ticket && std::memcmp(it->second.cn.data(), cn, 16) == 0) {
            if (it->second.addr == ga && it->second.port == gp) data_frame(peer, it->second.b_frame, out);  // a resent A
            return;
        }
        // An invader's handshake: under its ticket's key, and only while that ticket is good for this relay session.
        const Ticket* ticket = by_ticket ? find_ticket(in + 1, peer, now) : nullptr;
        if (by_ticket && !ticket) return;
        const Key& key = ticket ? ticket->key : pake_key_;
        if (!key_allowed(peer, ga, gp, now)) {
            note("host: refused a relayed guest at " + ep(ga, gp) + " (that address is a member's, ours or not a guest's)");
            return;
        }
        // One new handshake per relay session a second (a guest starts one only after a give-up, kHandshakeGiveUp /
        // kHostQuiet): anyone with the party's mailbox id gets guest tokens, and its few seats at the relay must not
        // use up the budget below for the guest that has the key.
        if (it != sessions_.end() && now - it->second.created < kHandshakeRetry) return;
        // Handshakes cost a curve operation: a budget for all of them.
        const double dt = std::chrono::duration<double>(now - hs_at_).count();
        hs_at_ = now;
        hs_tokens_ = std::min(2 * kHandshakeRate, hs_tokens_ + dt * kHandshakeRate);
        if (hs_tokens_ < 1) return;
        hs_tokens_ -= 1;
        if (it == sessions_.end() && sessions_.size() >= kMaxSessions) {
            // Full: an unconfirmed session (a guest that never proved the key) makes room, the oldest first.
            auto victim = sessions_.end();
            for (auto j = sessions_.begin(); j != sessions_.end(); ++j)
                if (!j->second.confirmed && (victim == sessions_.end() || j->second.created < victim->second.created)) victim = j;
            if (victim == sessions_.end()) return;
            sessions_.erase(victim);
        }
        Session s;
        s.peer = peer;
        s.addr = ga;
        s.port = gp;
        std::memcpy(s.cn.data(), cn, 16);
        s.created = s.last = now;
        if (ticket) {
            s.ticket = true;
            s.tid = ticket->id;
        }
        std::uint8_t yb_s[32], g[32], yb[32], kk[32], confirm[16];
        c_.random(yb_s, 32);
        c_.generator(key.data(), s.cn.data(), g);
        if (!c_.x25519(yb_s, g, yb) || !c_.x25519(yb_s, ya, kk)) return;  // a low-order point
        isk_keys(s.cn.data(), ya, yb, kk, true, &s.k, confirm);
        std::memset(yb_s, 0, sizeof yb_s);
        std::memset(kk, 0, sizeof kk);
        s.b_frame.push_back('B');
        s.b_frame.insert(s.b_frame.end(), s.cn.begin(), s.cn.end());
        s.b_frame.insert(s.b_frame.end(), yb, yb + 32);
        s.b_frame.insert(s.b_frame.end(), confirm, confirm + 16);
        data_frame(peer, s.b_frame, out);
        sessions_[peer] = std::move(s);
        return;
    }
    if (in[0] == 'S') {
        auto it = sessions_.find(peer);
        if (it == sessions_.end() || it->second.addr != ga || it->second.port != gp) return;
        Session& s = it->second;
        if (!open_s(s.k, in, m, data)) return;
        if (!s.confirmed && s.ticket) {
            // The ticket is this session's from now on: one invader, one session (another that proved it first keeps it).
            Ticket* t = find_ticket(s.tid.data(), peer, now);
            if (!t) {
                sessions_.erase(it);
                data->clear();
                return;
            }
            t->used = true;
            t->peer = peer;
        }
        s.last = now;
        s.left = false;
        ++s.up;
        ++down_;
        if (!s.confirmed) {
            s.confirmed = true;
            // It proved the key: an older session under the same key (the same guest before a relay restart) goes.
            for (auto j = sessions_.begin(); j != sessions_.end();)
                j = (j->first != peer && j->second.addr == ga && j->second.port == gp) ? sessions_.erase(j) : std::next(j);
            note(std::string("host: ") + (s.ticket ? "an invader" : "a guest") + " at " + ep(ga, gp) +
                 " joined through the relay server (sealed end to end)");
        }
        *sa = ga;
        *sp = gp;
        *res = In::Deliver;
    }
}

void ServerRelay::poll(RClock::time_point now, std::vector<Wire>* out) {
    std::lock_guard<std::mutex> lk(mu_);
    if (role_ == Role::Off) return;
    if (role_ == Role::Guest && !engaged_) return;
    if (st_ == State::Failed) {
        // A host refused for its token tries again too (a new token starts it at once, set_token): a refusal is not
        // authenticated, so one must not end the registration for good.
        if (now - failed_at_ < kRetryAfterFail) return;
        st_ = State::Opening;
        opened_at_ = now;
        open_sent_ = {};
        saw_no_host_ = false;
    }
    if (st_ == State::Opening) {
        if (now - opened_at_ > kOpenGiveUp) {
            fail(Failure::NoAnswer, now);
            return;
        }
        if (open_sent_ == RClock::time_point{} || now - open_sent_ >= kOpenRetry) send_open(now, out);
        return;
    }
    if (role_ == Role::Host) {
        // The way back: a guest whose direct path went quiet is carried by the relay server again (one line per change).
        for (auto& [peer, s] : sessions_) {
            if (!s.direct_noted || s.direct_until > now) continue;
            s.direct_noted = false;
            note("host: the direct path to the relayed guest at " + ep(s.addr, s.port) +
                 " stopped answering: back through the relay server");
        }
    }
    // Ready (host) or Handshake / Ready (guest): keep the relay's session and our NAT mapping alive.
    if (now - relay_heard_ > kRelaySilent) {
        note("nothing from the relay server for 50 s: opening again");
        st_ = State::Opening;
        opened_at_ = now;
        open_sent_ = {};
        return;
    }
    if (now - keepalive_sent_ >= kKeepalive) {
        relay_wire({kSRelayMagic, kKeep, 0, 0}, out);
        keepalive_sent_ = now;
    }
    if (role_ == Role::Host) {
        for (auto it = sessions_.begin(); it != sessions_.end();) {
            const Session& s = it->second;
            const bool idle = now - s.last > (s.confirmed ? kSessionIdle : kHandshakeGiveUp + std::chrono::seconds(3));
            if (idle && s.confirmed) note("host: the relayed guest at " + ep(s.addr, s.port) + " went quiet (60 s): session closed");
            it = idle ? sessions_.erase(it) : std::next(it);
        }
        return;
    }
    if (st_ == State::Handshake) {
        if (now - hs_started_ > kHandshakeGiveUp) {
            fail(failure_ == Failure::WrongKey ? Failure::WrongKey : saw_no_host_ ? Failure::NoHost : Failure::HostSilent, now);
            return;
        }
        if (hello_sent_ == RClock::time_point{} || now - hello_sent_ >= kHandshakeRetry) send_hello(now, out);
        return;
    }
    // Ready. Sent through the relay for a while and nothing sealed came back: the host no longer has our session (it
    // restarted). Prove the key again; a host that is gone ends that handshake and the usual pause follows.
    if (unanswered_since_ != RClock::time_point{} && now - unanswered_since_ > kHostQuiet && now - host_heard_ > kHostQuiet) {
        note("guest: nothing from the host through the relay server for 10 s (it restarted?): proving the party's key again");
        if (start_handshake(now)) send_hello(now, out);
        return;
    }
    // Probe the host's party port directly; follow the answers (Q once they come: the host goes direct on that).
    const bool direct = direct_until_ > now;
    if (now - probe_sent_ >= kProbeEvery) {
        Wire w;
        w.addr = h_addr_;
        w.port = h_port_;
        w.data = probe_frame(direct ? kProbeBoth : kProbeOut, peer_, gk_.psend, ++probe_ctr_);
        out->push_back(std::move(w));
        probe_sent_ = now;
    }
    if (direct != was_direct_) {
        was_direct_ = direct;
        note(direct ? "guest: the host answers directly now: datagrams go direct (the relay session stays as a spare)"
                    : "guest: the direct path stopped answering: back through the relay server");
    }
}

ServerRelay::Status ServerRelay::status(RClock::time_point now) const {
    std::lock_guard<std::mutex> lk(mu_);
    Status s;
    s.role = role_;
    s.state = st_;
    s.failure = failure_;
    s.engaged = engaged_;
    s.direct = role_ == Role::Guest && direct_until_ > now;
    s.ever_ready = ever_ready_;
    s.was_ready = was_ready_;
    for (const auto& [id, x] : sessions_) s.sessions += x.confirmed && !x.left ? 1 : 0;
    s.up = up_;
    s.down = down_;
    return s;
}

bool ServerRelay::carrying(RClock::time_point now) const {
    std::lock_guard<std::mutex> lk(mu_);
    return role_ == Role::Guest && engaged_ && st_ == State::Ready && direct_until_ <= now;
}

std::vector<ServerRelay::Guest> ServerRelay::guests(RClock::time_point now) const {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<Guest> v;
    for (const auto& [id, s] : sessions_)
        if (s.confirmed && !s.left) v.push_back(Guest{s.addr, s.port, s.direct_until > now});
    return v;
}

bool ServerRelay::ticket_session(std::uint32_t a, std::uint16_t p) const {
    std::lock_guard<std::mutex> lk(mu_);
    for (const auto& [id, s] : sessions_)
        if (s.confirmed && s.ticket && s.addr == a && s.port == p) return true;
    return false;
}

bool ServerRelay::relayed(std::uint32_t a, std::uint16_t p) const {
    std::lock_guard<std::mutex> lk(mu_);
    for (const auto& [id, s] : sessions_)
        if (s.confirmed && !s.left && s.addr == a && s.port == p) return true;
    return false;
}

ServerRelay& server_relay() {
    static ServerRelay* r = new ServerRelay;
    return *r;
}

}  // namespace bbnet::udp
