// SPDX-License-Identifier: GPL-3.0-or-later
// The remote characters' speed classes (gpu/shim/engine/remote_speed_rules.h). ninja -C out/gpu remote-speed-test
#include "gpu/shim/engine/remote_speed_rules.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <initializer_list>

using namespace BbEngine::RemoteSpeed;

int main() {
    assert(HunterClass(0.0f) == Still && HunterClass(0.0099f) == Still && HunterClass(0.02f) == Walk);
    assert(HunterClass(1.99f) == Walk && HunterClass(2.0f) == Run && HunterClass(5.99f) == Run && HunterClass(6.0f) == Sprint);
    assert(EnemyClass(0.0f) == Walk && EnemyClass(2.49f) == Walk && EnemyClass(2.5f) == Run);
    // At 30 the game's x 30 and the frame's own time agree; a 7 m/s sprint at 120 is a walk by x 30.
    for (const int fps : {30, 60, 120}) {
        const float dt = 1.0f / float(fps);
        Window w;
        for (int i = 0; i < fps; ++i) w.Add(true, 7.0f * dt, dt, 1);
        assert(w.frames == fps && w.held[Walk] == fps && w.real[Sprint] == fps);
        assert(std::fabs(w.moved / w.seconds - 7.0) < 1e-3);
        assert(w.game[fps == 30 ? Sprint : fps == 60 ? Run : Walk] == fps);
    }
    Window bad;
    bad.Add(true, NAN, 0.01f, 0);
    bad.Add(true, 1.0f, 0.0f, 0);
    assert(bad.frames == 0);
    std::puts("remote speed: ok");
}
