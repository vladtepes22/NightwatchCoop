// SPDX-License-Identifier: GPL-3.0-or-later
// BB_CSM_RATE: when the sun's far shadow cascades (2 and 3) are drawn (csm_cadence.cpp). The idea, the
// thresholds and the game addresses are bbhost's (d30c49734, src/engine/shadow_cadence.h, GPL-3.0).
// Pure code. Unit test: ninja -C out/gpu csm-cadence-test
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <vector>

namespace BbEngine::CsmCadence {

/// BB_CSM_RATE: the far cascades' rate in Hz; 0 (every frame, as the game) for unset, empty, 0 or no number.
inline int ParseRate(const char* v) {
    if (!v || !*v) return 0;
    char* end = nullptr;
    const long n = std::strtol(v, &end, 10);
    if (*end || n <= 0) return 0;
    return n > 1000 ? 1000 : int(n);
}

inline constexpr float kTurnCos = 0.9994f;       ///< about 2 degrees
inline constexpr float kMoveMetres = 0.5f;
inline constexpr float kLightCos = 0.99995f;
inline constexpr float kSplitMetres = 0.05f;
inline constexpr double kGapSeconds = 0.1;       ///< a longer frame: everything drawn again
inline constexpr double kOverdue = 0.75;         ///< periods a due cascade may be late to keep one a frame

struct Vec3 {
    float x = 0, y = 0, z = 0;
};
/// The cosine between two directions; -1 when one is zero or not finite (counts as turned).
inline float Cosine(const Vec3& a, const Vec3& b) {
    const float d = a.x * b.x + a.y * b.y + a.z * b.z;
    const float l = (a.x * a.x + a.y * a.y + a.z * a.z) * (b.x * b.x + b.y * b.y + b.z * b.z);
    const float c = l > 1e-12f ? d / std::sqrt(l) : -1.0f;
    return std::isfinite(c) ? c : -1.0f;
}

struct Camera {
    Vec3 right, forward, position;
};
/// Everything of a frame the decision depends on.
struct Frame {
    double now = 0;                       ///< seconds
    Camera camera;
    Vec3 light;
    std::array<float, 6> splits{};
    std::uint32_t atlas_w = 0, atlas_h = 0;
    std::uint64_t texture = 0;            ///< the atlas' depth texture
    std::uint64_t lost = 0;               ///< BbCsm::Status::lost
};

/// Why a far cascade is drawn (Due..Changed) or kept (Fresh, Waits) this frame.
enum Why : int { Due, Overdue, Moved, Changed, Fresh, Waits, WhyCount };
inline constexpr bool Draws(Why why) { return why < Fresh; }

class Cadence {
public:
    explicit Cadence(double rate) : period_(1.0 / rate) {}

    /// The far cascades (2, 3) of this frame. At most one is drawn for its age alone unless the other
    /// would grow too old; both are drawn when what they were drawn from changed.
    std::array<Why, 2> Decide(const Frame& f) {
        const double dt = f.now - last_.now;
        const bool changed = !started_ || !(dt >= 0.0 && dt <= kGapSeconds) || f.texture != last_.texture ||
                             f.atlas_w != last_.atlas_w || f.atlas_h != last_.atlas_h || f.lost != last_.lost ||
                             Cosine(f.light, light_) < kLightCos || SplitsMoved(f.splits);
        std::array<Why, 2> why{};
        if (changed) {
            why = {Changed, Changed};
            light_ = f.light;
            splits_ = f.splits;
        } else {
            // Each has a schedule of its own, one period from draw to draw, met at the nearest frame: the
            // rate holds on average at any frame rate, and frames that jitter around it all draw.
            std::array<bool, 2> due{}, over{};
            bool drawn = false;
            for (int i = 0; i < 2; ++i) {
                due[i] = f.now + dt / 2 >= far_[i].next;
                over[i] = f.now + dt - far_[i].next > period_ * kOverdue; // at the next frame, if left out now
                why[i] = Fresh;
                if (CameraMoved(far_[i].camera, f.camera)) {
                    why[i] = Moved;
                    drawn = true;
                }
            }
            const int first = far_[1].next < far_[0].next ? 1 : 0; // the later one
            for (const int i : {first, 1 - first}) {
                if (Draws(why[i]) || !due[i]) continue;
                why[i] = !drawn ? Due : over[i] ? Overdue : Waits;
                drawn |= Draws(why[i]);
            }
        }
        for (int i = 0; i < 2; ++i) {
            if (!Draws(why[i])) continue;
            const bool scheduled = why[i] == Due || why[i] == Overdue;
            far_[i] = {scheduled ? std::max(far_[i].next + period_, f.now) : f.now + period_, f.camera};
        }
        last_ = f;
        started_ = true;
        return why;
    }

private:
    struct Far {
        double next = 0; ///< when it is due again
        Camera camera;   ///< when it was drawn
    };
    static bool CameraMoved(const Camera& then, const Camera& now) {
        const float x = now.position.x - then.position.x, y = now.position.y - then.position.y,
                    z = now.position.z - then.position.z;
        return Cosine(then.right, now.right) < kTurnCos || Cosine(then.forward, now.forward) < kTurnCos ||
               !(x * x + y * y + z * z <= kMoveMetres * kMoveMetres); // not finite: moved
    }
    /// Against the values of the last full redraw, so a slow drift adds up.
    bool SplitsMoved(const std::array<float, 6>& now) const {
        for (std::size_t i = 0; i < now.size(); ++i) {
            if (!(std::fabs(now[i] - splits_[i]) <= kSplitMetres)) return true;
        }
        return false;
    }

    double period_;
    bool started_ = false;
    Frame last_;
    Vec3 light_;
    std::array<float, 6> splits_{};
    std::array<Far, 2> far_{};
};

/// Cascade c's quadrant of the 2x2 atlas.
struct Quadrant {
    std::uint16_t x, y, w, h;
};
inline Quadrant QuadrantOf(unsigned c, std::uint32_t w, std::uint32_t h) {
    return {std::uint16_t((c & 1) * (w / 2)), std::uint16_t((c >> 1 & 1) * (h / 2)), std::uint16_t(w / 2),
            std::uint16_t(h / 2)};
}

/// Read by the stub at the top of the game's cascade loop.
struct alignas(16) SkipData {
    std::uint64_t manager = 0;       ///< the main view's shadow manager
    std::uint8_t skip[4] = {};       ///< by cascade: 1 = left out
};
static_assert(offsetof(SkipData, skip) == 8);

/// The stub's code. In the loop r15 is the shadow manager and r14d the cascade; rax and the flags are dead
/// at its top. `moved`: the instructions the jump to the stub replaces (no rip-relative ones). A cascade left
/// out counts on as the loop's own end does: the next one from the top, or out after the fourth.
inline std::vector<std::uint8_t> LoopStub(const SkipData* data, const std::uint8_t* moved, std::size_t n,
                                          std::uint64_t resume, std::uint64_t top, std::uint64_t exit) {
    std::vector<std::uint8_t> c;
    const auto put = [&](std::initializer_list<std::uint8_t> b) { c.insert(c.end(), b); };
    const auto value = [&](std::uint64_t v) {
        const auto* p = reinterpret_cast<const std::uint8_t*>(&v);
        c.insert(c.end(), p, p + 8);
    };
    const auto jump = [&](std::uint64_t to) {
        put({0xff, 0x25, 0, 0, 0, 0});
        value(to);
    };
    put({0x48, 0xb8});                               // mov rax, data
    value(reinterpret_cast<std::uint64_t>(data));
    put({0x4c, 0x3b, 0x38, 0x75, 0x08});             // cmp r15, [rax]; jne normal
    put({0x42, 0x80, 0x7c, 0x30, 0x08, 0x00});       // cmp byte [rax + r14 + 8], 0
    put({0x75, std::uint8_t(n + 14)});               // jne skip
    c.insert(c.end(), moved, moved + n);             // normal:
    jump(resume);
    put({0x41, 0xff, 0xc6, 0x41, 0x83, 0xfe, 0x04}); // skip: inc r14d; cmp r14d, 4
    put({0x74, 0x0e});                               // je exit
    jump(top);
    jump(exit);
    return c;
}

} // namespace BbEngine::CsmCadence
