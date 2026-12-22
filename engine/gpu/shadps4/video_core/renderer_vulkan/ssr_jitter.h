// SPDX-License-Identifier: GPL-3.0-or-later
// bbport: the camera jitter for the game's screen-space reflections (idea: bbhost b5872c734, GPL-3; own code).
//
// The temporal upscalers and TAA move the viewport of the scene's draws by a fraction of a pixel, so the depth
// the reflection pass (pixel shader 6c2323c2, drawn by 0xea8f00) marches through is moved too, while the game
// fills the pass's constants from the camera alone. On a street seen at a low angle a depth value taken for the
// pixel beside it lies above or below the surface. The constants, as 0xea9070-0xea9611 writes them (dwords, rows):
//    0-15  clip to view: the inverse of the projection
//   16-31  view to clip: the projection; the shader divides by the view's z, which row 28 says is w
//   48-63  clip to the clip space of the frame before (inverse projection x inverse view x view-projection at
//          +0x1530): where the hit's colour is read in the last frame's picture (+0x1078, half size). That
//          picture is copied from the scene (0x22ae0a0) with the jitter of its own frame, unless the upscaler
//          resolved the scene first.
#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace Vulkan::SsrJitter {

inline constexpr std::size_t kDwords = 80;
using Constants = std::array<float, kDwords>;

/// How far the picture is moved, in the pass's clip space: x right, y up, 2 across the screen.
struct Shift {
    float x = 0.0f, y = 0.0f;
    [[nodiscard]] constexpr bool None() const noexcept {
        return x == 0.0f && y == 0.0f;
    }
};

/// A viewport offset in pixels (x right, y down) of a `width` x `height` viewport. The pass takes its
/// clip y from the texture coordinate (1 - 2v), so the viewport's own y direction does not matter.
[[nodiscard]] inline Shift FromPixels(std::array<float, 2> jitter, float width, float height) noexcept {
    width = std::abs(width);
    height = std::abs(height);
    if (!(width >= 1.0f) || !(height >= 1.0f)) {
        return {};
    }
    return {2.0f * jitter[0] / width, -2.0f * jitter[1] / height};
}

enum class Result : std::uint8_t { Unchanged, Changed, Unexpected };

/// Makes the matrices fit a depth moved by `depth` and a last picture moved by `picture`. Unchanged (not a
/// bit written) without jitter; Unexpected (nothing written either) when these are not the pass's constants.
[[nodiscard]] inline Result Apply(Constants& c, Shift depth, Shift picture) noexcept {
    if (depth.None() && picture.None()) {
        return Result::Unchanged;
    }
    for (std::size_t i = 0; i < 64; ++i) {
        if (!std::isfinite(c[i])) {
            return Result::Unexpected;
        }
    }
    if (std::abs(c[28]) > 1e-3f || std::abs(c[29]) > 1e-3f || std::abs(c[30] - 1.0f) > 1e-3f ||
        std::abs(c[31]) > 1e-3f) {
        return Result::Unexpected;
    }
    // Clip space in: the moved position less the move.
    for (const std::size_t first : {std::size_t{0}, std::size_t{48}}) {
        for (std::size_t row = first; row < first + 16; row += 4) {
            c[row + 3] -= depth.x * c[row] + depth.y * c[row + 1];
        }
    }
    // Clip space out: the move times w.
    for (std::size_t i = 0; i < 4; ++i) {
        c[16 + i] += depth.x * c[28 + i];
        c[20 + i] += depth.y * c[28 + i];
        c[48 + i] += picture.x * c[60 + i];
        c[52 + i] += picture.y * c[60 + i];
    }
    return Result::Changed;
}

/// What the pass's two inputs were drawn with, learned from the draws themselves.
struct Tracker {
    Shift scene;                 ///< this frame's scene draws so far
    Shift picture;               ///< the picture the pass reads its colour from
    std::uint64_t picture_at = 0; ///< its address, known from the pass's first draw on

    void NewFrame() noexcept {
        scene = {};
    }
    /// A draw into the picture; `jittered`: the scene it copies has not been resolved by the upscaler.
    void PictureDrawn(bool jittered) noexcept {
        picture = jittered ? scene : Shift{};
    }
    /// The picture the pass reads; another one than before (a new size): nothing is known of it yet.
    void PictureRead(std::uint64_t address) noexcept {
        if (address != picture_at) {
            picture_at = address;
            picture = {};
        }
    }
};

} // namespace Vulkan::SsrJitter
