// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: the object motion target's two formats (runtime_info.h, MotionVectors::packed) as the
// pipeline key and the image see them, and the barriers of its three uses.
#pragma once

#include "shader_recompiler/runtime_info.h"
#include "video_core/renderer_vulkan/vk_common.h"

namespace Vulkan::MotionTarget {

/// Of the attachment.
constexpr vk::Format Format(bool packed) {
    return packed ? vk::Format::eR32G32Uint : vk::Format::eR32G32B32A32Sfloat;
}
/// Of the view the compute shaders read: integers for both (object_motion.glsl).
constexpr vk::Format ReadFormat(bool packed) {
    return packed ? vk::Format::eR32G32Uint : vk::Format::eR32G32B32A32Uint;
}
constexpr u32 BytesPerPixel(bool packed) {
    return packed ? 8 : 16;
}

/// The motion attachment in a graphics pipeline key. Also run on keys read from the cache or the
/// shader catalog, so those stored with the other format build this one's pipelines.
template <class Key>
void SetAttachment(Key& key, bool packed) {
    constexpr u32 mv = Shader::MotionVectors::Output;
    auto& color_buffer = key.color_buffers[mv];
    using enum vk::ColorComponentFlagBits;
    if (packed) {
        color_buffer.data_format = AmdGpu::DataFormat::Format32_32;
        color_buffer.num_format = AmdGpu::NumberFormat::Uint;
        key.write_masks[mv] = eR | eG;
    } else {
        color_buffer.data_format = AmdGpu::DataFormat::Format32_32_32_32;
        color_buffer.num_format = AmdGpu::NumberFormat::Float;
        key.write_masks[mv] = eR | eG | eB | eA;
    }
    color_buffer.swizzle = AmdGpu::IdentityMapping;
}

/// What must finish before, or wait for, a barrier on the target. It has three uses only: the
/// attachment of the G-buffer passes, a sampled image of compute passes (camera motion, merge and
/// debug view, ray traced bounce) and the source of a dump's copy, which has a barrier of its own.
struct Sync {
    vk::PipelineStageFlags2 stage;
    vk::AccessFlags2 access;

    bool operator==(const Sync&) const = default;
};

/// The source half of a barrier that takes the target out of `layout`.
constexpr Sync LastUse(vk::ImageLayout layout) {
    switch (layout) {
    case vk::ImageLayout::eUndefined: // a new image: no use yet
        return {vk::PipelineStageFlagBits2::eNone, vk::AccessFlagBits2::eNone};
    case vk::ImageLayout::eColorAttachmentOptimal:
        return {vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                vk::AccessFlagBits2::eColorAttachmentWrite};
    case vk::ImageLayout::eGeneral: // reads only: they must end, there is nothing to make available
        return {vk::PipelineStageFlagBits2::eComputeShader | vk::PipelineStageFlagBits2::eTransfer,
                vk::AccessFlagBits2::eNone};
    default:
        return {vk::PipelineStageFlagBits2::eAllCommands,
                vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite};
    }
}

/// The destination half of a barrier that brings it into `layout`.
constexpr Sync NextUse(vk::ImageLayout layout) {
    switch (layout) {
    case vk::ImageLayout::eColorAttachmentOptimal:
        return {vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite};
    case vk::ImageLayout::eGeneral:
        return {vk::PipelineStageFlagBits2::eComputeShader, vk::AccessFlagBits2::eShaderSampledRead};
    default:
        return {vk::PipelineStageFlagBits2::eAllCommands,
                vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite};
    }
}

/// BB_OBJECT_MOTION_NARROW_BARRIERS=0: every barrier on the target waits for all commands.
inline bool NarrowBarriers() {
    static const bool narrow = Shader::MotionSwitchOn("BB_OBJECT_MOTION_NARROW_BARRIERS");
    return narrow;
}

inline vk::ImageMemoryBarrier2 Barrier(vk::Image image, vk::ImageLayout from, vk::ImageLayout to,
                                       bool narrow) {
    const Sync all{vk::PipelineStageFlagBits2::eAllCommands,
                   vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite};
    const Sync before = narrow ? LastUse(from) : all;
    const Sync after = NextUse(to);
    return {
        .srcStageMask = before.stage,
        .srcAccessMask = before.access,
        .dstStageMask = after.stage,
        .dstAccessMask = after.access,
        .oldLayout = from,
        .newLayout = to,
        .image = image,
        .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
    };
}

} // namespace Vulkan::MotionTarget
