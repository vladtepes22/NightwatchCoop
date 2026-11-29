// SPDX-License-Identifier: GPL-3.0-or-later
// The physics world's expected step under Live FPS (start/physics_hints.h): when the list's 1/60 is dropped and
// when it is written.
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "start/physics_hints.h"

namespace {
using namespace physicshints;

int Failures() {
    int failures = 0;
    const auto expect = [&](bool ok, const char* what) {
        if (!ok) {
            std::printf("FAIL: %s\n", what);
            ++failures;
        }
    };
    float game = 0, listed = 0;
    std::memcpy(&game, kGame.data(), 4);
    std::memcpy(&listed, kListed.data(), 4);
    expect(game == 1.0f / 30.0f, "the game's value is 1/30");
    expect(listed == 1.0f / 60.0f, "the list's value is 1/60");
    expect(kExpectedStepAt == 0xA3FC3F, "the site");

    const std::uint8_t other[4] = {1, 2, 3, 4};
    expect(Decide(false, kListed.data(), kGame.data()) == Plan::Keep, "the list's 1/60 over the game's 1/30 is dropped");
    expect(Decide(true, kListed.data(), kGame.data()) == Plan::Write, "BB_PHYSICS_HINTS=0 writes the list's value");
    expect(Decide(false, nullptr, kGame.data()) == Plan::Write, "no write at the site: nothing to drop");
    expect(Decide(false, other, kGame.data()) == Plan::Write, "another value written there is not touched");
    expect(Decide(false, kGame.data(), kGame.data()) == Plan::Write, "a write of the game's own value is not touched");
    expect(Decide(false, kListed.data(), other) == Plan::Differs, "another executable: nothing changes");
    expect(Decide(false, kListed.data(), nullptr) == Plan::Differs, "no original bytes: nothing changes");
    // The decision is a constant expression (the rules stay checkable at compile time).
    static_assert(Decide(false, kListed.data(), kGame.data()) == Plan::Keep);
    return failures;
}
} // namespace

int main() {
    const int failures = Failures();
    std::printf(failures ? "physics-hints-test: %d failed\n" : "physics-hints-test: ok\n", failures);
    return failures ? 1 : 0;
}
