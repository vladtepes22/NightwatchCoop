// SPDX-License-Identifier: GPL-3.0-or-later
// PartyTransport implementations (party_transport.h): LocalHost over the in-process host
// service, RemoteGuest over PartyLink (A4 plugs its RPC and EVENT frames in).
#include "party_transport.h"

#include "bbnet_internal.h"
#include "from_api.h"
#include "party_host_service.h"
#include "party_util.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <map>
#include <mutex>
#include <thread>

namespace bbnet::party {

bool PartyTransport::ok_call(const char* kind, const json::Value& request, json::Value& reply, std::string& error,
                             int timeout_ms) {
    if (!rpc(kind, request, reply, error, timeout_ms)) return false;
    if (int_of(reply, "ResKind", -1) != 0) {
        error = str_of(reply, "Error");
        if (error.empty()) error = "refused (ResKind " + std::to_string(int_of(reply, "ResKind", -1)) + ")";
        return false;
    }
    return true;
}

// The one entry point for a call that reached the host (in-process or over PartyLink).
void host_handle(const Caller& caller, const std::string& kind, const json::Value& request, json::Value& reply) {
    if (kind == call::kHttp) {
        FromApi::instance().handle_json(caller, request, reply);
        return;
    }
    PartyHostService::instance().handle(caller, kind, request, reply);
}

// ---- LocalHost -----------------------------------------------------------------------------

struct LocalHost::Pump {
    std::mutex mu;
    std::atomic<bool> run{false};
    std::thread thread;
    EventHandler handler;
    std::string online_id;
};

LocalHost::LocalHost(PartyHostService& service, FromApi* api)
    : service_(service), api_(api), pump_(std::make_unique<Pump>()) {}

LocalHost::~LocalHost() { stop_events(); }

bool LocalHost::rpc(const char* kind, const json::Value& request, json::Value& reply, std::string& error, int) {
    Caller me{settings().online_id, 0};
    if (std::string(kind) == call::kHttp) {
        // The host's own game: its FROM API is answered here (http_hle calls FromApi directly;
        // this path serves tests and tools).
        if (!api_) {
            error = "no FromApi on this transport";
            return false;
        }
        api_->handle_json(me, request, reply);
        return true;
    }
    service_.handle(me, kind, request, reply);
    return true;
}

void LocalHost::start_events(const std::string& online_id, EventHandler handler) {
    stop_events();
    Pump& p = *pump_;
    {
        std::lock_guard<std::mutex> lk(p.mu);
        p.handler = std::move(handler);
        p.online_id = online_id;
    }
    p.run = true;
    PartyHostService* svc = &service_;
    Pump* pp = &p;
    p.thread = std::thread([svc, pp] {
        std::uint64_t cursor = 0;
        std::string id;
        {
            std::lock_guard<std::mutex> lk(pp->mu);
            id = pp->online_id;
        }
        while (pp->run.load()) {
            std::vector<json::Value> evs = svc->wait_events(id, cursor, 250);
            for (const json::Value& ev : evs) {
                if (!pp->run.load()) break;
                const auto eid = static_cast<std::uint64_t>(int_of(ev, "EventId", 0));
                EventHandler h;
                {
                    std::lock_guard<std::mutex> lk(pp->mu);
                    h = pp->handler;
                }
                if (party_trace()) log("party: event #%llu %s", static_cast<unsigned long long>(eid),
                                       str_of(ev, "Name").c_str());
                if (h) h(ev);
                cursor = eid > cursor ? eid : cursor;
                svc->ack_events(id, cursor);
            }
        }
    });
}

void LocalHost::stop_events() {
    Pump& p = *pump_;
    if (!p.run.exchange(false)) return;
    service_.wake_all();
    if (p.thread.joinable()) {
        if (p.thread.get_id() == std::this_thread::get_id()) p.thread.detach();
        else p.thread.join();
    }
}

// ---- RemoteGuest ---------------------------------------------------------------------------

struct RemoteGuest::State {
    std::mutex mu;
    RpcFn rpc;
    std::uint32_t host_addr = 0;
    std::uint16_t host_port = 0;
    bool host_loopback = false;
    std::string host_online;
    std::map<std::string, std::pair<std::uint32_t, std::uint16_t>> peers;  // set_peer_endpoint
    EventHandler handler;
    std::string online_id;
    std::uint64_t last_event = 0;
    bool events_on = false;
    std::shared_ptr<LocalHost> solo;  // set_solo(true)
    // Online features (friends.md F): before the party link is up, a request waits for it (one shared deadline from
    // the first such request) instead of failing at once, so the title keeps "Connecting to ... server" up meanwhile.
    std::condition_variable rpc_cv;
    std::chrono::steady_clock::time_point wait_until{};
    bool waited_out = false;
    bool retry_holds = false;      // set_retry_holds: a request after the wait ran out waits again (the player said yes)
    std::uint32_t retries = 0;     // requests that came after the wait ran out while retry_holds was on
};

RemoteGuest::RemoteGuest() : st_(std::make_shared<State>()) {}

void RemoteGuest::set_rpc(RpcFn fn) {
    {
        std::lock_guard<std::mutex> lk(st_->mu);
        st_->rpc = std::move(fn);
        // A new link is a new session with the host, which may have restarted since the last one (a Rejoin after Leave
        // or after it ended the party): its EventIds start at 1 again. With the old cursor its first events, the invites
        // among them, counted as resends and were dropped. PartyLink itself never delivers an event twice.
        st_->last_event = 0;
    }
    st_->rpc_cv.notify_all();
}

// BB_PARTY_LOGIN_WAIT: seconds a guest's request waits for the party link before it fails (default 30, 0 = fail at once
// as before).
static std::chrono::seconds login_wait() {
    static const long s = [] {
        const char* v = std::getenv("BB_PARTY_LOGIN_WAIT");
        const long n = v && *v ? std::strtol(v, nullptr, 10) : 30;
        return n < 0 ? 0L : n > 600 ? 600L : n;
    }();
    return std::chrono::seconds(s);
}

void RemoteGuest::set_retry_holds(bool on) {
    {
        std::lock_guard<std::mutex> lk(st_->mu);
        st_->retry_holds = on;
    }
    st_->rpc_cv.notify_all();  // off: a request held for the move fails now
}

std::uint32_t RemoteGuest::retries_after_wait() const {
    std::lock_guard<std::mutex> lk(st_->mu);
    return st_->retries;
}

bool RemoteGuest::link_wait_expired() const {
    std::lock_guard<std::mutex> lk(st_->mu);
    return st_->waited_out && !st_->rpc && !st_->solo;
}

bool RemoteGuest::link_waiting() const {
    std::lock_guard<std::mutex> lk(st_->mu);
    return (st_->waited_out || st_->wait_until != std::chrono::steady_clock::time_point{}) && !st_->rpc && !st_->solo;
}

void RemoteGuest::set_host_endpoint(std::uint32_t addr_nbo, std::uint16_t port, bool loopback) {
    std::lock_guard<std::mutex> lk(st_->mu);
    st_->host_addr = addr_nbo;
    st_->host_port = port;
    st_->host_loopback = loopback;
}

bool RemoteGuest::host_endpoint(std::uint32_t* addr_nbo, std::uint16_t* port) const {
    std::lock_guard<std::mutex> lk(st_->mu);
    if (!st_->host_addr || !st_->host_port) return false;
    *addr_nbo = st_->host_addr;
    *port = st_->host_port;
    return true;
}

void RemoteGuest::set_host_online_id(const std::string& id) {
    std::lock_guard<std::mutex> lk(st_->mu);
    st_->host_online = id;
}

void RemoteGuest::set_peer_endpoint(const std::string& online_id, std::uint32_t addr_nbo, std::uint16_t port) {
    std::lock_guard<std::mutex> lk(st_->mu);
    if (online_id.empty() || !addr_nbo) return;
    if (st_->peers.size() < 8 || st_->peers.count(online_id)) st_->peers[online_id] = {addr_nbo, port};
}

void RemoteGuest::clear_peer_endpoints() {
    std::lock_guard<std::mutex> lk(st_->mu);
    st_->peers.clear();
}

bool RemoteGuest::host_is_local() const {
    std::lock_guard<std::mutex> lk(st_->mu);
    return st_->host_loopback || st_->solo;  // solo: our own service is the host
}

// A record (or invite) naming the host gets the endpoint PartyLink reached the host at, whenever it
// differs from the advertised one: game traffic takes the path the link proved, never the advertised
// public endpoint. A LAN link (a router without hairpin NAT drops the public one; live: the bell join
// timed out after 48 s with 9 datagrams each way), a VPN link of any range (Tailscale 100.64/10,
// ZeroTier, Hamachi 25/8, Radmin 26/8; PR #6 report: a symmetric-NAT host over Tailscale advertised
// its router's address and port, and the join fell back to the guest's own world), or a host whose
// STUN-mapped port only fits the STUN server (symmetric NAT) while its forwarded port answers.
void RemoteGuest::fix_host_addresses(json::Value& v) const {
    std::uint32_t addr;
    std::uint16_t port;
    std::map<std::string, std::pair<std::uint32_t, std::uint16_t>> peers;
    {
        std::lock_guard<std::mutex> lk(st_->mu);
        addr = st_->host_addr;
        port = st_->host_port;
        peers = st_->peers;
    }
    // Another member's records (set_peer_endpoint): the endpoint we reach it at, whatever the host
    // listed (a member relaying for us; the generic fix-up below is the host's own).
    if (!peers.empty()) {
        auto fix_peer = [&](json::Value& r, const char* addr_key, const char* port_key) {
            if (r.type != json::Value::Type::Object) return;
            auto it = peers.find(str_of(r, "OnlineId"));
            if (it == peers.end()) return;
            r.set(addr_key, ip_text(it->second.first));
            r.set(port_key, static_cast<int>(it->second.second));
            if (r.find("MappedAddr")) {
                r.set("MappedAddr", ip_text(it->second.first));
                r.set("MappedPort", static_cast<int>(it->second.second));
            }
        };
        if (json::Value* members = const_cast<json::Value*>(v.find("Members")))
            if (members->type == json::Value::Type::Array)
                for (json::Value& m : members->array) fix_peer(m, "Addr", "Port");
        if (str_of(v, "Name") == "room_member_joined" ||
            (str_of(v, "Name").empty() && v.find("ResKind") && !v.find("Members") && !v.find("RoomId")))
            fix_peer(v, "Addr", "Port");
    }
    if (!addr) return;
    auto fix_record = [&](json::Value& r, const char* addr_key, const char* port_key) {
        if (r.type != json::Value::Type::Object) return;
        // A room member's STUN-mapped endpoint wins over its Addr in the guest's peer table
        // (peers_from_members), so it gets the link's endpoint too (live, Radmin: Addr was fixed, the
        // game still punched the host's STUN address and the join timed out).
        const std::string mapped = str_of(r, "MappedAddr");
        const bool mapped_ok = mapped.empty() || (ip_parse(mapped) == addr && (!port || int_of(r, "MappedPort", 0) == port));
        if (ip_parse(str_of(r, addr_key)) == addr && (!port || int_of(r, port_key, 0) == port) && mapped_ok) return;
        r.set(addr_key, ip_text(addr));
        if (port || int_of(r, port_key, 0) <= 0) r.set(port_key, static_cast<int>(port));
        if (!mapped_ok) {
            r.set("MappedAddr", ip_text(addr));
            r.set("MappedPort", static_cast<int>(port ? port : int_of(r, port_key, 0)));
        }
    };
    if (str_of(v, "Name").empty() && v.find("ResKind") && !v.find("Members") && !v.find("RoomId")) {  // signaling_resolve
        std::string host_online;
        {
            std::lock_guard<std::mutex> lk(st_->mu);
            host_online = st_->host_online;
        }
        if (!host_online.empty() && str_of(v, "OnlineId") == host_online) fix_record(v, "Addr", "Port");
        return;
    }
    if (str_of(v, "Name") == "guest_invite") {
        fix_record(v, "HostAddr", "HostPort");
        return;
    }
    // The host is the room's owner (member 1 in every room it made) and the only member whose
    // records the host service fills from its own endpoint.
    const long long owner = int_of(v, "OwnerMemberId", 1);
    if (json::Value* members = const_cast<json::Value*>(v.find("Members"))) {
        if (members->type == json::Value::Type::Array) {
            for (json::Value& m : members->array) {
                if (int_of(m, "MemberId", 0) == owner) fix_record(m, "Addr", "Port");
            }
        }
    }
    if (str_of(v, "Name") == "room_member_joined" && int_of(v, "MemberId", 0) == owner) fix_record(v, "Addr", "Port");
}

bool RemoteGuest::wait_ready(std::string& error) {
    std::unique_lock<std::mutex> lk(st_->mu);
    if (!st_->rpc && !st_->solo && !st_->waited_out && login_wait().count() > 0) {
        if (st_->wait_until == std::chrono::steady_clock::time_point{})
            st_->wait_until = std::chrono::steady_clock::now() + login_wait();
        st_->rpc_cv.wait_until(lk, st_->wait_until, [&] { return st_->rpc || st_->solo; });
        if (!st_->rpc && !st_->solo) st_->waited_out = true;
    } else if (!st_->rpc && !st_->solo && st_->waited_out && st_->retry_holds) {
        // The player answered the online question with YES (OK retries the login): wait for the link again, up to
        // 5 minutes, while the launcher moves the party; the title shows "Connecting ..." meanwhile.
        ++st_->retries;
        st_->rpc_cv.wait_for(lk, std::chrono::minutes(5), [&] { return st_->rpc || st_->solo || !st_->retry_holds; });
    }
    if (st_->rpc || st_->solo) return true;
    error = "no party link";
    return false;
}

bool RemoteGuest::rpc(const char* kind, const json::Value& request, json::Value& reply, std::string& error,
                      int timeout_ms) {
    if (!wait_ready(error)) return false;
    RpcFn fn;
    std::shared_ptr<LocalHost> solo;
    {
        std::lock_guard<std::mutex> lk(st_->mu);
        fn = st_->rpc;
        solo = st_->solo;
    }
    if (solo) return solo->rpc(kind, request, reply, error, timeout_ms);
    if (!fn) {
        error = "no party link";  // the link went down between the wait and here
        return false;
    }
    std::string reply_json;
    if (!fn(kind, json::dump(request, 0), reply_json, error, timeout_ms)) return false;
    if (!json::parse(reply_json, reply, error)) {
        error = "bad reply: " + error;
        return false;
    }
    if (std::string(kind) == call::kJoinRoom || std::string(kind) == call::kSignalingResolve)
        fix_host_addresses(reply);
    return true;
}

std::uint64_t RemoteGuest::on_link_event(const std::string& event_json) {
    json::Value ev;
    std::string err;
    if (!json::parse(event_json, ev, err) || ev.type != json::Value::Type::Object) return 0;
    const auto id = static_cast<std::uint64_t>(int_of(ev, "EventId", 0));
    EventHandler h;
    {
        std::lock_guard<std::mutex> lk(st_->mu);
        if (!st_->events_on) return id;  // nothing listens: acknowledged and dropped
        if (id && id <= st_->last_event) return id;  // a resend
        if (id) st_->last_event = id;
        h = st_->handler;
    }
    fix_host_addresses(ev);
    if (h) h(ev);
    return id;
}

void RemoteGuest::reset_event_cursor() {
    std::lock_guard<std::mutex> lk(st_->mu);
    st_->last_event = 0;
}

void RemoteGuest::start_events(const std::string& online_id, EventHandler handler) {
    std::shared_ptr<LocalHost> solo;
    {
        std::lock_guard<std::mutex> lk(st_->mu);
        st_->online_id = online_id;
        st_->handler = handler;
        st_->events_on = true;
        solo = st_->solo;
    }
    if (solo) solo->start_events(online_id, std::move(handler));
}

void RemoteGuest::stop_events() {
    std::shared_ptr<LocalHost> solo;
    {
        std::lock_guard<std::mutex> lk(st_->mu);
        st_->events_on = false;
        st_->handler = nullptr;
        solo = st_->solo;
    }
    if (solo) solo->stop_events();
}

bool RemoteGuest::set_solo(bool on) {
    std::shared_ptr<LocalHost> old, fresh;
    std::string id;
    EventHandler h;
    bool events = false;
    {
        std::lock_guard<std::mutex> lk(st_->mu);
        if (on == static_cast<bool>(st_->solo)) return false;
        if (on) {
            fresh = std::make_shared<LocalHost>(PartyHostService::instance(), &FromApi::instance());
            st_->solo = fresh;
            events = st_->events_on;
            id = st_->online_id;
            h = st_->handler;
        } else {
            old = std::move(st_->solo);
            st_->solo.reset();
        }
    }
    if (fresh) st_->rpc_cv.notify_all();  // a request waiting for the link takes the solo service
    if (fresh && events && h) fresh->start_events(id, std::move(h));
    if (old) old->stop_events();
    log("party transport: %s", on ? "solo (this game's own host service: the party host refused us)"
                                  : "remote-guest again (the party link is up)");
    return true;
}

bool RemoteGuest::solo() const {
    std::lock_guard<std::mutex> lk(st_->mu);
    return static_cast<bool>(st_->solo);
}

// ---- the process's transport ---------------------------------------------------------------

namespace {
std::mutex g_tmu;
std::shared_ptr<PartyTransport> g_transport;
RemoteGuest* g_remote = nullptr;
}  // namespace

PartyTransport& transport() {
    std::lock_guard<std::mutex> lk(g_tmu);
    if (!g_transport) {
        if (settings().host) {
            g_transport = std::make_shared<LocalHost>(PartyHostService::instance(), &FromApi::instance());
        } else {
            auto rg = std::make_shared<RemoteGuest>();
            g_remote = rg.get();
            g_transport = rg;
        }
        log("party transport: %s", g_transport->name());
    }
    return *g_transport;
}

void set_transport(std::shared_ptr<PartyTransport> t) {
    std::lock_guard<std::mutex> lk(g_tmu);
    g_transport = std::move(t);
    g_remote = dynamic_cast<RemoteGuest*>(g_transport.get());
}

RemoteGuest* remote_guest() {
    transport();
    std::lock_guard<std::mutex> lk(g_tmu);
    return g_remote;
}

}  // namespace bbnet::party
