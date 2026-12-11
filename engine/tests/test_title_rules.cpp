// The title while a party member's sign-in runs (party/title_rules.h). ninja -C out/gpu party-title-rules-test
#include "party/title_rules.h"

#include <cstdio>
#include <cstdlib>

#define CHECK(c)                                                                         \
    do {                                                                                 \
        if (!(c)) {                                                                      \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c);   \
            std::exit(1);                                                                \
        }                                                                                \
    } while (0)

using namespace coop::title;

static SigninView Running() {
    SigninView v;
    v.in_party = true;
    v.ss_info = 1;
    v.ss_info_started = 1;
    v.pending = 1;
    return v;
}

int main() {
    // a sign-in request in flight: Cross held
    CHECK(SigninHold(Running()));
    {
        SigninView v = Running();
        v.pending = 0;
        v.since_last = 2.0;  // between two requests
        CHECK(SigninHold(v));
        v.since_last = 6.0;
        CHECK(!SigninHold(v));
    }
    // the test report: the login dialog came up while the request still waited for the party link: never held then
    {
        SigninView v = Running();
        v.dialog_up = true;
        CHECK(!SigninHold(v));
    }
    // a guest whose wait for the link ran out: its requests fail, nothing to protect (the held retry after YES too)
    {
        SigninView v = Running();
        v.link_wait_over = true;
        CHECK(!SigninHold(v));
    }
    // no party, the world, a load, off, given up, a failure, the notices done
    for (int k = 0; k < 7; ++k) {
        SigninView v = Running();
        if (k == 0) v.in_party = false;
        if (k == 1) v.world_up = true;
        if (k == 2) v.loading = true;
        if (k == 3) v.on = false;
        if (k == 4) v.gave_up = true;
        if (k == 5) v.failures = 1;
        if (k == 6) v.notice = 1;
        CHECK(!SigninHold(v));
    }
    // the game's request timer: raised for a guest on the title only, above any wait for the link (10 min at most)
    CHECK(RaiseRequestTimer(true, true, false));
    CHECK(!RaiseRequestTimer(true, true, true) && !RaiseRequestTimer(true, false, false) && !RaiseRequestTimer(false, true, false));
    CHECK(kTitleRequestS > 600.0f + 30.0f && kGameRequestS == 15.0f);
    std::puts("party-title-rules-test: ok");
    return 0;
}
