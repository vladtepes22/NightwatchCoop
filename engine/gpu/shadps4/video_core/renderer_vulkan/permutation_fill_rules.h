// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// bbport: the decisions of PipelineCache::FillPermutations (vk_pipeline_serialization.cpp), kept
// apart for the native test (tests/test_permutation_fill.cpp). After Supermedo 4c59e6304.
#include <cstddef>

namespace Vulkan::PermutationFill {

/// LoadShaderMeta refuses permutation indices from here on.
inline constexpr std::size_t MaxIndex = 4096;

/// The line warmup.running holds while FillPermutations runs (no pipeline key looks like it).
inline constexpr const char* GuardEntry = "shader-permutations";

/// BB_WARM_PERMUTATIONS: on unless it starts with '0'.
inline bool Enabled(const char* env) {
    return !(env && env[0] == '0');
}

enum class Step { Look, Skip, Stop };

/// Index `idx` of a program with `count` permutation slots, `loaded` when that slot holds a
/// module: look the cache record up, skip it (already there) or end the program's scan.
inline Step Next(std::size_t idx, std::size_t count, bool loaded) {
    if (idx >= MaxIndex) {
        return Step::Stop;
    }
    return idx < count && loaded ? Step::Skip : Step::Look;
}

/// No cache record at `idx`: a hole inside the slots goes on to the next index, past the last
/// slot the records have ended (each new permutation is stored at the next free index).
inline bool StopOnMissing(std::size_t idx, std::size_t count) {
    return idx >= count;
}

/// A cached permutation is taken in only where a cached pipeline using it could be built
/// (LoadGraphicsPipeline's rules): motion vertex shaders need vertexPipelineStoresAndAtomics,
/// position-capture ones ray query with the camera tracked at start.
inline bool Keep(bool vertex_motion, bool vertex_capture, bool stores_and_atomics,
                 bool capture_on) {
    if (vertex_motion && !stores_and_atomics) {
        return false;
    }
    return !vertex_capture || capture_on;
}

} // namespace Vulkan::PermutationFill
