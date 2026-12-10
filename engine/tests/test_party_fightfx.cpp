// SPDX-License-Identifier: GPL-3.0-or-later
// Boss fight effects the whole party carries (gpu/shim/party/party_fightfx_rules.h): which script wait names an
// effect, when a game tells the party, when a member applies it, the wire. Synthetic ids only.
// Build and run: ninja -C out/gpu party-fightfx-test && out/gpu/party-fightfx-test.exe
#include "party/party_fightfx_rules.h"

#include <cstdio>
#include <cstring>

using namespace coop::fightfx;

static int g_failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            ++g_failures;                                                        \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                        \
    } while (0)

// A 4[5] argument block: group, entity, effect, "has it".
static void Args(std::uint8_t* a, int group, int entity, int effect, int want) {
    std::memset(a, 0, 16);
    a[0] = static_cast<std::uint8_t>(group);
    std::memcpy(a + 4, &entity, 4);
    std::memcpy(a + 8, &effect, 4);
    a[12] = static_cast<std::uint8_t>(want);
}

static void Script() {
    std::uint8_t a[16];
    const Record boss[3] = {{2004, 8}, {2004, 17}, {4, 5}};  // give the boss an effect, an AI command, the next wait
    Args(a, 0, kLocalPlayerEntity, 777, 1);
    CHECK(FollowEffectOf(a, 13, boss, 3) == 777);
    CHECK(FollowEffectOf(a, 16, boss, 3) == 777);
    // the AI command right after the wait
    const Record direct[1] = {{2004, 17}};
    CHECK(FollowEffectOf(a, 13, direct, 1) == 777);
    // no AI command in reach: an event that only logs, or gives another chr an effect
    const Record log_only[2] = {{2013, 1}, {3, 0}};
    CHECK(FollowEffectOf(a, 13, log_only, 2) == 0);
    const Record late[4] = {{2004, 8}, {1001, 0}, {2003, 2}, {2004, 17}};
    CHECK(FollowEffectOf(a, 13, late, 4) == 0);
    CHECK(FollowEffectOf(a, 13, nullptr, 0) == 0);
    // the wait for "no longer has it" names nothing
    Args(a, 0, kLocalPlayerEntity, 777, 0);
    CHECK(FollowEffectOf(a, 13, boss, 3) == 0);
    // a registered condition group (not the main group's wait), another chr, no effect
    Args(a, 1, kLocalPlayerEntity, 777, 1);
    CHECK(FollowEffectOf(a, 13, boss, 3) == 0);
    Args(a, -1, kLocalPlayerEntity, 777, 1);
    CHECK(FollowEffectOf(a, 13, boss, 3) == 0);
    Args(a, 0, 1234500, 777, 1);
    CHECK(FollowEffectOf(a, 13, boss, 3) == 0);
    Args(a, 0, kLocalPlayerEntity, 0, 1);
    CHECK(FollowEffectOf(a, 13, boss, 3) == 0);
    // a short argument block
    Args(a, 0, kLocalPlayerEntity, 777, 1);
    CHECK(FollowEffectOf(a, 12, boss, 3) == 0);
    CHECK(FollowEffectOf(nullptr, 13, boss, 3) == 0);
}

static void KnownSet() {
    Known k;
    CHECK(!k.Has(777) && !k.Has(0));
    CHECK(k.Add(777) && k.Has(777));
    CHECK(!k.Add(777));   // once
    CHECK(!k.Add(0) && !k.Add(-5));
    for (int i = 0; i < kMaxKnown - 1; ++i) CHECK(k.Add(1000 + i));
    CHECK(k.Has(777));
    CHECK(k.Add(2000));   // the oldest gives way
    CHECK(!k.Has(777) && k.Has(2000) && k.Has(1000));
    CHECK(k.At(-1) == 0 && k.At(kMaxKnown) == 0);
}

static void Announce() {
    // the boss's cast hit this player in the fight: once, on the rising edge
    CHECK(ShouldAnnounce(true, true, false, true, 1e9));
    CHECK(!ShouldAnnounce(true, true, true, true, 1e9));    // still on: nothing new
    CHECK(!ShouldAnnounce(true, false, true, true, 1e9));   // went off
    CHECK(!ShouldAnnounce(true, true, false, false, 1e9));  // no boss fight
    CHECK(!ShouldAnnounce(false, true, false, true, 1e9));  // switched off
    // it came on from our own shared apply: not a cast (no echo back and forth)
    CHECK(!ShouldAnnounce(true, true, false, true, 0.1));
    CHECK(!ShouldAnnounce(true, true, false, true, kOwnApplyS));
    CHECK(ShouldAnnounce(true, true, false, true, kOwnApplyS + 0.1));
}

static void Apply() {
    CHECK(ShouldApply(true, true, true, false, 1e9));
    CHECK(!ShouldApply(false, true, true, false, 1e9));  // switched off
    CHECK(!ShouldApply(true, false, true, false, 1e9));  // an effect this game's scripts never named
    CHECK(!ShouldApply(true, true, false, false, 1e9));  // not in a boss fight here
    CHECK(!ShouldApply(true, true, true, true, 1e9));    // the cast hit this player too
    CHECK(!ShouldApply(true, true, true, false, 1.0));   // a relay echo right after our apply
    CHECK(ShouldApply(true, true, true, false, kRepeatS + 0.1));
}

static void Resend() {
    // the origin repeats the state at a low rate while the effect and the fight last
    CHECK(ShouldResendState(true, true, true, true, kStateS));
    CHECK(!ShouldResendState(true, true, true, true, kStateS - 0.1));  // bounded rate
    CHECK(!ShouldResendState(true, false, true, true, 1e9));           // the effect ended
    CHECK(!ShouldResendState(true, true, false, true, 1e9));           // a copy a notice made never repeats
    CHECK(!ShouldResendState(true, true, true, false, 1e9));           // no boss fight
    CHECK(!ShouldResendState(false, true, true, true, 1e9));           // switched off
}

// Two games, A (origin) and B (late entrant). Each step is one frame at 1 s; messages arrive the same step.
static void Converge() {
    struct G { bool has = false, origin = false, bar = false; double applied = -1e9, sent = -1e9; int sent_n = 0; };
    G a, b;
    a.has = a.origin = a.bar = true;  // the cast hit A alone; A's rising edge notice was lost / B was not in the fight
    int applies = 0;
    for (int t = 0; t < 40; ++t) {
        const double now = t;
        if (t == 10) b.bar = true;    // B comes through the fog
        G* g[2] = {&a, &b};
        bool msg[2] = {false, false};  // a message that goes out from game i
        for (int i = 0; i < 2; ++i) {
            if (ShouldResendState(true, g[i]->has, g[i]->origin, g[i]->bar, now - g[i]->sent)) {
                g[i]->sent = now;
                ++g[i]->sent_n;
                msg[i] = true;
            }
        }
        for (int i = 0; i < 2; ++i) {
            if (!msg[i]) continue;
            G& r = *g[1 - i];
            if (ShouldApply(true, true, r.bar, r.has, now - r.applied)) {
                r.has = true;
                r.applied = now;
                ++applies;
            }
        }
    }
    CHECK(b.has && !b.origin);          // B converged
    CHECK(applies == 1);                // once
    CHECK(b.sent_n == 0);               // the copy never sends back: no ping-pong
    CHECK(a.sent_n <= 40 / int(kStateS) + 1);  // bounded
}

static void Ending() {
    CHECK(ShouldAnnounceEnd(true, false, true, true));
    CHECK(!ShouldAnnounceEnd(true, true, true, true));    // still on
    CHECK(!ShouldAnnounceEnd(true, false, false, true));  // was never on
    CHECK(!ShouldAnnounceEnd(true, false, true, false));   // a copy ending (its own removal) says nothing
    CHECK(!ShouldAnnounceEnd(false, false, true, true));
    CHECK(ShouldRemoveCopy(true, true, true, true));
    CHECK(!ShouldRemoveCopy(true, true, false, true));    // the cast hit this player itself: its own effect runs
    CHECK(!ShouldRemoveCopy(true, true, true, false));    // already gone
    CHECK(!ShouldRemoveCopy(true, false, true, true));    // not an effect this game's scripts named
    CHECK(!ShouldRemoveCopy(false, true, true, true));
    int fx = 0, slot = 0;
    bool st = true, end = false;
    CHECK(Decode(Encode(777, 3, false, true), &fx, &slot, &st, &end) && end && !st && slot == 3);
    CHECK(Decode(Encode(777, 3), &fx, &slot, &st, &end) && !end);
}

static void Wire() {
    int fx = 0, slot = 0;
    CHECK(Decode(Encode(777, 2), &fx, &slot) && fx == 777 && slot == 2);
    CHECK(Decode("{\"fx\":41}", &fx, &slot) && fx == 41 && slot == -1);
    CHECK(Decode("{\"fx\":41,\"slot\":99}", &fx, &slot) && slot == -1);
    CHECK(!Decode("", &fx, &slot));
    CHECK(!Decode("{\"fx\":0}", &fx, &slot));
    CHECK(!Decode("{\"fx\":-3}", &fx, &slot));
    CHECK(!Decode("{\"fx\":999999999}", &fx, &slot));
    CHECK(!Decode("{\"slot\":1}", &fx, &slot));
    bool st = true;
    CHECK(Decode(Encode(777, 1), &fx, &slot, &st) && !st);
    CHECK(Decode(Encode(777, 1, true), &fx, &slot, &st) && st && fx == 777 && slot == 1);
    CHECK(EnabledFromEnv(nullptr) && EnabledFromEnv("1") && EnabledFromEnv("") && !EnabledFromEnv("0"));
}

int main() {
    Script();
    KnownSet();
    Announce();
    Apply();
    Resend();
    Converge();
    Ending();
    Wire();
    if (g_failures) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::puts("party-fightfx-test: ok");
    return 0;
}
