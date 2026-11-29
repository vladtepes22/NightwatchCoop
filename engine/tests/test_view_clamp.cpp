// SPDX-License-Identifier: GPL-2.0-or-later
// Standalone CPU checks of the texture view clamp (texture_cache/view_clamp.h).
#include <cassert>
#include <cstdint>
#include <cstdio>
#include "gpu/shadps4/video_core/texture_cache/view_clamp.h"

using namespace VideoCore::ViewClamp;

int main() {
    // Inside the image: returned as it is.
    {
        const Range r{1, 3, 0, 2};
        assert(Fits(r, 4, 2));
        assert(Clamp(r, 4, 2) == r);
        assert(Clamp(r, 10, 10) == r);
    }
    // Exactly the whole image.
    {
        const Range r{0, 5, 0, 6};
        assert(Fits(r, 5, 6));
        assert(Clamp(r, 5, 6) == r);
    }
    // Partly outside: the extents shrink to what is left.
    {
        const Range r{2, 6, 1, 4};
        assert(!Fits(r, 4, 3));
        const Range c = Clamp(r, 4, 3);
        assert((c == Range{2, 2, 1, 2}));
        assert(Fits(c, 4, 3));
    }
    // Only the layers are outside.
    {
        const Range r{0, 2, 0, 6};
        const Range c = Clamp(r, 3, 1);
        assert((c == Range{0, 2, 0, 1}));
    }
    // Fully outside: the base moves to the last mip and layer, one of each stays.
    {
        const Range r{7, 3, 9, 2};
        const Range c = Clamp(r, 4, 2);
        assert((c == Range{3, 1, 1, 1}));
        assert(Fits(c, 4, 2));
    }
    // Zero-sized extents: kept when they fit, one when the range does not fit.
    {
        const Range zero{1, 0, 0, 0};
        assert(Fits(zero, 4, 4));
        assert(Clamp(zero, 4, 4) == zero);
        const Range outside{9, 0, 9, 0};
        assert(!Fits(outside, 4, 4));
        assert((Clamp(outside, 4, 4) == Range{3, 1, 3, 1}));
    }
    // An image reporting no mips or layers counts as one.
    {
        const Range r{2, 2, 2, 2};
        assert((Clamp(r, 0, 0) == Range{0, 1, 0, 1}));
        assert(Fits(Range{0, 1, 0, 1}, 0, 0));
    }
    // No wrap-around at the top of u32.
    {
        const Range r{0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
        assert(!Fits(r, 4, 4));
        const Range c = Clamp(r, 4, 4);
        assert((c == Range{3, 1, 3, 1}));
    }
    std::puts("view-clamp-test: ok");
    return 0;
}
