// SPDX-License-Identifier: GPL-3.0-or-later
// ninja -C out/gpu party-isz-chalice-rules-test && out/gpu/party-isz-chalice-rules-test
#include "party/party_isz_chalice_rules.h"

#include <cstdio>

using namespace coop::iszchalice;

static int g_fail = 0;
#define CHECK(x)                                                     \
    do {                                                             \
        if (!(x)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
            ++g_fail;                                                \
        }                                                            \
    } while (0)

static Input Steady() {
    Input in;
    in.enabled = true;
    in.world_up = true;
    in.loading = false;
    in.load_mode = 0;
    return in;
}

int main() {
    // The flags: the two groups of rows 6530/6532 (base 5280, groups 10 and 11) no Isz treasure sets.
    CHECK(kFlags[0] == 5290 && kFlags[1] == 5291);

    // Own world, steady, setting on: apply once.
    {
        State st;
        CHECK(Decide(st, Steady()) == Step::Apply);
        MarkDone(st);
        CHECK(Decide(st, Steady()) == Step::Wait);
        CHECK(Decide(st, Steady()) == Step::Wait);
    }
    // Setting off: never.
    {
        State st;
        Input in = Steady();
        in.enabled = false;
        CHECK(Decide(st, in) == Step::Wait);
        // Turned on later in the same load: applies then.
        CHECK(Decide(st, Steady()) == Step::Apply);
    }
    // Loading screen, no world, no flag store: wait.
    {
        State st;
        Input in = Steady();
        in.loading = true;
        CHECK(Decide(st, in) == Step::Wait);
        in = Steady();
        in.world_up = false;
        CHECK(Decide(st, in) == Step::Wait);
        in = Steady();
        in.load_mode = -1;
        CHECK(Decide(st, in) == Step::Wait);
        CHECK(!st.done);
    }
    // A guest standing in a host's world (overlay, mode 1): never written there.
    {
        State st;
        Input in = Steady();
        in.load_mode = 1;
        CHECK(Decide(st, in) == Step::Wait);
        // Back in its own world: applies.
        CHECK(Decide(st, Steady()) == Step::Apply);
    }
    // Re-armed when the world goes down (title, another character), not by a loading screen.
    {
        State st;
        CHECK(Decide(st, Steady()) == Step::Apply);
        MarkDone(st);
        Input in = Steady();
        in.loading = true;
        CHECK(Decide(st, in) == Step::Wait);
        CHECK(Decide(st, Steady()) == Step::Wait);
        in = Steady();
        in.world_up = false;
        CHECK(Decide(st, in) == Step::Wait);
        CHECK(!st.done);
        CHECK(Decide(st, Steady()) == Step::Apply);
    }
    // Only the unset flags are written.
    {
        const bool none[2] = {false, false}, first[2] = {true, false}, second[2] = {false, true}, both[2] = {true, true};
        CHECK(ToWrite(none) == 3u);
        CHECK(ToWrite(first) == 2u);
        CHECK(ToWrite(second) == 1u);
        CHECK(ToWrite(both) == 0u);
    }
    std::printf(g_fail ? "FAILED\n" : "ok\n");
    return g_fail ? 1 : 0;
}
