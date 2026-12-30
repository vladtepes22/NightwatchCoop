// SPDX-License-Identifier: GPL-3.0-or-later
// bb-shader-lab: the shader numbers in a stored pipeline key (tests/shader_lab.cpp SeedCache, tests/test_shader_records.cpp).
#pragma once

#include <map>
#include <span>

#include "common/types.h"

namespace LabKeys {

/// Points a key's stages at the permutations' numbers in another cache. Each stage is looked up once, by its old
/// hash: replacing one number after the other in place joined a stage to another permutation when one's new
/// number was the next one's old number.
inline void RenameStages(std::span<u64> hashes, const std::map<u64, u64>& renamed) {
    for (u64& hash : hashes) {
        if (const auto it = renamed.find(hash); hash && it != renamed.end()) hash = it->second;
    }
}

} // namespace LabKeys
