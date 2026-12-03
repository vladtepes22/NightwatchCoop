// SPDX-License-Identifier: GPL-3.0-or-later
// I5 "Gather the party", the game side (party_gather.h). Main thread: Tick; OnEvent on the link's
// callback thread only queues.
#include "party_gather.h"
#include "party_stayhome.h"
#include "party_gather_rules.h"

#include "game_state.h"
#include "party_async_io.h"
#include "party_b2.h"
#include "party_dsummon.h"
#include "party_hud.h"
#include "party_link.h"
#include "party_split.h"
#include "party_status.h"
#include "seamless_rules.h"
#include "../bbport_game_menu_pages.h"
#include "../bbport_settings.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

extern "C" void runtime_pad_director_press(std::uint32_t buttons); // src/runtime_pad.c

namespace coop::gather {

namespace {

using u32 = std::uint32_t;
using u64 = std::uint64_t;

constexpr u32 kPadCross = 0x4000, kPadRight = 0x20, kPadCircle = 0x2000, kPadOptions = 0x8;
constexpr double kLateAnswerS = 60.0;   // a YES this late (the question left open) no longer moves
constexpr double kArrivalWaitS = 120.0; // after the travel: beside the host once it is in
constexpr float kTestLiftM = 8.0f;      // test aid "yesdrop": the spot this much higher (no ground under it)

void Log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void Log(const char* fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    coop::asyncio::Print(std::string("Party gather: ") + line + "\n");
}

double Now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/// The local chr's physics position (chr +0x58 -> +8 -> +0x3B0 -> +0x68, +0x1E0), as the director's
/// DescribeHere reads it.
bool OwnPos(u64 player, float p[3]) {
    u64 a = 0;
    return player && SafeGet(player + 0x58, &a) && a && SafeGet(a + 8, &a) && a && SafeGet(a + 0x3b0, &a) && a &&
           SafeGet(a + 0x68, &a) && a && SafeRead(a + 0x1e0, p, 12);
}

std::atomic<bool> g_request{false};
std::mutex g_mu;
std::deque<std::pair<int, std::string>> g_in;  // under g_mu
std::deque<std::string> g_self;                // under g_mu: the asks of a guest's gather the host answers itself (CL-a3a9e6)
bool g_is_host = false;                        // main thread: this game hosts the party (Tick's argument)

// ---- host ----
struct HostState {
    // the own height over the last half second (HostStanding: a jump or a fall)
    double y_at[8] = {};
    float y[8] = {};
    int y_n = 0;
    double last_gather_at = -1e9;
    u32 next_round = 0;
    bool open = false;
    u32 round = 0;
    double at = 0;
    std::vector<int> slots;            // the guests asked, as m
    std::vector<MemberAnswer> m;
};
HostState g_host;

// ---- guest ----
struct GuestState {
    bool active = false;   // a question for `ask`
    Ask ask;
    double since = 0;
    u64 dialog = 0;
    double dialog_at = 0;  // when the box was opened
    double open_until = 0; // the dialog must be up by then
    // after a travel: beside the host once it has arrived
    bool arriving = false;
    double arriving_since = 0;
    u32 arriving_map = 0;
    // after the in-world warp beside the host: watched until it stands (LandingCheck)
    bool landing = false;
    bool landing_arrival = false;  // the warp after the travel (no second travel on a fall)
    double landing_since = 0;
    float landing_dest[3] = {};
    float landing_from[4] = {};    // where it stood before (x, y, z, yaw)
    float landing_low = 0;         // the lowest height seen
    int landing_try = 0;           // the side tried (SpotForTry), kHostSpot = the host's own ground position
    float landing_ref_y = 0;       // the host's floor height
    Ask landing_ask;               // the question this landing answers (the next side's warp)
    u32 next_req = 0;              // CL-a3a9e6: this guest's own gather requests
    double last_req_at = -1e9;
    int test_bad = 0;              // test aid: this many landings count as bad (the next sides)
    float test_lift = 0;           // test aid: this YES's lift (BB_PARTY_GATHER_TEST "yesdrop")
    // test aid
    std::vector<std::string> test;
    std::size_t test_next = 0;
    int test_step = 0;
    double test_at = 0, release_at = 0;
    bool menu_opened = false;
    double menu_at = 0;
};
GuestState g_guest;

std::string RosterName(party::PartyLink* link, int slot) {
    if (link) {
        for (const party::RosterEntry& e : link->roster()) {
            if (e.slot == slot) return e.name;
        }
    }
    return "slot " + std::to_string(slot);
}

/// The own vertical speed (m/s) over the last ~0.3 s; 0 while not enough is known.
float VerticalSpeed(HostState& h, const GameSnapshot& s, double now) {
    float p[3];
    if (!s.world_up || s.loading || !OwnPos(s.player, p)) {
        h.y_n = 0;
        return 0.0f;
    }
    if (h.y_n == 0 || now - h.y_at[(h.y_n - 1) % 8] >= 0.05) {
        h.y_at[h.y_n % 8] = now;
        h.y[h.y_n % 8] = p[1];
        ++h.y_n;
    }
    // the oldest sample 0.25 .. 0.6 s ago
    for (int k = std::max(0, h.y_n - 8); k < h.y_n; ++k) {
        const double dt = now - h.y_at[k % 8];
        if (dt >= 0.25 && dt <= 0.6) return float((p[1] - h.y[k % 8]) / dt);
    }
    return 0.0f;
}

/// CL-a3a9e6: a guest asks to gather the party. The host checks its rule (party_guest_gather) and the cooldown it shares
/// with its own gather, then asks itself and every other guest with the question of its own gather.
void HandleRequest(party::PartyLink* link, int slot, const Ask& req, double now) {
    HostState& h = g_host;
    if (!link) return;
    const std::string who = RosterName(link, slot);
    RequestReply rp;
    rp.round = req.round;
    const std::int64_t age = link->host_clock_ms() - req.t;
    if (req.t != 0 && age > kAskMaxAgeMs) {
        Log("host: slot %d (%s) request %u is %lld ms old: dropped", slot, who.c_str(), req.round, (long long)age);
        return;
    }
    int wait = 0;
    const Refusal r = RequestHostRefusal(link->is_host(), BbSettings::Get().party_guest_gather.load(), h.open, now,
                                         h.last_gather_at, &wait);
    if (r != Refusal::None) {
        rp.why = r;
        link->post_event(slot, kEventName, EncodeReply(rp));
        party::status::SetLastEvent(who + " tried to gather the party: " + RefusalReason(r));
        Log("host: slot %d (%s) asked to gather the party: refused (%s, %d s)", slot, who.c_str(), RefusalReason(r), wait);
        return;
    }
    Ask a = req;
    a.round = ++h.next_round;
    a.by = slot;
    a.standing = req.standing;
    a.t = link->host_clock_ms();
    h.last_gather_at = now;
    h.open = true;
    h.round = a.round;
    h.at = now;
    h.slots.clear();
    h.m.clear();
    h.slots.push_back(0);  // the host answers like a guest (GuestTick)
    MemberAnswer self;
    self.name = RosterName(link, 0);
    h.m.push_back(self);
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_self.push_back(EncodeAsk(a));
    }
    for (const party::RosterEntry& e : link->roster()) {
        if (e.slot == 0 || !e.connected || e.slot == slot) continue;
        h.slots.push_back(e.slot);
        MemberAnswer m;
        m.name = e.name;
        h.m.push_back(m);
        link->post_event(e.slot, kEventName, EncodeAsk(a));
    }
    rp.ok = true;
    rp.asked = int(h.slots.size());
    link->post_event(slot, kEventName, EncodeReply(rp));
    party::status::SetLastEvent(who + " gathers the party: asking " + std::to_string(h.slots.size()) +
                                (h.slots.size() == 1 ? " player" : " players"));
    Log("round %u: %s (slot %d) gathers the party: %zu member(s) asked, in %s at (%.1f, %.1f, %.1f)", a.round, who.c_str(), slot,
        h.slots.size(), MapName(a.map).c_str(), double(a.pos[0]), double(a.pos[1]), double(a.pos[2]));
}

void HostTick(const GameSnapshot& s, party::PartyLink* link, const std::vector<std::pair<int, std::string>>& in) {
    HostState& h = g_host;
    const double now = Now();
    const float vmps = VerticalSpeed(h, s, now);
    for (const auto& [slot, body] : in) {
        Ask req;
        if (DecodeAsk(body, &req, "req")) {
            HandleRequest(link, slot, req, now);
            continue;
        }
        Answer a;
        if (!DecodeAnswer(body, &a)) {
            Log("host: bad event from slot %d dropped", slot);
            continue;
        }
        bool matched = false;
        for (std::size_t i = 0; h.open && a.round == h.round && i < h.slots.size(); ++i) {
            if (h.slots[i] == slot && !h.m[i].answered) {
                h.m[i].answered = true;
                h.m[i].answer = a;
                matched = true;
            }
        }
        Log("host: round %u: slot %d (%s) answered %s%s%s%s%s", a.round, slot, RosterName(link, slot).c_str(),
            ReplyWord(a.reply), a.reply == Reply::Yes ? ", " : "", a.reply == Reply::Yes ? RouteWord(a.route) : "",
            a.reply == Reply::Refused ? ": " : "", a.reply == Reply::Refused ? RefusalReason(a.why) : "");
        if (!matched) {
            Log("host: (the answer is for round %u; the open round is %u%s)", a.round, h.round, h.open ? "" : ", closed");
        }
    }
    if (h.open && RoundOver(h.m, now - h.at)) {
        h.open = false;
        const std::string sum = Summary(h.m);
        party::status::SetLastEvent(sum);
        Log("round %u over (%.1f s): %s", h.round, now - h.at, sum.c_str());
    }
    if (!g_request.exchange(false)) {
        return;
    }
    HostView v;
    v.enabled = Enabled();
    v.host = link && link->is_host();
    if (link) {
        for (const party::RosterEntry& e : link->roster()) {
            if (e.slot != 0 && e.connected) ++v.guests_connected;
        }
    }
    v.world_up = s.world_up;
    v.loading = s.loading;
    v.alive = b2::LocalHp() > 0;
    v.boss_fight = BossBarShown();
    v.cutscene = CutscenePlaying();
    v.travelling = b2::HostRejoinRunning() || b2::RejoinRunning();
    const int ladder = b2::OwnLadderState();
    v.standing = HostStanding(ladder, vmps);
    v.now = now;
    v.last_gather_at = h.last_gather_at;
    int wait = 0;
    const Refusal r = HostRefusal(v, &wait);
    if (r != Refusal::None) {
        const std::string text = HostRefusalText(r, wait);
        party::status::SetLastEvent(text);
        Log("Gather the party refused: %s (%s; ladder state %d, %.1f m/s up)", RefusalReason(r), text.c_str(), ladder,
            double(vmps));
        return;
    }
    Ask a;
    a.round = ++h.next_round;
    a.map = s.map_id;
    OwnPos(s.player, a.pos);
    a.yaw = b2::OwnYaw();
    a.standing = true;  // HostRefusal: standing (not on a ladder, not in the air)
    a.t = link->host_clock_ms();
    h.last_gather_at = now;
    h.open = true;
    h.round = a.round;
    h.at = now;
    h.slots.clear();
    h.m.clear();
    for (const party::RosterEntry& e : link->roster()) {
        if (e.slot == 0 || !e.connected) continue;
        h.slots.push_back(e.slot);
        MemberAnswer m;
        m.name = e.name;
        h.m.push_back(m);
    }
    link->post_event(party::kBroadcast, kEventName, EncodeAsk(a));
    party::status::SetLastEvent("Gathering the party: asking " + std::to_string(h.slots.size()) +
                                (h.slots.size() == 1 ? " guest" : " guests"));
    Log("round %u: Gather the party: %zu guest(s) asked; the host in %s at (%.1f, %.1f, %.1f)", a.round, h.slots.size(),
        MapName(a.map).c_str(), double(a.pos[0]), double(a.pos[1]), double(a.pos[2]));
}

/// Test answers YES: "yes", "yesdrop" (the spot kTestLiftM higher: a bad landing, above the floor) or "yesdropbad" (that, and
/// the next two landings count as bad too: all sides are tried, the host's own spot is the last).
bool TestYes(const std::string& w) {
    return w == "yes" || w == "yesdrop" || w == "yesdropbad";
}

void Press(u32 buttons, double now, GuestState& g) {
    runtime_pad_director_press(buttons);
    g.release_at = now + 0.25;  // held long enough for a slow frame (split travel's test aid)
}

void SendAnswer(party::PartyLink* link, const Answer& a) {
    if (g_is_host) {  // the host answering a guest's gather: its own round book (HostTick, slot 0)
        std::lock_guard<std::mutex> lk(g_mu);
        g_in.emplace_back(0, EncodeAnswer(a));
        return;
    }
    if (link) link->post_event(party::kHostSlot, kEventName, EncodeAnswer(a));
}

/// The guest's view of itself now. `own_question`: our YES / NO box is (or was just) up - it is not
/// "another dialog".
GuestView ReadGuestView(const GameSnapshot& s, bool own_question) {
    GuestView v;
    v.world_up = s.world_up && s.player;
    v.loading = s.loading;
    v.alive = b2::LocalHp() > 0;
    v.spectating = b2::Spectating();
    v.boss_fight = BossBarShown();
    v.cutscene = CutscenePlaying();
    v.travelling = b2::RejoinRunning() || b2::GuestTravelPending() || (g_is_host && b2::HostRejoinRunning());
    v.stay_home = !g_is_host && stayhome::Active();
    if (!own_question) {
        v.menu = party::hud::GameMenu();
        v.dialog = party::hud::GameDialog() || split::DialogUp();
    }
    return v;
}

void Refuse(party::PartyLink* link, const Ask& ask, Refusal why) {
    Answer a;
    a.round = ask.round;
    a.reply = Reply::Refused;
    a.why = why;
    SendAnswer(link, a);
    const std::string text = GuestRefusalText(why, ask.by > 0 ? RosterName(link, ask.by) : std::string());
    party::status::SetLastEvent(text);
    Log("%s: round %u refused: %s", g_is_host ? "host as a member" : "guest", ask.round, RefusalReason(why));
}

/// The in-world warp beside the host (SpotFor: its chr, or the ground it asked from when its chr
/// has climbed or dropped since), then watched until the guest stands (LandingCheck).
bool PutBeside(const Ask& ask, const char* why, bool arrival, int attempt = 0) {
    GuestState& g = g_guest;
    float live[3] = {};
    // A guest's gather (ask.by): always the spot it asked from (ground it checked), never the host's chr.
    const Spot spot = ask.by > 0 ? Spot::Asked : b2::HostChrPos(live) ? SpotFor(ask.standing, live[1], ask.pos[1]) : Spot::Live;
    if (spot == Spot::Asked && attempt == 0 && ask.by == 0) {
        Log("guest: the host's chr is %.1f m %s the spot it asked from (a ladder, a jump, a drop): beside that spot",
            double(std::fabs(live[1] - ask.pos[1])), live[1] > ask.pos[1] ? "above" : "below");
    }
    float dest[3] = {}, from[4] = {}, floor_y = 0;
    if (!b2::GatherBesideHost(why, spot == Spot::Asked ? ask.pos : nullptr, ask.yaw, attempt == 0 ? g.test_lift : 0.0f, dest,
                              attempt == 0 ? from : nullptr, attempt, &floor_y)) {
        return false;
    }
    if (attempt == 0) {
        std::memcpy(g.landing_from, from, sizeof from);
        g.landing_ask = ask;
    }
    g.landing = true;
    g.landing_arrival = arrival;
    g.landing_since = Now();
    g.landing_try = attempt;
    g.landing_ref_y = floor_y;
    std::memcpy(g.landing_dest, dest, sizeof dest);
    g.landing_low = dest[1];
    return true;
}

/// After PutBeside: the guest stands, or it fell (no ground there): back where it stood, then the
/// travel (one loading screen) - or, after the travel already, it stays where the load put it.
void LandingTick(const GameSnapshot& s) {
    GuestState& g = g_guest;
    if (!g.landing) return;
    const double now = Now();
    float p[3];
    if (!s.world_up || s.loading || b2::LocalHp() <= 0 || !OwnPos(s.player, p)) {
        g.landing = false;
        Log("guest: landing watch ended (%s)", b2::LocalHp() <= 0 ? "dead" : "no world");
        return;
    }
    g.landing_low = std::min(g.landing_low, p[1]);
    const float shove = std::hypot(p[0] - g.landing_dest[0], p[2] - g.landing_dest[2]);
    float sg[3] = {};
    const bool ground_known = b2::OwnSafeGround(sg);
    const bool ground = ground_known && std::fabs(sg[1] - p[1]) <= kSpotLevelM &&
                        std::hypot(sg[0] - p[0], sg[2] - p[2]) <= kSpotShoveM;
    const double since = now - g.landing_since;
    // The game's safe-ground spot is positive evidence only: it did not follow the member within 3 s of a
    // warp in the live run (stale spot from before), so a missing match is not "no ground"; no ground
    // shows as a fall, caught by the watch (below the host's floor, or LandingCheck's drop).
    Verdict v = LandingVerdict(since, g.landing_ref_y, g.landing_dest[1], p[1], shove, ground, ground,
                                     b2::OwnLadderState());
    if (v == Verdict::Fell && g.landing_try < kHostSpot) v = Verdict::Bad;  // another side first
    if (v == Verdict::Wait) return;
    if (v == Verdict::Landed && g.test_bad > 0) {
        --g.test_bad;
        v = Verdict::Bad;  // test aid: a landing counted as bad
    }
    if (v == Verdict::Bad) {
        const int next = NextTry(g.landing_try);
        Log("guest: bad landing on try %d (%s; %.1f m above the host's floor, %.1f m from the spot): %s", g.landing_try,
            BadWhy(p[1] - g.landing_ref_y, shove, ground, ground), double(p[1] - g.landing_ref_y), double(shove),
            next < 0 ? "no side left, it stays" : next == kHostSpot ? "the host's own ground position" : "the next side");
        g.landing = false;
        if (next >= 0 && PutBeside(g.landing_ask, "gather: bad landing, next spot", g.landing_arrival, next)) return;
        party::status::SetLastEvent("Gathered: near the host");
        return;
    }
    g.landing = false;
    if (v == Verdict::Landed) {
        Log("guest: stands beside the host %.1f s after the warp (%.1f m below the spot at most, try %d)", since,
            double(g.landing_dest[1] - g.landing_low), g.landing_try);
        return;
    }
    const bool no_travel = g.landing_arrival || g.landing_ask.by > 0;  // a guest's gather never loads a map
    Log("guest: FELL %.1f m %.1f s after the warp beside the host (no ground there): back where it stood (%.1f, %.1f, "
        "%.1f)%s", double(g.landing_dest[1] - p[1]), now - g.landing_since, double(g.landing_from[0]),
        double(g.landing_from[1]), double(g.landing_from[2]),
        no_travel ? "" : ", then the travel to the host (one loading screen)");
    if (!b2::GatherWarpBack(g.landing_from, g.landing_from[3], "gather: no ground beside the host, back")) {
        Log("guest: the warp back did not run");
    }
    if (g.landing_arrival || g.landing_ask.by > 0) {
        party::status::SetLastEvent(g.landing_ask.by > 0 ? "Gathering: no safe ground beside the guest, you stay"
                                                          : "Gathered: near the host (no ground beside it)");
        return;
    }
    g.test_lift = 0;  // test aid: the arrival is not lifted again
    if (dsummon::ChaliceMap(g.ask.map)) {
        // A map load into m29 has no dungeon: the member stays where it stood (in the dungeon, or in the
        // Rejoin's reach); the next gather or Party > Rejoin brings it.
        Log("guest: a Chalice Dungeon: no map load (it would come without the dungeon)");
        party::status::SetLastEvent("Gathering: no safe spot beside the host in its Chalice Dungeon");
        return;
    }
    if (b2::GatherTravelToHost()) {
        g.arriving = true;
        g.arriving_since = now;
        g.arriving_map = g.ask.map;
        party::status::SetLastEvent("Gathering: travelling to the host");
    } else {
        party::status::SetLastEvent("Gathering: could not reach the host");
    }
}

/// YES: come to the host by RouteFor. False: could not move (the answer says Failed).
/// YES to a guest's gather: an in-world warp beside its spot (same map only, checked at the ask), no load.
bool ComeToGuest(const GameSnapshot& s, const Ask& ask, Route* route) {
    float me[3] = {};
    float d = 1e9f;
    if (OwnPos(s.player, me)) d = std::sqrt((me[0] - ask.pos[0]) * (me[0] - ask.pos[0]) + (me[1] - ask.pos[1]) * (me[1] - ask.pos[1]) +
                                            (me[2] - ask.pos[2]) * (me[2] - ask.pos[2]));
    *route = d <= kBesideM ? Route::Here : Route::InWorld;
    Log("%s: YES to the guest in slot %d: route %s (%.1f m from its spot)", g_is_host ? "host" : "guest", ask.by, RouteWord(*route),
        double(d));
    if (*route == Route::Here) {
        party::status::SetLastEvent("Gathering: you are already with the guest");
        return true;
    }
    if (PutBeside(ask, "gather (guest)", false)) {
        party::status::SetLastEvent("Gathered: beside the guest");
        return true;
    }
    return false;
}

bool Come(const GameSnapshot& s, const Ask& ask, Route* route) {
    if (ask.by > 0) return ComeToGuest(s, ask, route);
    Place p;
    p.client = s.session_role == RoleClient;
    p.own_map = s.map_id;
    p.host_map = ask.map;
    float d = 1e9f;
    p.host_chr_here = p.client && b2::HostChrHere(&d);
    p.distance = d;
    p.host_dungeon = dsummon::ChaliceMap(ask.map);
    *route = RouteFor(p);
    Log("guest: YES: route %s (own %s, the host's %s, the host's chr %s, %.1f m)", RouteWord(*route),
        MapName(p.own_map).c_str(), MapName(p.host_map).c_str(), p.host_chr_here ? "here" : "not here", double(d));
    switch (*route) {
    case Route::Here:
        party::status::SetLastEvent("Gathering: you are already with the host");
        return true;
    case Route::InWorld:
        if (PutBeside(ask, "gather", false)) {
            party::status::SetLastEvent("Gathered: beside the host");
            return true;
        }
        if (dsummon::ChaliceMap(ask.map)) {
            Log("guest: the in-world warp did not run in the host's Chalice Dungeon; the Rejoin (summon) instead");
            *route = Route::Rejoin;
            party::status::RequestRejoin();
            party::status::SetLastEvent("Gathering: rejoining the host's Chalice Dungeon");
            return true;
        }
        Log("guest: the in-world warp did not run; the travel instead");
        *route = Route::Travel;
        [[fallthrough]];
    case Route::Travel:
        if (b2::GatherTravelToHost()) {
            g_guest.arriving = true;
            g_guest.arriving_since = Now();
            g_guest.arriving_map = ask.map;
            party::status::SetLastEvent("Gathering: travelling to the host");
            return true;
        }
        return false;
    case Route::Rejoin:
        party::status::RequestRejoin();
        party::status::SetLastEvent("Gathering: rejoining the host");
        return true;
    }
    return false;
}

/// CL-a3a9e6: this guest pressed Gather the party (the Party page / the status bridge): check, then ask the host.
void RequestTick(const GameSnapshot& s, party::PartyLink* link, double now) {
    GuestState& g = g_guest;
    RequesterView v;
    v.allowed = party::status::HostRuleOn(party::status::HostRule::GuestGather);
    v.client = s.session_role == RoleClient;
    v.guest = ReadGuestView(s, false);
    const int ladder = b2::OwnLadderState();
    v.standing = HostStanding(ladder, VerticalSpeed(g_host, s, now));
    v.now = now;
    v.last_request_at = g.last_req_at;
    int wait = 0;
    Refusal r = RequestRefusal(v, &wait);
    if (r == Refusal::None && !link) r = Refusal::OwnWorld;
    if (r != Refusal::None) {
        const std::string text = HostRefusalText(r, wait);
        party::status::SetLastEvent(text);
        Log("guest: Gather the party refused: %s (%s)", RefusalReason(r), text.c_str());
        return;
    }
    Ask a;
    a.round = ++g.next_req;
    a.map = s.map_id;
    OwnPos(s.player, a.pos);
    a.yaw = b2::OwnYaw();
    a.standing = true;  // RequestRefusal: standing
    a.t = link->host_clock_ms();
    g.last_req_at = now;
    link->post_event(party::kHostSlot, kEventName, EncodeAsk(a, "req"));
    party::status::SetLastEvent("Gathering the party: asking the host");
    Log("guest: Gather the party: request %u sent to the host, in %s at (%.1f, %.1f, %.1f)", a.round, MapName(a.map).c_str(),
        double(a.pos[0]), double(a.pos[1]), double(a.pos[2]));
}

void OnReply(const RequestReply& rp) {
    if (rp.ok) {
        party::status::SetLastEvent("Gathering the party: asking " + std::to_string(rp.asked) +
                                    (rp.asked == 1 ? " player" : " players"));
        Log("guest: request %u accepted: %d member(s) asked", rp.round, rp.asked);
    } else {
        const std::string text = rp.why == Refusal::Cooldown ? std::string("Gather the party: too soon after the last gather")
                                                              : HostRefusalText(rp.why, 0);
        party::status::SetLastEvent(text);
        Log("guest: request %u refused by the host: %s", rp.round, RefusalReason(rp.why));
    }
}

void GuestTick(const GameSnapshot& s, party::PartyLink* link, const std::vector<std::pair<int, std::string>>& in) {
    GuestState& g = g_guest;
    const double now = Now();
    if (!g_is_host) {
        VerticalSpeed(g_host, s, now);  // the own height samples (HostStanding) for a request
        if (g_request.exchange(false)) RequestTick(s, link, now);
    }
    LandingTick(s);
    if (g.release_at > 0 && now >= g.release_at) {
        runtime_pad_director_press(0);
        g.release_at = 0;
    }
    // Test aid: "menu" opens the in-game menu ahead of the next question.
    if (!g.test.empty() && g.test_next < g.test.size() && g.test[g.test_next] == "menu" && !g.menu_opened && !g.active &&
        !g.arriving && s.world_up && !s.loading && now - g.test_at > 3.0 && !b2::RejoinRunning()) {
        Press(kPadOptions, now, g);
        g.menu_opened = true;
        g.menu_at = now;
        Log("test: the in-game menu opened (Options) for the next question");
    }
    for (const auto& [slot, body] : in) {
        RequestReply rp;
        if (DecodeReply(body, &rp)) {
            OnReply(rp);
            continue;
        }
        Ask a;
        if (!DecodeAsk(body, &a)) {
            Log("guest: bad event from slot %d dropped", slot);
            continue;
        }
        const std::int64_t age = link ? link->host_clock_ms() - a.t : 0;
        if (a.t != 0 && age > kAskMaxAgeMs) {
            Log("guest: round %u is %lld ms old (a replay after a reconnect): dropped", a.round, (long long)age);
            continue;
        }
        Log("%s: round %u: %s gathers the party (in %s at (%.1f, %.1f, %.1f))", g_is_host ? "host as a member" : "guest", a.round,
            a.by > 0 ? RosterName(link, a.by).c_str() : "the host", MapName(a.map).c_str(), double(a.pos[0]), double(a.pos[1]),
            double(a.pos[2]));
        if (!party::status::HostRuleOn(a.by > 0 ? party::status::HostRule::GuestGather : party::status::HostRule::Gather)) {
            Refuse(link, a, a.by > 0 ? Refusal::GuestsOff : Refusal::Off);  // the host's rule (late)
            continue;
        }
        if (g.active) {
            Refuse(link, a, Refusal::Dialog);
            continue;
        }
        const Refusal r = GuestRefusal(ReadGuestView(s, false));
        if (r != Refusal::None) {
            Refuse(link, a, r);
            if (g.menu_opened && g.test_next < g.test.size() && g.test[g.test_next] == "menu") {
                ++g.test_next;  // test aid: close the menu again
                g.menu_opened = false;
                Press(kPadCircle, now, g);
                g.test_at = now;
                Log("test: menu refusal seen; closing the menu (Circle)");
            }
            continue;
        }
        if (a.by > 0) {  // a guest's gather: only a member in the same map is moved (no load, no computed point)
            if (const Refusal ar = MemberAreaRefusal(s.map_id, a.map); ar != Refusal::None) {
                Refuse(link, a, ar);
                continue;
            }
        }
        g.active = true;
        g.ask = a;
        g.since = now;
        g.dialog = 0;
        g.open_until = now + 2.0;
        g.test_step = 0;
        g.test_at = now;
    }
    if (g.menu_opened && g.release_at == 0 && now - g.menu_at > 60.0) {
        // test aid: no question came; close it anyway
        g.menu_opened = false;
        Press(kPadCircle, now, g);
    }
    if (g.active) {
        if (!g.dialog) {
            if (g.ask.by > 0) BbGameMenu::Pages::SetGuestGatherQuestion(RosterName(link, g.ask.by));
            g.dialog = split::AskYesNo(g.ask.by > 0 ? BbGameMenu::Pages::GuestGatherQuestionText()
                                                    : BbGameMenu::Pages::GatherQuestionText());
            if (g.dialog) {
                Log("guest: round %u: question open (dialog %#llx)", g.ask.round, static_cast<unsigned long long>(g.dialog));
                g.dialog_at = now;
                g.test_at = now;
            } else if (now > g.open_until) {
                g.active = false;
                Refuse(link, g.ask, Refusal::Dialog);
            }
            return;
        }
        const int r = split::QuestionResult(g.dialog);
        // Test answer: YES = Cross; NO = Right, then Cross (the cursor starts on YES).
        if (r == -1 && g.test_next < g.test.size() && (TestYes(g.test[g.test_next]) || g.test[g.test_next] == "no") &&
            now - g.test_at > 1.5 && g.release_at == 0 && g.test_step < 6) {
            const bool yes = TestYes(g.test[g.test_next]);
            const u32 b = yes || g.test_step % 2 == 1 ? kPadCross : kPadRight;
            Press(b, now, g);
            g.test_at = now;
            ++g.test_step;
            Log("test: answer %s: press %#x (step %d)", yes ? "yes" : "no", b, g.test_step);
        }
        int res = r;
        if (r == -1) {
            const Question qs = QuestionState(r, split::DialogUp(), now - g.dialog_at, now - g.since);
            if (qs == Question::Open) return;
            Log("guest: round %u: the question %s without a result: counts as NO", g.ask.round,
                qs == Question::Dismissed ? "box is gone" : "stayed open too long");
            res = 2;
        }
        g.active = false;
        g.test_lift = 0;
        if (g.test_next < g.test.size() && (TestYes(g.test[g.test_next]) || g.test[g.test_next] == "no")) {
            if (g.test[g.test_next] == "yesdrop" || g.test[g.test_next] == "yesdropbad") g.test_lift = kTestLiftM;
            g.test_bad = g.test[g.test_next] == "yesdropbad" ? 2 : 0;
            ++g.test_next;
        }
        Answer a;
        a.round = g.ask.round;
        if (res != 1) {
            a.reply = Reply::No;
            SendAnswer(link, a);
            party::status::SetLastEvent("Gathering: you stay where you are");
            Log("guest: round %u: NO (result %d)", a.round, res);
            return;
        }
        if (now - g.since > kLateAnswerS) {
            a.reply = Reply::NoAnswer;
            SendAnswer(link, a);
            party::status::SetLastEvent("The gather is over (answered too late)");
            Log("guest: round %u: YES %.0f s after the question: too late, no move", a.round, now - g.since);
            return;
        }
        // The state may have changed while the question was up (a boss fight, a death).
        const Refusal now_r = GuestRefusal(ReadGuestView(s, true));
        if (now_r != Refusal::None) {
            Refuse(link, g.ask, now_r);
            return;
        }
        Route route = Route::Here;
        if (Come(s, g.ask, &route)) {
            a.reply = Reply::Yes;
            a.route = route;
        } else {
            a.reply = Reply::Refused;
            a.why = Refusal::Failed;
            party::status::SetLastEvent(GuestRefusalText(Refusal::Failed, g.ask.by > 0 ? RosterName(link, g.ask.by) : std::string()));
        }
        SendAnswer(link, a);
        Log("guest: round %u: YES -> %s", a.round, a.reply == Reply::Yes ? RouteWord(a.route) : "could not move");
        return;
    }
    if (g.arriving) {
        if (now - g.arriving_since > kArrivalWaitS) {
            g.arriving = false;
            Log("guest: no arrival in the host's map within %.0f s", kArrivalWaitS);
            return;
        }
        if (!s.world_up || s.loading || b2::RejoinRunning() || !SameBlock(s.map_id, g.arriving_map)) {
            return;
        }
        float d = 0;
        if (!b2::HostChrHere(&d)) {
            return;  // the host's chr is built again after the arrival (the member task rewind)
        }
        g.arriving = false;
        g.test_at = now;
        if (d > kBesideM) {
            g.test_lift = 0;
            PutBeside(g.ask, "gather arrival", true);
        }
        party::status::SetLastEvent("Gathered: beside the host");
        Log("guest: arrived in the host's map %s %.1f s after the YES; the host %.1f m away%s", MapName(s.map_id).c_str(),
            now - g.arriving_since, double(d), d > kBesideM ? ": put beside it" : "");
    }
}

} // namespace

bool Enabled() {
    return BbSettings::Get().party_gather.load();
}

void RequestFromMenu() {
    g_request = true;
}

bool HotkeyAvailable() {
    const party::status::Board b = party::status::Snapshot();
    if (!b.enabled || b.state == party::status::State::Off) return false;
    // As the menu row: the host while its own setting is on, a guest while the host lets guests
    // gather (CL-a3a9e6; the host checks its rule again).
    if (b.role == party::status::Role::Host) return Enabled();
    return b.role == party::status::Role::Guest && party::status::HostRuleOn(party::status::HostRule::GuestGather);
}

bool RequestFromHotkey(const char* source) {
    if (!HotkeyAvailable()) return false;
    Log("Gather the party: %s pressed", source ? source : "hotkey");
    return party::status::RequestGather();  // the menu row's path: the same refusals and notices
}

void OnEvent(int slot, const std::string& body) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_in.size() < 16) g_in.emplace_back(slot, body);
}

void Tick(const GameSnapshot& s, party::PartyLink* link, bool host) {
    static bool parsed = false;
    if (!parsed) {
        parsed = true;
        if (const char* v = std::getenv("BB_PARTY_GATHER_TEST"); v && v[0]) {
            std::string item;
            for (const char* p = v;; ++p) {
                if (*p == ',' || *p == 0) {
                    if (!item.empty()) g_guest.test.push_back(item);
                    item.clear();
                    if (*p == 0) break;
                } else {
                    item.push_back(*p);
                }
            }
            Log("test: %zu answer(s) scripted (%s)", g_guest.test.size(), v);
        }
    }
    std::vector<std::pair<int, std::string>> in, self;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        in.assign(g_in.begin(), g_in.end());
        g_in.clear();
        for (const std::string& b : g_self) self.emplace_back(0, b);
        g_self.clear();
    }
    g_is_host = host;
    if (host) {
        HostTick(s, link, in);
        GuestTick(s, link, self);  // the host is a member of a guest's gather
    } else {
        GuestTick(s, link, in);
    }
}

} // namespace coop::gather

extern "C" int bbgpu_gather_combo_enabled(void) {
    return coop::gather::HotkeyAvailable() ? 1 : 0;
}

extern "C" void bbgpu_gather_request(const char* source) {
    coop::gather::RequestFromHotkey(source);
}
