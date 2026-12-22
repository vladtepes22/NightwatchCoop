// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: the object motion target's two formats (runtime_info.h, MotionVectors::packed) as the
// pipeline key and the image see them.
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

} // namespace Vulkan::MotionTarget
