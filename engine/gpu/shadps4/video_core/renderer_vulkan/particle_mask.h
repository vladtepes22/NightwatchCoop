// SPDX-License-Identifier: GPL-2.0-or-later
// The particle mask (bbport.ini particle_mask, BB_PARTICLE_MASK; docs/upscaler.md): which mask the
// upscaler's frame takes, and the draw the frame's particles begin at. Pure rules, no Vulkan.
#pragma once

namespace Vulkan::ParticleMask {

enum class Mask {
    None,
    Blended,   ///< `reactive`: everything blended into the scene (particles, haze, water)
    Particles, ///< `particle_mask`: only small bright spots the frame's particles added
};

/// `reactive` keeps its meaning under FSR and DLSS and covers the particles there; TAA never took it.
constexpr Mask Choose(bool reactive, bool particle_mask, bool taa) {
    if (reactive && !taa) return Mask::Blended;
    return particle_mask ? Mask::Particles : Mask::None;
}

/// A draw into the scene colour at which the frame's particles begin (after bbhost 6b4b168e2 and
/// 824655276): a geometry shader's quads (Cainhurst's snow), or a blended patch draw, the effects'
/// billboards the game expands by tessellation (Central Yharnam's ash). Patches that write depth
/// are surfaces. The sky and the fog cards blend in as plain triangles and never start it.
constexpr bool Begins(bool geometry_shader, bool patches, bool blended, bool writes_depth) {
    return geometry_shader || (patches && blended && !writes_depth);
}

} // namespace Vulkan::ParticleMask
