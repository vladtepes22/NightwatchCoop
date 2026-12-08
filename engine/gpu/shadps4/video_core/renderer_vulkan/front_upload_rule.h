// SPDX-FileCopyrightText: Copyright 2026 bbport
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

// bbport (BB_FRONT_UPLOADS, after Supermedo 4c59e6304 RefreshImage, a safe subset): whether the
// first upload of a texture goes into the command buffer submitted ahead of the frame's
// (Scheduler::RecordFrontCopy) instead of in line, where it ends the render pass and waits at
// barriers between the draws.
//
// The upload then runs before every command recorded earlier in the same submission, so it may
// only when none of them can see a difference:
//  - state: the image was never used (one backing with the image's sample count, undefined
//    layout, no per-subresource states), so nothing earlier reads or writes it;
//  - flags: not written by the GPU (GpuModified, GpuDirty, MaybeGpuDirty);
//  - usage: not a render, depth or storage target, a video-out surface or a scene proxy;
//  - source: the data is guest memory read by the CPU into staging (the copy threads), or the
//    guest memory chunk itself; never a buffer the GPU fills in this submission (the buffer
//    cache's VRAM copy, the pre-upload arena, the arena bound in place);
//  - GPU-written: the guest range has no GPU write pending (buffer cache), nothing recorded in
//    this submission wrote the source buffer range (Runtime::WrittenThisSubmission, by buffer)
//    nor the guest range (BufferCache::GuestWrittenInSubmission, by guest address).
// The first five are Supermedo's conditions, the GPU-dirty flags, the source kind and the
// written check are ours (threaded recording, guest memory in place).
//
// Plain logic: tests/test_front_upload_rule.cpp.

#include <cstdint>

namespace Vulkan::FrontUpload {

/// Why an upload stays in line; None: it goes ahead.
enum class Refusal : std::uint8_t {
    None = 0,
    Off,        ///< BB_FRONT_UPLOADS=0, or a small GPU without the switch (never counted)
    State,      ///< used before (layout, subresource states, backing samples)
    Flags,      ///< written by the GPU
    Usage,      ///< a target, storage image, video-out surface or scene proxy
    Source,     ///< data from a buffer the GPU fills
    GpuWritten, ///< the guest range or the source range has a GPU write pending
    Count,
};

inline constexpr const char* RefusalName(Refusal refusal) {
    switch (refusal) {
    case Refusal::None:
        return "taken";
    case Refusal::Off:
        return "off";
    case Refusal::State:
        return "state";
    case Refusal::Flags:
        return "flags";
    case Refusal::Usage:
        return "usage";
    case Refusal::Source:
        return "source";
    case Refusal::GpuWritten:
        return "GPU-written";
    case Refusal::Count:
        break;
    }
    return "?";
}

/// Where the texture data comes from (BufferCache::ObtainBufferForImage).
enum class Source : std::uint8_t {
    Other = 0,  ///< a buffer the GPU may fill (VRAM copy, arena, pre-upload, stream data)
    CpuStaging, ///< staging the CPU (the copy threads) fills from guest memory
    GuestChunk, ///< the guest memory chunk itself, read in place (BB_GUEST_IN_PLACE)
};

struct Inputs {
    bool enabled = false; ///< Enabled(): the switch and the small-GPU rule
    // State.
    bool has_backing = false;
    bool samples_match = false; ///< backing samples == the image's
    bool undefined_layout = false;
    bool no_subresource_states = false;
    // Flags.
    bool gpu_modified = false;
    bool gpu_dirty = false;
    bool maybe_gpu_dirty = false;
    // Usage.
    bool render_target = false;
    bool depth_target = false;
    bool storage = false;
    bool vo_surface = false;
    bool scene_proxy = false;
    // Known once the source is obtained: Decide answers Source before reading these.
    Source source = Source::Other;
    bool region_gpu_modified = false;     ///< BufferCache::IsRegionGpuModified
    bool written_this_submission = false; ///< Runtime::WrittenThisSubmission (by buffer)
    /// BufferCache::GuestWrittenInSubmission: a GPU write to the guest range noted in the open
    /// submission, by guest address, whichever buffer it goes through (the in-place arena or the
    /// guest chunk map the same memory). IsRegionGpuModified already answers yes for these with
    /// BB_GUEST_IN_PLACE; this asks the write ticks directly, without its refresh throttle.
    bool guest_written_this_submission = false;
};

/// The checks that need no source: an image that fails them stays in line before its data is
/// obtained (and the render pass ends where it always did).
constexpr Refusal DecideImage(const Inputs& in) {
    if (!in.enabled) {
        return Refusal::Off;
    }
    if (!in.has_backing || !in.samples_match || !in.undefined_layout ||
        !in.no_subresource_states) {
        return Refusal::State;
    }
    if (in.gpu_modified || in.gpu_dirty || in.maybe_gpu_dirty) {
        return Refusal::Flags;
    }
    if (in.render_target || in.depth_target || in.storage || in.vo_surface || in.scene_proxy) {
        return Refusal::Usage;
    }
    return Refusal::None;
}

/// All checks, in the order above.
constexpr Refusal Decide(const Inputs& in) {
    if (const Refusal refusal = DecideImage(in); refusal != Refusal::None) {
        return refusal;
    }
    if (in.source != Source::CpuStaging && in.source != Source::GuestChunk) {
        return Refusal::Source;
    }
    if (in.region_gpu_modified || in.written_this_submission || in.guest_written_this_submission) {
        return Refusal::GpuWritten;
    }
    return Refusal::None;
}

namespace Detail {
constexpr bool Same(const char* a, const char* b) {
    for (; *a && *b; ++a, ++b) {
        if (*a != *b) {
            return false;
        }
    }
    return *a == *b;
}
} // namespace Detail

/// BB_FRONT_UPLOADS: off for "0" (or anything starting with 0, as the renderer's other BB_*
/// switches read, GpuSavings::EnvOn), "off", "false" or "no" (as the party switches read,
/// SwitchOn); any other value: on, small GPUs included (as Supermedo's). Unset or empty: on
/// unless the GPU is small (StagingPrewarm::IsSmallGpu).
constexpr bool Enabled(const char* env, bool small_gpu) {
    if (!env || !env[0]) {
        return !small_gpu;
    }
    return !(env[0] == '0' || Detail::Same(env, "off") || Detail::Same(env, "false") ||
             Detail::Same(env, "no"));
}

} // namespace Vulkan::FrontUpload
