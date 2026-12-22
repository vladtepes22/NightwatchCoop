// SPDX-License-Identifier: GPL-2.0-or-later
// The particle mask's rules (renderer_vulkan/particle_mask.h).
#include <cstdio>
#include "video_core/renderer_vulkan/particle_mask.h"

using namespace Vulkan::ParticleMask;

// Which mask: off changes nothing, `reactive` keeps its meaning under FSR / DLSS and never reaches TAA.
static_assert(Choose(false, false, false) == Mask::None);
static_assert(Choose(false, false, true) == Mask::None);
static_assert(Choose(true, false, true) == Mask::None);
static_assert(Choose(true, false, false) == Mask::Blended);
static_assert(Choose(true, true, false) == Mask::Blended);
static_assert(Choose(false, true, false) == Mask::Particles);
static_assert(Choose(false, true, true) == Mask::Particles);
static_assert(Choose(true, true, true) == Mask::Particles);

// Where the particles begin: snow (geometry shader), ash (blended patches); not the sky or a fog card (blended
// triangles), not displaced ground (patches, opaque or writing depth).
static_assert(Begins(true, false, true, false));
static_assert(Begins(true, false, false, false));
static_assert(Begins(false, true, true, false));
static_assert(!Begins(false, false, true, false));
static_assert(!Begins(false, true, false, true));
static_assert(!Begins(false, true, false, false));
static_assert(!Begins(false, true, true, true));

int main() {
    std::puts("particle mask rules: PASS");
}
