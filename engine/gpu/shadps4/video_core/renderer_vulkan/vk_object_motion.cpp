// SPDX-License-Identifier: GPL-2.0-or-later
#include "video_core/renderer_vulkan/vk_object_motion.h"

#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

#include <vk_mem_alloc.h>
#include "bbport_settings.h"
#include "bbport_toggles.h"
#include "shader_recompiler/runtime_info.h"
#include "video_core/renderer_vulkan/motion_target.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

namespace Vulkan {

namespace {

bool CreateBuffer(const Instance& instance, vk::DeviceSize size, bool host, vk::Buffer& buffer,
                  VmaAllocation& allocation, void** mapped, u64& address,
                  VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) {
    const VkBufferCreateInfo buffer_ci{
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = usage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
    };
    VmaAllocationCreateInfo alloc_ci{
        .usage = VMA_MEMORY_USAGE_AUTO,
    };
    if (host) {
        alloc_ci.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        alloc_ci.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT |
                         VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
    } else {
        alloc_ci.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    }
    VkBuffer raw{};
    VmaAllocationInfo info{};
    if (vmaCreateBuffer(instance.GetAllocator(), &buffer_ci, &alloc_ci, &raw, &allocation, &info) !=
        VK_SUCCESS) {
        return false;
    }
    buffer = raw;
    if (mapped) {
        *mapped = info.pMappedData;
    }
    address = instance.GetDevice().getBufferAddress({.buffer = buffer});
    return address != 0;
}

} // namespace

vk::UniqueDescriptorSetLayout ObjectMotion::CreateAddressLayout(vk::Device device) {
    const vk::DescriptorSetLayoutBinding binding{
        .binding = Shader::MotionVectors::AddressBinding,
        .descriptorType = vk::DescriptorType::eUniformBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eVertex,
    };
    auto [result, layout] = device.createDescriptorSetLayoutUnique(
        {.bindingCount = 1, .pBindings = &binding});
    if (result != vk::Result::eSuccess) {
        throw std::runtime_error("Cannot create object-motion address layout");
    }
    return std::move(layout);
}

void ObjectMotion::BindAddresses(vk::PipelineLayout layout) {
    ASSERT(enabled && address_set);
    scheduler.Record([layout, set = address_set](vk::CommandBuffer command) {
        command.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, layout,
                                   Shader::MotionVectors::DescriptorSet, set, {});
    });
}

ObjectMotion::ObjectMotion(const Instance& instance_, Scheduler& scheduler_)
    : instance{instance_}, scheduler{scheduler_} {
    // Pipeline selection limits the extra attachment and vertex stores to likely
    // animated draws. A setting or environment override can still disable the path.
    if (!BbSettings::Get().object_motion ||
        BbSettings::Get().upscaler == BbSettings::UpscalerOff) {
        std::puts("Object motion: off (enable in menu or BB_OBJECT_MOTION=1)");
        return;
    }
    const auto& features = instance.GetPhysicalDevice().getFeatures();
    if (!features.vertexPipelineStoresAndAtomics) {
        std::printf("Object motion: vertexPipelineStoresAndAtomics unsupported, off\n");
        return;
    }
    void* mapped = nullptr;
    u64 params_address = 0, positions_address = 0;
    if (!CreateBuffer(instance, vk::DeviceSize(1 + FrameSlots * ParamsPerFrame) * 32, true,
                      params_buffer, params_allocation, &mapped, params_address) ||
        !CreateBuffer(instance, vk::DeviceSize(1 + 2 * PositionsPerFrame) * 16, false,
                      positions_buffer, positions_allocation, nullptr, positions_address)) {
        std::printf("Object motion: buffer creation failed, off\n");
        return;
    }
    // Before the shaders can see the addresses: the pipeline selection reads it.
    if (const char* face = std::getenv("BB_OBJECT_MOTION_FACE"); face && face[0] == '0') {
        Motion::shared_palettes = false;
        Motion::world_gate = false;
        std::puts("Object motion: face vectors off (BB_OBJECT_MOTION_FACE=0)");
    }
    params_mapped = static_cast<u32*>(mapped);
    std::memset(params_mapped, 0, 32);
    // Immutable until destruction, after scheduler.Finish(). Parameters and position history
    // retain their existing rings/barriers; only their base addresses move out of SPIR-V.
    // A small UBO avoids a >128 MiB SSBO descriptor (not portable on all supported devices).
    u64 unused_address{};
    if (!CreateBuffer(instance, sizeof(Shader::MotionVectors::Addresses), true, address_buffer,
                      address_allocation, &mapped, unused_address, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT)) {
        std::puts("Object motion: address table allocation failed, off");
        return;
    }
    const Shader::MotionVectors::Addresses addresses{params_address, positions_address};
    address_table = addresses;
    std::memcpy(mapped, &addresses, sizeof(addresses));
    const auto device = instance.GetDevice();
    try {
        address_layout = CreateAddressLayout(device);
    } catch (const std::exception&) {
        // Complete construction in the disabled state so our destructor owns the buffers
        // already allocated above, just as on the other optional-motion allocation failures.
        std::puts("Object motion: descriptor layout allocation failed, off");
        return;
    }
    const vk::DescriptorPoolSize pool_size{vk::DescriptorType::eUniformBuffer, 1};
    auto [pool_result, pool] = device.createDescriptorPoolUnique(
        {.maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &pool_size});
    if (pool_result != vk::Result::eSuccess) {
        std::puts("Object motion: descriptor pool allocation failed, off");
        return;
    }
    address_pool = std::move(pool);
    const vk::DescriptorSetLayout layout = *address_layout;
    auto [set_result, sets] = device.allocateDescriptorSets(
        {.descriptorPool = *address_pool, .descriptorSetCount = 1, .pSetLayouts = &layout});
    if (set_result != vk::Result::eSuccess) {
        std::puts("Object motion: descriptor allocation failed, off");
        return;
    }
    address_set = sets[0];
    const vk::DescriptorBufferInfo buffer_info{
        .buffer = address_buffer, .offset = 0, .range = sizeof(addresses),
    };
    const vk::WriteDescriptorSet write{
        .dstSet = address_set,
        .dstBinding = Shader::MotionVectors::AddressBinding,
        .descriptorCount = 1,
        .descriptorType = vk::DescriptorType::eUniformBuffer,
        .pBufferInfo = &buffer_info,
    };
    device.updateDescriptorSets(write, {});
    // bbport: BB_OBJECT_MOTION_HOLD=<frames> (default 30, a quarter second at 120 FPS): how long
    // a small skeleton (weapon, prop) keeps its history after its bone palette last changed, so
    // bones the game moves on some frames only still get object vectors (Motion::History::
    // Moving). 0 is the old rule: history only on frames whose palette changed.
    static const u32 hold = [] {
        const char* value = std::getenv("BB_OBJECT_MOTION_HOLD");
        return value && value[0] ? u32(std::strtoul(value, nullptr, 10)) : 30u;
    }();
    history.SetHold(hold);
    // bbport: BB_MOTION_INCUMBENCY=0 is the old first-come choice of the draws that keep
    // history when the positions buffer is full, and the old index-range revalidation timing
    // (Motion::History::SetIncumbency, IndexRangeCache::spread).
    static const bool incumbency = [] {
        const char* value = std::getenv("BB_MOTION_INCUMBENCY");
        return !(value && value[0] == '0');
    }();
    history.SetIncumbency(incumbency);
    index_ranges.spread = incumbency;
    if (const char* log = std::getenv("BB_OBJECT_MOTION_LOG")) {
        log_draws = log[0] == '1';
    }
    enabled = true;
    std::printf("Object motion: on (%u vertices per frame, moved small skeletons held %u frames), "
                "%u bytes a pixel (BB_OBJECT_MOTION_PACKED)\n",
                PositionsPerFrame, hold, MotionTarget::BytesPerPixel(Shader::MotionVectors::packed));
}

ObjectMotion::~ObjectMotion() {
    scheduler.Finish();
    const auto allocator = instance.GetAllocator();
    if (address_buffer) {
        vmaDestroyBuffer(allocator, address_buffer, address_allocation);
    }
    if (params_buffer) {
        vmaDestroyBuffer(allocator, params_buffer, params_allocation);
    }
    if (positions_buffer) {
        vmaDestroyBuffer(allocator, positions_buffer, positions_allocation);
    }
}

void ObjectMotion::OnFrameStart() {
    if (!enabled) {
        return;
    }
    if (BbStats::enabled && (frame % 600) == 0 && history.stats.draws) {
        const auto& s = history.stats;
        // bbport: "held" counts small-skeleton draws kept in history though their palette did
        // not change this frame (BB_OBJECT_MOTION_HOLD); they are part of "draws".
        std::printf("Object motion: %llu draws, %llu stored, %llu with history, %llu unmatched, "
                    "%llu capacity skips, %llu invalid, %llu still, %llu held (600 frames); last frame "
                    "%u/%u vertices; index ranges %llu reused, %llu scanned (%llu found changed), "
                    "%zu cached\n",
                    (unsigned long long)s.draws, (unsigned long long)s.stored,
                    (unsigned long long)s.loaded, (unsigned long long)s.unmatched,
                    (unsigned long long)s.exhausted, (unsigned long long)s.invalid,
                    (unsigned long long)s.still, (unsigned long long)s.held,
                    history.Used(), PositionsPerFrame, (unsigned long long)index_ranges.stats.hits,
                    (unsigned long long)index_ranges.stats.scans,
                    (unsigned long long)index_ranges.stats.stale, index_ranges.Size());
        index_ranges.stats = {};
        history.stats = {};
    }
    LogFill();
    history.NextFrame();
    ++frame;
    if (frame % Motion::IndexRangeCache::Unused == 0) {
        index_ranges.Trim(frame);
    }
    const u32 slot = u32(frame % FrameSlots);
    // Do not overwrite host parameters still referenced by queued GPU work.
    if (params_ticks[slot]) {
        scheduler.Wait(params_ticks[slot]);
        params_ticks[slot] = 0;
    }
    params_used = 0;
    for (auto& target : targets) {
        target.written = false;
    }
    scheduler.EndRendering();
    // Last frame's stores must be visible to this frame's loads. Also finish old reads
    // before the ping-pong half they reference is reused for writes.
    scheduler.Record([](vk::CommandBuffer cmd) {
        const vk::MemoryBarrier2 barrier{
            .srcStageMask = vk::PipelineStageFlagBits2::eVertexShader,
            .srcAccessMask = vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eShaderWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eVertexShader,
            .dstAccessMask = vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eShaderWrite,
        };
        cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &barrier});
    });
}

// bbport (upstream v0.9.43): how full the positions buffer runs. Printed at most once a
// minute and only when draws were skipped for space, so a scene that fits logs nothing new.
void ObjectMotion::LogFill() {
    const auto now = std::chrono::steady_clock::now();
    if (fill_start == std::chrono::steady_clock::time_point{}) {
        fill_start = now;
        fill_base = history.totals;
    }
    const u32 used = history.Used();
    ++fill_frames;
    fill_sum += used;
    fill_max = std::max(fill_max, used);
    if (now - fill_start < std::chrono::seconds(60)) {
        return;
    }
    const auto& t = history.totals;
    const u64 draws = t.draws - fill_base.draws;
    const u64 skipped = t.exhausted - fill_base.exhausted;
    if (draws && skipped) {
        const double capacity = history.Capacity();
        std::printf("Object motion: %llu frames in %.1f s, positions %.0f%% full on average, %.0f%% at most "
                    "(%u per frame); %llu of %llu draws skipped for space (%llu of characters, %.1f M "
                    "vertices)\n",
                    (unsigned long long)fill_frames,
                    std::chrono::duration<double>(now - fill_start).count(),
                    100.0 * double(fill_sum) / (double(fill_frames) * capacity),
                    100.0 * fill_max / capacity, history.Capacity(), (unsigned long long)skipped,
                    (unsigned long long)draws,
                    (unsigned long long)(t.exhausted_characters - fill_base.exhausted_characters),
                    double(t.exhausted_vertices - fill_base.exhausted_vertices) / 1e6);
    }
    fill_start = now;
    fill_base = t;
    fill_frames = 0;
    fill_sum = 0;
    fill_max = 0;
}

u32 ObjectMotion::PrepareDraw(const DrawInfo& draw, u64 object, bool character) {
    last_result = 0;
    if (!enabled || BbToggle::Disabled(1u << 29) || params_used >= ParamsPerFrame) {
        history.SkipGate();
        return 0;
    }
    const auto allocation = history.Prepare(draw, object, character);
    last_result = allocation.load ? 2 : allocation.store ? 1 : 0;
    u32 flags = (allocation.store ? Shader::MotionVectors::FlagStore : 0) |
                (allocation.load ? Shader::MotionVectors::FlagLoad : 0);
    if (!flags) {
        return 0;
    }
    const u32 slot = u32(frame % FrameSlots);
    const u32 index = 1 + slot * ParamsPerFrame + params_used++;
    u32* param = params_mapped + index * 8;
    param[0] = allocation.store;
    param[1] = allocation.load;
    param[2] = allocation.vertices;
    param[3] = flags;
    param[4] = allocation.first_vertex;
    param[5] = allocation.first_instance;
    param[6] = allocation.instances;
    param[7] = 0;
    params_ticks[slot] = scheduler.CurrentTick();
    return index;
}

ObjectMotion::Target& ObjectMotion::GetTarget(u32 width, u32 height) {
    for (auto& target : targets) {
        if (target.image && target.width == width && target.height == height) {
            target.used_frame = frame;
            return target;
        }
    }
    // A free slot, else the image used longest ago (not the one being read).
    Target* slot = nullptr;
    for (auto& target : targets) {
        if (!target.image) {
            slot = &target;
            break;
        }
        if (&target != read_target && (!slot || target.used_frame < slot->used_frame)) {
            slot = &target;
        }
    }
    if (slot->image) {
        // Destroyed once the GPU is past the work recorded so far (it may still use it).
        scheduler.DeferOperation([image = std::move(slot->image),
                                  view = std::move(slot->view),
                                  read_view = std::move(slot->read_view)]() mutable {
            read_view.reset();
            view.reset();
            image.Destroy();
        });
    }
    static u32 reports = 0;
    if (BbStats::enabled && reports < 16) {
        ++reports;
        std::printf("Object motion: motion image %ux%u%s\n", width, height,
                    slot->width ? " (replacing one)" : "");
    }
    CreateTarget(*slot, width, height);
    return *slot;
}

void ObjectMotion::CreateTarget(Target& target, u32 width, u32 height) {
    const auto device = instance.GetDevice();
    const bool packed = Shader::MotionVectors::packed;
    // RGBA32F is read through an integer view, so the compute shaders need no second build.
    const std::array formats{MotionTarget::Format(packed), MotionTarget::ReadFormat(packed)};
    const vk::ImageFormatListCreateInfo format_list{
        .viewFormatCount = u32(formats.size()),
        .pViewFormats = formats.data(),
    };
    target.image = VideoCore::UniqueImage(device, instance.GetAllocator());
    target.image.Create(vk::ImageCreateInfo{
        .pNext = packed ? nullptr : &format_list,
        .flags = packed ? vk::ImageCreateFlags{} : vk::ImageCreateFlagBits::eMutableFormat,
        .imageType = vk::ImageType::e2D,
        .format = formats[0],
        .extent = {width, height, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = vk::SampleCountFlagBits::e1,
        .tiling = vk::ImageTiling::eOptimal,
        .usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled |
                 vk::ImageUsageFlagBits::eTransferSrc,
        .initialLayout = vk::ImageLayout::eUndefined,
    });
    const auto make_view = [&](vk::Format format, vk::ImageUsageFlags usage) {
        const vk::ImageViewUsageCreateInfo view_usage{.usage = usage};
        return Check(device.createImageViewUnique({
            .pNext = &view_usage,
            .image = vk::Image(target.image),
            .viewType = vk::ImageViewType::e2D,
            .format = format,
            .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
        }));
    };
    target.view = make_view(formats[0], vk::ImageUsageFlagBits::eColorAttachment);
    target.read_view = make_view(formats[1], vk::ImageUsageFlagBits::eSampled);
    target.width = width;
    target.height = height;
    target.written = false;
    target.layout = vk::ImageLayout::eUndefined;
    target.used_frame = frame;
}

vk::ImageView ObjectMotion::EmptyView() {
    if (!empty.image) {
        CreateTarget(empty, 1, 1);
        const vk::ImageMemoryBarrier2 barrier{
            .srcStageMask = vk::PipelineStageFlagBits2::eNone,
            .srcAccessMask = vk::AccessFlagBits2::eNone,
            .dstStageMask = vk::PipelineStageFlagBits2::eComputeShader,
            .dstAccessMask = vk::AccessFlagBits2::eShaderSampledRead,
            .oldLayout = vk::ImageLayout::eUndefined,
            .newLayout = vk::ImageLayout::eGeneral,
            .image = vk::Image(empty.image),
            .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
        };
        scheduler.Record([barrier](vk::CommandBuffer cmd) {
            cmd.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &barrier});
        });
        empty.layout = vk::ImageLayout::eGeneral;
    }
    return *empty.read_view;
}

void ObjectMotion::Attach(RenderState& state, u32 width, u32 height) {
    constexpr u32 slot = Shader::MotionVectors::Output;
    Target& target = GetTarget(width, height);
    auto& attachment = state.color_attachments[slot];
    attachment = {};
    attachment.image_view = *target.view;
    attachment.image_layout = vk::ImageLayout::eColorAttachmentOptimal;
    if (Shader::MotionVectors::packed) {
        attachment.clear_value = {0u, std::bit_cast<u32>(Shader::MotionVectors::DepthCleared), 0u, 0u};
    }
    if (!target.written || target.layout != vk::ImageLayout::eColorAttachmentOptimal) {
        // Clear once per frame; later reads must not erase the validity of this history.
        scheduler.EndRendering();
        const vk::ImageMemoryBarrier2 barrier{
            .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            .dstAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite |
                             vk::AccessFlagBits2::eColorAttachmentRead,
            .oldLayout = target.layout,
            .newLayout = vk::ImageLayout::eColorAttachmentOptimal,
            .image = vk::Image(target.image),
            .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
        };
        // Recorded in order on the recording thread: CommandBuffer() here switched the rest of
        // the submission (most of the G-buffer) to direct recording on the GPU thread.
        scheduler.Record([barrier](vk::CommandBuffer cmd) {
            cmd.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &barrier});
        });
        target.layout = vk::ImageLayout::eColorAttachmentOptimal;
        attachment.is_clear = !target.written;
        target.written = true;
    }
    state.num_color_attachments = std::max<u16>(state.num_color_attachments, slot + 1);
}

vk::ImageView ObjectMotion::PrepareRead(u32 width, u32 height, bool& valid) {
    // The image of this size; otherwise the empty one (the pass binds it, its vectors unused).
    Target* target = const_cast<Target*>(Find(width, height));
    if (!target) {
        valid = false;
        const vk::ImageView view = EmptyView();
        read_target = &empty;
        return view;
    }
    valid = target->written;
    const vk::ImageMemoryBarrier2 barrier{
        .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .srcAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eComputeShader,
        .dstAccessMask = vk::AccessFlagBits2::eShaderRead,
        .oldLayout = target->layout,
        .newLayout = vk::ImageLayout::eGeneral,
        .image = vk::Image(target->image),
        .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
    };
    scheduler.Record([barrier](vk::CommandBuffer cmdbuf) {
        cmdbuf.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &barrier});
    });
    target->layout = vk::ImageLayout::eGeneral;
    read_target = target;
    return *target->read_view;
}

} // namespace Vulkan
