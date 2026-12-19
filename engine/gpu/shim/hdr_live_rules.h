// SPDX-License-Identifier: GPL-2.0-or-later
// HDR output on and off without a restart (after Lantern a4b92fcc6, 0.9.44 beta 1, HdrLive): the
// in-game menu's change makes the swapchain again with or without the HDR format. Kept for the
// restart: a frame generation swapchain (Streamline's DLSS-G owns it), and a game started in
// Native+ (its 16-bit chain is fixed at start, HdrChannel::Native16).
#pragma once

namespace BbHdrLive {

/// The HDR switch applies live (a swapchain recreate) on this run.
constexpr bool Live(bool frame_gen_swapchain, bool native16_at_start) {
    return !frame_gen_swapchain && !native16_at_start;
}

/// The menu's HDR choice differs from the start's and only a restart applies it.
constexpr bool NeedsRestart(bool now, bool at_start, bool frame_gen_swapchain, bool native16_at_start) {
    return now != at_start && !Live(frame_gen_swapchain, native16_at_start);
}

/// The presenter makes the swapchain again: the choice differs from the one the swapchain
/// follows, and it may change live.
constexpr bool Recreate(bool now, bool swapchain_follows, bool frame_gen_swapchain, bool native16_at_start) {
    return now != swapchain_follows && Live(frame_gen_swapchain, native16_at_start);
}

} // namespace BbHdrLive
