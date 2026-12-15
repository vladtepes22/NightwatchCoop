// SPDX-License-Identifier: GPL-3.0-or-later
// Nightwatch: the relay of last resort (tools/relay-server), the game's side. When a guest reaches its host neither
// directly (IPv4, IPv6, hole punching) nor through a member (party_route.h), everything it sends its host, the party
// link's reliable UDP stream included, goes through a small UDP relay the project runs, under the host's IPv4 key, as
// the member relay does: the layers above see no change. Beside Router: net_socket.cpp asks this table first (port_send,
// the party port's reader); party/online_relay.cpp decides when (switch, token, the guest's wait).
//
// Wire to the relay (tools/relay-server/relay.js), magic 0xf9 (0xfa link / discovery, 0xfb host relay, 0xfc member
// relay, 0xfe probes, 0xff game):
//   [f9 'O'][token 90]([cookie 8])  open    [f9 'K' 0 0]  keepalive    [f9 'D'][peer u32][payload]  data
//   [f9 'c'][cookie 8]  the relay's address check: the open is sent again with the cookie
//   [f9 'o'][peer u32][flags]   [f9 'k'][flags]            [f9 'd'][peer u32]([addr 4][port 2] to the host)[payload]
//   [f9 'x'][code]([peer u32])  refusal
// The token (Worker-signed, short-lived, one party id and a role) only opens a session at the relay. A guest's data
// carries its own id at the relay (from 'o'); the host's names the guest.
//
// End to end, inside the relay's payload (the relay sees only these opaque bytes):
//   A  guest -> host  ['A'][cn 16][Ya 32]                     the PAKE's first message (resent every second)
//   I  guest -> host  ['I'][ticket 8][cn 16][Ya 32]          the same under an invader's one-off secret (below)
//   B  host -> guest  ['B'][cn 16][Yb 32][confirm 16]         its answer (cached: a resent A costs no curve work)
//   S  both ways      ['S'][counter u64][mac 16][ciphertext]  one sealed datagram (XChaCha20-Poly1305, AD = 'S'+counter)
// and directly between the two PCs (the guest probing whether the direct path works now):
//   [f9 'P'][peer u32][counter u64][mac 16]   guest -> host's party port (MAC over the 14-byte header, probe keys)
//   [f9 'Q'][peer u32][counter u64][mac 16]   the same once the guest hears the answers: both directions work
//   [f9 'p'][peer u32][counter u64][mac 16]   host -> guest, only when P / Q came from the very endpoint the relay
//                                             names for that peer (then the host's key for the guest stays the same)
// The PAKE is the member relay's CPace on X25519 (party_crypto.h), under a key of its own from the party's relay key
// (keyed BLAKE2b, "nightwatch server relay v1"): generator g = cpace_generator(key, cn), K = X25519, ISK = BLAKE2b-256(
// "nw srelay isk v1" || cn || Ya || Yb || K); confirm = MAC(ISK, "nw srelay confirm v1" || cn || Ya || Yb); the two
// direction keys BLAKE2b-256(label || ISK). The relay cannot learn the key: it would need the party code and gets no
// offline test; each guess costs it a handshake with a player's game (the host answers kHandshakeRate a second in
// all, a guest gives up a handshake after kMaxBadAnswers wrong answers). Counters: one per direction from 1, a 64-wide
// replay window; every handshake has fresh keys.
//
// An invader of a party with a password has neither the party code nor the password, so no party key: the host's
// launcher gives it a one-off secret (32 random bytes, sealed launcher to launcher) and the host's game the same
// (add_ticket). Its handshake is I: the PAKE under a key from that secret alone (BLAKE2b-256("nw srelay ticket key v1"
// || secret); the ticket id on the wire is BLAKE2b-256("nw srelay ticket id v1" || secret)[0..8]), so it never matches
// the party key's transcripts in either direction. A ticket admits one relay session (the first that proves it), within
// kTicketLife; the session is marked (ticket_session) so the party link takes only an invader's HELLO from it.
//
// Paths: a guest that uses the relay keeps probing the host's party port every kProbeEvery; while answers come
// (kDirectHold), its datagrams to the host go direct again and its probes say so (Q); the host goes direct for that
// guest only on Q, so neither side sends into a path that works one way only (both keep the relay session alive with
// keepalives). The host keys a relayed guest by the address the relay saw it at (the same key a direct datagram from
// it would have), so the party link and the game keep one peer across the switch.
// A guest that sends through the relay and hears nothing sealed from its host for kHostQuiet (the host restarted and
// lost the session) proves the key again by itself.
// Pure state machine plus a mutex: no sockets, no threads (party-srelay-test drives a host, guests and a relay).
#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "party_route.h"  // Wire, RClock

namespace bbnet::udp {

constexpr std::uint8_t kSRelayMagic = 0xf9;
inline bool is_srelay_frame(const std::uint8_t* d, std::size_t n) { return n >= 2 && d[0] == kSRelayMagic; }

class ServerRelay {
public:
    // The party runtime's primitives (party_crypto.h, monocypher), injected so this file needs no crypto of its own.
    struct Crypto {
        std::function<void(const std::uint8_t key[32], const std::uint8_t sid[16], std::uint8_t g[32])> generator;
        std::function<bool(const std::uint8_t scalar[32], const std::uint8_t point[32], std::uint8_t out[32])> x25519;
        std::function<void(const std::uint8_t* d, std::size_t n, std::uint8_t out[32])> hash;  // BLAKE2b-256
        std::function<void(const std::uint8_t key[32], const std::uint8_t* d, std::size_t n, std::uint8_t out[16])> mac;
        // XChaCha20-Poly1305: cipher = text's size; mac 16 bytes. open: false when forged.
        std::function<void(const std::uint8_t key[32], const std::uint8_t nonce[24], const std::uint8_t* ad, std::size_t adn,
                           const std::uint8_t* text, std::size_t n, std::uint8_t* cipher, std::uint8_t mac[16])>
            seal;
        std::function<bool(const std::uint8_t key[32], const std::uint8_t nonce[24], const std::uint8_t* ad, std::size_t adn,
                           const std::uint8_t* cipher, std::size_t n, const std::uint8_t mac[16], std::uint8_t* text)>
            open;
        std::function<void(void* out, std::size_t n)> random;
    };
    using Key = std::array<std::uint8_t, 32>;

    enum class Role : std::uint8_t { Off, Host, Guest };
    // Guest: Idle (ready, not in use) -> Opening -> Handshake -> Ready; Failed (why: Failure) until it is engaged again.
    // Host: Opening -> Ready (registered); Failed when the relay refuses or never answers (it keeps trying).
    enum class State : std::uint8_t { Off, Idle, Opening, Handshake, Ready, Failed };
    enum class Failure : std::uint8_t { None, NoAnswer, BadToken, Expired, Full, NoHost, HostSilent, WrongKey, Lost };
    static const char* state_name(State s);
    static const char* failure_text(Failure f);

    static constexpr std::size_t kTokenLen = 90;
    static constexpr std::size_t kMaxSessions = 16;  // host: relayed guests (live and half-open)
    static constexpr auto kOpenRetry = std::chrono::seconds(1);
    static constexpr auto kOpenGiveUp = std::chrono::seconds(10);
    static constexpr auto kKeepalive = std::chrono::seconds(20);
    static constexpr auto kRelaySilent = std::chrono::seconds(50);   // nothing from the relay: open again
    static constexpr auto kHandshakeRetry = std::chrono::seconds(1);
    static constexpr auto kHandshakeGiveUp = std::chrono::seconds(12);
    static constexpr auto kRetryAfterFail = std::chrono::seconds(30);  // guest: an engaged relay that failed tries again
    static constexpr auto kProbeEvery = std::chrono::seconds(2);
    static constexpr auto kDirectHold = std::chrono::seconds(6);
    static constexpr auto kSessionIdle = std::chrono::seconds(60);
    static constexpr auto kTakeOverQuiet = std::chrono::seconds(3);  // a session's key moves to a new one after this silence
    static constexpr double kHandshakeRate = 10;                       // host: handshakes per second in all (burst twice)
    static constexpr int kMaxBadAnswers = 3;                           // guest: wrong B answers before a handshake fails
    static constexpr auto kHostQuiet = std::chrono::seconds(10);     // guest: sent through the relay, nothing back
    static constexpr auto kRefusalTrust = std::chrono::seconds(3);   // guest: "no session" counts after this silence
    static constexpr std::size_t kTicketIdLen = 8;
    static constexpr std::size_t kMaxTickets = 8;                    // host: invaders' secrets not used yet (the oldest goes)
    static constexpr auto kTicketLife = std::chrono::minutes(10);

    ServerRelay();

    // The host: register with the relay at relay_addr:relay_port (network order) under `token` and serve relayed
    // guests. `base`: the party's relay key (party_crypto relay_key_for); the PAKE key is derived from it here.
    // `loopback_ok`: a relayed guest may sit on 127.0.0.0/8 (local tests, a relay on loopback).
    void host(std::uint32_t relay_addr, std::uint16_t relay_port, std::vector<std::uint8_t> token, const Key& base,
              Crypto c, RClock::time_point now);
    // A guest of the host at key host_addr:host_port (as the game knows it): ready, not in use until engage().
    // `ticket`: base is an invader's one-off secret from the host's launcher, not a party key (the I handshake).
    void guest(std::uint32_t relay_addr, std::uint16_t relay_port, std::vector<std::uint8_t> token, const Key& base,
               std::uint32_t host_addr, std::uint16_t host_port, Crypto c, RClock::time_point now, bool ticket = false);
    // Host: one relayed invader may prove `secret` instead of the party's key: one session, within kTicketLife.
    void add_ticket(const Key& secret, RClock::time_point now);
    // A fresh token (and maybe another relay address) for the next opening; the session in use stays. Host: a token of
    // another party id (the party's new code, a new mailbox) registers again at once under it.
    void set_token(std::uint32_t relay_addr, std::uint16_t relay_port, std::vector<std::uint8_t> token,
                   RClock::time_point now = RClock::now());
    // Host: the party's relay key changed (a new party code): new handshakes take the new key.
    void rekey(const Key& base);
    // Guest: use the relay now (the direct paths failed for a while); idempotent. disengage: back to Idle.
    void engage(RClock::time_point now);
    void disengage();
    void stop();
    // Host: a connected party member's link is at this endpoint (never given to a relayed guest's new session).
    void set_member_check(std::function<bool(std::uint32_t addr, std::uint16_t port)> member);

    // ---- datagrams ----
    // A datagram for key to_addr:to_port. True: this table took it (sent through the relay); false: send it as usual
    // (also while a guest's relay opens or proves the key: an invader's only dial may work directly).
    bool outgoing(std::uint32_t to_addr, std::uint16_t to_port, const std::uint8_t* d, std::size_t n, RClock::time_point now,
                  std::vector<Wire>* out);
    enum class In : std::uint8_t { NotOurs, Consumed, Deliver };
    // An IPv4 datagram from from_addr:from_port. Deliver: *data from key *src_addr:*src_port goes to the layers above.
    In incoming(std::uint32_t from_addr, std::uint16_t from_port, const std::uint8_t* d, std::size_t n, RClock::time_point now,
                std::vector<std::uint8_t>* data, std::uint32_t* src_addr, std::uint16_t* src_port, std::vector<Wire>* out);
    // Retries, keepalives, probes, expiry.
    void poll(RClock::time_point now, std::vector<Wire>* out);

    // ---- status ----
    struct Status {
        Role role = Role::Off;
        State state = State::Off;
        Failure failure = Failure::None;
        bool engaged = false;   // guest: in use (or trying)
        bool direct = false;    // guest: the direct path answers, datagrams go direct now
        bool ever_ready = false;  // guest: the relay carried us at least once in this run
        bool was_ready = false;   // guest: ... at least once since it was engaged (it is opening or proving the key again)
        std::size_t sessions = 0;  // host: relayed guests with a confirmed session
        std::uint64_t up = 0, down = 0;  // datagrams sealed out / opened in
    };
    Status status(RClock::time_point now = RClock::now()) const;
    // Guest: datagrams to the host go through the relay now (Ready and not direct).
    bool carrying(RClock::time_point now = RClock::now()) const;
    // Host: the relayed guests' keys (confirmed sessions) and whether each is on the direct path now.
    struct Guest {
        std::uint32_t addr = 0;
        std::uint16_t port = 0;
        bool direct = false;
    };
    std::vector<Guest> guests(RClock::time_point now = RClock::now()) const;
    bool relayed(std::uint32_t addr, std::uint16_t port) const;
    // Host: the session at this key proved an invader's ticket, not the party's key.
    bool ticket_session(std::uint32_t addr, std::uint16_t port) const;
    std::vector<std::string> take_notes();

private:
    struct Replay {
        std::uint64_t top = 0, mask = 0;
        bool any = false;
        bool accept(std::uint64_t c);
    };
    struct Keys {
        Key send{}, recv{};    // S frames
        Key psend{}, precv{};  // P / p probes (a MAC: they carry nothing)
        std::uint64_t send_ctr = 0;
        Replay recv_win;
    };
    struct Session {  // host side, by relay peer id
        std::uint32_t peer = 0;
        std::uint32_t addr = 0;
        std::uint16_t port = 0;
        std::array<std::uint8_t, 16> cn{};
        std::vector<std::uint8_t> b_frame;  // the B answer (resent for a repeated A)
        Keys k;
        std::uint64_t probe_ctr = 0;
        Replay probe_win;
        bool confirmed = false;
        bool left = false;  // the relay no longer knows this guest: nothing is sent for it, its key stays its own
        bool ticket = false;  // it came with an invader's ticket (tid)
        bool direct_noted = false;  // "reached directly" was logged and the way back to the relay was not yet
        std::array<std::uint8_t, kTicketIdLen> tid{};
        RClock::time_point created{}, last{}, direct_until{};
        std::uint64_t up = 0, down = 0;
    };
    struct Ticket {
        std::array<std::uint8_t, kTicketIdLen> id{};
        Key key{};
        RClock::time_point expires{};
        bool used = false;
        std::uint32_t peer = 0;  // the relay session that proved it
    };
    void note(std::string s);
    void derive_pake_key(const Key& base);
    void derive_ticket(const Key& secret, Key* key, std::array<std::uint8_t, kTicketIdLen>* id) const;
    Ticket* find_ticket(const std::uint8_t* id, std::uint32_t peer, RClock::time_point now);
    void send_open(RClock::time_point now, std::vector<Wire>* out);
    bool start_handshake(RClock::time_point now);
    void send_hello(RClock::time_point now, std::vector<Wire>* out);
    void relay_wire(std::vector<std::uint8_t> f, std::vector<Wire>* out) const;
    void data_frame(std::uint32_t peer, const std::vector<std::uint8_t>& inner, std::vector<Wire>* out) const;
    std::vector<std::uint8_t> seal_s(Keys& k, const std::uint8_t* d, std::size_t n);
    bool open_s(Keys& k, const std::uint8_t* f, std::size_t n, std::vector<std::uint8_t>* text);
    void isk_keys(const std::uint8_t* cn, const std::uint8_t* ya, const std::uint8_t* yb, const std::uint8_t* kk, bool host_side,
                  Keys* keys, std::uint8_t confirm[16]);
    std::vector<std::uint8_t> probe_frame(char type, std::uint32_t peer, const Key& key, std::uint64_t ctr) const;
    bool probe_ok(const std::uint8_t* d, std::size_t n, const Key& key, std::uint32_t* peer, std::uint64_t* ctr) const;
    void fail(Failure f, RClock::time_point now);
    void host_on_inner(std::uint32_t peer, std::uint32_t ga, std::uint16_t gp, const std::uint8_t* d, std::size_t n,
                       RClock::time_point now, std::vector<std::uint8_t>* data, std::uint32_t* sa, std::uint16_t* sp,
                       std::vector<Wire>* out, In* res);
    bool key_allowed(std::uint32_t peer, std::uint32_t a, std::uint16_t p, RClock::time_point now) const;

    mutable std::mutex mu_;
    std::vector<std::string> notes_;
    Role role_ = Role::Off;
    State st_ = State::Off;
    Failure failure_ = Failure::None;
    Crypto c_;
    Key pake_key_{};
    std::uint32_t relay_addr_ = 0;
    std::uint16_t relay_port_ = 0;
    std::vector<std::uint8_t> token_;
    bool loopback_ok_ = false;
    std::function<bool(std::uint32_t, std::uint16_t)> member_;
    RClock::time_point opened_at_{}, open_sent_{}, keepalive_sent_{}, relay_heard_{}, failed_at_{};
    bool open_ok_ = false;
    std::array<std::uint8_t, 8> cookie_{};  // the relay's address check for our source ('c'), sent with every open
    bool have_cookie_ = false;
    std::uint64_t up_ = 0, down_ = 0;
    // guest
    std::uint32_t h_addr_ = 0;
    std::uint16_t h_port_ = 0;
    bool engaged_ = false, host_present_ = false, ever_ready_ = false, was_ready_ = false, saw_no_host_ = false;
    std::uint32_t peer_ = 0;  // our id at the relay
    bool ticket_ = false;      // our key is an invader's ticket: the I handshake with tid_
    std::array<std::uint8_t, kTicketIdLen> tid_{};
    std::array<std::uint8_t, 16> cn_{};
    std::array<std::uint8_t, 32> ya_s_{}, ya_{};
    Keys gk_;
    RClock::time_point hs_started_{}, hello_sent_{}, probe_sent_{}, direct_until_{};
    RClock::time_point host_heard_{};  // the last sealed datagram or probe answer from the host
    RClock::time_point unanswered_since_{};  // the first datagram sent through the relay since then ({}: none)
    int bad_answers_ = 0;
    std::uint64_t probe_ctr_ = 0;
    Replay probe_win_;
    bool was_direct_ = false;
    // host
    std::map<std::uint32_t, Session> sessions_;  // by relay peer id
    std::vector<Ticket> tickets_;
    double hs_tokens_ = 2 * kHandshakeRate;
    RClock::time_point hs_at_{};
};

// The party port's one table (net_socket.cpp asks it; party/online_relay.cpp configures it).
ServerRelay& server_relay();

}  // namespace bbnet::udp
