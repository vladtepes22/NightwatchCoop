// SPDX-License-Identifier: GPL-2.0-or-later
// bbport: object motion vectors for temporal upscaling (docs/history/ROADMAP_2026-09.md, plan step 1).
//
// G-buffer shaders preserve clip positions for the exact indexed range of each draw.
// Matching includes vertex streams, index contents and base offsets. A missing match falls
// back to camera motion. See motion_history.h for CPU bookkeeping and its regression test.

#pragma once

#include <array>
#include <chrono>
#include "video_core/renderer_vulkan/motion_history.h"

#include "common/types.h"
#include "shader_recompiler/runtime_info.h"
#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/texture_cache/image.h"

namespace Vulkan {

class Instance;
class Scheduler;
struct RenderState;

class ObjectMotion {
public:
    ObjectMotion(const Instance& instance, Scheduler& scheduler);
    ~ObjectMotion();
    static vk::UniqueDescriptorSetLayout CreateAddressLayout(vk::Device device);
    void BindAddresses(vk::PipelineLayout layout);

    [[nodiscard]] bool Enabled() const noexcept {
        return enabled;
    }

    /// bbport (upstream v0.9.43): the two addresses motion shaders read, for the table of a shader
    /// that does object motion and position capture at once (RtShadow).
    [[nodiscard]] Shader::MotionVectors::Addresses AddressTable() const noexcept {
        return address_table;
    }

    using DrawInfo = Motion::Draw;
    /// `object`: the draw's skeleton palette address (0: the draw alone), `character`: a
    /// character-size skeleton; they pick who keeps history when space runs short.
    u32 PrepareDraw(const DrawInfo& draw, u64 object = 0, bool character = false);
    /// Small skeletons: whether the bone palette changed (Motion::History::Moving).
    bool Moving(const Motion::History::GateKey& key, u64 palette) {
        return history.Moving(key, palette);
    }
    /// Index range and topology hash of an indexed draw, reused across frames.
    template <class Scan>
    Motion::IndexRangeCache::Result IndexRange(const Motion::IndexRangeCache::Key& key,
                                               Scan&& scan) {
        return index_ranges.Get(key, frame, scan);
    }

    /// BB_OBJECT_MOTION_LOG=1: whether this frame's motion draws are listed (every 120th frame),
    /// and what the last PrepareDraw got (0 nothing, 1 stored only, 2 history loaded).
    [[nodiscard]] bool LogFrame() const noexcept {
        return log_draws && frame % 120 < 4; // frames in a row: what changed between them
    }
    [[nodiscard]] bool Logging() const noexcept {
        return log_draws;
    }
    [[nodiscard]] u64 Frame() const noexcept {
        return frame;
    }
    [[nodiscard]] u32 LastResult() const noexcept {
        return last_result;
    }

    /// Rendering of a motion pipeline: the motion attachment (render-target size).
    void Attach(RenderState& state, u32 width, u32 height);

    /// Start of a frame (display pass).
    void OnFrameStart();
    void InvalidateHistory() { history.NextFrame(); history.NextFrame(); }

    /// The motion image for the compose pass (layout General after this call) and whether it
    /// holds this frame's vectors at `width` x `height`.
    vk::ImageView PrepareRead(u32 width, u32 height, bool& valid);
    /// The image of the last PrepareRead (layout General), or null.
    [[nodiscard]] vk::ImageView View() const noexcept {
        return read_target && read_target->read_view ? *read_target->read_view : vk::ImageView{};
    }
    /// A 1x1 image in the readers' format (layout General): what a pass binds without vectors.
    vk::ImageView EmptyView();
    struct Written {
        vk::Image image;
        vk::ImageView view;
        vk::ImageLayout layout = vk::ImageLayout::eUndefined;
    };
    [[nodiscard]] Written WrittenTarget(u32 width, u32 height) const noexcept {
        const Target* target = Find(width, height);
        if (!target || !target->written || !target->read_view) {
            return {};
        }
        return {vk::Image(target->image), *target->read_view, target->layout};
    }
    [[nodiscard]] vk::Image Image(u32 width, u32 height) const noexcept {
        const Target* target = Find(width, height);
        return target && target->written ? vk::Image(target->image) : vk::Image{};
    }

private:
    /// bbport: a motion image per render-target size. Scenes with G-buffer passes at two sizes
    /// (a reduced proxy and the full target) shared one image: every switch recreated it after
    /// a full GPU wait (Scheduler::Finish), twice a frame — ~70% of the draw recording thread's
    /// time and an idle GPU — and threw this frame's vectors away.
    struct Target {
        VideoCore::UniqueImage image;
        vk::UniqueImageView view;      ///< the attachment (MotionTarget::Format)
        vk::UniqueImageView read_view; ///< the readers' (MotionTarget::ReadFormat)
        u32 width = 0, height = 0;
        bool written = false; ///< this frame's vectors are in the image
        vk::ImageLayout layout = vk::ImageLayout::eUndefined;
        u64 used_frame = 0;
    };
    static constexpr u32 MaxTargets = 4;

    [[nodiscard]] const Target* Find(u32 width, u32 height) const noexcept {
        for (const auto& target : targets) {
            if (target.image && target.width == width && target.height == height) {
                return &target;
            }
        }
        return nullptr;
    }
    /// The image of this size, created when missing (replacing the one used longest ago; it is
    /// destroyed once the GPU is done with it, without waiting).
    Target& GetTarget(u32 width, u32 height);
    void CreateTarget(Target& target, u32 width, u32 height);

    const Instance& instance;
    Scheduler& scheduler;
    bool enabled = false;

    // Parameter ring (host visible): FrameSlots frames of ParamsPerFrame entries (two u32x4),
    // element 0 all zero (motion off).
    static constexpr u32 FrameSlots = 4;
    static constexpr u32 ParamsPerFrame = 8192;
    // Positions (device local): two halves (current/previous frame) of vec4; element 0 is reserved.
    static constexpr u32 PositionsPerFrame = 4u << 20;
    Motion::History history{PositionsPerFrame};
    Motion::IndexRangeCache index_ranges;
    std::array<u64, FrameSlots> params_ticks{};
    vk::Buffer params_buffer{};
    VmaAllocation params_allocation{};
    u32* params_mapped{};
    static_assert(1 + FrameSlots * ParamsPerFrame == Shader::MotionVectors::ParamsCapacity);
    static_assert(Shader::MotionVectors::ParamsCapacity <= 0x10000); // the low half of motion_param
    Shader::MotionVectors::Addresses address_table{};
    vk::Buffer positions_buffer{};
    VmaAllocation positions_allocation{};
    vk::Buffer address_buffer{};
    VmaAllocation address_allocation{};
    vk::UniqueDescriptorSetLayout address_layout;
    vk::UniqueDescriptorPool address_pool;
    vk::DescriptorSet address_set;

    u64 frame = 0;
    bool log_draws = false;
    u32 last_result = 0;
    u32 params_used = 0;
    void LogFill();
    std::chrono::steady_clock::time_point fill_start{};
    u64 fill_frames = 0, fill_sum = 0;
    u32 fill_max = 0;
    Motion::History::Totals fill_base{};
    std::array<Target, MaxTargets> targets;
    Target empty; ///< EmptyView
    const Target* read_target = nullptr; ///< of the last PrepareRead
};

} // namespace Vulkan
