// SPDX-License-Identifier: GPL-3.0-or-later
// Light zone blends (zone_blend.h). The fault and the nine blend functions: BB Vulkan (lapothecary/bloodborne-pc-vulkan)
// d4e383155, which replaces the functions; here the game's still run and only a wrong result is corrected.
//
// The zone update (0x21842b0, or its job 0x2188480) calls every parameter's blend through its class's table, and nothing else
// calls these functions, so the table entry is what changes. The classes for floats and vectors have no cut-off, the one for
// booleans takes the new value at once. The two other blends in each class (+0x38, +0x40) do cut off as well, but the game
// only ever gives them a blend time of zero.
#include "zone_blend.h"
#include "zone_blend_rules.h"
#include "engine_hooks.h"
#include "engine_state.h"
#include "../bbport_env.h"
#include <atomic>
#include <cstring>

namespace BbEngine::ZoneBlend {
namespace {
namespace R = ZoneBlendRules;

constexpr std::size_t kBlendEntry = 0x88; ///< in the class's table
constexpr std::uint8_t kBlendStart[] = {0x48, 0x8b, 0x47, 0x30, 0xeb, 0x0e}; ///< mov rax, [rdi + 0x30]; jmp +0xe

R::BlendFn g_game[9] = {};
std::atomic<unsigned> g_corrected{0};

template <int N, typename T>
bool __attribute__((sysv_abi)) Blend(const std::uint8_t* param, std::uint32_t zone, const void* old_value, void* out, float t) {
    bool corrected;
    const bool found = R::Blend<T>(g_game[N], param, zone, old_value, out, t, &corrected);
    if (corrected) {
        const unsigned n = g_corrected.fetch_add(1, std::memory_order_relaxed);
        if (n < 4 || (n & (n + 1)) == 0) host_log("Zone blend: a graphics parameter kept its value (%u so far)", n + 1);
    }
    return found;
}

struct Class {
    std::size_t table, blend;
    R::BlendFn ours;
};
constexpr Class kClasses[] = {
    {0x52e63a0, 0x291b690, Blend<0, R::Bytes4>},      {0x52e69a0, 0x2922a30, Blend<1, std::uint64_t>},
    {0x52e6a60, 0x29235e0, Blend<2, std::uint32_t>},  {0x52e6b20, 0x2924140, Blend<3, std::uint16_t>},
    {0x52e6be0, 0x2924c80, Blend<4, std::uint8_t>},   {0x52e6ca0, 0x29257c0, Blend<5, std::int64_t>},
    {0x52e6d60, 0x29262f0, Blend<6, std::int32_t>},   {0x52e6e20, 0x2926e50, Blend<7, std::int16_t>},
    {0x52e6ee0, 0x2927980, Blend<8, std::int8_t>},
};
static_assert(std::size(kClasses) == std::size(g_game));
}

bool Install(std::uint8_t* image, std::size_t size) {
    if (!bbenv::EnvOn("BB_ZONE_BLEND", true)) {
        host_log("Zone blend: the game's own (BB_ZONE_BLEND=0)");
        return false;
    }
    for (const auto& c : kClasses) {
        if (c.table + kBlendEntry + 8 > size || c.blend + sizeof(kBlendStart) > size ||
            R::Load<std::uint8_t*>(image + c.table + kBlendEntry) != image + c.blend ||
            std::memcmp(image + c.blend, kBlendStart, sizeof(kBlendStart)) != 0) {
            host_log("Zone blend: the game's own, the code at %#zx differs from 1.09", c.blend);
            return false;
        }
    }
    for (std::size_t i = 0; i < std::size(kClasses); ++i) {
        const auto& c = kClasses[i];
        g_game[i] = reinterpret_cast<R::BlendFn>(image + c.blend);
        if (!WriteCode(image + c.table + kBlendEntry, &c.ours, sizeof(c.ours))) {
            host_log("Zone blend: only %zu of %zu kinds of parameter, the table could not be written", i, std::size(kClasses));
            return false;
        }
    }
    host_log("Zone blend: whole-number graphics parameters keep their value between light zones");
    return true;
}
} // namespace BbEngine::ZoneBlend
