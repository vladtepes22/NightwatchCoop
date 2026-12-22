// SPDX-License-Identifier: GPL-3.0-or-later
// The speed classes the game gives other players' hunters and the enemies another PC runs (remote_speed.cpp), as pure
// code. Test: remote-speed-test (tests/test_remote_speed.cpp).
#pragma once
#include <cmath>

namespace BbEngine::RemoteSpeed {
inline constexpr float kGameRate = 30.0f;  ///< the game's "movement this frame" to "metres a second"
inline constexpr float kEnemyRun = 2.5f;

enum Class : int { Still, Walk, Run, Sprint, kClasses };

/// NetworkManipulator (0x1525982..0x15259c2): under 0.01 m/s still, under 2 walk, under 6 run, else sprint.
inline Class HunterClass(float speed) {
    if (speed < 0.01f) return Still;
    if (speed < 2.0f) return Walk;
    return speed < 6.0f ? Run : Sprint;
}

/// NetAIManipulator (0x1523a12..0x1523a26): under 2.5 m/s the stick at half (walk), else full (run).
inline Class EnemyClass(float speed) { return speed < kEnemyRun ? Walk : Run; }

/// The rate for an update whose own step is `step` s: 1 / step above 30 FPS, the game's 30 for a step of 1/30 s or
/// longer (an update the game skipped frames for covers more time at once; it takes that x 30 on the console too).
inline constexpr float kGameStep = 0.0333f, kLeastStep = 0.001f;
inline float Rate(float step) {
    if (step >= kGameStep) return kGameRate;
    return 1.0f / (step > kLeastStep ? step : kLeastStep);
}

/// One character's frames since its last log line.
struct Window {
    int frames = 0;
    double seconds = 0, moved = 0;
    int game[kClasses] = {};  ///< the class by the game's movement x 30
    int real[kClasses] = {};  ///< the class by movement / the frame's time
    int held[kClasses] = {};  ///< the class the hunter's manipulator holds (0.2 s hysteresis)

    void Add(bool hunter, float move, float dt, int held_class) {
        if (!std::isfinite(move) || !(dt > 0.0f)) return;
        ++frames;
        seconds += dt;
        moved += move;
        ++game[hunter ? HunterClass(move * kGameRate) : EnemyClass(move * kGameRate)];
        ++real[hunter ? HunterClass(move / dt) : EnemyClass(move / dt)];
        if (held_class >= 0 && held_class < kClasses) ++held[held_class];
    }
};
}
