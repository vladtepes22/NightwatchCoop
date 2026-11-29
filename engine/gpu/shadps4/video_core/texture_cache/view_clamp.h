// SPDX-FileCopyrightText: Copyright 2026 bbport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <cstdint>

namespace VideoCore::ViewClamp {

/// bbport: a texture view's mip and layer range, in u32 so any width of the callers' fields fits.
struct Range {
    std::uint32_t base_level{};
    std::uint32_t levels{1};
    std::uint32_t base_layer{};
    std::uint32_t layers{1};

    bool operator==(const Range&) const = default;
};

/// True when the range lies inside an image of `image_levels` mips and `image_layers` layers (an
/// image reporting none counts as one).
[[nodiscard]] constexpr bool Fits(const Range& range, std::uint32_t image_levels,
                                  std::uint32_t image_layers) {
    image_levels = std::max<std::uint32_t>(image_levels, 1);
    image_layers = std::max<std::uint32_t>(image_layers, 1);
    return std::uint64_t(range.base_level) + range.levels <= image_levels &&
           std::uint64_t(range.base_layer) + range.layers <= image_layers;
}

/// bbport: the range moved inside the image it resolved to (FindImage can resolve a descriptor to
/// an existing image with fewer mips or layers: another format or a smaller size at the same
/// address, or a range a constant mip index moved). A base past the last mip or layer becomes the
/// last one, and the extents shrink to what is left, never under one (a zero-sized extent of a
/// range that does not fit becomes one). A range that fits, a zero-sized extent included, is
/// returned as it is.
[[nodiscard]] constexpr Range Clamp(Range range, std::uint32_t image_levels,
                                    std::uint32_t image_layers) {
    image_levels = std::max<std::uint32_t>(image_levels, 1);
    image_layers = std::max<std::uint32_t>(image_layers, 1);
    if (Fits(range, image_levels, image_layers)) {
        return range;
    }
    range.base_level = std::min(range.base_level, image_levels - 1);
    range.base_layer = std::min(range.base_layer, image_layers - 1);
    range.levels = std::clamp<std::uint32_t>(range.levels, 1, image_levels - range.base_level);
    range.layers = std::clamp<std::uint32_t>(range.layers, 1, image_layers - range.base_layer);
    return range;
}

} // namespace VideoCore::ViewClamp
