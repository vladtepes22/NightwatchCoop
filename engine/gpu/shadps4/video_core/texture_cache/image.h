// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/enum.h"
#include "common/incremental_id.h"
#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/texture_cache/gc_superseded.h"
#include "video_core/texture_cache/host_compatibility.h"
#include "video_core/texture_cache/image_info.h"
#include "video_core/texture_cache/image_view.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <optional>
#include <vector>
#include <boost/container/small_vector.hpp>
#include <boost/container/static_vector.hpp>

namespace Vulkan {
class Instance;
class Runtime;
} // namespace Vulkan

VK_DEFINE_HANDLE(VmaAllocation)
VK_DEFINE_HANDLE(VmaAllocator)

namespace VideoCore {

enum ImageFlagBits : u32 {
    Empty = 0,
    MaybeCpuDirty = 1 << 0, ///< The page this image is in was touched before the image address
    CpuDirty = 1 << 1,      ///< Contents have been modified from the CPU
    GpuDirty = 1 << 2, ///< Contents have been modified from the GPU (valid data in buffer cache)
    Dirty = MaybeCpuDirty | CpuDirty | GpuDirty,
    GpuModified = 1 << 3, ///< Contents have been modified from the GPU
    MaybeGpuDirty = 1 << 4, ///< bbport: a GPU write into the buffer cache may have changed its memory
    Registered = 1 << 6,  ///< True when the image is registered
    Picked = 1 << 7,      ///< Temporary flag to mark the image as picked
};
DECLARE_ENUM_FLAG_OPERATORS(ImageFlagBits)

/// bbport (visy f4dafbcc): called when the driver refused an image even past the budget; frees
/// what it can (round 0, 1, 2: more each time) and returns true if it may be worth retrying.
using ImageAllocRelief = bool (*)(void* owner, int round);
void SetImageAllocRelief(ImageAllocRelief relief, void* owner);

struct UniqueImage {
    explicit UniqueImage() = default;
    explicit UniqueImage(vk::Device device, VmaAllocator allocator)
        : device{device}, allocator{allocator} {}
    ~UniqueImage();

    UniqueImage(const UniqueImage&) = delete;
    UniqueImage& operator=(const UniqueImage&) = delete;

    UniqueImage(UniqueImage&& other)
        : allocator{std::exchange(other.allocator, VK_NULL_HANDLE)},
          allocation{std::exchange(other.allocation, VK_NULL_HANDLE)},
          image{std::exchange(other.image, VK_NULL_HANDLE)}, image_ci{std::move(other.image_ci)},
          size_bytes{std::exchange(other.size_bytes, 0)} {}
    UniqueImage& operator=(UniqueImage&& other) {
        if (this == &other) return *this;
        Destroy();
        device = other.device;
        image = std::exchange(other.image, VK_NULL_HANDLE);
        allocator = std::exchange(other.allocator, VK_NULL_HANDLE);
        allocation = std::exchange(other.allocation, VK_NULL_HANDLE);
        image_ci = std::move(other.image_ci);
        size_bytes = std::exchange(other.size_bytes, 0);
        return *this;
    }

    void Create(const vk::ImageCreateInfo& image_ci);

    void Destroy();

    operator vk::Image() const {
        return image;
    }

    operator bool() const {
        return image;
    }

public:
    vk::Device device{};
    VmaAllocator allocator{};
    VmaAllocation allocation{};
    vk::Image image{};
    vk::ImageCreateInfo image_ci{};
    vk::DeviceSize size_bytes{};
};

struct Image {
    explicit Image(const Vulkan::Instance& instance, Vulkan::Runtime& runtime,
                   Common::SlotVector<ImageView>& slot_image_views, const ImageInfo& info);
    ~Image();

    Image(const Image&) = delete;
    Image& operator=(const Image&) = delete;

    Image(Image&&) = default;
    Image& operator=(Image&&) = default;

    bool Overlaps(VAddr overlap_cpu_addr, size_t overlap_size) const noexcept {
        const VAddr overlap_end = overlap_cpu_addr + overlap_size;
        const auto image_addr = info.guest_address;
        const auto image_end = info.guest_address + info.guest_size;
        return image_addr < overlap_end && overlap_cpu_addr < image_end;
    }

    vk::Image GetImage() const {
        return backing->image.image;
    }

    vk::DeviceSize GetHostImageSize() const {
        return backing->image.size_bytes;
    }

    bool IsTracked() {
        return track_addr != 0 && track_addr_end != 0;
    }

    bool SafeToDownload() const {
        return True(flags & ImageFlagBits::GpuModified) && False(flags & (ImageFlagBits::Dirty));
    }

    /// bbport (visy 080567ecc, from Mrsuss60 d81d63be, shadPS4 GC part 2): fit for a write-back to
    /// guest memory: single sample, no stencil plane, and a host format that reads back as the
    /// guest's.
    bool CanBeDownloaded() const {
        return SafeToDownload() && info.num_samples == 1 && !info.props.has_stencil && backing &&
               IsVulkanFormatCompatible(info.pixel_format, backing->image.image_ci.format);
    }

    void AssociateDepth(ImageId depth_image_id, u64 depth_image_uid) {
        depth_id = depth_image_id;
        depth_uid = depth_image_uid;
    }

    void DisassociateDepth() {
        depth_id = {};
        depth_uid = {};
    }

    ImageView& FindView(const ImageViewInfo& view_info, bool ensure_guest_samples = true);

    using Barriers = boost::container::small_vector<vk::ImageMemoryBarrier2, 32>;
    void GetBarriers(Barriers& out_barriers, vk::ImageLayout dst_layout, vk::AccessFlags2 dst_mask,
                     vk::PipelineStageFlags2 dst_stage,
                     std::optional<SubresourceRange> subres_range = {});

public:
    struct BackingImage;
    // bbport: fields every binding of the image reads, together ahead of the large ImageInfo
    // (they were spread over several cache lines: one miss each per texture per draw).
    ImageFlagBits flags = ImageFlagBits::Dirty;
    struct {
        u32 is_bound : 1;
        u32 is_target : 1;
        u32 needs_rebind : 1;
        u32 force_general : 1;
    } binding{};
    struct {
        u32 texture : 1;
        u32 storage : 1;
        u32 render_target : 1;
        u32 depth_target : 1;
        u32 vo_surface : 1;
    } usage{};
    bool scene_proxy = false; ///< bbport: SceneTargets holds a reduced-size proxy of it
    VAddr track_addr = 0;
    VAddr track_addr_end = 0;
    VAddr guest_begin = 0; ///< info.guest_address
    VAddr guest_end = 0;   ///< info.guest_address + info.guest_size
    BackingImage* backing{};
    /// bbport: gc tick of the last LRU touch; skips the LRU list (a cache miss) when current.
    mutable u64 lru_touched_tick = ~0ULL;
    u64 tick_accessed_last{};
    /// bbport: counts accesses that may write the image (Runtime::Transit with a write access,
    /// backing swaps): unchanged, the image holds what it held (BB_IMAGE_TILE_MEMO).
    u64 write_seq = 0;
    /// bbport (gc_superseded.h): the submission tick of the last GPU access that may write all of
    /// the image (Runtime::Transit; not uploads of guest data).
    u64 tick_written = 0;
    /// bbport: made again where the superseded rule freed an image: 2 until its first upload, 1
    /// until its first use (NoteRemadeUse), 0 any other.
    u8 remade_watch = 0;
    /// bbport: writes over this image by images freed since, so that a freed one does not leave
    /// this one the last owner of its memory again (UnregisterImage).
    std::vector<GcSuperseded::Overwrite> lost;
    /// Lantern Engine (StoreTiledImage): the collector does not try storing this image again
    /// before this tick; each failure doubles the wait (store_failures).
    u64 store_retry_tick = 0;
    u8 store_failures = 0;
    /// bbport collector verification (visy 080567ecc): the hash of the guest memory under the
    /// image when the buffer cache was written over it (gpu_hash), and of its untracked first /
    /// last page (0: none).
    u64 gpu_hash{};
    u64 head_hash{};
    u64 tail_hash{};
    ImageId depth_id{};
    u64 depth_uid{};
    u64 image_uid{};

    ImageInfo info;
    /// bbport (texture_quality): the whole texture's description when info.skip_levels != 0
    /// (the request it was made for: matching and upload use it); else unused.
    ImageInfo guest_info;
    Vulkan::Runtime* runtime;
    Common::SlotVector<ImageView>* slot_image_views;
    vk::ImageAspectFlags aspect_mask = vk::ImageAspectFlagBits::eColor;
    vk::SampleCountFlags supported_samples = vk::SampleCountFlagBits::e1;

    vk::ImageUsageFlags usage_flags;
    vk::FormatFeatureFlags2 format_features;
    struct State {
        vk::PipelineStageFlags2 pl_stage = vk::PipelineStageFlagBits2::eAllCommands;
        vk::AccessFlags2 access_mask = vk::AccessFlagBits2::eNone;
        vk::ImageLayout layout = vk::ImageLayout::eUndefined;
    };
    struct BackingImage {
        UniqueImage image;
        State state;
        std::vector<State> subresource_states;
        boost::container::small_vector<ImageViewInfo, 4> image_view_infos;
        boost::container::small_vector<ImageViewId, 4> image_view_ids;
        u32 last_view = 0; ///< bbport: index of the view FindView returned last
        u32 num_samples;
    };
    std::deque<BackingImage> backing_images;
    boost::container::static_vector<u64, 16> mip_hashes{};
    /// bbport: mip_hashes still describe guest memory. Set when RefreshImage has hashed every mip;
    /// cleared by whatever may write that memory unseen afterwards (an invalidation over its pages,
    /// untracking, a store of image data into it).
    bool mip_hashes_current = false;
    u64 lru_id{};
    u64 hash{};

private:
    static Common::IncrementalIdProvider<u64> global_image_uid;
};

/// bbport: the first use of an image made again where the superseded rule freed one
/// (Image::remade_watch): counted, the first ones that could show stale contents logged.
void NoteRemadeUse(Image& image, GcSuperseded::FirstUse use);

/// bbport BB_IMAGE_TRACE_ADDR=0x... (diagnostics): what happens to images at that guest address
/// (created, freed, CPU / GPU writes that mark or skip them, refreshes, GPU writes), one line each,
/// 3000 lines at most.
inline bool ImageTraced(VAddr address) {
    // Up to 4 addresses, comma separated.
    static const std::array<VAddr, 4> addrs = [] {
        std::array<VAddr, 4> out{};
        const char* env = std::getenv("BB_IMAGE_TRACE_ADDR");
        for (size_t i = 0; env && *env && i < out.size(); ++i) {
            char* end = nullptr;
            out[i] = VAddr(std::strtoull(env, &end, 16));
            env = end && *end == ',' ? end + 1 : nullptr;
        }
        return out;
    }();
    return address && std::find(addrs.begin(), addrs.end(), address) != addrs.end();
}
inline void ImageTrace(const Image& image, const char* what, VAddr addr = 0, u64 size = 0) {
    if (!ImageTraced(image.info.guest_address)) {
        return;
    }
    // The page's routine CPU writes (MaybeCpuDirty, then an unchanged hash) are not worth a line.
    if (std::strstr(what, "MaybeCpuDirty") || std::strstr(what, "hash unchanged")) {
        return;
    }
    static std::atomic<int> lines{0};
    if (lines.fetch_add(1, std::memory_order_relaxed) >= 3000) {
        return;
    }
    // A freed image's memory may be unmapped already: no guest bytes then.
    static const u8 none[4]{};
    const u8* g = std::strncmp(what, "unreg", 5) == 0
                      ? none
                      : reinterpret_cast<const u8*>(image.info.guest_address);
    std::printf("Image trace %#llx %ux%u fmt %u (%#llx bytes) flags %#x: %s (write %#llx+%#llx), "
                "guest %02x%02x%02x%02x\n",
                static_cast<unsigned long long>(image.info.guest_address), image.info.size.width,
                image.info.size.height, u32(image.info.pixel_format),
                static_cast<unsigned long long>(image.info.guest_size), u32(image.flags), what,
                static_cast<unsigned long long>(addr), static_cast<unsigned long long>(size), g[0],
                g[1], g[2], g[3]);
}

} // namespace VideoCore
