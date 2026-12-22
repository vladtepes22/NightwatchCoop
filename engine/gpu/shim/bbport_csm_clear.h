// SPDX-License-Identifier: GPL-3.0-or-later
// BB_CSM_RATE (engine/csm_cadence.cpp): the clear of one cascade's quadrant of the sun's shadow atlas, as a
// packet in the game's command stream. The game clears the whole atlas once a frame by filling its HTILE,
// which the renderer turns into a load-op clear of the whole image: a cascade that is not drawn again would
// lose its shadows. With the switch on, each drawn cascade writes this NOP instead; the renderer clears
// exactly that rectangle where the packet stands (Rasterizer::ClearDepthRect). Without the switch no packet
// is ever written. Both sides report through Status. Test: csm-cadence-test.
#pragma once

#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>

namespace BbCsm {

/// First payload word: private, beside bbport_native_calls.h's 0xbb5d0000 tags.
inline constexpr std::uint32_t kPacketTag = 0xbbc50001u;
inline constexpr std::size_t kPayloadWords = 9;
inline constexpr std::size_t kPacketWords = kPayloadWords + 1;

struct ClearRect {
    std::uint64_t depth = 0; ///< guest address of the depth surface (256-byte aligned)
    std::uint64_t htile = 0; ///< guest address of its HTILE
    std::uint16_t atlas_w = 0, atlas_h = 0;
    std::uint16_t x = 0, y = 0, w = 0, h = 0;
    float value = 1.0f;
    bool operator==(const ClearRect&) const = default;
};

/// A rectangle inside the atlas, and addresses the packet can hold.
inline bool Valid(const ClearRect& r) {
    const auto address = [](std::uint64_t a) { return a != 0 && (a & 0xff) == 0 && (a >> 40) == 0; };
    return address(r.depth) && address(r.htile) && r.w != 0 && r.h != 0 && r.x + r.w <= r.atlas_w &&
           r.y + r.h <= r.atlas_h && r.value >= 0.0f && r.value <= 1.0f;
}

inline std::uint32_t Checksum(const std::uint32_t* words, std::size_t n) {
    std::uint32_t h = 0x811c9dc5u;
    for (std::size_t i = 0; i < n; ++i) h = (h ^ words[i]) * 0x01000193u;
    return h;
}

/// The whole packet: a type 3 NOP (0x10) and its payload.
inline std::array<std::uint32_t, kPacketWords> Encode(const ClearRect& r) {
    std::array<std::uint32_t, kPacketWords> p{};
    p[0] = 0xc0001000u | (std::uint32_t(kPayloadWords - 1) << 16);
    p[1] = kPacketTag;
    p[2] = std::uint32_t(r.depth >> 8);
    p[3] = std::uint32_t(r.htile >> 8);
    p[4] = r.atlas_w | std::uint32_t(r.atlas_h) << 16;
    p[5] = r.x | std::uint32_t(r.y) << 16;
    p[6] = r.w | std::uint32_t(r.h) << 16;
    p[7] = std::bit_cast<std::uint32_t>(r.value);
    p[8] = 0;
    p[9] = Checksum(p.data() + 1, kPayloadWords - 1);
    return p;
}

/// `payload`: the words after the NOP's header. False: not a whole packet of ours.
inline bool Decode(const std::uint32_t* payload, std::size_t words, ClearRect* out) {
    if (words != kPayloadWords || payload[0] != kPacketTag ||
        payload[kPayloadWords - 1] != Checksum(payload, kPayloadWords - 1)) {
        return false;
    }
    ClearRect r;
    r.depth = std::uint64_t(payload[1]) << 8;
    r.htile = std::uint64_t(payload[2]) << 8;
    r.atlas_w = std::uint16_t(payload[3]);
    r.atlas_h = std::uint16_t(payload[3] >> 16);
    r.x = std::uint16_t(payload[4]);
    r.y = std::uint16_t(payload[4] >> 16);
    r.w = std::uint16_t(payload[5]);
    r.h = std::uint16_t(payload[5] >> 16);
    r.value = std::bit_cast<float>(payload[6]);
    if (!Valid(r)) return false;
    *out = r;
    return true;
}

/// What the renderer did with the packets, read by the game side once a frame.
struct Status {
    std::atomic<std::uint64_t> cleared{0}; ///< rectangles cleared
    std::atomic<std::uint64_t> lost{0};    ///< the atlas image was missing or replaced: what a cascade kept is gone
    std::atomic<std::uint64_t> whole{0};   ///< whole-atlas clears seen after the first rectangle
    std::atomic<std::uint64_t> bad{0};     ///< packets or images that do not fit
};
inline Status& Shared() {
    static Status status;
    return status;
}

} // namespace BbCsm
