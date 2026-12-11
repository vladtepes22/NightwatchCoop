// SPDX-License-Identifier: GPL-3.0-or-later
// Boss fight effects the whole party carries (wetnurse083, NW-00a8167), the game side (party_fightfx_rules.h).
// NoteEffectWait runs on the game's event thread (the EMEVD dispatch hook), OnEvent on the link's callback
// thread, Tick on the main thread (the director's tick, once a frame).
#include "party_fightfx.h"

#include "game_state.h"
#include "party_async_io.h"
#include "party_director.h"
#include "party_link.h"
#include "seamless_rules.h"

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <utility>
#include <vector>

namespace coop::fightfx {

namespace {

std::mutex g_mu;
Known g_known;                                 // g_mu
std::vector<std::pair<int, std::string>> g_in; // g_mu: (slot, body)

struct Track {
    bool had = false;
    double applied_at = -1e9;  // our own shared apply
    bool origin = false;       // the effect on this player came from the boss, not from a notice
    bool copy = false;         // it is one this game made from a notice
    double sent_at = -1e9;     // the last notice of this effect we sent
};
Track g_track[kMaxKnown];  // main thread, by Known index

double Now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void Log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void Log(const char* fmt, ...) {
    char line[320];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    coop::asyncio::Print(std::string("Party fight effect: ") + line + "\n");
}

bool Enabled() {
    static const bool on = EnabledFromEnv(std::getenv("BB_PARTY_FIGHT_FX"));
    return on;
}

}  // namespace

void NoteEffectWait(std::uint64_t event, std::uint64_t instr, int event_id) {
    if (!Enabled() || !event || !instr) return;
    std::uint8_t args[16] = {};
    std::uint32_t size = 0;
    const std::uint64_t at = EmevdInstructionArgs(event, instr, &size);
    if (!at || size < 13 || !SafeRead(at, args, 13)) return;
    // The records after it (0x20 bytes each: bank +0, id +4). Reading past the event's last record gives the next
    // event's first ones: a wait that ends an event is never followed by its own AI command, and the worst a
    // foreign record can do is name an effect nothing here ever applies on its own.
    Record next[kLookAhead];
    int n = 0;
    for (; n < kLookAhead; ++n) {
        std::int32_t bank = -1, id = -1;
        if (!SafeGet(instr + 0x20ull * std::uint64_t(n + 1), &bank) || !SafeGet(instr + 0x20ull * std::uint64_t(n + 1) + 4, &id)) break;
        next[n].bank = bank;
        next[n].id = id;
    }
    const int fx = FollowEffectOf(args, 13, next, n);
    if (!fx) return;
    bool added = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        added = g_known.Add(fx);
    }
    if (added) {
        Log("event %d reads the boss's state from SpEffect %d on this game's player: shared in the party "
            "(BB_PARTY_FIGHT_FX=0 off)", event_id, fx);
    }
}

void OnEvent(int slot, const std::string& body) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_in.size() < 32) g_in.emplace_back(slot, body);
}

void Tick(const GameSnapshot& s, party::PartyLink* link, bool in_world) {
    std::vector<std::pair<int, std::string>> in;
    Known known;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        in.swap(g_in);
        known = g_known;
    }
    if (!Enabled() || !link || !in_world || !s.player) {
        for (Track& t : g_track) t.had = t.origin = t.copy = false;
        return;
    }
    const double now = Now();
    const bool bar = BossBarShown();
    // Our own player: an effect that just came on from the boss goes out once.
    for (int i = 0; i < kMaxKnown; ++i) {
        const int fx = known.At(i);
        if (!fx) continue;
        Track& t = g_track[i];
        const bool has = LocalHasSpEffect(fx);
        if (ShouldAnnounce(true, has, t.had, bar, now - t.applied_at)) {
            const std::string body = Encode(fx, link->local_slot());
            link->post_event(link->is_host() ? party::kBroadcast : party::kHostSlot, kEventName, body);
            Log("SpEffect %d came on this game's player in the boss fight: the party is told", fx);
            t.origin = true;
            t.sent_at = now;
        } else if (ShouldResendState(true, has, t.origin, bar, now - t.sent_at)) {
            // a member that came in since (joined, got up, through the fog) lacks it: tell the party again
            link->post_event(link->is_host() ? party::kBroadcast : party::kHostSlot, kEventName,
                             Encode(fx, link->local_slot(), true));
            t.sent_at = now;
        }
        if (ShouldAnnounceEnd(true, has, t.had, t.origin)) {
            link->post_event(link->is_host() ? party::kBroadcast : party::kHostSlot, kEventName,
                             Encode(fx, link->local_slot(), false, true));
            Log("SpEffect %d ran out on this game's player: the party is told", fx);
        }
        if (!has) t.origin = t.copy = false;
        t.had = has;
    }
    for (const auto& [slot, body] : in) {
        int fx = 0, from = -1;
        bool state = false, end = false;
        if (!Decode(body, &fx, &from, &state, &end)) {
            Log("event from slot %d refused", slot);
            continue;
        }
        if (link->is_host()) {
            if (slot <= party::kHostSlot) continue;
            from = slot;  // the host names the sender
            const std::string relay = Encode(fx, from, state, end);
            for (const party::RosterEntry& r : link->roster()) {
                if (r.slot != slot && r.slot != party::kHostSlot && r.connected) link->post_event(r.slot, kEventName, relay);
            }
        } else {
            if (slot != party::kHostSlot || from == link->local_slot()) continue;
        }
        int idx = -1;
        for (int i = 0; i < kMaxKnown; ++i) {
            if (known.At(i) == fx) idx = i;
        }
        const bool has = idx >= 0 && LocalHasSpEffect(fx);
        if (end) {
            if (ShouldRemoveCopy(true, idx >= 0, g_track[idx < 0 ? 0 : idx].copy, has)) {
                const bool off = RemoveLocalSpEffect(fx);
                g_track[idx].copy = false;
                g_track[idx].had = LocalHasSpEffect(fx);
                Log("slot %d's SpEffect %d ran out: %s on this game's player too", from, fx, off ? "taken off" : "NOT taken off");
            }
            continue;
        }
        const double since = idx >= 0 ? now - g_track[idx].applied_at : 1e9;
        if (!ShouldApply(true, idx >= 0, bar, has, since)) {
            if (state) continue;  // the standing state, repeated: nothing to say when it is already here
            Log("slot %d got SpEffect %d from the boss: not applied here (%s)", from, fx,
                idx < 0 ? "this game's scripts do not name it" : !bar ? "no boss fight here" : has ? "this player has it" : "applied a moment ago");
            continue;
        }
        g_track[idx].applied_at = now;
        g_track[idx].copy = true;
        const bool ok = ApplyLocalSpEffect(fx);
        const bool on = LocalHasSpEffect(fx);
        g_track[idx].had = on;
        Log("slot %d got SpEffect %d from the boss%s: %s to this game's player too (%s)", from, fx,
            state ? " (standing state, a late member)" : "", ok ? "applied" : "NOT applied", on ? "now on" : "not on");
    }
}

}  // namespace coop::fightfx
