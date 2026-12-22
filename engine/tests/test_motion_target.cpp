// SPDX-License-Identifier: GPL-2.0-or-later
// The precision of the packed object motion target (runtime_info.h, MotionVectors): how far a
// vector moves by its two half floats, and that a second rounding into the upscaler's RG16F image
// adds nothing. No GPU; camera-motion-test runs the shader.
#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>

#include "motion_half.h"

int main() {
    using MotionHalf::Pack;
    using MotionHalf::Unpack;
    assert(Pack(1.0f) == 0x3c00 && Pack(-2.0f) == 0xc000 && Pack(65504.0f) == 0x7bff);
    assert(Pack(0.0f) == 0 && Pack(6.103515625e-5f) == 0x0400 && Pack(1.0f / 3.0f) == 0x3555);
    assert(Pack(1.0f / 3.0f * 2.0f, false) == 0x3955 && Pack(1.9999f) == 0x4000);
    struct Range { const char* name; float from, to; double nearest, down; };
    // The bound of a half float: half a step (nearest) or a step (towards zero) of 2^(e - 10).
    const Range ranges[] = {
        {"slow, below 1 pixel a frame", 0.0f, 1.0f, 1.0 / 4096, 1.0 / 2048},
        {"walking, below 16", 1.0f, 16.0f, 1.0 / 256, 1.0 / 128},
        {"fast, below 128", 16.0f, 128.0f, 1.0 / 32, 1.0 / 16},
        {"very fast, below 1024", 128.0f, 1024.0f, 1.0 / 4, 1.0 / 2},
        {"half a 4K screen, below 2048", 1024.0f, 2048.0f, 0.5, 1.0},
        {"a whole 4K screen, up to 3840", 2048.0f, 3840.0f, 1.0, 2.0},
    };
    for (const auto& range : ranges) {
        double worst[2] = {0, 0};
        for (int i = 0; i < 1000003; ++i) {
            const float v = range.from + (range.to - range.from) * (float(i) / 1000003.0f);
            for (int down = 0; down < 2; ++down) {
                const auto half = Pack(v, !down);
                const float back = Unpack(half);
                worst[down] = std::max(worst[down], std::fabs(double(back) - double(v)));
                // What the compute pass stores again is already a half float.
                assert(Pack(back, true) == half && Pack(back, false) == half);
            }
        }
        std::printf("Motion target: %s: worst error %.5f pixels (rounded to nearest), %.5f (cut)\n",
                    range.name, worst[0], worst[1]);
        assert(worst[0] <= range.nearest && worst[1] <= range.down);
    }
    std::puts("Motion target: PASS");
}
