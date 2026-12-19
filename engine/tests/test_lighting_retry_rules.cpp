#include <cassert>
#include <cstdio>
#include "gpu/shim/lighting_retry_rules.h"

using namespace BbLightingRetry;

int main() {
    State s;
    assert(Fail(s) == Verdict::SkipAndLog);
    for (std::uint32_t i = 2; i < kLimit; ++i) {
        assert(Fail(s) == Verdict::Skip);
    }
    assert(Fail(s) == Verdict::GiveUp);

    State t;
    for (std::uint32_t i = 0; i < kLimit - 1; ++i) {
        Fail(t);
    }
    Ok(t); // a good frame resets the run, so it never gives up on scattered failures
    assert(t.consecutive == 0);
    assert(Fail(t) == Verdict::SkipAndLog);
    assert(t.skipped == kLimit);
    std::puts("lighting-retry-rules-test: ok");
    return 0;
}
