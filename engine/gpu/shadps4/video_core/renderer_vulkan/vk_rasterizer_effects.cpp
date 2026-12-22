// SPDX-License-Identifier: GPL-3.0-or-later
// bbport: where the optional lighting passes hook into the frame. Every hook returns at once
// unless a lighting effect is on, so a player with all of them off pays one branch per call.
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <optional>
#include <string>

#include <fmt/format.h>

#include <xxhash.h>

#include "bbport_settings.h"
#include "core/memory.h"
#include "video_core/amdgpu/liverpool.h"
#include "video_core/renderer_vulkan/lighting_rules.h"
#include "video_core/renderer_vulkan/rt_lamp_rules.h"
#include "video_core/renderer_vulkan/vk_ao_spatial.h"
#include "video_core/renderer_vulkan/vk_effect_shaders.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"
#include "video_core/renderer_vulkan/vk_volumetric_light.h"

namespace Vulkan {

namespace {
// The game's pixel shaders (pgm_hash): the sun shadow resolve (writes the shadow mask the contact
// shadow pass and soft sun shadows rework), the blur that follows it, and passes that are never lamps.
constexpr u64 ShadowResolveHash = 0xf55643de;
constexpr u64 ShadowBlurHash = 0x11ffdfb5;
constexpr u64 HdrPostHash = 0xccbf44a6;
constexpr u64 DirectionalTableHash = 0xd92266b9;
constexpr u64 SceneTargetHash = 0x32e47788;
constexpr u64 PointGridVertexHash = 0x8747a367;

/// Lights per tile in the game's tiled point-light shaders (lamp fog reads them).
u32 PointLightCount(u64 hash) {
    return RtLamps::TileFamily(hash, false).count;
}

/// The game's own light list as extra lamps: ray traced lamps only, which this build does not have.
bool GameLamps() {
    return false;
}

RtLamps::Family LampFamily(const GraphicsPipeline* pipeline, u64 hash, bool families, bool extended) {
    RtLamps::Family family = RtLamps::TileFamily(hash, families || extended);
    const bool claimed = hash == ShadowResolveHash || hash == ShadowBlurHash || hash == HdrPostHash ||
                         hash == DirectionalTableHash || hash == SceneTargetHash ||
                         hash == EffectShaders::SsaoHash || hash == EffectShaders::SsrHash ||
                         hash == EffectShaders::SsrCompositeHash || hash == EffectShaders::MotionBlurHash;
    if (!family.Lamp() && extended && !claimed && (pipeline->GetGraphicsKey().mrt_mask & 3) == 3 &&
        pipeline->GetStage(Shader::SwStage::Vertex).pgm_hash == PointGridVertexHash) {
        family.unknown = true;
    }
    return family;
}

/// The first four buffer offsets of a draw, packed as the shaders read them (PushData::buf_offsets).
u32 PackedOffsets(const Shader::PushData& push) {
    static_assert(offsetof(Shader::PushData, buf_offsets) == 80);
    u32 word = 0;
    std::memcpy(&word, push.buf_offsets.data(), sizeof(word));
    return word;
}

u64 FragmentHash(const GraphicsPipeline* pipeline) {
    const auto* ps = pipeline->GetStages()[u32(Shader::SwStage::Fragment)];
    return ps ? ps->pgm_hash : 0;
}
} // namespace

void Rasterizer::EffectsOnFrameEnd() {
    ssr_jitter.NewFrame();
    const auto& s = BbSettings::Get();
    bool on[BbSettings::EffectCount];
    for (int e = 0; e < BbSettings::EffectCount; ++e) {
        on[e] = s.effects[e].load(std::memory_order_relaxed);
    }
    // Ray traced lighting on a GPU without ray query, or switched on after the start: nothing of it
    // runs, so its row alone does not start the hooks either.
    on[BbSettings::EffectRayTracing] = on[BbSettings::EffectRayTracing] && rt_shadow->Capturing();
    const bool lighting = LightingRules::AnyWanted(on);
    // Improved reflections is built in at start (the SSR pass's shader replaced): while it is, its
    // passes run whatever the row says now (upstream v0.9.43).
    effects_wanted = lighting || EffectShaders::SsrActive();
    if (!lighting) {
        contact_shadow->Drop();
        point_shadow->Drop();
    }
    point_shadow->OnFrameEnd();
    rt_shadow->OnFrameEnd();
    ssgi->OnFrameEnd();
    if (ssr_temporal) {
        ssr_temporal->OnFrameEnd();
    }
    if (!on[BbSettings::EffectGi] && !rt_shadow->Wanted()) {
        ssgi->Release(); // the row was switched off: give the images back
    }
}

void Rasterizer::EffectsBeforeTargets(const GraphicsPipeline* pipeline) {
    if (!effects_wanted) {
        return;
    }
    const u64 hash = FragmentHash(pipeline);
    // Improved reflections: the SSR pass drawn last is resolved over frames (and traced at full size)
    // before the next draw.
    if (ssr_temporal && hash != EffectShaders::SsrHash) {
        ssr_temporal->Flush(upscaler->Jitter());
    }
    // The contact shadow / soft sun shadow pass runs on the finished sun shadow mask: before the next
    // draw that changes targets, but not before the game's own blur of it (which it then follows).
    contact_shadow->Flush(hash == ShadowBlurHash);
    if (!LampFamily(pipeline, hash, rt_shadow->Wanted(), GameLamps() && rt_shadow->Wanted()).Lamp()) {
        if (point_shadow->Pending()) {
            const auto& regs = stage_regs ? *stage_regs : liverpool->regs; // Regs(), inline in vk_rasterizer.cpp
            const auto* ps = pipeline->GetStages()[u32(Shader::SwStage::Fragment)];
            const bool writes_color =
                pipeline->GetGraphicsKey().mrt_mask != 0 &&
                regs.color_control.mode != AmdGpu::ColorControl::OperationMode::Disable;
            const bool writes_depth =
                regs.depth_control.depth_enable && regs.depth_control.depth_write_enable;
            const auto lights = point_shadow->PendingAddresses();
            const auto is_light = [&](VAddr address) {
                return address != 0 && (address == lights[0] || address == lights[1]);
            };
            const u32 mrt = pipeline->GetGraphicsKey().mrt_mask;
            bool touches = !lights[0] || !lights[1] || (ps && ps->has_storage_images);
            for (u32 cb = 0; writes_color && !touches && cb < 8; ++cb) {
                touches = (mrt & (1u << cb)) && is_light(regs.color_buffers[cb].Address());
            }
            for (std::size_t i = 0; ps && !touches && i < ps->images.size(); ++i) {
                touches = is_light(ps->images[i].GetSharp(*ps).Address());
            }
            if (!writes_depth && !touches) {
                point_shadow->Kept();
                return;
            }
            point_shadow->Ended(hash);
        }
        const auto jitter = upscaler->Jitter();
        point_shadow->Flush(jitter[0] != 0.0f || jitter[1] != 0.0f);
    }
}

void Rasterizer::EffectsAfterTargets(const GraphicsPipeline* pipeline) {
    if (!effects_wanted) {
        return;
    }
    const auto& key = pipeline->GetGraphicsKey();
    if (std::popcount(key.mrt_mask) >= 5 && db_desc.first) {
        volumetric_light->Reset();
        ssgi->OnGBufferDraw(db_desc.first, cb_descs[2].first, cb_descs[0].first);
    }
    if (cb_descs[0].first && EffectShaders::GtaoActive() &&
        FragmentHash(pipeline) == EffectShaders::SsaoHash) {
        ssgi->OnAoDraw(cb_descs[0].first);
    }
}

void Rasterizer::EffectsBlendedScene() {
    if (!effects_wanted) {
        return;
    }
    ssgi->OnOpaqueScene(cb_descs[0].first, db_desc.first, upscaler->Jitter());
}

void Rasterizer::EffectsBeforeUpscaler(u64 compute_hash) {
    if (!effects_wanted) {
        return;
    }
    if (compute_hash == upscaler->TriggerHash()) {
        const auto camera = camera_motion->PassMatrices();
        volumetric_light->SetCamera({camera.view, camera.inv_view, camera.valid});
        volumetric_light->Composite(upscaler->SceneColor(), "the upscaler");
    }
}

void Rasterizer::EffectsBeforeResources(const GraphicsPipeline* pipeline) {
    if (!effects_wanted) {
        return;
    }
    if (FragmentHash(pipeline) == HdrPostHash) {
        const auto camera = camera_motion->PassMatrices();
        volumetric_light->SetCamera({camera.view, camera.inv_view, camera.valid});
        volumetric_light->Composite();
    }
}

// bbport (upstream v0.9.43): only draws of capture pipelines come here, and those exist only while
// ray traced lighting is running (PipelineCache::SetPositionCapture). The capture index goes into
// motion_param: all of it, or its high half when the shader also does object motion.
void Rasterizer::EffectsCaptureDraw(const AmdGpu::Regs& regs, const GraphicsPipeline* pipeline,
                                    bool is_indexed, u32 index_offset) {
    const u32 mode = pipeline->GetGraphicsKey().motion_vectors;
    if (mode == Shader::MotionVectors::VertexBoth) {
        push_data.motion_param &= 0xffffu;
    } else {
        push_data.motion_param = 0;
    }
    if (!rt_shadow->Wanted() || !motion_geometry) {
        return;
    }
    u64* const capture_clock = rt_shadow->CaptureClock();
    const auto capture_start =
        capture_clock ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    const auto& vs = pipeline->GetStage(Shader::SwStage::Vertex);
    const auto* ps = pipeline->GetStages()[u32(Shader::SwStage::Fragment)];
    const auto& fetch = pipeline->GetFetchShader();
    u32 first_vertex = regs.index_offset, first_instance = 0;
    if (fetch) {
        if (first_vertex == 0 && fetch->vertex_offset_sgpr != -1) {
            first_vertex = vs.UserData()[fetch->vertex_offset_sgpr];
        }
        if (fetch->instance_offset_sgpr != -1) {
            first_instance = vs.UserData()[fetch->instance_offset_sgpr];
        }
    }
    const u32 index_size = regs.index_buffer_type.index_type == AmdGpu::IndexType::Index16 ? 2u : 4u;
    RtShadow::Draw draw{
        .shader = vs.pgm_hash,
        .geometry = motion_geometry,
        .index_size = index_size,
        .index_count = regs.num_indices,
        .first_vertex = first_vertex,
        .first_instance = first_instance,
        .instances = regs.num_instances.NumInstances(),
        .restart = regs.enable_primitive_restart != 0,
        .strip = regs.primitive_type == AmdGpu::PrimitiveType::TriangleStrip,
        .triangles = regs.primitive_type == AmdGpu::PrimitiveType::TriangleStrip ||
                     regs.primitive_type == AmdGpu::PrimitiveType::TriangleList,
        .shadow_pass = !gbuffer_draw &&
                       regs.depth_buffer.Pitch() == regs.depth_buffer.Height() &&
                       regs.depth_buffer.Height() >= 1024,
        .camera_pass = gbuffer_draw,
        .solid = regs.depth_control.depth_write_enable != 0 && !regs.blend_control[0].enable,
        .alpha = ps && ps->has_discard,
    };
    if (fetch) {
        for (const auto& attribute : fetch->attributes) {
            if (attribute.semantic == 0) {
                draw.positions = attribute.GetSharp(vs).base_address;
                break;
            }
        }
    }
    if (is_indexed) {
        const VAddr address = regs.index_base_address.Address<VAddr>() + u64(index_offset) * index_size;
        const u64 bytes = u64(regs.num_indices) * index_size;
        if (address && memory->IsValidGpuMapping(address, 0) &&
            memory->ClampRangeSize(address, bytes) == bytes) {
            draw.indices = address;
        }
    }
    const bool rigid = rt_shadow->RigidWanted();
    draw.pose.known = rigid && (draw.camera_pass || draw.shadow_pass) && vs.images.empty() && !vs.has_readconst &&
                      !vs.uses_dma;
    for (const auto& resource : vs.buffers) {
        if (resource.IsSpecial()) {
            continue;
        }
        const auto buffer = resource.GetSharp(vs);
        const u32 size = buffer.GetSize();
        if (!buffer.Valid() || !memory->IsValidGpuMapping(buffer.base_address, 0) ||
            memory->ClampRangeSize(buffer.base_address, size) != size) {
            draw.pose.known = false;
            continue;
        }
        if (size == 864) {
            draw.constants = reinterpret_cast<const float*>(buffer.base_address);
            continue;
        }
        if (draw.pose.known) {
            if (size > RtRules::PaletteHashLimit ||
                buffer_cache.IsRegionGpuWrittenTracked(buffer.base_address, size)) {
                draw.pose.known = false;
            } else {
                draw.pose.hash = XXH3_64bits_withSeed(reinterpret_cast<const void*>(buffer.base_address), size,
                                                      draw.pose.hash ^ size);
            }
        }
        if (buffer.GetStride() == 16) {
            const auto role = Motion::ClassifyBuffer(size);
            if (role == Motion::BufferRole::Skeleton) {
                draw.skinned = true;
            } else if (role == Motion::BufferRole::SmallSkeleton) {
                draw.palette = XXH3_64bits_withSeed(reinterpret_cast<const void*>(buffer.base_address),
                                                    size, draw.palette);
                if (!draw.anchor) {
                    draw.anchor = reinterpret_cast<const float*>(buffer.base_address);
                }
            }
            if (rigid && role != Motion::BufferRole::Skeleton &&
                RtRules::PaletteBuffer(size, resource.only_const_reads)) {
                draw.bones.present = true;
                if (buffer_cache.IsRegionGpuWrittenTracked(buffer.base_address, size)) {
                    draw.bones.written = true;
                } else if (!RtRules::PaletteHashed(size)) {
                    draw.bones.pooled = true;
                } else {
                    draw.bones.hash = XXH3_64bits_withSeed(
                        reinterpret_cast<const void*>(buffer.base_address), size, draw.bones.hash);
                    draw.bones.bytes += size;
                }
            }
        }
    }
    const u32 param = rt_shadow->PrepareDraw(draw);
    if (mode == Shader::MotionVectors::VertexBoth) {
        push_data.motion_param |= param << 16;
    } else {
        push_data.motion_param = param;
    }
    if (capture_clock) {
        *capture_clock += u64(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                  std::chrono::steady_clock::now() - capture_start)
                                  .count());
    }
}

vk::Rect2D Rasterizer::EffectTile(const AmdGpu::Regs& regs, const GraphicsPipeline* pipeline,
                                  bool is_indexed, u32 index_offset, u32 first_vertex) const {
    const vk::Rect2D scissor = DrawScissor(0);
    const auto& fetch = pipeline->GetFetchShader();
    const auto& v = vertex_binds;
    const auto position =
        std::ranges::find(v.attributes, 0u, &vk::VertexInputAttributeDescription2EXT::location);
    if (!fetch || position == v.attributes.end() || position->binding >= v.num_buffers) {
        return scissor;
    }
    const auto& vs = pipeline->GetStage(Shader::SwStage::Vertex);
    VAddr base = 0;
    u32 stride = 0;
    for (const auto& attribute : fetch->attributes) {
        if (attribute.semantic == 0) {
            const auto sharp = attribute.GetSharp(vs);
            base = sharp.base_address;
            stride = sharp.GetStride();
        }
    }
    if (!base || stride < 16) {
        return scissor;
    }
    const u32 index_size = regs.index_buffer_type.index_type == AmdGpu::IndexType::Index16 ? 2u : 4u;
    const VAddr indices =
        is_indexed ? regs.index_base_address.Address<VAddr>() + u64(index_offset) * index_size : 0;
    if (is_indexed && (!memory->IsValidGpuMapping(indices, 0) ||
                       memory->ClampRangeSize(indices, 4 * index_size) != 4 * index_size)) {
        return scissor;
    }
    const auto& vp = regs.viewports[0];
    float lo_x = 1e30f, lo_y = 1e30f, hi_x = -1e30f, hi_y = -1e30f;
    for (u32 i = 0; i < 4; ++i) {
        u32 index = i;
        if (is_indexed) {
            index = index_size == 2
                        ? reinterpret_cast<const u16*>(indices)[i]
                        : reinterpret_cast<const u32*>(indices)[i];
        }
        const VAddr at = base + u64(s64(index) + s64(s32(first_vertex))) * stride + position->offset;
        if (!memory->IsValidGpuMapping(at, 0) || memory->ClampRangeSize(at, 16) != 16) {
            return scissor;
        }
        const auto* p = reinterpret_cast<const float*>(at);
        if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[3]) ||
            std::abs(p[3]) < 1e-8f) {
            return scissor;
        }
        const float x = p[0] / p[3] * (vp.xscale * target_scale[0]) +
                        (vp.xoffset * target_scale[0] + target_offset[0]);
        const float y = p[1] / p[3] * (vp.yscale * target_scale[1]) +
                        (vp.yoffset * target_scale[1] + target_offset[1]);
        lo_x = std::min(lo_x, x);
        lo_y = std::min(lo_y, y);
        hi_x = std::max(hi_x, x);
        hi_y = std::max(hi_y, y);
    }
    const s32 x0 = std::max(s32(std::floor(lo_x)), scissor.offset.x);
    const s32 y0 = std::max(s32(std::floor(lo_y)), scissor.offset.y);
    const s32 x1 = std::min(s32(std::ceil(hi_x)), scissor.offset.x + s32(scissor.extent.width));
    const s32 y1 = std::min(s32(std::ceil(hi_y)), scissor.offset.y + s32(scissor.extent.height));
    if (x1 <= x0 || y1 <= y0) {
        return scissor;
    }
    return {.offset = {x0, y0}, .extent = {u32(x1 - x0), u32(y1 - y0)}};
}

void Rasterizer::SsrNoteDraw(const AmdGpu::Regs& regs) {
    if (draw_jitter[0] != 0.0f || draw_jitter[1] != 0.0f) {
        if (!regs.IsClipDisabled()) { // UpdateViewportScissorState moves no other viewport
            const auto& vp = regs.viewports[0];
            ssr_jitter.scene = SsrJitter::FromPixels(draw_jitter, 2.0f * vp.xscale * target_scale[0],
                                                     2.0f * vp.yscale * target_scale[1]);
        }
    } else if (ssr_jitter.picture_at && cb_descs[0].first &&
               regs.color_buffers[0].Address() == ssr_jitter.picture_at) {
        // Jitter() is zero once the upscaler has resolved the scene this draw copies.
        const auto jitter = upscaler->Jitter();
        ssr_jitter.PictureDrawn(jitter[0] != 0.0f || jitter[1] != 0.0f);
    }
}

void Rasterizer::SsrMatchJitter(const GraphicsPipeline* pipeline) {
    if (FragmentHash(pipeline) != EffectShaders::SsrHash) {
        return;
    }
    // The fragment stage binds first: its buffers are buffer_infos[0..]. Images: depth, normals, last picture.
    const auto& ps = pipeline->GetStage(Shader::SwStage::Fragment);
    if (ps.images.size() == 3) {
        ssr_jitter.PictureRead(ps.images[2].GetSharp(ps).Address());
    }
    if (ssr_jitter.scene.None() && ssr_jitter.picture.None()) {
        return;
    }
    const auto say = [](std::atomic<bool>& said, const char* text) {
        if (!said.exchange(true, std::memory_order_relaxed)) {
            std::printf("Reflections (SSR): %s\n", text);
        }
    };
    static std::atomic<bool> changed{false}, unexpected{false}, unread{false};
    for (u32 i = 0; i < ps.buffers.size() && i < buffer_infos.size(); ++i) {
        const auto& desc = ps.buffers[i];
        auto& info = buffer_infos[i];
        if (desc.IsSpecial() || !info.buffer) {
            continue;
        }
        const auto sharp = desc.GetSharp(ps);
        SsrJitter::Constants constants;
        if (sharp.GetSize() < sizeof(constants)) {
            continue; // not the buffer with the matrices
        }
        // The bytes the game wrote, never the changed ones: the copy below is only bound for this draw.
        if (constant_ring && info.buffer == constant_ring->Handle() && info.range >= sizeof(constants)) {
            std::memcpy(constants.data(), constant_ring->Data(info.offset), sizeof(constants));
        } else if (memory->IsValidGpuMapping(sharp.base_address, 0) &&
                   memory->ClampRangeSize(sharp.base_address, sizeof(constants)) == sizeof(constants) &&
                   !buffer_cache.IsRegionGpuModified(sharp.base_address, sizeof(constants))) {
            std::memcpy(constants.data(), reinterpret_cast<const void*>(sharp.base_address),
                        sizeof(constants));
        } else {
            say(unread, "the pass's constants cannot be read here; its matrices stay without the jitter");
            return;
        }
        if (SsrJitter::Apply(constants, ssr_jitter.scene, ssr_jitter.picture) !=
            SsrJitter::Result::Changed) {
            say(unexpected, "the pass's constants are not as expected; its matrices stay without the jitter");
            return;
        }
        auto& stream = buffer_cache.GetStreamBuffer();
        const u64 offset =
            stream.Copy(constants.data(), sizeof(constants),
                        std::max<u64>(instance.UniformMinAlignment(), instance.StorageMinAlignment()));
        info = vk::DescriptorBufferInfo{stream.Handle(), offset, sizeof(constants)};
        push_data.AddOffset(i, 0);
        say(changed, "the pass's matrices get the upscaler's jitter (BB_SSR_JITTER=0: the game's)");
        return;
    }
    say(unexpected, "the pass's constants were not found; its matrices stay without the jitter");
}

void Rasterizer::EffectsBeforeBind(const AmdGpu::Regs& regs, const GraphicsPipeline* pipeline,
                                   bool is_indexed, u32 index_offset, u32 first_vertex) {
    if (!pipeline->GetGraphicsKey().mrt_mask) {
        return;
    }
    const u64 hash = FragmentHash(pipeline);
    static_assert(offsetof(Shader::PushData, motion_param) == 120);
    if (hash == EffectShaders::SsrHash) {
        // ssr.frag reads its frame index (jitter) at push offset 120; the full-size trace gets the
        // pass's constants, normals and color (3 images + 3 samplers in image_infos).
        // Without camera tracking (no upscaler, no party) nothing resolves the jittered trace over
        // frames: the frame index stays 0 so the pass does not shimmer.
        if (ssr_temporal && EffectShaders::SsrActive() && cb_descs[0].first && camera_motion->Enabled()) {
            push_data.motion_param = ssr_frame;
            SsrTemporal::TraceInputs inputs{.frame_index = ssr_frame};
            if (!buffer_infos.empty() && buffer_infos[0].buffer && image_infos.size() == 6) {
                inputs.constants = buffer_infos[0].buffer;
                inputs.constants_offset = buffer_infos[0].offset;
                inputs.constants_range = buffer_infos[0].range;
                inputs.constants_dword_offset = PackedOffsets(push_data);
                inputs.normals_view = image_infos[1].imageView;
                inputs.normals_layout = image_infos[1].imageLayout;
                inputs.color_view = image_infos[2].imageView;
                inputs.color_layout = image_infos[2].imageLayout;
            }
            ssr_temporal->OnSsrDraw(cb_descs[0].first, inputs);
            ++ssr_frame;
        }
        return;
    }
    if (hash == EffectShaders::SsrCompositeHash) {
        // The patched composite reads the reflection strength at push offset 120 and, when the
        // full-size trace ran this frame, samples it in place of the game's reflection image.
        if (EffectShaders::SsrCompositeActive()) {
            const float intensity = BbSettings::Get().graphics_ssr_intensity.load(std::memory_order_relaxed);
            push_data.motion_param =
                std::bit_cast<u32>(std::clamp(std::isfinite(intensity) ? intensity : 1.0f, 0.0f, 3.0f));
            if (const auto full = ssr_temporal ? ssr_temporal->FullResult() : vk::ImageView{};
                full && image_infos.size() == 12) {
                image_infos[6].imageView = full;
                image_infos[6].imageLayout = vk::ImageLayout::eGeneral;
            }
        }
        return;
    }
    if (!effects_wanted) {
        return; // only Improved reflections' two draws come here with no lighting row on
    }
    const auto family = LampFamily(pipeline, hash, rt_shadow->Wanted(), GameLamps() && rt_shadow->Wanted());
    if (family.Lamp()) {
        effect_tile = EffectTile(regs, pipeline, is_indexed, index_offset, first_vertex);
    }
    if (hash == ShadowBlurHash) {
        if (cb_descs[0].first) {
            const auto& blur = pipeline->GetStage(Shader::SwStage::Fragment);
            contact_shadow->OnBlurDraw(
                cb_descs[0].first, blur.images.empty() ? 0 : blur.images[0].GetSharp(blur).Address());
        }
    } else if (hash == ShadowResolveHash) {
        if (cb_descs[0].first && !buffer_infos.empty() && buffer_infos[0].buffer) {
            const bool has_ubo = buffer_infos.size() > 1 && buffer_infos[1].buffer;
            const bool has_map = image_infos.size() > 1 && image_infos[1].imageView;
            contact_shadow->OnShadowDraw(
                cb_descs[0].first,
                {.constants = buffer_infos[0].buffer,
                 .constants_offset = buffer_infos[0].offset,
                 .constants_range = buffer_infos[0].range,
                 .uniforms = has_ubo ? buffer_infos[1].buffer : vk::Buffer{},
                 .uniforms_offset = has_ubo ? buffer_infos[1].offset : 0,
                 .uniforms_range = has_ubo ? buffer_infos[1].range : 0,
                 .shadow_map = has_map ? image_infos[1].imageView : vk::ImageView{},
                 .shadow_layout = has_map ? image_infos[1].imageLayout : vk::ImageLayout::eUndefined,
                 .constants_offset_word = PackedOffsets(push_data),
                 .frame_index = shadow_frame++});
        }
    } else if (family.unknown) {
        if (cb_descs[0].first && cb_descs[1].first) {
            point_shadow->OnLightDraw(cb_descs[0].first, cb_descs[1].first,
                                      {.shader = hash, .tile = effect_tile});
        }
    } else if (family.count != 0) {
        const auto& ps = pipeline->GetStage(Shader::SwStage::Fragment);
        if ((pipeline->GetGraphicsKey().mrt_mask & 3) == 3 && cb_descs[0].first &&
            cb_descs[1].first && ps.buffers.size() >= 2 && !ps.buffers[0].IsSpecial() &&
            !ps.buffers[1].IsSpecial()) {
            const VAddr constants = ps.buffers[0].GetSharp(ps).base_address;
            const VAddr lights = ps.buffers[1].GetSharp(ps).base_address;
            const u64 light_bytes = u64(family.count) * family.stride * 4;
            if (memory->IsValidGpuMapping(constants, 0) && memory->ClampRangeSize(constants, 64) == 64 &&
                memory->IsValidGpuMapping(lights, 0) &&
                memory->ClampRangeSize(lights, light_bytes) == light_bytes) {
                point_shadow->OnLightDraw(cb_descs[0].first, cb_descs[1].first,
                                          {.constants = reinterpret_cast<const u32*>(constants),
                                           .lights = reinterpret_cast<const u32*>(lights),
                                           .count = family.count,
                                           .stride = family.stride,
                                           .radius_in_w = family.radius_in_w,
                                           .shader = hash,
                                           .tile = effect_tile});
            }
        }
    }
}

// bbport: GTAO (gtao.frag, effect_gtao) reads the AO strength from the push constant word the
// object motion uses elsewhere (motion_param, offset 120): the float's bits, clamped to 0..1.
// Not behind effects_wanted: that is refreshed only on frames the camera motion runs for
// (EffectsOnFrameEnd), and the replaced shader needs its strength whenever it is in use.
void Rasterizer::GtaoBeforeBind(const GraphicsPipeline* pipeline) {
    if (!EffectShaders::GtaoActive()) {
        return;
    }
    const auto* ps = pipeline->GetStages()[u32(Shader::SwStage::Fragment)];
    if (!ps || ps->pgm_hash != EffectShaders::SsaoHash) {
        return;
    }
    static_assert(offsetof(Shader::PushData, motion_param) == 120);
    static_assert(offsetof(Shader::PushData, scene_size) == 124);
    const float k = std::clamp(BbSettings::Get().graphics_ao_strength.load(std::memory_order_relaxed),
                               0.0f, 1.0f);
    push_data.motion_param = std::bit_cast<u32>(k);
}

// bbport: graphics_ao_quality=1 (vk_ao_spatial.h). The GTAO gather (the HQ variant of gtao.frag)
// is denoised in place; the draw right after it is the game's bilateral upscale to the internal
// resolution (R8, sampling the gather and the full-resolution depth), whose output HQ AO
// recomputed at that resolution replaces.
void Rasterizer::HqAoAfterDraw(const GraphicsPipeline* pipeline, const RenderState& state) {
    const auto* ps_info = pipeline->GetStages()[u32(Shader::SwStage::Fragment)];
    const auto& dynamic = scheduler.GetDynamicState();
    const auto draw_region = [&]() -> std::optional<vk::Rect2D> {
        if (dynamic.scissors.size() != 1 || dynamic.viewports.size() != 1) {
            return std::nullopt;
        }
        const auto& vp = dynamic.viewports[0];
        const auto& scissor = dynamic.scissors[0];
        const s32 left =
            std::max(scissor.offset.x, s32(std::ceil(std::min(vp.x, vp.x + vp.width))));
        const s32 top =
            std::max(scissor.offset.y, s32(std::ceil(std::min(vp.y, vp.y + vp.height))));
        const s32 right = std::min<s32>(
            state.width, std::min<s32>(scissor.offset.x + s32(scissor.extent.width),
                                       s32(std::floor(std::max(vp.x, vp.x + vp.width)))));
        const s32 bottom = std::min<s32>(
            state.height, std::min<s32>(scissor.offset.y + s32(scissor.extent.height),
                                        s32(std::floor(std::max(vp.y, vp.y + vp.height)))));
        return vk::Rect2D{{left, top},
                          {u32(std::max(right - left, 0)), u32(std::max(bottom - top, 0))}};
    };
    if (spatial_ao->UpscalePending()) {
        const auto gather = spatial_ao->GatherTarget();
        s32 depth_index = -1;
        bool reads_gather = false;
        // bound_images lists the render target first, then the sampled images in binding order.
        if (ps_info && cb_descs[0].first && state.num_color_attachments == 1 &&
            state.num_layers == 1 && ps_info->images.size() == 2 &&
            ps_info->buffers.size() == 2 && bound_images.size() == 3 &&
            bound_images[0] == cb_descs[0].first && image_infos.size() >= 2 &&
            buffer_infos.size() >= 2) {
            for (s32 i = 0; i < 2; ++i) {
                const auto id = bound_images[i + 1];
                if (id == gather) {
                    reads_gather = true;
                } else if (texture_cache.GetImage(id).info.pixel_format ==
                           vk::Format::eR32Sfloat) {
                    depth_index = i;
                }
            }
        }
        const auto region = draw_region();
        if (reads_gather && depth_index >= 0 && region && region->offset.x == 0 &&
            region->offset.y == 0 && region->extent.width == state.width &&
            region->extent.height == state.height) {
            const float k = std::clamp(
                BbSettings::Get().graphics_ao_strength.load(std::memory_order_relaxed), 0.0f,
                1.0f);
            const u32 offsets = u32(push_data.buf_offsets[0]) | (u32(push_data.buf_offsets[1]) << 8);
            spatial_ao->FullResolution(cb_descs[0].first, cb_descs[0].second.view_info,
                                       image_infos[depth_index], buffer_infos[0],
                                       buffer_infos[1], offsets, k);
        } else {
            spatial_ao->SkipUpscale(fmt::format(
                "next draw: colors={} ps_images={} ps_buffers={} bound={} gather={} depth={} "
                "region={}",
                state.num_color_attachments, ps_info ? ps_info->images.size() : 0,
                ps_info ? ps_info->buffers.size() : 0, bound_images.size(), reads_gather,
                depth_index,
                region ? fmt::format("{},{} {}x{} of {}x{}", region->offset.x, region->offset.y,
                                     region->extent.width, region->extent.height, state.width,
                                     state.height)
                       : std::string{"none"}));
        }
    }
    if (!ps_info || ps_info->pgm_hash != EffectShaders::SsaoHash || !EffectShaders::GtaoActive()) {
        return;
    }
    // Descriptors are appended per stage with the fragment stage first, so its Cb0 and normals
    // stay at the front while other stages may append their own buffers.
    if (cb_descs[0].first && state.num_color_attachments == 1 && state.num_layers == 1 &&
        ps_info->buffers.size() == 3 && ps_info->images.size() == 3 &&
        buffer_infos.size() >= 3 && image_infos.size() >= 6 && dynamic.scissors.size() == 1 &&
        dynamic.viewports.size() == 1) {
        const auto region = *draw_region();
        if (region.extent.width && region.extent.height) {
            spatial_ao->Filter(cb_descs[0].first, cb_descs[0].second.view_info, image_infos[1],
                               buffer_infos[0], push_data.buf_offsets[0], push_data.scene_size,
                               state.width, state.height, region);
            spatial_ao->NoteGather(cb_descs[0].first, image_infos[1]);
        } else {
            spatial_ao->WarnUnsupported(fmt::format("empty region {},{} {}x{}", region.offset.x,
                                                    region.offset.y, region.extent.width,
                                                    region.extent.height));
        }
    } else {
        spatial_ao->WarnUnsupported(fmt::format(
            "cb={} colors={} layers={} ps_buffers={} ps_images={} images={} buffers={} "
            "scissors={} viewports={}",
            bool(cb_descs[0].first), state.num_color_attachments, state.num_layers,
            ps_info->buffers.size(), ps_info->images.size(), image_infos.size(),
            buffer_infos.size(), dynamic.scissors.size(), dynamic.viewports.size()));
    }
}


void Rasterizer::EffectsAfterDraw(const AmdGpu::Regs&, const GraphicsPipeline* pipeline, bool, u32, u32,
                                  u32) {
    if (!effects_wanted) {
        return;
    }
    const auto* ps_info = pipeline->GetStages()[u32(Shader::SwStage::Fragment)];
    if (!ps_info) {
        return;
    }
    const auto& vs_info = pipeline->GetStage(Shader::SwStage::Vertex);
    const u64 hash = ps_info->pgm_hash;
    if (hash == ShadowResolveHash && cb_descs[0].first && buffer_infos.size() >= 2 &&
        image_infos.size() >= 2) {
        // The game's directional shadow resolve: cascade constants (buffer 0), scene constants
        // (buffer 1), the scene depth (image 0) and the shadow atlas (image 1).
        volumetric_light->Integrate(cb_descs[0].first, image_infos[0],
                                    {.constants = buffer_infos[0].buffer,
                                     .constants_offset = buffer_infos[0].offset,
                                     .constants_range = buffer_infos[0].range,
                                     .uniforms = buffer_infos[1].buffer,
                                     .uniforms_offset = buffer_infos[1].offset,
                                     .uniforms_range = buffer_infos[1].range,
                                     .shadow_map = image_infos[1].imageView,
                                     .shadow_layout = image_infos[1].imageLayout,
                                     .constants_offset_word = PackedOffsets(push_data)});
    } else if (hash == DirectionalTableHash && !buffer_infos.empty()) {
        volumetric_light->Tint(buffer_infos[0], push_data.buf_offsets[0] & 255u);
    } else if (const u32 count = PointLightCount(hash);
               count != 0 && (pipeline->GetGraphicsKey().mrt_mask & 3) == 3 && cb_descs[0].first &&
               cb_descs[1].first && buffer_infos.size() >= 2) {
        if (vs_info.pgm_hash != PointGridVertexHash || ps_info->buffers.size() < 2 ||
            ps_info->buffers[0].IsSpecial() || ps_info->buffers[1].IsSpecial()) {
            return;
        }
        // The lamp fog's lights: read from guest memory now (copied by AddPointLights).
        const VAddr constants = ps_info->buffers[0].GetSharp(*ps_info).base_address;
        const VAddr lights = ps_info->buffers[1].GetSharp(*ps_info).base_address;
        const u64 light_bytes = u64(count) * 64;
        if (memory->IsValidGpuMapping(constants, 0) && memory->ClampRangeSize(constants, 64) == 64 &&
            memory->IsValidGpuMapping(lights, 0) &&
            memory->ClampRangeSize(lights, light_bytes) == light_bytes) {
            volumetric_light->AddPointLights(reinterpret_cast<const u32*>(constants),
                                             reinterpret_cast<const u32*>(lights), count);
        }
    } else if (hash == SceneTargetHash && cb_descs[0].first) {
        volumetric_light->Scene(cb_descs[0].first);
    }
}

} // namespace Vulkan
