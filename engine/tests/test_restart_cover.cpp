// SPDX-License-Identifier: GPL-3.0-or-later
// The restart cover's rules (gpu/restart_cover.h): when the owner's black window stays, closes or gives up, when the
// covered new game shows its hidden window, and the token and process id the processes pass each other.
// Build and run: ninja -C out/gpu restart-cover-test && out/gpu/restart-cover-test.exe
#include "restart_cover.h"

#include <cstdio>

static int g_failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            ++g_failures;                                                        \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                        \
    } while (0)

static int Decide(double shown, double started, int running, int window, int input = 0, int other = 0, int end = 0) {
    bb_cover_seen s{};
    s.since_shown_s = shown;
    s.since_start_s = started;
    s.new_running = running;
    s.new_window_shown = window;
    s.player_input = input;
    s.other_in_front = other;
    s.end_asked = end;
    return bb_cover_decide(&s);
}

static void OwnerRule() {
    // the old game closes, bb-start prepares the next start: the cover stays, up to the start wait
    CHECK(Decide(1, -1, 0, 0) == BB_COVER_KEEP);
    CHECK(Decide(BB_COVER_START_WAIT_S - 1, -1, 0, 0) == BB_COVER_KEEP);
    CHECK(Decide(BB_COVER_START_WAIT_S + 1, -1, 0, 0) == BB_COVER_GIVE_UP);
    // through the new game's boot, title and load (its window hidden)
    CHECK(Decide(30, 20, 1, 0) == BB_COVER_KEEP);
    CHECK(Decide(BB_COVER_SHOW_WAIT_S, BB_COVER_SHOW_WAIT_S - 5, 1, 0) == BB_COVER_KEEP);
    // the new game shows its window: done (the foreground goes to it)
    CHECK(Decide(30, 20, 1, 1) == BB_COVER_DONE);
    // every doubt ends it: the new game ended, the time limit, a click or key, another window in front, the owner's end
    CHECK(Decide(30, 20, 0, 0) == BB_COVER_GIVE_UP);
    CHECK(Decide(200, BB_COVER_SHOW_WAIT_S + 1, 1, 0) == BB_COVER_GIVE_UP);
    CHECK(Decide(3, -1, 0, 0, 1) == BB_COVER_GIVE_UP);
    CHECK(Decide(30, 20, 1, 0, 0, 1) == BB_COVER_GIVE_UP);
    CHECK(Decide(3, -1, 0, 0, 0, 0, 1) == BB_COVER_GIVE_UP);
    // a doubt wins over a shown window: the player's input or another window is not overruled by a hand-over
    CHECK(Decide(30, 20, 1, 1, 1) == BB_COVER_GIVE_UP);
    // the game shows itself before the owner gives up on it
    CHECK(BB_REVEAL_LIMIT_S < BB_COVER_SHOW_WAIT_S);
}

static bb_reveal_seen Seen(int until_world, unsigned long long frames, double since = 10) {
    bb_reveal_seen s{};
    s.until_world = until_world;
    s.frames = frames;
    s.since_window_s = since;
    return s;
}

static void RevealRule() {
    // the title (nothing continues the character): hidden until the first frame, then shown
    bb_reveal_seen s = Seen(0, 0);
    CHECK(!bb_reveal_now(&s));
    s = Seen(0, 1);
    CHECK(bb_reveal_now(&s));
    // a party character that continues: hidden through the title and the load, shown when it is in the world
    s = Seen(1, 500);
    CHECK(!bb_reveal_now(&s));
    s.loading = 1;
    s.in_world = 1;
    CHECK(!bb_reveal_now(&s));  // the loading card still shows
    s.loading = 0;
    CHECK(bb_reveal_now(&s));
    s = Seen(1, 500);
    s.scene = 1;  // the 3D scene draws with no load (a host's world before the party board has its member)
    CHECK(bb_reveal_now(&s));
    s = Seen(1, 0);
    s.in_world = 1;  // no frame yet: nothing to show
    CHECK(!bb_reveal_now(&s));
    // shown at once whatever it waits for: the cover ended, the player must see something, the time limit
    s = Seen(1, 0);
    s.cover_gone = 1;
    CHECK(bb_reveal_now(&s));
    s = Seen(1, 500);
    s.needs_player = 1;
    CHECK(bb_reveal_now(&s));
    s = Seen(1, 0, BB_REVEAL_LIMIT_S + 1);
    CHECK(bb_reveal_now(&s));
    s = Seen(1, 0, BB_REVEAL_LIMIT_S - 1);
    CHECK(!bb_reveal_now(&s));
}

static void UntilWorld() {
    CHECK(bb_reveal_until_world(1, "1"));
    CHECK(!bb_reveal_until_world(1, "0"));
    CHECK(!bb_reveal_until_world(1, ""));
    CHECK(!bb_reveal_until_world(1, nullptr));
    CHECK(!bb_reveal_until_world(1, "10"));
    CHECK(!bb_reveal_until_world(0, "1"));  // no party: the title
}

static void Tokens() {
    CHECK(bb_cover_token_ok("1234.1"));
    CHECK(bb_cover_token_ok("42.17"));
    CHECK(!bb_cover_token_ok(nullptr));
    CHECK(!bb_cover_token_ok(""));
    CHECK(!bb_cover_token_ok(".1"));
    CHECK(!bb_cover_token_ok("1."));
    CHECK(!bb_cover_token_ok("12\\..\\x"));
    CHECK(!bb_cover_token_ok("1 2"));
    CHECK(!bb_cover_token_ok("12345678901234567890123456789012345678901"));
    CHECK(bb_cover_pid_ok("4242"));
    CHECK(!bb_cover_pid_ok("42.1"));
    CHECK(!bb_cover_pid_ok(""));
    CHECK(!bb_cover_pid_ok(nullptr));
    CHECK(!bb_cover_pid_ok("12345678901"));
}

int main() {
    OwnerRule();
    RevealRule();
    UntilWorld();
    Tokens();
    if (g_failures) {
        std::fprintf(stderr, "restart cover rules: %d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("restart cover rules: all checks passed\n");
    return 0;
}
