// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "bbport_gpu_logic.h"
#include <xxhash.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <optional>

#include "bbport_copy.h"
#include "bbport_sections.h"
#include "bbport_toggles.h"
#include "bbport_free_check.h"
#include "bbport_settings.h"
#include "engine/texture_quality_rules.h"
#include "engine/key_prompts.h"
#include "common/assert.h"
#include "common/debug.h"
#include "common/div_ceil.h"
#include "common/hash.h"
#include "common/scope_exit.h"
#include "core/emulator_settings.h"
#include "core/memory.h"
#include "video_core/buffer_cache/buffer_cache.h"
#include "video_core/page_manager.h"
#include "video_core/renderer_vulkan/liverpool_to_vk.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scene_resolution.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/host_compatibility.h"
#include "video_core/texture_cache/overlap_diagnostics.h"
#include "video_core/texture_cache/texture_cache.h"
#include "video_core/texture_cache/depth_copy_rules.h"
#include "video_core/texture_cache/tile_manager.h"
#include "video_core/texture_cache/view_clamp.h"
#include "video_core/renderer_vulkan/front_upload_rule.h"

namespace VideoCore {

namespace FrontUpload = Vulkan::FrontUpload; // bbport BB_FRONT_UPLOADS

static constexpr u64 PageShift = 12;
static constexpr u64 NumFramesBeforeRemoval = 32;

// bbport (visy 080567ecc + 3572e0720, from Mrsuss60/bloodborne_pc_windows_port d81d63be, shadPS4
// issue #184 "GC part 2"): the collector checks what it writes back. BB_GC_VERIFY=0 returns to
// the earlier rules.
static bool GcVerify() {
    static const bool enabled = [] {
        const char* env = std::getenv("BB_GC_VERIFY");
        return !(env && env[0] == '0');
    }();
    return enabled;
}

// bbport: GPU-written images the guest also wrote into are kept instead of freed without a
// write-back (GcEvict::Decide). BB_GC_KEEP_GPU_WRITTEN=0 (launcher: Engine > Experimental) frees
// them as before.
static bool GcKeepGpuWritten() {
    static const bool enabled = [] {
        const char* env = std::getenv("BB_GC_KEEP_GPU_WRITTEN");
        return !(env && env[0] == '0');
    }();
    return enabled;
}

// bbport: render targets of a layout the game has left are freed once unused for a minute, with
// room in video memory too (gc_superseded.h). BB_GC_SUPERSEDED=0: they stay, as before.
static bool GcDropSuperseded() {
    static const bool enabled = [] {
        const char* env = std::getenv("BB_GC_SUPERSEDED");
        const bool on = !(env && env[0] == '0');
        std::printf("Texture cache: old render targets the game has drawn others over since %s\n",
                    on ? "are freed after 60 s unused (BB_GC_SUPERSEDED=0: they stay)"
                       : "stay (BB_GC_SUPERSEDED=0)");
        return on;
    }();
    return enabled;
}

// Counts of the verification's decisions, printed with the collector's pressure report.
static struct GcVerifyStats {
    std::atomic<u64> gated{0};        // write-back refused: CanBeDownloaded false
    std::atomic<u64> unverifiable{0}; // kept: buffer-written, no hash
    std::atomic<u64> overlap_checked{0};
    std::atomic<u64> overlap_freed{0}; // buffer data newer: freed without write-back
    std::atomic<u64> edge_flushes{0};
    std::atomic<u64> edge_dirty{0}; // edge pages rewritten by the guest
    std::atomic<u64> marked{0};     // images marked maybe-GPU-dirty
    std::atomic<u64> verified_write_backs{0};
} g_vfy;

static u64 HashBackingMemory(VAddr virtual_addr, u64 size) {
    if (virtual_addr == 0 || size == 0) {
        return 0;
    }
    // Through the backing view in chunks: a page the GPU's read protection covers must not fault
    // on the thread that would have to serve the fault (MemoryManager::ReadBacking).
    XXH3_state_t* state = XXH3_createState();
    XXH3_64bits_reset(state);
    std::array<u8, 64_KB> chunk;
    auto* memory = Core::Memory::Instance();
    for (u64 done = 0; done < size;) {
        const u64 n = std::min<u64>(chunk.size(), size - done);
        memory->ReadBacking(virtual_addr + done, chunk.data(), n);
        XXH3_64bits_update(state, chunk.data(), n);
        done += n;
    }
    const u64 hash = XXH3_64bits_digest(state);
    XXH3_freeState(state);
    return hash | 1; // never 0: 0 means "no hash"
}

namespace {
using Binding = TextureCache::BindingType;

void TraceOverlap(const ImageInfo& requested, Binding binding, ImageId id, const Image* candidate,
                  std::string_view action, std::string_view reason, int mip = -1, int slice = -1) {
    if (!ImageOverlapLogging()) {
        return;
    }

    // Detailed Logs is meant for short diagnostic captures. Skip the extremely common
    // exact-reuse path and rate-limit the rest so a loading screen cannot create a multi-GB log.
    if (action == "reuse") {
        return;
    }
    static std::atomic<u64> emitted{0};
    const u64 index = emitted.fetch_add(1, std::memory_order_relaxed);
    if (index >= 512 && (index % 1024) != 0) {
        return;
    }

    const ImageInfo empty{};
    const auto& cached = candidate ? candidate->info : empty;
    const auto requested_format = vk::to_string(requested.pixel_format);
    const auto cached_format = vk::to_string(cached.pixel_format);
    std::printf(
        "TextureDiag overlap[%llu]: action=%.*s reason=%.*s req_addr=0x%llx req_size=%llu "
        "req_fmt=%s req=%ux%ux%u mips=%u layers=%u type=%llu binding=%u "
        "candidate=%u cand_addr=0x%llx cand_size=%llu cand_fmt=%s cand=%ux%ux%u "
        "cand_mips=%u cand_layers=%u cand_type=%llu bound=%u target=%u view_mip=%d "
        "view_slice=%d\n",
        static_cast<unsigned long long>(index), static_cast<int>(action.size()), action.data(),
        static_cast<int>(reason.size()), reason.data(),
        static_cast<unsigned long long>(requested.guest_address),
        static_cast<unsigned long long>(requested.guest_size), requested_format.c_str(),
        requested.size.width, requested.size.height, requested.size.depth,
        requested.resources.levels, requested.resources.layers,
        static_cast<unsigned long long>(u64(requested.type)), u32(binding), id.index,
        static_cast<unsigned long long>(cached.guest_address),
        static_cast<unsigned long long>(cached.guest_size), cached_format.c_str(),
        cached.size.width, cached.size.height, cached.size.depth, cached.resources.levels,
        cached.resources.layers, static_cast<unsigned long long>(u64(cached.type)),
        candidate ? unsigned(candidate->binding.is_bound) : 0u,
        candidate ? unsigned(candidate->binding.is_target) : 0u, mip, slice);
    std::fflush(stdout);
}

bool ReusableFormat(const ImageInfo& requested, const ImageInfo& cached, Binding binding,
                    bool exact) {
    if (cached.pixel_format == vk::Format::eUndefined ||
        (exact && requested.pixel_format != cached.pixel_format)) {
        return false;
    }
    if (binding == Binding::DepthTarget) {
        return cached.props.is_depth && requested.props.has_stencil == cached.props.has_stencil &&
               requested.num_bits == cached.num_bits;
    }
    if (binding == Binding::Storage || binding == Binding::RenderTarget) {
        if (cached.props.is_depth) {
            return false;
        }
    }
    if (binding == Binding::Texture && cached.props.is_depth &&
        Vulkan::LiverpoolToVK::IsFormatDepthCompatible(requested.pixel_format)) {
        // ImageView promotes R16/R32 sampling to the cached depth image's actual format.
        return true;
    }
    return IsVulkanFormatCompatible(cached.pixel_format, requested.pixel_format);
}

std::string_view ReuseRejection(const ImageInfo& requested, const ImageInfo& cached, Binding binding,
                               bool exact, int& mip, int& slice) {
    mip = slice = 0;
    if (requested.guest_address != cached.guest_address) {
        mip = requested.MipOf(cached);
        slice = mip >= 0 ? requested.SliceOf(cached, mip) : -1;
        if (mip < 0 || slice < 0) {
            return "not an aligned, contained mip/slice";
        }
    }
    if (const auto reason = requested.ViewRejection(cached, {u32(mip), u32(slice)}); !reason.empty()) {
        return reason;
    }
    return ReusableFormat(requested, cached, binding, exact)
               ? std::string_view{} : "format or binding requires another backing image";
}
} // namespace

/// bbport (texture_quality): the whole texture's description of an image made without its top
/// levels; the image's own for any other.
static const ImageInfo& WholeInfo(const Image& image) {
    return image.info.skip_levels != 0 ? image.guest_info : image.info;
}

void TextureCache::AdjustView(const Image& image, ImageViewInfo& view) {
    const u32 skip = image.info.skip_levels;
    if (skip == 0) {
        return;
    }
    view.range = KeptRange(image, view.range);
    view.min_lod = TextureQuality::KeptMinLod(view.min_lod, skip);
}

SubresourceRange TextureCache::KeptRange(const Image& image, SubresourceRange range) {
    const u32 skip = image.info.skip_levels;
    if (skip == 0) {
        return range;
    }
    const auto kept = TextureQuality::KeptLevels(range.base.level, range.extent.levels, skip,
                                                 image.info.resources.levels);
    range.base.level = kept.first;
    range.extent.levels = kept.count;
    return range;
}

TextureCache::TextureCache(const Vulkan::Instance& instance_, Vulkan::Scheduler& scheduler_,
                           Vulkan::Runtime& runtime_, AmdGpu::Liverpool* liverpool_,
                           BufferCache& buffer_cache_, PageManager& tracker_)
    : instance{instance_}, scheduler{scheduler_}, runtime{runtime_}, liverpool{liverpool_},
      buffer_cache{buffer_cache_}, tracker{tracker_}, blit_helper{instance, scheduler},
      tile_manager{instance, scheduler, runtime, buffer_cache.GetStreamBuffer()},
      readback_linear_images{EmulatorSettings.IsReadbackLinearImagesEnabled()} {

    SetImageAllocRelief(
        [](void* owner, int round) { return static_cast<TextureCache*>(owner)->ReliefForImageAlloc(round); },
        this);

    // bbport: texture_quality (visy c55cd33d, after Mrsuss60 8841db5b and deadinside28), fixed for
    // the session. Auto decides on the card's own device-local memory, not the budget left at
    // start (other programs holding VRAM never make a 4 GB card half); BB_VRAM_LIMIT_MB, the
    // test cap, lowers it.
    {
        const int quality = BbSettings::Get().texture_quality.load(std::memory_order_relaxed);
        u64 decide_mem = instance.GetDeviceLocalMemory() ? instance.GetDeviceLocalMemory()
                                                         : instance.GetTotalMemoryBudget();
        if (std::getenv("BB_VRAM_LIMIT_MB")) {
            decide_mem = std::min(decide_mem, instance.GetTotalMemoryBudget());
        }
        // visy 0.8.3 (vram083): Auto halves on cards up to 4352 MiB (the 3-4 GB cards of player logs); was 3 GB.
        // BB_AUTO_HALF_MAX_MB=3072 gives the old limit back, =0 never halves in auto.
        static const u64 half_max = [] {
            const char* env = std::getenv("BB_AUTO_HALF_MAX_MB");
            return env && *env ? std::strtoull(env, nullptr, 10) << 20 : TextureQuality::AutoHalfMax;
        }();
        texture_skip_wanted = TextureQuality::WantedSkip(quality, decide_mem, half_max);
        // A plain line (LOG_INFO does not reach players' logs): reports show the setting used.
        std::printf("Textures: quality %s, effective %s (device memory %.2f GB, texture_quality)\n",
                    TextureQuality::Name(quality),
                    texture_skip_wanted == 0 ? "full" : texture_skip_wanted == 1 ? "half" : "quarter",
                    double(decide_mem) / double(1ull << 30));
    }

    u32 max_samplers = instance.GetMaxSamplerAllocationCount();
    trigger_gc_samplers = max_samplers * 3 / 4;
    pressure_gc_samplers = max_samplers * 7 / 8;
    critical_gc_samplers = max_samplers * 15 / 16;

    // Set up garbage collection parameters.
    if (!instance.CanReportMemoryUsage()) {
        trigger_gc_memory = 0;
        pressure_gc_memory = DEFAULT_PRESSURE_GC_MEMORY;
        critical_gc_memory = DEFAULT_CRITICAL_GC_MEMORY;
        return;
    }

    const s64 device_local_memory = static_cast<s64>(instance.GetTotalMemoryBudget());
    const s64 min_spacing_expected = device_local_memory - 1_GB;
    const s64 min_spacing_critical = device_local_memory - 512_MB;
    const s64 mem_threshold = std::min<s64>(device_local_memory, TARGET_GC_THRESHOLD);
    const s64 min_vacancy_expected = (6 * mem_threshold) / 10;
    const s64 min_vacancy_critical = (2 * mem_threshold) / 10;
    pressure_gc_memory = static_cast<u64>(
        std::max<u64>(std::min(device_local_memory - min_vacancy_expected, min_spacing_expected),
                      DEFAULT_PRESSURE_GC_MEMORY));
    critical_gc_memory = static_cast<u64>(
        std::max<u64>(std::min(device_local_memory - min_vacancy_critical, min_spacing_critical),
                      DEFAULT_CRITICAL_GC_MEMORY));
    trigger_gc_memory = static_cast<u64>((device_local_memory - mem_threshold) / 2);
}

namespace {
/// bbport (GPU hang guard): the collector never frees, nor writes back, an image used in the
/// last this many collector passes, one per guest submission and several a frame
/// (BB_GC_RECENT_FRAMES, default 48; 0: off). The memo hits that bind most
/// images (texture sets, binding and target memos: MarkFound) do not touch the LRU, so an image
/// sampled every frame looked idle: it was freed while in use, re-created and uploaded again,
/// and GPU-written render targets went through a synchronous write-back each time (stalls of
/// 0.3-2 s in area loads before a VK_ERROR_DEVICE_LOST in a full-screen blit).
u64 GcRecentFrames() {
    static const u64 frames = [] {
        const char* env = std::getenv("BB_GC_RECENT_FRAMES");
        return std::min<u64>(env && env[0] ? std::strtoull(env, nullptr, 10) : 48, 60);
    }();
    return frames;
}
/// bbport (GPU hang guard): a deleted image's Vulkan objects outlive its unregistration by this
/// many collector passes (submissions), then the GPU's completion of the tick of that pass
/// (BB_IMAGE_FREE_DELAY_FRAMES, default 32; 0: only the GPU tick, as shadPS4). A reference that outlived the registry change
/// (a memo, a proxy, the upscaler) then reads a still valid image instead of freed memory.
u64 ImageFreeDelayFrames() {
    static const u64 frames = [] {
        const char* env = std::getenv("BB_IMAGE_FREE_DELAY_FRAMES");
        return std::min<u64>(env && env[0] ? std::strtoull(env, nullptr, 10) : 32, 240);
    }();
    return frames;
}
/// bbport: the device memory of all of an image's backings (gc_pending_free_bytes).
u64 BackingBytes(const Image& image) {
    u64 bytes = 0;
    for (const auto& backing : image.backing_images) {
        bytes += backing.image.size_bytes;
    }
    return bytes;
}
} // namespace

TextureCache::~TextureCache() {
    SetImageAllocRelief(nullptr, nullptr);
}

/// bbport (visy f4dafbcc, TEXTURE_GC_BACKPORT.md Part 2): called from UniqueImage::Create with the
/// cache's mutex held (an image is being made), when the driver refused the allocation. Round 0
/// only lets the GPU finish and reclaims what was already deleted; rounds 1 and 2 also evict up to
/// 64 images unused for 600 / 16 ticks (GPU-written ones and those in recent use stay). The
/// scheduler is drained after each round so the memory is back before the retry.
bool TextureCache::ReliefForImageAlloc(int round) {
    if (round > 0) {
        const u64 age = round == 1 ? 600 : 16;
        const u64 recent = GcRecentFrames();
        const u64 recent_tick =
            recent == 0 ? 0
                        : (gc_tick >= recent ? std::max<u64>(sched_tick_at_gc[(gc_tick - recent) %
                                                                              sched_tick_at_gc.size()], 1)
                                             : ~0ull);
        u32 left = 64;
        lru_cache.ForEachItemBelow(gc_tick > age ? gc_tick - age : 0, [&](ImageId image_id) {
            if (left == 0) {
                return true;
            }
            auto& image = slot_images[image_id];
            // bbport: GPU-written images stay, dirty or not (a guest write into one leaves
            // texels only the GPU held: GcEvict::Decide).
            if ((GcKeepGpuWritten() ? True(image.flags & ImageFlagBits::GpuModified)
                                    : image.SafeToDownload()) ||
                (recent_tick != 0 && (image.tick_accessed_last >= recent_tick ||
                                      !scheduler.IsFree(image.tick_accessed_last)))) {
                lru_cache.Touch(image.lru_id, gc_tick);
                return false;
            }
            --left;
            BbStats::gc_freed_images.fetch_add(1, std::memory_order_relaxed);
            FreeImage(image_id);
            return false;
        });
    }
    scheduler.Finish();
    {
        std::scoped_lock lk{graveyard_mutex};
        for (const auto& grave : image_graveyard) {
            ReclaimImage(grave.image_id);
        }
        image_graveyard.clear();
    }
    scheduler.PopPendingOperations();
    return true;
}

/// bbport BB_REFRESH_TRACE=1 (diagnostics): for images of 4 MiB and up, the writes that mark one
/// dirty (and their kind, InvalidateReason) and its refreshes, with the flags they found and what
/// they did: each combination once, 150 lines at most (loading screens would use up a plain
/// count before the frames that repeat one).
namespace RefreshTrace {
static bool On() {
    static const bool on = [] {
        const char* env = std::getenv("BB_REFRESH_TRACE");
        return env && env[0] == '1';
    }();
    return on;
}
static bool Large(const Image& image) {
    return On() && image.info.guest_size >= (4ull << 20);
}
static bool First(VAddr image, const char* kind, const char* what, u32 flags) {
    static std::mutex mutex;
    static std::vector<std::tuple<VAddr, const char*, const char*, u32>> seen;
    std::scoped_lock lock{mutex};
    const auto key = std::make_tuple(image, kind, what, flags);
    if (seen.size() >= 150 || std::find(seen.begin(), seen.end(), key) != seen.end()) {
        return false;
    }
    seen.push_back(key);
    return true;
}
static void Mark(const Image& image, const char* what, VAddr addr, u64 size) {
    if (!Large(image) ||
        !First(image.info.guest_address, invalidate_reason, what, u32(image.flags))) {
        return;
    }
    const auto format = vk::to_string(image.info.pixel_format);
    std::printf("Refresh trace: %s write %#llx (+%#llx, %#llx bytes) marks image %#llx %s "
                "%ux%u (%#llx bytes, flags %#x) %s\n",
                invalidate_reason, static_cast<unsigned long long>(addr),
                static_cast<unsigned long long>(addr - image.info.guest_address),
                static_cast<unsigned long long>(size),
                static_cast<unsigned long long>(image.info.guest_address), format.c_str(),
                image.info.size.width, image.info.size.height,
                static_cast<unsigned long long>(image.info.guest_size), u32(image.flags), what);
}
static void Refresh(const Image& image, u32 flags, const char* outcome) {
    if (!Large(image) || !First(image.info.guest_address, "refresh", outcome, flags)) {
        return;
    }
    const auto format = vk::to_string(image.info.pixel_format);
    std::printf("Refresh trace: image %#llx %s %ux%u, %u mips, flags %#x: %s\n",
                static_cast<unsigned long long>(image.info.guest_address), format.c_str(),
                image.info.size.width, image.info.size.height, image.info.resources.levels, flags,
                outcome);
}
} // namespace RefreshTrace

std::string TextureCache::DescribeImagesIn(VAddr addr, u64 size) {
    std::unique_lock lock{mutex, std::try_to_lock}; // the caller may hold it already
    if (!lock.owns_lock()) {
        return " [images: not looked up]";
    }
    std::string out;
    int shown = 0;
    ForEachImageInRegion(addr, size, [&](ImageId, Image& image) {
        if (shown++ < 3) {
            out += fmt::format(" [image {:#x}+{:#x} {}x{} fmt {} tile {}{}{}]", image.info.guest_address,
                               image.info.guest_size, image.info.size.width,
                               image.info.size.height, u32(image.info.pixel_format),
                               u32(image.info.tile_mode), image.usage.render_target ? " RT" : "",
                               True(image.flags & ImageFlagBits::GpuModified) ? " gpu" : "");
        }
    });
    if (shown > 3) {
        out += fmt::format(" +{} more", shown - 3);
    }
    return out;
}

void TextureCache::ProcessDownloadImages() {
    // bbport: called for every fence (~450 a frame): the lock only when something is queued.
    if (!downloads_queued.load(std::memory_order_acquire)) {
        return;
    }
    std::unique_lock lk{download_images_mutex};
    downloads_queued.store(false, std::memory_order_relaxed);
    for (const ImageId image_id : download_images) {
        DownloadImageMemory(image_id, true);
    }
    download_images.clear();
}

// bbport (Lantern 0.9.41): the part of an image's guest memory whose pages the image still
// watches. A guest write beside the image on its first or last page (the game's heap header in
// front of it) ends the watch of that page (UntrackImageHead / Tail); after the game freed the
// block its heap keeps the free list in those bytes, and storing the whole image put pixels over
// it (crash in the game's heap after a death and reload). Those pages keep the game's bytes.
// BB_STORE_WATCHED_ONLY=0: the whole image, as before.
static std::pair<VAddr, u64> WatchedPart(Image& image, VAddr address, u64 size) {
    static const bool enabled = [] {
        const char* env = std::getenv("BB_STORE_WATCHED_ONLY");
        return !(env && env[0] == '0');
    }();
    if (!enabled || !image.IsTracked()) {
        return {address, size};
    }
    const VAddr begin = std::max(address, image.track_addr);
    const VAddr end = std::min(address + size, image.track_addr_end);
    if (begin >= end) {
        return {address, 0};
    }
    if (end - begin != size) {
        static std::atomic<u32> said{0};
        if (said.fetch_add(1, std::memory_order_relaxed) < 6) {
            std::printf("Texture cache: image at %#llx stored back without %llu bytes on its first "
                        "or last page (the game wrote beside it; BB_STORE_WATCHED_ONLY=0: all of "
                        "it)\n",
                        static_cast<unsigned long long>(address),
                        static_cast<unsigned long long>(size - (end - begin)));
        }
    }
    return {begin, end - begin};
}

void TextureCache::DownloadImageMemory(ImageId image_id, bool sync) {
    Image& image = slot_images[image_id];
    if (False(image.flags & ImageFlagBits::GpuModified)) {
        return;
    }
    const u32 download_size = image.info.pitch * image.info.size.height * image.info.size.depth *
                              image.info.resources.layers * (image.info.num_bits / 8);
    ASSERT(download_size <= image.info.guest_size);
    image.mip_hashes_current = false; // its data lands in guest memory
    vk::BufferImageCopy image_copy = {
        .bufferOffset = 0,
        .bufferRowLength = image.info.pitch,
        .bufferImageHeight = image.info.size.height,
        .imageSubresource =
            {
                .aspectMask = image.info.props.is_depth ? vk::ImageAspectFlagBits::eDepth
                                                        : vk::ImageAspectFlagBits::eColor,
                .mipLevel = 0,
                .baseArrayLayer = 0,
                .layerCount = image.info.resources.layers,
            },
        .imageOffset = {0, 0, 0},
        .imageExtent = {image.info.size.width, image.info.size.height, image.info.size.depth},
    };
    // bbport BB_GUEST_IN_PLACE: the GPU copies the image into the game's memory itself, in stream
    // order: before the fences that follow, no wait here and no CPU copy afterwards.
    if (GuestInPlace() && image.info.guest_address != 0) {
        const auto [arena, offset] =
            buffer_cache.ObtainBuffer(image.info.guest_address, download_size, true);
        if (buffer_cache.IsInPlace(image.info.guest_address, download_size)) {
            image_copy.bufferOffset = offset;
            runtime.DownloadImage(&image, arena, std::span{&image_copy, 1});
            return;
        }
    }
    const auto download =
        runtime.GetStagingPool().Request(download_size, MemoryType::HostCached, 16, !sync);
    const vk::BufferImageCopy image_download = {
        .bufferOffset = download.offset,
        .bufferRowLength = image.info.pitch,
        .bufferImageHeight = image.info.size.height,
        .imageSubresource =
            {
                .aspectMask = image.info.props.is_depth ? vk::ImageAspectFlagBits::eDepth
                                                        : vk::ImageAspectFlagBits::eColor,
                .mipLevel = 0,
                .baseArrayLayer = 0,
                .layerCount = image.info.resources.layers,
            },
        .imageOffset = {0, 0, 0},
        .imageExtent = {image.info.size.width, image.info.size.height, image.info.size.depth},
    };
    runtime.DownloadImage(&image, download.buffer, std::span{&image_download, 1});
    if (sync) {
        scheduler.Finish();
        download.Invalidate();
        BbFreeCheck::Check(image.info.guest_address, download_size, download.mapped,
                           BbFreeCheck::ImageDownload);
        const auto watched = WatchedPart(image, image.info.guest_address, download_size);
        if (watched.second != 0) {
            Core::Memory::Instance()->TryWriteBacking(
                std::bit_cast<u8*>(watched.first),
                download.mapped + (watched.first - image.info.guest_address), watched.second);
        }
        if (!WriteTracking()) {
            // bbport: the caches' own thread (stage A drained, or the draw recording thread):
            // a readback the range needs runs here. Sent to the GPU command thread, it waited
            // for that thread, or for this one, which never came back to run it.
            buffer_cache.InvalidateMemory(image.info.guest_address, download_size, true);
        }
    } else {
        // The watched part as it stands now: the image may be gone when this runs.
        const auto watched = WatchedPart(image, image.info.guest_address, download_size);
        scheduler.DeferPriorityOperation(
            [this, device_addr = image.info.guest_address, download, download_size, watched] {
                download.Invalidate();
                BbFreeCheck::Check(device_addr, download_size, download.mapped,
                                   BbFreeCheck::ImageDownload);
                if (watched.second != 0) {
                    Core::Memory::Instance()->TryWriteBacking(
                        std::bit_cast<u8*>(watched.first),
                        download.mapped + (watched.first - device_addr), watched.second);
                }
                if (!WriteTracking()) {
                    buffer_cache.InvalidateMemory(device_addr, download_size);
                }
                runtime.GetStagingPool().FreeDeferred(download);
            });
    }
}

// Lantern Engine: freeing a GPU-written tiled image under VRAM pressure. Its contents exist only
// in VRAM, in linear form; guest memory holds the surface tiled. The image is copied out linearly
// and tiled by the tiling shader into a host buffer that already holds the guest bytes, writing
// only texels inside the image's extent (TileImage's extent_only): padding rows and columns, and
// whatever lies beyond a render target's hinted size, keep the game's bytes. The buffer then
// replaces the guest surface.
bool TextureCache::StoreTiledImage(ImageId image_id) {
    Image& image = slot_images[image_id];
    if (False(image.flags & ImageFlagBits::GpuModified)) {
        return true; // guest memory already has it
    }
    const ImageInfo& info = image.info;
    const VAddr address = info.guest_address;
    const u64 size = info.guest_size;
    if (!info.props.is_tiled || address == 0 || size == 0 || !image.backing) {
        return false;
    }
    const auto watched = WatchedPart(image, address, size);
    if (watched.second == 0) {
        return false;
    }

    // What the tiling shader can express: one colour plane, single-sampled, thin tiling, no
    // compression metadata, whole texels of a size it has a pipeline for; not a scene proxy's
    // source (its newest contents may be in the reduced-resolution copy).
    const bool plain_colour =
        image.aspect_mask == vk::ImageAspectFlags{vk::ImageAspectFlagBits::eColor} &&
        !info.props.is_depth && !info.props.has_stencil && info.stencil_addr == 0 &&
        !info.props.is_block && !info.props.is_volume && info.num_samples == 1 &&
        AmdGpu::GetMicroTileThickness(info.array_mode) == 1 && !image.scene_proxy &&
        info.meta_info.cmask_addr == 0 && info.meta_info.fmask_addr == 0 &&
        info.meta_info.htile_addr == 0;
    const u32 bits = info.num_bits;
    const bool texel_size =
        bits == 8 || bits == 16 || bits == 32 || bits == 64 || bits == 96 || bits == 128;
    if (!plain_colour || !texel_size) {
        return false;
    }
    const u32 texel_bytes = bits / 8;
    // The shader runs in groups of 64 texels over the whole surface, and finds a texel's mip by
    // walking the mip sizes: the surface must be whole groups, its mips back to back, each
    // pitch x height x layers texels.
    const u32 levels = info.resources.levels;
    const u32 layers = info.resources.layers;
    if (size % (u64{texel_bytes} * 64) != 0 || levels == 0 || layers == 0 ||
        levels > info.mips_layout.size()) {
        return false;
    }
    u64 next_offset = 0;
    for (u32 level = 0; level < levels; ++level) {
        const auto& mip = info.mips_layout[level];
        const u64 expected = u64{mip.pitch} * mip.height * texel_bytes * layers;
        if (mip.pitch == 0 || mip.height == 0 || (mip.pitch | mip.height) % 8 != 0 ||
            mip.offset != next_offset || mip.size != expected) {
            return false;
        }
        next_offset += mip.size;
    }
    if (next_offset != size) {
        return false;
    }

    // Guest memory must take all of it, and nothing else may have GPU data there that storing
    // this image would overwrite (the buffer cache's, or another image's).
    auto* const memory = Core::Memory::Instance();
    if (memory->ClampRangeSize(address, size) != size ||
        buffer_cache.IsRegionGpuModified(address, size)) {
        return false;
    }
    ImageIds others;
    bool others_hold_gpu_data = false;
    ForEachImageInRegion(address, size, [&](ImageId other_id, Image& other) {
        if (other_id != image_id) {
            others.push_back(other_id);
            others_hold_gpu_data |= True(other.flags & ImageFlagBits::GpuModified);
        }
    });
    if (others_hold_gpu_data) {
        return false;
    }

    // The guest bytes first (the shader leaves the padding as it finds it), then the image.
    const auto host = runtime.GetStagingPool().Request(
        size, MemoryType::HostCached, std::max<u64>(instance.StorageMinAlignment(), 16));
    if (!host.mapped) {
        return false;
    }
    memory->CopySparseMemory(address, host.mapped, size);
    host.Flush();

    boost::container::small_vector<vk::BufferImageCopy, 14> copies;
    for (u32 level = 0; level < levels; ++level) {
        const auto& mip = info.mips_layout[level];
        copies.push_back(vk::BufferImageCopy{
            .bufferOffset = mip.offset,
            .bufferRowLength = mip.pitch,
            .bufferImageHeight = mip.height,
            .imageSubresource{vk::ImageAspectFlagBits::eColor, level, 0, layers},
            .imageOffset = {0, 0, 0},
            .imageExtent = {std::min(mip.pitch, std::max(info.size.width >> level, 1u)),
                            std::min(mip.height, std::max(info.size.height >> level, 1u)), 1},
        });
    }
    scheduler.EndRendering();
    tile_manager.TileImage(image, copies, host.buffer, host.offset, /*extent_only=*/true);
    runtime.FlushBarriers();
    // Waited for here: the image still watches its pages until the store has landed (a store
    // after FreeImage would land over whatever the game put there meanwhile).
    scheduler.Finish();
    host.Invalidate();
    BbFreeCheck::Check(address, size, host.mapped, BbFreeCheck::ImageDownload);
    const bool stored = memory->TryWriteBacking(std::bit_cast<u8*>(watched.first),
                                                host.mapped + (watched.first - address),
                                                watched.second);
    image.mip_hashes_current = false;
    // Guest memory changed under the copies made of it (also by a partial store).
    if (!WriteTracking()) {
        buffer_cache.InvalidateMemory(address, size, true);
    }
    // The other images over the range read guest memory again at their next use.
    for (const ImageId other_id : others) {
        Image& other = slot_images[other_id];
        RefreshTrace::Mark(other, "CPU dirty (tiled image stored)", address, size);
        other.flags |= ImageFlagBits::CpuDirty;
        UntrackImage(other_id);
    }
    return stored;
}

void TextureCache::DumpImagesAt(VAddr address, const char* dir) {
    boost::container::small_vector<ImageId, 4> ids;
    {
        std::scoped_lock lock{mutex};
        ForEachImageInRegion(address, 1, [&](ImageId image_id, Image& image) {
            if (image.info.guest_address == address) {
                ids.push_back(image_id);
            }
        });
    }
    std::printf("Image dump %#llx: %zu images\n", static_cast<unsigned long long>(address),
                ids.size());
    u32 n = 0;
    for (const ImageId image_id : ids) {
        Image& image = slot_images[image_id];
        const auto format = vk::to_string(image.info.pixel_format);
        const u32 width = image.info.size.width, height = image.info.size.height;
        std::printf("  image %u: %s %ux%u tile %u, flags %#x, layers %u, mips %u, %s\n",
                    image_id.index, format.c_str(), width, height,
                    static_cast<u32>(image.info.tile_mode), static_cast<u32>(image.flags),
                    image.info.resources.layers, image.info.resources.levels,
                    image.info.props.is_depth ? "depth" : "color");
        if (image.info.props.is_block) {
            continue;
        }
        const u32 bytes_per_pixel = image.info.props.is_depth ? 4 : image.info.num_bits / 8;
        const u64 size = u64(width) * height * bytes_per_pixel;
        const auto download = runtime.GetStagingPool().Request(size, MemoryType::HostCached, 16);
        const vk::BufferImageCopy copy = {
            .bufferOffset = download.offset,
            .imageSubresource = {image.info.props.is_depth ? vk::ImageAspectFlagBits::eDepth
                                                           : vk::ImageAspectFlagBits::eColor,
                                 0, 0, 1},
            .imageExtent = {width, height, 1},
        };
        runtime.DownloadImage(&image, download.buffer, std::span{&copy, 1});
        scheduler.Finish();
        download.Invalidate();
        const std::string path = std::format("{}/img_{:x}_{}_{}x{}_{}.raw", dir, address, n++, width,
                                             height, format);
        if (FILE* f = std::fopen(path.c_str(), "wb")) {
            // bbport (Lantern v0.9.43): a short write (disk full) leaves no partial file.
            const bool written = std::fwrite(download.mapped, 1, size, f) == size;
            if (std::fclose(f) != 0 || !written) {
                std::remove(path.c_str());
                std::printf("  image %u could not be written to %s; partial file removed\n",
                            image_id.index, path.c_str());
            }
        }
    }
}

/// bbport: a hash of guest memory for the refresh checks. From 1 MiB on, 256 KiB chunks are
/// hashed on the copy threads and then their hashes: a 1080p R32F image the game refreshes every
/// frame (its own compute copy of the depth buffer) cost ~1 ms of hashing on the draw recording
/// thread. Only compared with hashes made here. BB_PARALLEL_IMAGE_HASH=0: one XXH3 as before.
static u64 GuestMemoryHash(const void* data, u64 size) {
    static const bool parallel = [] {
        const char* env = std::getenv("BB_PARALLEL_IMAGE_HASH");
        return !(env && env[0] == '0');
    }();
    constexpr u64 Chunk = 256 * 1024;
    if (!parallel || size < 4 * Chunk || !BbCopy::Enabled()) {
        return XXH3_64bits(data, size);
    }
    const auto* bytes = static_cast<const u8*>(data);
    const u64 count = (size + Chunk - 1) / Chunk;
    boost::container::small_vector<u64, 128> hashes(count);
    BbCopy::ParallelFor(count, [&](std::size_t i) {
        const u64 offset = i * Chunk;
        hashes[i] = XXH3_64bits(bytes + offset, std::min(Chunk, size - offset));
    });
    return XXH3_64bits(hashes.data(), count * sizeof(u64));
}

/// bbport: whether a GPU-dirty refresh may keep the mip hashes (RefreshImage).
static bool KeepMipHashes() {
    static const bool keep = [] {
        const char* env = std::getenv("BB_KEEP_MIP_HASHES");
        return !(env && env[0] == '0');
    }();
    return keep;
}

/// bbport: the guest memory a MaybeCpuDirty check compares, the same at marking and at
/// refresh (they hashed different ranges, the whole image and its first 8x8 pixels, so the
/// first check never matched). Such an image lies within the faulting page: cheap to hash
/// whole, and a CPU write past its first pixels still counts.
u64 TextureCache::MaybeDirtyHash(const Image& image) {
    return GuestMemoryHash(std::bit_cast<const u8*>(image.info.guest_address), image.info.guest_size);
}

void TextureCache::MarkAsMaybeDirty(ImageId image_id, Image& image) {
    if (image.hash == 0) {
        // Initialize hash. bbport: from a copy read by CopySparseMemory (through the backing view
        // with BB_READBACKS=2), the same bytes MaybeDirtyHash reads. This runs in the fault
        // handlers with `mutex` held: a read fault on a GPU-written page of the image sent a
        // guest thread to wait for the GPU command thread, which drains the draw recording
        // thread first, which waited for `mutex`.
        std::vector<u8> bytes(image.info.guest_size);
        Core::Memory::Instance()->CopySparseMemory(image.info.guest_address, bytes.data(),
                                                   bytes.size());
        image.hash = GuestMemoryHash(bytes.data(), bytes.size());
    }
    image.flags |= ImageFlagBits::MaybeCpuDirty;
    UntrackImage(image_id);
}

void TextureCache::InvalidateMemory(VAddr addr, size_t size) {
    std::scoped_lock lock{mutex};
    const auto pages_start = PageManager::GetPageAddr(addr);
    const auto pages_end = PageManager::GetNextPageAddr(addr + size - 1);
    ForEachImageInRegion(pages_start, pages_end - pages_start, [&](ImageId image_id, Image& image) {
        const auto image_begin = image.info.guest_address;
        const auto image_end = image.info.guest_address + image.info.guest_size;
        image.mip_hashes_current = false;
        if (image.Overlaps(addr, size)) {
            // Modified region overlaps image, so the image was definitely accessed by this fault.
            // Untrack the image, so that the range is unprotected and the guest can write freely.
            RefreshTrace::Mark(image, "CPU dirty", addr, size);
            ImageTrace(image, "CPU write overlaps: CpuDirty", addr, size);
            image.flags |= ImageFlagBits::CpuDirty;
            PageManager::NoteImageFault(image.info.guest_address, image.info.guest_size,
                                        image.info.size.width, image.info.size.height,
                                        u32(image.info.pixel_format), u32(image.info.tile_mode));
            UntrackImage(image_id);
        } else if (pages_end < image_end) {
            // This page access may or may not modify the image.
            // We should not mark it as dirty now. If it really was modified
            // it will receive more invalidations on its other pages.
            // Remove tracking from this page only.
            ImageTrace(image, "CPU write on its page: head untracked", addr, size);
            UntrackImageHead(image_id);
        } else if (image_begin < pages_start) {
            // This page access does not modify the image but the page should be untracked.
            // We should not mark this image as dirty now. If it really was modified
            // it will receive more invalidations on its other pages.
            ImageTrace(image, "CPU write on its page: tail untracked", addr, size);
            UntrackImageTail(image_id);
        } else {
            // Image begins and ends on this page so it can not receive any more invalidations.
            // We will check it's hash later to see if it really was modified.
            ImageTrace(image, "CPU write on its page: MaybeCpuDirty", addr, size);
            MarkAsMaybeDirty(image_id, image);
        }
    });
}

bool TextureCache::KeyPromptData(const Image& image, std::vector<u8>& data) {
    const ImageInfo& info = image.info;
    const bool icon = info.guest_size == KeyPrompts::kIconBytes && info.size.width == 32;
    const bool hud = info.guest_size == KeyPrompts::kHudBytes && info.size.width == 1024;
    if ((!icon && !hud) || info.resources.levels != 1 || info.resources.layers != 1 ||
        (info.pixel_format != vk::Format::eBc7UnormBlock &&
         info.pixel_format != vk::Format::eBc7SrgbBlock)) {
        return false;
    }
    const u8* guest = std::bit_cast<const u8*>(info.guest_address);
    const int texture = KeyPrompts::Identify(guest, info.guest_size, info.size.width, info.size.height);
    if (texture < 0) {
        return false;
    }
    {
        std::scoped_lock lock{key_icons_mutex};
        const std::pair<VAddr, u32> where{info.guest_address, info.guest_size};
        if (std::find(key_icons.begin(), key_icons.end(), where) == key_icons.end()) {
            // The game loads its icons once; a few reloads elsewhere at most.
            if (key_icons.size() >= 256) {
                key_icons.erase(key_icons.begin());
            }
            key_icons.push_back(where);
        }
    }
    data.assign(guest, guest + info.guest_size);
    return KeyPrompts::Draw(texture, data.data(), data.size());
}

void TextureCache::UpdateKeyPrompts() {
    if (!KeyPrompts::Changed()) {
        return;
    }
    std::vector<std::pair<VAddr, u32>> icons;
    {
        std::scoped_lock lock{key_icons_mutex};
        icons = key_icons;
    }
    // As a CPU write to them would: uploaded again where next drawn.
    for (const auto& [addr, size] : icons) {
        InvalidateMemory(addr, size);
    }
}

void TextureCache::InvalidateMemoryFromGPU(VAddr address, size_t max_size) {
    std::scoped_lock lock{mutex};
    // bbport (visy 080567ecc): images the write only overlaps (not at their start) are looked at
    // by the collector before it writes them back; small ranges only: this runs for every
    // written binding.
    if (GcVerify() && max_size <= 1_MB) {
        MarkAsMaybeGpuDirty(address, max_size);
    }
    ForEachImageInRegion(address, max_size, [&](ImageId image_id, Image& image) {
        // Only consider images that match base address.
        // TODO: Maybe also consider subresources
        if (image.info.guest_address != address) {
            ImageTrace(image, "GPU write not at its start: skipped", address, max_size);
            return;
        }
        ImageTrace(image, "GPU write: GpuDirty", address, max_size);
        // Ensure image is reuploaded when accessed again.
        RefreshTrace::Mark(image, "GPU dirty", address, max_size);
        image.flags |= ImageFlagBits::GpuDirty;
    });
}

void TextureCache::MarkAsMaybeGpuDirty(VAddr addr, size_t size) {
    // Collector candidates only (GPU-written, no CPU changes pending), and bounded: the walk and
    // the hash of a big range would cost more than the write-back it guards.
    constexpr u64 MaxHashBytes = 16_MB;
    ForEachImageInRegion(addr, size, [&](ImageId, Image& image) {
        if (!image.SafeToDownload() || True(image.flags & ImageFlagBits::MaybeGpuDirty)) {
            return;
        }
        if (image.info.guest_size <= MaxHashBytes) {
            image.gpu_hash = HashBackingMemory(image.info.guest_address, image.info.guest_size);
        }
        image.flags |= ImageFlagBits::MaybeGpuDirty;
        g_vfy.marked.fetch_add(1, std::memory_order_relaxed);
    });
}

void TextureCache::UnmapMemory(VAddr cpu_addr, size_t size) {
    std::scoped_lock lk{mutex};

    ImageIds deleted_images;
    ForEachImageInRegion(cpu_addr, size, [&](ImageId id, Image&) { deleted_images.push_back(id); });
    for (const ImageId id : deleted_images) {
        // TODO: Download image data back to host.
        FreeImage(id);
    }
}

ImageId TextureCache::GetAssociatedDepth(Image& image, vk::Format view_format) {
    if (!Vulkan::LiverpoolToVK::IsFormatStencilCompatible(view_format) &&
        !Vulkan::LiverpoolToVK::IsFormatDepthCompatible(view_format)) {
        return {};
    }
    return GetAssociatedDepth(image);
}

ImageId TextureCache::ResolveDepthOverlap(const ImageInfo& requested_info, BindingType binding,
                                          ImageId cache_image_id, bool exact_fmt) {
    auto& cache_image = slot_images[cache_image_id];

    if (!cache_image.info.props.is_depth && !requested_info.props.is_depth) {
        return {};
    }

    const bool stencil_match =
        requested_info.props.has_stencil == cache_image.info.props.has_stencil;
    const bool bpp_match = requested_info.num_bits == cache_image.info.num_bits;

    // If an image in the cache has less slices we need to expand it
    bool recreate = !requested_info.ViewRejection(cache_image.info).empty() ||
                    (exact_fmt && requested_info.pixel_format != cache_image.info.pixel_format);

    switch (binding) {
    case BindingType::Texture:
        // The guest requires a depth sampled texture, but cache can offer only Rxf. Need to
        // recreate the image.
        recreate |= requested_info.props.is_depth && !cache_image.info.props.is_depth;
        break;
    case BindingType::Storage:
        // If the guest is going to use previously created depth as storage, the image needs to be
        // recreated. (TODO: Probably a case with linear rgba8 aliasing is legit)
        recreate |= cache_image.info.props.is_depth;
        break;
    case BindingType::RenderTarget:
        // Render target can have only Rxf format. If the cache contains only Dx[S8] we need to
        // re-create the image.
        ASSERT(!requested_info.props.is_depth);
        recreate |= cache_image.info.props.is_depth;
        break;
    case BindingType::DepthTarget:
        // The guest has requested previously allocated texture to be bound as a depth target.
        // In this case we need to convert Rx float to a Dx[S8] as requested
        recreate |= !cache_image.info.props.is_depth;

        // The guest is trying to bind a depth target and cache has it. Need to be sure that aspects
        // and bpp match
        recreate |= cache_image.info.props.is_depth && !(stencil_match && bpp_match);
        break;
    default:
        break;
    }

    if (recreate) {
        // Use a real covering allocation's layout. Combining independently larger mip/layer
        // counts or recomputing attachment padding can invent guest memory/shift later mips.
        // The existing color-channel -> MS depth conversion has different samples/bpp but the
        // same byte footprint; normalize only these two fields for the geometry check.
        auto source_layout = cache_image.info;
        source_layout.num_bits = requested_info.num_bits;
        source_layout.num_samples = requested_info.num_samples;
        const bool request_covers = source_layout.ViewRejection(requested_info).empty();
        const bool cache_covers = requested_info.ViewRejection(source_layout).empty();
        if (!request_covers && !cache_covers) {
            TraceOverlap(requested_info, binding, cache_image_id, &cache_image, "reject",
                         "depth conversion has incompatible guest subresource layout");
            return {};
        }
        auto new_info = request_covers ? requested_info : source_layout;
        new_info.pixel_format = requested_info.pixel_format;
        new_info.props.is_depth = requested_info.props.is_depth;
        new_info.props.has_stencil = requested_info.props.has_stencil;
        new_info.meta_info = requested_info.meta_info;
        new_info.stencil_addr = requested_info.stencil_addr;
        new_info.stencil_size = requested_info.stencil_size;
        int mip{}, slice{};
        if (!ReuseRejection(requested_info, new_info, binding, exact_fmt, mip, slice).empty()) {
            return {};
        }
        const auto new_image_id = slot_images.insert(instance, runtime, slot_image_views, new_info);
        RegisterImage(new_image_id);

        // SlotVector insertion may relocate images. Reacquire the source after allocation.
        auto& source_image = slot_images[cache_image_id];
        auto& new_image = slot_images[new_image_id];
        new_image.usage = source_image.usage;
        RefreshImage(new_image);
        RefreshImage(source_image);
        // When creating a depth buffer through overlap resolution don't clear it on first use.
        new_image.info.meta_info.htile_clear_mask = 0;
        runtime.CopyColorAndDepth(&source_image, &new_image);

        // Keep bound attachments valid until the renderer notices the replacement.
        if (source_image.binding.is_bound || source_image.binding.is_target) {
            source_image.binding.needs_rebind = 1u;
        }
        new_image.binding.is_target = source_image.binding.is_target;
        FreeImage(cache_image_id);
        TrackImage(new_image_id);
        return new_image_id;
    }

    int mip{}, slice{};
    return ReuseRejection(requested_info, cache_image.info, binding, exact_fmt, mip, slice).empty()
               ? cache_image_id : ImageId{};
}

std::tuple<ImageId, int, int> TextureCache::ResolveOverlap(const ImageInfo& image_info,
                                                         BindingType binding,
                                                         ImageId cache_image_id,
                                                         ImageId merged_image_id,
                                                         bool exact_fmt) {
    auto& cached = slot_images[cache_image_id];
    if (cache_image_id == merged_image_id || False(cached.flags & ImageFlagBits::Registered) ||
        cached.info.pixel_format == vk::Format::eUndefined) {
        // Undefined images are stencil/depth association records, not reusable Vulkan images.
        return {{}, -1, -1};
    }
    const auto reject = [&](std::string_view reason) -> std::tuple<ImageId, int, int> {
        TraceOverlap(image_info, binding, cache_image_id, &cached, "reject", reason);
        // Retain the old cheap retirement of cold aliases, but leave bound/GPU-modified
        // images to normal GC (which can write them back). Rejection must not lose GPU data.
        // bbport: a cold GPU-written alias with exactly the requested memory goes too: the game
        // handed that memory to another image (one small slot was a 1x1 target, then an 8x8, a
        // 4x4 and a 16x16 R8 texture). Kept, it outlived the new image's contents: refreshed with
        // the CPU data meant for the new one, it was sampled in its place (Cainhurst's tone
        // mapping went magenta after a long route, while the collector's trigger was not reached).
        const bool same_memory = cached.info.guest_address == image_info.guest_address &&
                                 cached.info.guest_size == image_info.guest_size;
        if (!cached.binding.is_bound && !cached.binding.is_target &&
            (False(cached.flags & ImageFlagBits::GpuModified) || same_memory) &&
            scheduler.CurrentTick() - cached.tick_accessed_last > NumFramesBeforeRemoval) {
            ImageTrace(cached, "retired: a cold alias of the requested memory");
            FreeImage(cache_image_id);
        }
        return {{}, -1, -1};
    };

    // Once a covering image has been selected, only merge its actual child subresources.
    // Do not replace it with a later, smaller alias and lose the previously selected view.
    if (!merged_image_id && image_info.guest_address == cached.info.guest_address) {
        if (image_info.BlockDim() != cached.info.BlockDim() ||
            image_info.num_bits * image_info.num_samples !=
                cached.info.num_bits * cached.info.num_samples) {
            return reject("different block dimensions or sample footprint");
        }
        if (image_info.array_mode != cached.info.array_mode ||
            image_info.tile_mode != cached.info.tile_mode ||
            image_info.alt_tile != cached.info.alt_tile) {
            return reject("different guest tiling layout");
        }
        if (image_info.type != cached.info.type) {
            const bool volume_copy =
                (image_info.type == AmdGpu::ImageType::Color3D &&
                 cached.info.type == AmdGpu::ImageType::Color2D &&
                 image_info.size.depth == cached.info.resources.layers) ||
                (cached.info.type == AmdGpu::ImageType::Color3D &&
                 image_info.type == AmdGpu::ImageType::Color2D &&
                 cached.info.size.depth == image_info.resources.layers);
            if (volume_copy && image_info.guest_size == cached.info.guest_size &&
                image_info.resources.levels == cached.info.resources.levels &&
                image_info.IsCompatible(cached.info)) {
                TraceOverlap(image_info, binding, cache_image_id, &cached, "expand",
                             "2D/3D backing conversion");
                return {ExpandImage(image_info, cache_image_id), -1, -1};
            }
            return reject("different image type");
        }
        const bool cached_covers = cached.info.resources.Contains(image_info.resources);
        const bool request_covers = image_info.resources.Contains(cached.info.resources);
        if (!cached_covers && !request_covers) {
            // Taking a component-wise maximum here could invent guest memory beyond BOTH
            // allocations (e.g. more mips versus more layers). Preserve this legitimate alias.
            return reject("crossed mip/layer extents; neither image contains the other");
        }
        if (const auto depth = ResolveDepthOverlap(image_info, binding, cache_image_id, exact_fmt)) {
            TraceOverlap(image_info, binding, depth, &slot_images[depth],
                         depth == cache_image_id ? "view" : "expand", "depth/color binding");
            return {depth, -1, -1};
        }

        int mip{}, slice{};
        const auto reason = ReuseRejection(image_info, cached.info, binding, exact_fmt, mip, slice);
        if (reason.empty()) {
            TraceOverlap(image_info, binding, cache_image_id, &cached, "view", "covering backing");
            return {cache_image_id, mip, slice};
        }
        if (request_covers && image_info.IsCompatible(cached.info) &&
            cached.info.ViewRejection(image_info).empty() &&
            // Changing the number of layers relocates later guest mips. Only a one-mip
            // source, or an unchanged layer stride, can be preserved by CopyImage.
            (cached.info.resources.levels == 1 ||
             image_info.resources.layers == cached.info.resources.layers)) {
            TraceOverlap(image_info, binding, cache_image_id, &cached, "expand", reason);
            return {ExpandImage(image_info, cache_image_id), -1, -1};
        }
        return reject(reason);
    }

    if (!merged_image_id && image_info.guest_address > cached.info.guest_address) {
        int mip{}, slice{};
        const auto reason = ReuseRejection(image_info, cached.info, binding, exact_fmt, mip, slice);
        if (!reason.empty()) {
            return reject(reason);
        }
        TraceOverlap(image_info, binding, cache_image_id, &cached, "view",
                     "contained subresource", mip, slice);
        return {cache_image_id, mip, slice};
    }

    // Preserve a cached mip/array slice, including a currently bound render target, before
    // retiring it. Previously the target branch freed it before any larger image/copy existed.
    const int mip = cached.info.MipOf(image_info);
    const int slice = mip >= 0 ? cached.info.SliceOf(image_info, mip) : -1;
    if (mip < 0 || slice < 0 ||
        !cached.info.ViewRejection(image_info, {u32(mip), u32(slice)}).empty() ||
        !IsVulkanFormatCompatible(image_info.pixel_format, cached.info.pixel_format)) {
        return reject("cached image is not a covered child subresource");
    }
    if (!merged_image_id) {
        merged_image_id = slot_images.insert(instance, runtime, slot_image_views, image_info);
        RegisterImage(merged_image_id);
        RefreshImage(slot_images[merged_image_id]);
    }
    // Inserting the parent may relocate SlotVector storage.
    auto& source = slot_images[cache_image_id];
    auto& merged = slot_images[merged_image_id];
    RefreshImage(source);
    runtime.CopyMip(&source, &merged, mip, slice);
    if (source.binding.is_bound || source.binding.is_target) {
        source.binding.needs_rebind = 1u;
    }
    merged.binding.is_target |= source.binding.is_target;
    TraceOverlap(image_info, binding, cache_image_id, &source, "merge",
                 "copy child before retiring backing", mip, slice);
    FreeImage(cache_image_id);
    TrackImage(merged_image_id);
    return {merged_image_id, -1, -1};
}

ImageId TextureCache::ExpandImage(const ImageInfo& info, ImageId image_id) {
    const auto new_info = info;
    const auto new_image_id = slot_images.insert(instance, runtime, slot_image_views, new_info);
    RegisterImage(new_image_id);

    auto& src_image = slot_images[image_id];
    auto& new_image = slot_images[new_image_id];

    RefreshImage(new_image);
    RefreshImage(src_image);
    runtime.CopyImage(&src_image, &new_image);
    new_image.binding.is_target = src_image.binding.is_target;

    if (src_image.binding.is_bound || src_image.binding.is_target) {
        src_image.binding.needs_rebind = 1u;
    }

    FreeImage(image_id);
    TrackImage(new_image_id);
    return new_image_id;
}

/// bbport (Supermedo d259c2f59 ClampViewRange): a view never reaches past the image it resolved
/// to. FindImage can resolve a descriptor to an existing image with fewer mips or layers (another
/// format or a smaller size at the same address, or a range a constant mip index moved): the
/// range then ended beyond the image, its barriers asserted (image.cpp GetBarriers) and the
/// Vulkan view was invalid. The range is in the whole texture's levels (AdjustView and KeptRange
/// bring it to a reduced image after this). The first clamps are reported.
static void ClampViewRange(ImageViewInfo& view, const Image& image) {
    const ImageInfo& whole = WholeInfo(image);
    auto& range = view.range;
    const ViewClamp::Range before{range.base.level, range.extent.levels, range.base.layer,
                                  range.extent.layers};
    if (ViewClamp::Fits(before, whole.resources.levels, whole.resources.layers)) {
        return;
    }
    const auto after = ViewClamp::Clamp(before, whole.resources.levels, whole.resources.layers);
    static std::atomic<u32> reported{0};
    if (reported.fetch_add(1, std::memory_order_relaxed) < 8) {
        std::printf("Texture cache: view mips %u+%u layers %u+%u clamped to image %#llx "
                    "(%u mips, %u layers)\n",
                    before.base_level, before.levels, before.base_layer, before.layers,
                    static_cast<unsigned long long>(whole.guest_address),
                    whole.resources.levels, whole.resources.layers);
    }
    range.base.level = after.base_level;
    range.base.layer = after.base_layer;
    range.extent.levels = after.levels;
    range.extent.layers = after.layers;
}

ImageId TextureCache::FindImage(ImageDesc& desc, bool exact_fmt) {
    const auto& info = desc.info;
    ASSERT(info.guest_address != 0);

    std::scoped_lock lock{mutex};

    u64 key_hash = info.guest_address ^ info.guest_size << 17 ^ u64(info.pixel_format) << 40 ^
                   u64(info.size.width) << 24 ^ info.size.height ^ u64(desc.type) << 58 ^
                   u64(exact_fmt) << 63;
    key_hash = (key_hash ^ key_hash >> 33) * 0xFF51AFD7ED558CCDull;
    key_hash = (key_hash ^ key_hash >> 33) * 0xC4CEB9FE1A85EC53ull;
    key_hash ^= key_hash >> 33;
    auto& cached = find_image_cache[key_hash % find_image_cache.size()];
    // An exact match stays valid while that image is registered with the same description;
    // resolved overlaps (views into other images) only until any image registration changes.
    const auto still_exact = [&] {
        if (cached.view_mip >= 0 || cached.view_slice >= 0 || !cached.image_id ||
            !slot_images.is_allocated(cached.image_id)) {
            return false;
        }
        const Image& image = slot_images[cached.image_id];
        const ImageInfo& whole = WholeInfo(image);
        return True(image.flags & ImageFlagBits::Registered) &&
               whole.guest_address == info.guest_address &&
               whole.guest_size == info.guest_size && whole.size == info.size &&
               whole.pixel_format == info.pixel_format && whole.type == info.type &&
               whole.resources.Contains(info.resources) && whole.LayoutKey() == info.LayoutKey();
    };
    if (cached.image_id && !slot_images.is_allocated(cached.image_id)) {
        cached = {}; // a freed slot is not a hit, whatever the generation says (visy 040fe8ff)
    }
    if (cached.image_id &&
        (cached.generation == registry_generation.load(std::memory_order_relaxed) || still_exact()) &&
        cached.address == info.guest_address &&
        cached.size == info.guest_size && cached.extent == info.size &&
        cached.format == info.pixel_format && cached.type == info.type &&
        cached.exact_fmt == exact_fmt && cached.binding == desc.type &&
        cached.levels == info.resources.levels && cached.layers == info.resources.layers &&
        cached.layout_key == info.LayoutKey() &&
        !BbToggle::Disabled(BbToggle::FindImageCache)) {
        Image& image = slot_images[cached.image_id];
        image.tick_accessed_last = scheduler.CurrentTick();
        TouchImage(image);
        if (cached.view_mip > 0) {
            desc.view_info.range.base.level += cached.view_mip;
        }
        if (cached.view_slice > 0) {
            desc.view_info.range.base.layer += cached.view_slice;
        }
        ClampViewRange(desc.view_info, image);
        return cached.image_id;
    }

    ImageIds image_ids;
    ForEachImageInRegion(info.guest_address, info.guest_size,
                         [&](ImageId image_id, Image& image) { image_ids.push_back(image_id); });

    // bbport (texture_quality, visy c55cd33d): an image without its top levels serves only the
    // sampled binding of that very texture. Met by any other use (a target, storage, another
    // description over its memory) it goes, bound ones rebound, and its address keeps its
    // textures whole from then on.
    // None exist at full quality (texture_skip_wanted is fixed for the session): no walk then.
    for (auto it = image_ids.begin(); texture_skip_wanted != 0 && it != image_ids.end();) {
        Image& reduced = slot_images[*it];
        if (reduced.info.skip_levels == 0) {
            ++it;
            continue;
        }
        const ImageInfo& whole = reduced.guest_info;
        int mip{}, slice{};
        if (desc.type == BindingType::Texture && whole.guest_address == info.guest_address &&
            whole.guest_size == info.guest_size && whole.size == info.size &&
            whole.resources == info.resources &&
            ReuseRejection(info, whole, desc.type, exact_fmt, mip, slice).empty() && mip == 0 &&
            slice == 0) {
            ++it;
            continue;
        }
        whole_textures.insert(whole.guest_address);
        if (reduced.binding.is_bound || reduced.binding.is_target) {
            reduced.binding.needs_rebind = 1u;
        }
        TraceOverlap(info, desc.type, *it, &reduced, "drop reduced", "texture_quality: other use");
        FreeImage(*it);
        it = image_ids.erase(it);
    }

    ImageId image_id{};

    int view_mip{-1};
    int view_slice{-1};
    // Preserve the exact-match fast path, but validate independent mip/layer coverage too.
    // Other covering parents go through resolution so modified child targets can be merged.
    for (const auto cache_id : image_ids) {
        const auto& candidate = slot_images[cache_id];
        const ImageInfo& candidate_info = WholeInfo(candidate);
        if (candidate_info.pixel_format == vk::Format::eUndefined ||
            candidate_info.guest_address != info.guest_address ||
            candidate_info.guest_size != info.guest_size || candidate_info.size != info.size ||
            candidate_info.resources != info.resources) {
            continue;
        }
        int mip{}, slice{};
        const auto reason = ReuseRejection(info, candidate_info, desc.type, exact_fmt, mip, slice);
        if (reason.empty()) {
            image_id = cache_id;
            view_mip = mip ? mip : -1;
            view_slice = slice ? slice : -1;
            TraceOverlap(info, desc.type, cache_id, &candidate,
                         mip || slice ? "view" : "reuse", "covers requested resources", mip, slice);
            break;
        }
        TraceOverlap(info, desc.type, cache_id, &candidate, "reject reuse", reason, mip, slice);
    }

    if (!image_id) {
        for (const auto cache_id : image_ids) {
            const auto& candidate = slot_images[cache_id];
            if (cache_id == image_id || False(candidate.flags & ImageFlagBits::Registered)) {
                continue;
            }
            // Exact-format callers cannot end up with a differently formatted covering view.
            // A conversion/expansion may still create the requested format, so let it proceed.
            const auto& merged_info = image_id ? slot_images[image_id].info : info;
            const auto [resolved, mip, slice] =
                ResolveOverlap(merged_info, desc.type, cache_id, image_id, exact_fmt);
            if (!resolved || resolved == image_id) {
                continue; // Keep the original subresource location on non-matches/child merges.
            }
            int original_mip{}, original_slice{};
            const auto reason = ReuseRejection(info, slot_images[resolved].info, desc.type,
                                               exact_fmt, original_mip, original_slice);
            if (!reason.empty()) {
                TraceOverlap(info, desc.type, resolved, &slot_images[resolved], "reject result", reason);
                continue;
            }
            image_id = resolved;
            view_mip = original_mip ? original_mip : -1;
            view_slice = original_slice ? original_slice : -1;
        }
    }
    // Create and register a new image
    if (!image_id) {
        view_mip = view_slice = -1;
        TraceOverlap(info, desc.type, {}, nullptr, "create", "no candidate covers requested view");
        // bbport (texture_quality): only a sampled, plain 2D block-compressed texture that
        // nothing on the GPU has written loses its top levels.
        u32 skip = 0;
        if (texture_skip_wanted != 0 && desc.type == BindingType::Texture &&
            !desc.view_info.is_storage && !whole_textures.contains(info.guest_address)) {
            const bool plain = info.props.is_block && !info.props.is_depth &&
                               !info.props.is_volume && info.type == AmdGpu::ImageType::Color2D &&
                               info.num_samples == 1 && info.resources.layers == 1;
            skip = TextureQuality::SkipLevels(
                plain && !buffer_cache.IsRegionGpuModified(info.guest_address, info.guest_size),
                info.size.width, info.size.height, info.resources.levels, texture_skip_wanted);
        }
        image_id = slot_images.insert(instance, runtime, slot_image_views,
                                      skip ? info.Reduced(skip) : info);
        if (skip) {
            slot_images[image_id].guest_info = info;
        }
        RegisterImage(image_id);
    }

    Image& image = slot_images[image_id];
    image.tick_accessed_last = scheduler.CurrentTick();
    TouchImage(image);

    // If the image requested is a subresource of the image from cache record its location.
    if (view_mip > 0) {
        desc.view_info.range.base.level += view_mip;
    }
    if (view_slice > 0) {
        desc.view_info.range.base.layer += view_slice;
    }
    ClampViewRange(desc.view_info, image);

    cached = FindImageCacheEntry{
        .address = info.guest_address,
        .size = info.guest_size,
        .extent = info.size,
        .format = info.pixel_format,
        .type = info.type,
        .exact_fmt = exact_fmt,
        .binding = desc.type,
        .levels = info.resources.levels,
        .layers = info.resources.layers,
        .layout_key = info.LayoutKey(),
        .generation = registry_generation.load(std::memory_order_relaxed),
        .image_id = image_id,
        .view_mip = view_mip,
        .view_slice = view_slice,
    };
    return image_id;
}

bool TextureCache::IsExactMatch(ImageId image_id, const ImageInfo& info) const {
    if (!image_id || !slot_images.is_allocated(image_id)) {
        return false;
    }
    const Image& image = slot_images[image_id];
    const ImageInfo& whole = WholeInfo(image);
    return True(image.flags & ImageFlagBits::Registered) &&
           whole.guest_address == info.guest_address && whole.guest_size == info.guest_size &&
           whole.size == info.size && whole.pixel_format == info.pixel_format &&
           whole.type == info.type && whole.resources == info.resources &&
           whole.LayoutKey() == info.LayoutKey();
}

u64 TextureCache::CopyDepthIntoColor(VAddr src, VAddr dst, u64 size) {
    // Image flags and layouts change below: the texture binding helper finishes first (it takes
    // the cache's lock itself).
    runtime.BeforeImageAccess();
    std::scoped_lock lock{mutex};
    const char* reason = nullptr;
    // Undefined images are stencil/depth association records, not Vulkan images.
    const auto real = [](const Image& image) {
        return True(image.flags & ImageFlagBits::Registered) &&
               image.info.pixel_format != vk::Format::eUndefined;
    };
    boost::container::small_vector<ImageId, 2> src_ids, dst_ids;
    ForEachImageInRegion(src, size, [&](ImageId id, Image& image) {
        if (real(image)) {
            src_ids.push_back(id);
        }
    });
    ForEachImageInRegion(dst, size, [&](ImageId id, Image& image) {
        if (real(image)) {
            dst_ids.push_back(id);
        }
    });
    const size_t src_images = src_ids.size(), dst_images = dst_ids.size();
    const ImageId src_id = src_images ? src_ids[0] : ImageId{};
    const ImageId dst_id = dst_images ? dst_ids[0] : ImageId{};
    // Each copy and outcome once (24 lines at most).
    static std::vector<std::tuple<VAddr, VAddr, const char*>> told;
    const auto found = [&] {
        std::string out;
        const auto add = [&](const char* side, std::span<const ImageId> ids) {
            for (const ImageId id : ids) {
                const auto& info = slot_images[id].info;
                out += fmt::format(" [{} {:#x}+{:#x} {} {}x{}]", side, info.guest_address,
                                   info.guest_size, vk::to_string(info.pixel_format),
                                   info.size.width, info.size.height);
            }
        };
        add("source", src_ids);
        add("destination", dst_ids);
        return out;
    };
    if (src_images != 1 || dst_images != 1) {
        reason = src_images != 1 ? "not one image in the source" : "not one image in the destination";
    }
    Image* source = reason ? nullptr : &slot_images[src_id];
    Image* dest = reason ? nullptr : &slot_images[dst_id];
    if (!reason) {
        DepthCopyRules::Surface s{}, d{};
        const auto fill = [](DepthCopyRules::Surface& out, const Image& image) {
            const auto& info = image.info;
            out = {
                .address = info.guest_address,
                .guest_size = info.guest_size,
                .width = info.size.width,
                .height = info.size.height,
                .depth = info.size.depth,
                .pitch = info.pitch,
                .num_bits = info.num_bits,
                .num_samples = info.num_samples,
                .levels = info.resources.levels,
                .layers = info.resources.layers,
                .tile_mode = u32(info.tile_mode),
                .array_mode = u32(info.array_mode),
                .bank_swizzle = info.bank_swizzle,
                .alt_tile = info.alt_tile,
                .is_depth = info.props.is_depth,
                .is_float32 = info.pixel_format == vk::Format::eD32Sfloat ||
                              info.pixel_format == vk::Format::eD32SfloatS8Uint ||
                              info.pixel_format == vk::Format::eR32Sfloat,
                .skip_levels = info.skip_levels,
            };
        };
        fill(s, *source);
        fill(d, *dest);
        reason = DepthCopyRules::Rejection(s, d, src, dst, size);
    }
    if (!reason) {
        constexpr auto Dirty = ImageFlagBits::Dirty;
        if (True(source->flags & Dirty)) {
            reason = "the depth image waits for a refresh";
        } else if (!runtime.GetInstance().IsMaintenance8Supported()) {
            reason = "no VK_KHR_maintenance8 (depth to color image copy)";
        } else if (runtime.scene_targets && (runtime.scene_targets->Tracks(source->image_uid) ||
                                             runtime.scene_targets->Tracks(dest->image_uid))) {
            reason = "a scene-resolution proxy stands in for one of them";
        } else if (dest->binding.is_target) {
            reason = "the color image is a bound render target";
        }
    }
    const auto first = [&] {
        const auto key = std::make_tuple(src, dst, reason);
        if (told.size() >= 24 || std::ranges::find(told, key) != told.end()) {
            return false;
        }
        told.push_back(key);
        return true;
    };
    if (reason) {
        if (first()) {
            std::printf("Depth copy: game copy %#llx -> %#llx (%#llx bytes) runs as the game has "
                        "it: %s;%s\n",
                        static_cast<unsigned long long>(src), static_cast<unsigned long long>(dst),
                        static_cast<unsigned long long>(size), reason, found().c_str());
        }
        return 0;
    }
    if (first()) {
        std::printf("Depth copy: game copy %#llx -> %#llx (%#llx bytes) as an image copy %s -> %s "
                    "%ux%u (tile %u, pitch %u)\n",
                    static_cast<unsigned long long>(src), static_cast<unsigned long long>(dst),
                    static_cast<unsigned long long>(size),
                    vk::to_string(source->info.pixel_format).c_str(),
                    vk::to_string(dest->info.pixel_format).c_str(), dest->info.size.width,
                    dest->info.size.height, u32(dest->info.tile_mode), dest->info.pitch);
    }
    ImageTrace(*dest, "depth copy: written from the depth image");
    runtime.CopyImage(source, dest);
    // The image holds the copy, guest memory does not: written back from the image when needed
    // (texel buffer reads, the collector), as for any image the GPU wrote.
    dest->flags |= ImageFlagBits::GpuModified;
    dest->flags &= ~(ImageFlagBits::Dirty | ImageFlagBits::MaybeGpuDirty);
    return dest->info.guest_size;
}

// bbport: the layer of an array or cube image that `size` bytes at `address` are exactly (one face of the
// point lights' shadow cube cleared by a compute shader). Ported from deadinside28/bloodborne_pc
// 0fc2921c (GPL-2.0-or-later) FindImageLayer, written for our texture cache.
ImageId TextureCache::FindImageLayer(VAddr address, size_t size, u32& layer) {
    ImageId found{};
    ForEachImageInRegion(address, size, [&](ImageId id, Image& image) {
        const auto& info = image.info;
        const u32 layers = info.resources.layers;
        if (found || info.skip_levels != 0 || info.resources.levels != 1 || layers < 2 ||
            info.guest_size % layers != 0 || address < info.guest_address) {
            return;
        }
        const int index =
            BbGpuLogic::LayerOfRange(address, size, info.guest_address, info.guest_size, layers);
        if (index >= 0) {
            layer = u32(index);
            found = id;
        }
    });
    return found;
}

ImageId TextureCache::FindDepthImageAt(VAddr address, u32 width, u32 height) {
    ImageId found{};
    ForEachImageInRegion(address, 1, [&](ImageId image_id, Image& image) {
        const auto& info = image.info;
        if (info.guest_address == address && info.props.is_depth && info.size.width == width &&
            info.size.height == height) {
            found = image_id;
        }
    });
    return found;
}

ImageId TextureCache::FindImageFromRange(VAddr address, size_t size, bool ensure_valid) {
    ImageIds image_ids;
    ForEachImageWithAddress(address, size, [&](ImageId image_id, Image& image) {
        if (ensure_valid && !image.SafeToDownload()) {
            return;
        }
        if (image.info.skip_levels != 0) {
            return; // texture_quality: a reduced texture; its whole bytes are in guest memory
        }
        image_ids.push_back(image_id);
    });
    if (image_ids.size() == 1) {
        // Sometimes image size might not exactly match with requested buffer size
        // If we only found 1 candidate image use it without too many questions.
        return image_ids.back();
    }
    if (!image_ids.empty()) {
        for (s32 i = 0; i < image_ids.size(); ++i) {
            Image& image = slot_images[image_ids[i]];
            if (image.info.guest_size == size) {
                return image_ids[i];
            }
        }
        LOG_WARNING(Render_Vulkan,
                    "Failed to find exact image match for copy addr={:#x}, size={:#x}", address,
                    size);
    }
    return {};
}

ImageView& TextureCache::FindTexture(ImageId image_id, const ImageDesc& desc, ViewMemo* memo,
                                     bool refresh) {
    Image& image = slot_images[image_id];
    if (desc.type == BindingType::Storage) {
        image.flags |= ImageFlagBits::GpuModified;
        ImageTrace(image, "GPU modified (texture cache)");
        if (readback_linear_images && (!image.info.props.is_tiled || image.info.size.width <= 8) &&
            image.info.guest_address != 0) {
            std::unique_lock lk{download_images_mutex};
            download_images.emplace(image_id);
            downloads_queued.store(true, std::memory_order_release);
        }
    }
    if (refresh) {
        UpdateImage(image_id);
    }
    // bbport (texture_quality): `desc` keeps the whole texture's levels (bind memos and rebinds
    // reuse it); a reduced image's view is moved onto the levels it kept here.
    ImageViewInfo view_info = desc.view_info;
    AdjustView(image, view_info);
    if (memo && !BbToggle::Disabled(BbToggle::TextureViewMemo)) {
        if (memo->image_id == image_id && memo->image_uid == image.image_uid &&
            memo->backing == image.backing && memo->view_id) {
            return slot_image_views[memo->view_id];
        }
        ImageView& view = image.FindView(view_info);
        const auto& ids = image.backing->image_view_ids;
        const u32 last = image.backing->last_view;
        memo->image_id = image_id;
        memo->image_uid = image.image_uid;
        memo->backing = image.backing;
        memo->view_id = last < ids.size() && &slot_image_views[ids[last]] == &view ? ids[last]
                                                                                    : ids.back();
        return view;
    }
    return image.FindView(view_info);
}

ImageView& TextureCache::FindRenderTarget(ImageId image_id, const ImageDesc& desc) {
    Image& image = slot_images[image_id];
    image.flags |= ImageFlagBits::GpuModified;
    ImageTrace(image, "GPU modified (texture cache)");
    if (readback_linear_images && (!image.info.props.is_tiled || image.info.size.width <= 8)) {
        std::unique_lock lk{download_images_mutex};
        download_images.emplace(image_id);
        downloads_queued.store(true, std::memory_order_release);
    }
    image.usage.render_target = 1u;
    UpdateImage(image_id);

    // Register meta data for this color buffer
    if (desc.info.meta_info.cmask_addr) {
        surface_metas.emplace(desc.info.meta_info.cmask_addr,
                              MetaDataInfo{.type = MetaType::CMask});
        image.info.meta_info.cmask_addr = desc.info.meta_info.cmask_addr;
    }

    if (desc.info.meta_info.fmask_addr) {
        surface_metas.emplace(desc.info.meta_info.fmask_addr,
                              MetaDataInfo{.type = MetaType::FMask});
        image.info.meta_info.fmask_addr = desc.info.meta_info.fmask_addr;
    }

    return image.FindView(desc.view_info, false);
}

ImageView& TextureCache::FindDepthTarget(ImageId image_id, const ImageDesc& desc) {
    Image& image = slot_images[image_id];
    image.flags |= ImageFlagBits::GpuModified;
    ImageTrace(image, "GPU modified (texture cache)");
    image.usage.depth_target = 1u;
    UpdateImage(image_id);

    // Register meta data for this depth buffer
    if (desc.info.meta_info.htile_addr) {
        surface_metas.emplace(desc.info.meta_info.htile_addr,
                              MetaDataInfo{.type = MetaType::HTile,
                                           .clear_mask = image.info.meta_info.htile_clear_mask});
        image.info.meta_info.htile_addr = desc.info.meta_info.htile_addr;
    }

    // If there is a stencil attachment, link depth and stencil.
    if (desc.info.stencil_addr != 0 && desc.info.stencil_addr != desc.info.guest_address) {
        ImageId stencil_id{};
        ForEachImageInRegion(desc.info.stencil_addr, desc.info.stencil_size,
                             [&](ImageId image_id, Image& image) {
                                 if (image.info.guest_address == desc.info.stencil_addr) {
                                     stencil_id = image_id;
                                 }
                             });
        if (!stencil_id) {
            ImageInfo info{};
            info.guest_address = desc.info.stencil_addr;
            info.guest_size = desc.info.stencil_size;
            info.size = desc.info.size;
            stencil_id = slot_images.insert(instance, runtime, slot_image_views, info);
            RegisterImage(stencil_id);
        }
        const auto depth_uid = slot_images[image_id].image_uid;
        Image& stencil_image = slot_images[stencil_id];
        TouchImage(stencil_image);
        stencil_image.AssociateDepth(image_id, depth_uid);
    }

    return slot_images[image_id].FindView(desc.view_info, false);
}

void TextureCache::RefreshImage(Image& image) {
    if (False(image.flags & ImageFlagBits::Dirty) || image.info.num_samples > 1) {
        return;
    }
    BbStats::Timer timer{BbStats::t_refresh};

    RENDERER_TRACE;
    TRACE_HINT(fmt::format("{:x}:{:x}", image.info.guest_address, image.info.guest_size));
    const u32 entry_flags = u32(image.flags);

    if (True(image.flags & ImageFlagBits::MaybeCpuDirty) &&
        False(image.flags & ImageFlagBits::CpuDirty)) {
        const u64 hash = MaybeDirtyHash(image);
        if (image.hash == hash) {
            ImageTrace(image, "refresh: maybe dirty, hash unchanged");
            image.flags &= ~ImageFlagBits::MaybeCpuDirty;
            RefreshTrace::Refresh(image, entry_flags, "unchanged (maybe dirty check)");
            return;
        }
        image.hash = hash;
    }

    const u32 num_layers = image.info.resources.layers;
    const u32 num_mips = image.info.resources.levels;
    const bool is_gpu_modified = True(image.flags & ImageFlagBits::GpuModified);
    const bool is_gpu_dirty = True(image.flags & ImageFlagBits::GpuDirty);
    // bbport: a GPU-dirty refresh uploads the buffer cache's data, and the guest memory the mip
    // hashes record is unchanged unless something wrote it since they were taken (which clears
    // mip_hashes_current): they are kept instead of hashing it again. The game's compute copy of
    // the depth buffer into a 1080p R32F image made that ~1 ms of every frame on the draw
    // recording thread. BB_KEEP_MIP_HASHES=0: hashed every time.
    constexpr u32 CpuDirtyBits = u32(ImageFlagBits::MaybeCpuDirty) | u32(ImageFlagBits::CpuDirty);
    const bool keep_hashes = is_gpu_dirty && image.mip_hashes_current &&
                             (entry_flags & CpuDirtyBits) == 0 && KeepMipHashes();

    BbStats::image_upload_bytes.fetch_add(image.info.guest_size, std::memory_order_relaxed);
    boost::container::small_vector<vk::BufferImageCopy, 14> image_copies;
    // bbport (texture_quality): a reduced image's levels keep their guest offsets; detiled, its
    // linear data starts at the first level kept (DetileImage).
    const u32 detiled_from =
        image.info.skip_levels != 0 && image.info.props.is_tiled ? image.info.mips_layout[0].offset : 0;
    for (u32 m = 0; m < num_mips; m++) {
        const u32 width = std::max(image.info.size.width >> m, 1u);
        const u32 height = std::max(image.info.size.height >> m, 1u);
        const u32 depth =
            image.info.props.is_volume ? std::max(image.info.size.depth >> m, 1u) : 1u;
        const auto [mip_size, mip_pitch, mip_height, mip_offset] = image.info.mips_layout[m];

        // Protect GPU modified resources from accidental CPU reuploads.
        // bbport: every upload records the guest memory it saw, not only uploads of images
        // the GPU had already written. An image the GPU writes after an upload from the buffer
        // cache (GpuDirty: a storage image's first binding) or from a plain texture otherwise
        // had no reference, and the first CPU write anywhere in its page replaced the GPU's
        // contents with stale guest memory (a 1x1 exposure texture computed once: the
        // character creation preview went black after one frame).
        const u8* mip_addr = std::bit_cast<u8*>(image.info.guest_address) + mip_offset;
        u64 mip_hash = image.mip_hashes[m];
        if (!keep_hashes) {
            BB_SECTION(RefreshHash);
            BbStats::Timer hash_timer{BbStats::t_refresh_hash};
            mip_hash = GuestMemoryHash(mip_addr, mip_size);
        }
        if (is_gpu_modified && !is_gpu_dirty && image.mip_hashes[m] == mip_hash) {
            continue;
        }
        image.mip_hashes[m] = mip_hash;

        const u32 extent_width = mip_pitch ? std::min(mip_pitch, width) : width;
        const u32 extent_height = mip_height ? std::min(mip_height, height) : height;
        image_copies.push_back({
            .bufferOffset = mip_offset - detiled_from,
            .bufferRowLength = mip_pitch,
            .bufferImageHeight = mip_height,
            .imageSubresource{
                .aspectMask = image.aspect_mask & ~vk::ImageAspectFlagBits::eStencil,
                .mipLevel = m,
                .baseArrayLayer = 0,
                .layerCount = num_layers,
            },
            .imageOffset = {0, 0, 0},
            .imageExtent = {extent_width, extent_height, depth},
        });
    }

    // Only a tracked image hears of the writes that would outdate them.
    image.mip_hashes_current =
        image.track_addr == image.guest_begin && image.track_addr_end == image.guest_end;

    if (image_copies.empty()) {
        ImageTrace(image, "refresh: guest unchanged, GPU contents kept");
        image.flags &= ~ImageFlagBits::Dirty;
        RefreshTrace::Refresh(image, entry_flags, "unchanged guest memory, the GPU's contents kept");
        return;
    }
    RefreshTrace::Refresh(image, entry_flags,
                          !is_gpu_dirty ? "uploaded"
                          : keep_hashes ? "uploaded from the buffer cache, hashes kept"
                                        : "uploaded from the buffer cache");

    ImageTrace(image, is_gpu_dirty ? "refresh: uploaded from the buffer cache" : "refresh: uploaded");

    // bbport BB_FRONT_UPLOADS (after Supermedo 4c59e6304 RefreshImage, a safe subset): the first
    // upload of a texture never used before goes into the command buffer ahead of the
    // submission's (Scheduler::FrontUploads), without ending the render pass. Which ones:
    // front_upload_rule.h (Supermedo's conditions, and ours for the GPU-dirty flags, the source
    // kind and writes recorded in this submission). Off (BB_FRONT_UPLOADS=0, small GPUs): the
    // upload in line, as before.
    using FrontUpload::Refusal;
    const bool front_on = scheduler.FrontUploads();
    FrontUpload::Inputs front_in{};
    Refusal front_refusal = Refusal::Off;
    if (front_on) {
        const auto* backing = image.backing;
        front_in.enabled = true;
        front_in.has_backing = backing != nullptr;
        front_in.samples_match = backing && backing->num_samples == image.info.num_samples;
        front_in.undefined_layout = backing && backing->state.layout == vk::ImageLayout::eUndefined;
        front_in.no_subresource_states = backing && backing->subresource_states.empty();
        front_in.gpu_modified = is_gpu_modified;
        front_in.gpu_dirty = is_gpu_dirty;
        front_in.maybe_gpu_dirty = True(image.flags & ImageFlagBits::MaybeGpuDirty);
        front_in.render_target = image.usage.render_target;
        front_in.depth_target = image.usage.depth_target;
        front_in.storage = image.usage.storage;
        front_in.vo_surface = image.usage.vo_surface;
        front_in.scene_proxy = image.scene_proxy;
        front_refusal = FrontUpload::DecideImage(front_in);
    }
    const bool front_candidate = front_on && front_refusal == Refusal::None;
    if (!front_candidate) {
        scheduler.EndRendering();
    }

    std::optional<BbStats::Timer> part_timer{std::in_place, BbStats::t_refresh_obtain};
    BbSections::Scope obtain_scope{BbSections::RefreshObtain};
    std::pair<const Buffer*, u64> source;
    // bbport: the game's button icons, as the keys they are bound to (engine/key_prompts.h).
    std::vector<u8> keycaps;
    if (KeyPromptData(image, keycaps)) {
        auto& stream = buffer_cache.GetStreamBuffer();
        source = {&stream, stream.Copy(keycaps.data(), keycaps.size(), 256)};
    } else {
        source = buffer_cache.ObtainBufferForImage(image.info.guest_address, image.info.guest_size,
                                                   front_candidate ? &front_in.source : nullptr);
    }
    const auto [in_buffer, in_offset] = source;
    bool front = false;
    if (front_candidate) {
        if (front_in.source != FrontUpload::Source::Other) {
            front_in.region_gpu_modified = buffer_cache.IsRegionGpuModified(
                image.info.guest_address, image.info.guest_size);
            front_in.written_this_submission =
                runtime.WrittenThisSubmission(in_buffer, in_offset, image.info.guest_size);
            // By guest address too: the in-place arena and the guest chunk buffer map the same
            // memory, and the written ranges above are by buffer.
            front_in.guest_written_this_submission = buffer_cache.GuestWrittenInSubmission(
                image.info.guest_address, image.info.guest_size);
            if (Vulkan::Runtime::FrontVerify() && !front_in.written_this_submission &&
                runtime.IsBufferAccessed(in_buffer, in_offset, image.info.guest_size)) {
                std::printf("Front uploads verify: image %#llx: the barrier tracker has a write "
                            "to its source the submission's written ranges do not\n",
                            static_cast<unsigned long long>(image.info.guest_address));
            }
        }
        front_refusal = FrontUpload::Decide(front_in);
        front = front_refusal == Refusal::None;
        if (!front) {
            scheduler.EndRendering();
        }
    }
    if (front_on) {
        NoteFrontUpload(front_refusal);
    }
    obtain_scope.End();
    part_timer.emplace(BbStats::t_refresh_detile);
    BbSections::Scope detile_scope{BbSections::RefreshDetile};
    const auto [buffer, offset] = tile_manager.DetileImage(in_buffer, in_offset, WholeInfo(image),
                                                           image.info.skip_levels, front);
    detile_scope.End();
    part_timer.reset();
    for (auto& copy : image_copies) {
        copy.bufferOffset += offset;
    }

    BB_SECTION(RefreshUpload);
    if (front) {
        runtime.UploadImageFront(&image, buffer, image_copies);
    } else {
        runtime.UploadImage(&image, buffer, image_copies);
    }
}

void TextureCache::NoteFrontUpload(FrontUpload::Refusal refusal) {
    // Off never reaches here (FrontUploads() false: nothing is counted).
    ++front_counts[static_cast<size_t>(refusal)];
}

void TextureCache::LogFrontUploads() {
    // bbport BB_FRONT_UPLOADS: every 600 frames when the numbers changed (with BB_FRAME_STATS:
    // every 600 frames), totals since the start.
    if (!scheduler.FrontUploads()) {
        return;
    }
    const u32 frame = BbStats::frame_number.load(std::memory_order_relaxed);
    if (frame - front_log_frame < 600) {
        return;
    }
    front_log_frame = frame;
    if (front_counts == front_logged && !BbStats::enabled) {
        return;
    }
    front_logged = front_counts;
    using FrontUpload::Refusal;
    const auto count = [&](Refusal refusal) {
        return static_cast<unsigned long long>(front_counts[static_cast<size_t>(refusal)]);
    };
    std::printf("Front uploads: %llu taken; refused: state %llu, flags %llu, usage %llu, "
                "source %llu, GPU-written %llu (BB_FRONT_UPLOADS)\n",
                count(Refusal::None), count(Refusal::State), count(Refusal::Flags),
                count(Refusal::Usage), count(Refusal::Source), count(Refusal::GpuWritten));
}

vk::Sampler TextureCache::GetSampler(const AmdGpu::Sampler& sampler,
                                     AmdGpu::BorderColorBuffer border_color_base,
                                     const bool is_depth, float extra_lod_bias,
                                     size_t* lru_id) {
    // Compare and plain uses of one S# need separate samplers; so do extra LOD biases.
    const u64 hash = HashCombine(HashCombine(XXH3_64bits(&sampler, sizeof(sampler)), is_depth),
                                 u64(std::bit_cast<u32>(extra_lod_bias)));

    std::scoped_lock lock{samplers_mutex};
    const auto [it, new_sampler] = samplers.try_emplace(hash, instance, sampler, border_color_base,
                                                        is_depth, extra_lod_bias);
    if (new_sampler) {
        samplers.at(hash).lru_id = sampler_lru_cache.Insert(hash, gc_tick);
    } else {
        sampler_lru_cache.Touch(it->second.lru_id, gc_tick);
    }
    if (lru_id) {
        *lru_id = it->second.lru_id;
    }

    return it->second.Handle();
}

void TextureCache::RegisterImage(ImageId image_id) {
    BbStats::images_registered.fetch_add(1, std::memory_order_relaxed);
    Image& image = slot_images[image_id];
    ImageTrace(image, "registered");
    ASSERT_MSG(False(image.flags & ImageFlagBits::Registered),
               "Trying to register an already registered image");
    image.flags |= ImageFlagBits::Registered;
    WatchIfRemade(image);
    ++registry_generation;
    if (!gc_freed_at.empty()) {
        const auto it =
            gc_freed_at.find(image.info.guest_address ^ (u64(image.info.guest_size) << 40));
        if (it != gc_freed_at.end()) {
            const u32 now = BbStats::coarse_second.load(std::memory_order_relaxed);
            if (now - it->second <= 60) {
                BbStats::gc_remade.fetch_add(1, std::memory_order_relaxed);
                BbStats::gc_remade_bytes.fetch_add(image.info.guest_size,
                                                   std::memory_order_relaxed);
            }
            gc_freed_at.erase(it);
        }
    }
    total_used_memory += Common::AlignUp(image.info.guest_size, 1024);
    BbStats::live_image_bytes.fetch_add(Common::AlignUp(image.info.guest_size, 1024),
                                        std::memory_order_relaxed);
    BbStats::live_images.fetch_add(1, std::memory_order_relaxed);
    image.lru_id = lru_cache.Insert(image_id, gc_tick);
    image.lru_touched_tick = gc_tick;
    ForEachPage(image.info.guest_address, image.info.guest_size,
                [this, image_id](u64 page) { page_table[page].push_back(image_id); });
}

void TextureCache::UnregisterImage(ImageId image_id) {
    // visy 040fe8ff: no memoized lookup keeps the id of an image that leaves the registry.
    for (auto& entry : find_image_cache) {
        if (entry.image_id == image_id) {
            entry = {};
        }
    }
    Image& image = slot_images[image_id];
    ImageTrace(image, "unregistered");
    ASSERT_MSG(True(image.flags & ImageFlagBits::Registered),
               "Trying to unregister an already unregistered image");
    NoteOverwritesOf(image_id);
    image.flags &= ~ImageFlagBits::Registered;
    ++registry_generation;
    lru_cache.Free(image.lru_id);
    total_used_memory -= Common::AlignUp(image.info.guest_size, 1024);
    BbStats::live_image_bytes.fetch_sub(Common::AlignUp(image.info.guest_size, 1024),
                                        std::memory_order_relaxed);
    BbStats::live_images.fetch_sub(1, std::memory_order_relaxed);
    ForEachPage(image.info.guest_address, image.info.guest_size, [this, image_id](u64 page) {
        const auto page_it = page_table.find(page);
        if (page_it == nullptr) {
            UNREACHABLE_MSG("Unregistering unregistered page=0x{:x}", page << PageShift);
            return;
        }
        auto& image_ids = *page_it;
        const auto vector_it = std::ranges::find(image_ids, image_id);
        if (vector_it == image_ids.end()) {
            ASSERT_MSG(false, "Unregistering unregistered image in page=0x{:x}", page << PageShift);
            return;
        }
        image_ids.erase(vector_it);
    });
}

void TextureCache::WatchPages(VAddr addr, u64 size) {
    watched_pages.Add(addr, size, 1);
    tracker.UpdatePageWatchers<1>(addr, size);
}

void TextureCache::UnwatchPages(VAddr addr, u64 size) {
    tracker.UpdatePageWatchers<false>(addr, size);
    watched_pages.Add(addr, size, -1);
}

void TextureCache::TrackImage(ImageId image_id) {
    auto& image = slot_images[image_id];
    if (!(image.flags & ImageFlagBits::Registered)) {
        return;
    }
    const auto image_begin = image.info.guest_address;
    const auto image_end = image.info.guest_address + image.info.guest_size;
    if (image_begin == image.track_addr && image_end == image.track_addr_end) {
        return;
    }

    if (!image.IsTracked()) {
        // Re-track the whole image
        image.track_addr = image_begin;
        image.track_addr_end = image_end;
        WatchPages(image_begin, image.info.guest_size);
    } else {
        if (image_begin < image.track_addr) {
            TrackImageHead(image_id);
        }
        if (image.track_addr_end < image_end) {
            TrackImageTail(image_id);
        }
    }
    // bbport (visy 080567ecc): the edges are watched again; a guest write to them meanwhile means
    // the memory was reused.
    MarkDirtyIfEdgesModified(image);
    image.head_hash = 0;
    image.tail_hash = 0;
}

void TextureCache::TrackImageHead(ImageId image_id) {
    auto& image = slot_images[image_id];
    if (!(image.flags & ImageFlagBits::Registered)) {
        return;
    }
    const auto image_begin = image.info.guest_address;
    if (image_begin == image.track_addr) {
        return;
    }
    ASSERT(image.track_addr != 0 && image_begin < image.track_addr);
    const auto size = image.track_addr - image_begin;
    image.track_addr = image_begin;
    WatchPages(image_begin, size);
}

void TextureCache::TrackImageTail(ImageId image_id) {
    auto& image = slot_images[image_id];
    if (!(image.flags & ImageFlagBits::Registered)) {
        return;
    }
    const auto image_end = image.info.guest_address + image.info.guest_size;
    if (image_end == image.track_addr_end) {
        return;
    }
    ASSERT(image.track_addr_end != 0 && image.track_addr_end < image_end);
    const auto addr = image.track_addr_end;
    const auto size = image_end - image.track_addr_end;
    image.track_addr_end = image_end;
    WatchPages(addr, size);
}

void TextureCache::UntrackImage(ImageId image_id) {
    auto& image = slot_images[image_id];
    image.mip_hashes_current = false; // writes go unseen until it is tracked again
    if (!image.IsTracked()) {
        return;
    }
    const auto addr = image.track_addr;
    const auto size = image.track_addr_end - image.track_addr;
    image.track_addr = 0;
    image.track_addr_end = 0;
    if (size != 0) {
        UnwatchPages(addr, size);
    }
}

void TextureCache::UntrackImageHead(ImageId image_id) {
    auto& image = slot_images[image_id];
    image.mip_hashes_current = false;
    const auto image_begin = image.info.guest_address;
    if (!image.IsTracked() || image_begin < image.track_addr) {
        return;
    }
    const auto addr = tracker.GetNextPageAddr(image_begin);
    const auto size = addr - image_begin;
    if (GcVerify()) {
        image.head_hash = HashBackingMemory(image_begin, size);
    }
    image.track_addr = addr;
    if (image.track_addr == image.track_addr_end) {
        // This image spans only 2 pages and both are modified,
        // but the image itself was not directly affected.
        // Cehck its hash later.
        MarkAsMaybeDirty(image_id, image);
    }
    UnwatchPages(image_begin, size);
}

void TextureCache::UntrackImageTail(ImageId image_id) {
    auto& image = slot_images[image_id];
    image.mip_hashes_current = false;
    const auto image_end = image.info.guest_address + image.info.guest_size;
    if (!image.IsTracked() || image.track_addr_end < image_end) {
        return;
    }
    ASSERT(image.track_addr_end != 0);
    const auto addr = tracker.GetPageAddr(image_end);
    const auto size = image_end - addr;
    if (GcVerify()) {
        image.tail_hash = HashBackingMemory(addr, size);
    }
    image.track_addr_end = addr;
    if (image.track_addr == image.track_addr_end) {
        // This image spans only 2 pages and both are modified,
        // but the image itself was not directly affected.
        // Cehck its hash later.
        MarkAsMaybeDirty(image_id, image);
    }
    UnwatchPages(addr, size);
}

void TextureCache::MarkDirtyIfEdgesModified(Image& image) {
    const auto image_begin = image.info.guest_address;
    const auto image_end = image.info.guest_address + image.info.guest_size;
    if (image.head_hash != 0) {
        const auto head_end = tracker.GetNextPageAddr(image_begin);
        if (HashBackingMemory(image_begin, std::min(head_end, image_end) - image_begin) !=
            image.head_hash) {
            image.flags |= ImageFlagBits::CpuDirty;
            g_vfy.edge_dirty.fetch_add(1, std::memory_order_relaxed);
        }
    }
    if (image.tail_hash != 0) {
        const auto tail_begin = std::max<VAddr>(tracker.GetPageAddr(image_end), image_begin);
        if (HashBackingMemory(tail_begin, image_end - tail_begin) != image.tail_hash) {
            image.flags |= ImageFlagBits::CpuDirty;
            g_vfy.edge_dirty.fetch_add(1, std::memory_order_relaxed);
        }
    }
}

GcSuperseded::Target TextureCache::SupersededView(const Image& image) const {
    const ImageInfo& info = image.info;
    u64 texels = 0;
    for (u32 level = 0; level < info.resources.levels; ++level) {
        texels += u64{std::max(info.size.width >> level, 1u)} *
                  std::max(info.size.height >> level, 1u) * std::max(info.size.depth >> level, 1u);
    }
    // Of a block-compressed image nothing is known here: all padding (the GPU does not draw them).
    const u64 used =
        info.props.is_block ? 0 : texels * info.resources.layers * info.num_bits / 8;
    return {
        .memory = {info.guest_address, info.guest_address + info.guest_size},
        .padding = info.guest_size > used ? info.guest_size - used : 0,
        .written = image.tick_written,
        .last_used = std::max(image.tick_accessed_last, image.tick_written),
        .gpu_written = True(image.flags & ImageFlagBits::GpuModified),
        .depth = info.props.is_depth != 0,
        .multisampled = info.num_samples != 1,
        .tiled = info.props.is_tiled != 0,
        .guest_wrote = True(image.flags & (ImageFlagBits::CpuDirty | ImageFlagBits::MaybeCpuDirty)) ||
                       image.track_addr != info.guest_address ||
                       image.track_addr_end != info.guest_address + info.guest_size,
        // Not its scene proxies: they are the image's own and go with it (DeleteImage).
        .referenced = image.binding.is_bound || image.binding.is_target || image.usage.vo_surface,
    };
}

bool TextureCache::IsSuperseded(ImageId image_id) {
    const Image& image = slot_images[image_id];
    GcSuperseded::Target target = SupersededView(image);
    if (!GcSuperseded::Candidate(target)) {
        return false;
    }
    {
        std::unique_lock lk{download_images_mutex};
        target.referenced = download_images.contains(image_id);
    }
    const auto t0 = std::chrono::steady_clock::now();
    boost::container::small_vector<GcSuperseded::Overwrite, 32> writes(image.lost.begin(),
                                                                       image.lost.end());
    ForEachImageInRegion(image.info.guest_address, image.info.guest_size,
                         [&](ImageId other_id, Image& other) {
                             const auto view = SupersededView(other);
                             if (other_id != image_id &&
                                 GcSuperseded::Overwrites(view, target.last_used)) {
                                 writes.push_back({view.memory, view.written, view.padding});
                             }
                         });
    const bool superseded = GcSuperseded::Superseded(target, {writes.data(), writes.size()});
    const u64 ns = u64(std::chrono::duration_cast<std::chrono::nanoseconds>(
                           std::chrono::steady_clock::now() - t0)
                           .count());
    BbStats::gc_superseded_checks.fetch_add(1, std::memory_order_relaxed);
    BbStats::gc_superseded_ns.fetch_add(ns, std::memory_order_relaxed);
    if (ns > BbStats::gc_superseded_max_ns.load(std::memory_order_relaxed)) {
        BbStats::gc_superseded_max_ns.store(ns, std::memory_order_relaxed);
    }
    return superseded;
}

void TextureCache::NoteOverwritesOf(ImageId image_id) {
    const auto freed = SupersededView(slot_images[image_id]);
    if (!GcSuperseded::Overwrites(freed, 0)) {
        return;
    }
    ForEachImageInRegion(
        freed.memory.begin, freed.memory.end - freed.memory.begin, [&](ImageId id, Image& image) {
            const auto view = SupersededView(image);
            if (id == image_id || !view.gpu_written || view.depth ||
                !GcSuperseded::Overwrites(freed, view.last_used)) {
                return;
            }
            std::erase_if(image.lost, [&](const auto& o) { return o.written <= view.last_used; });
            // Past the cap nothing is noted: the image is only kept longer.
            if (image.lost.size() < 32) {
                image.lost.push_back({freed.memory, freed.written, freed.padding});
            }
        });
}

/// bbport: a hash of 64 samples across a range of guest memory: whether the guest wrote new data
/// there (cheap enough for each image freed, unlike a hash of its 8-16 MiB).
static u64 SampleGuest(VAddr address, u64 size) {
    std::array<u8, 64 * 64> samples{};
    const u64 step = std::max<u64>(size / 64, 64);
    auto* memory = Core::Memory::Instance();
    for (u64 i = 0; i < 64 && i * step + 64 <= size; ++i) {
        memory->ReadBacking(address + i * step, samples.data() + i * 64, 64);
    }
    return XXH3_64bits(samples.data(), samples.size());
}

void TextureCache::RememberSuperseded(const Image& image) {
    superseded_ring[superseded_next++ % superseded_ring.size()] = {
        .address = image.info.guest_address,
        .guest_hash = SampleGuest(image.info.guest_address, image.info.guest_size),
        .size = image.info.guest_size,
        .format = image.info.pixel_format,
    };
}

void TextureCache::WatchIfRemade(Image& image) {
    if (superseded_next == 0) {
        return;
    }
    for (auto& freed : superseded_ring) {
        if (freed.address != image.info.guest_address || freed.size != image.info.guest_size ||
            freed.format != image.info.pixel_format) {
            continue;
        }
        const bool new_data = freed.guest_hash != SampleGuest(freed.address, freed.size);
        freed = {};
        if (new_data) {
            NoteRemadeUse(image, GcSuperseded::FirstUse::GuestData);
        } else {
            image.remade_watch = 2;
        }
        return;
    }
}

void TextureCache::GarbageCollectImages() {
    // bbport (visy 90a18103 + a816985a, docs/TEXTURE_GC_BACKPORT.md): marks a fixed reserve under
    // the driver's budget, the usage less what a new image can reuse, least-recently-used
    // eviction a few images per frame, GPU-written images written back only past the budget
    // (GcPolicy). Before, the marks were a share of the budget (BB_GC_PRESSURE_PERCENT) and the
    // usage counted freed images and block holes: on 4-8 GB cards it stayed over the pressure
    // mark, every pass evicted tens of textures (uploaded again next frame) and wrote render
    // targets back with a GPU wait each.
    const auto t0 = std::chrono::steady_clock::now();
    SCOPE_EXIT {
        BbStats::gc_ns_total.fetch_add(u64(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                               std::chrono::steady_clock::now() - t0)
                                               .count()),
                                       std::memory_order_relaxed);
    };
    const u32 frame = BbStats::frame_number.load(std::memory_order_relaxed);
    gc_frame_ticks.Note(frame, gc_tick);
    // gc_tick (one per guest submission, hundreds a second) at each of the last 256 seconds, for
    // ages in seconds.
    const u64 second = u64(std::chrono::duration_cast<std::chrono::seconds>(
                               std::chrono::steady_clock::now().time_since_epoch())
                               .count());
    if (second != gc_second) {
        gc_second = second;
        BbStats::coarse_second.store(u32(second), std::memory_order_relaxed);
        gc_tick_at_second.Note(second, gc_tick);
    }
    // The usage once a frame (and every 64 submissions while no frame is shown): two driver
    // queries at each of the tens of submissions a frame cost more than they told. In between,
    // images registered and unregistered move it by their size.
    if (instance.CanReportMemoryUsage() &&
        (frame != gc_measured_frame || gc_tick - gc_measured_tick >= 64)) {
        gc_measured_frame = frame;
        gc_measured_tick = gc_tick;
        // BB_GC_BUDGET_MB=N: the marks from a fixed budget on any GPU (tests: the pressure of a
        // smaller card on a desktop one).
        static const u64 forced = [] {
            const char* env = std::getenv("BB_GC_BUDGET_MB");
            const u64 mib = env ? std::strtoull(env, nullptr, 10) : 0;
            if (mib != 0) {
                std::printf("Texture cache: collector budget %llu MiB (BB_GC_BUDGET_MB)\n",
                            (unsigned long long)mib);
            }
            return mib << 20;
        }();
        const u64 usage = instance.GetDeviceMemoryUsage();
        const u64 driver_budget = forced ? forced : instance.GetDeviceMemoryBudgetNow();
        const u64 local_mem = instance.GetDeviceLocalMemory();
        if (driver_budget != 0 || local_mem != 0) {
            // bbport: the driver's budget on every card, as the guest memory's VRAM level
            // (BufferCache::UpdateVramLevel). Cards up to 4 GB took the VRAM heap instead (4149
            // MiB on a GTX 1650, over what the driver gives with the desktop's share): textures
            // stayed while the game's data went in place, 1-3 FPS. On integrated GPUs the usage
            // covers system-memory heaps holding much more than images: the driver's budget only.
            gc_marks = GcPolicy::MarksFor(GcPolicy::BudgetFor(
                driver_budget, forced || instance.IsIntegrated() ? 0 : local_mem));
            // BB_GC_TRIGGER / BB_GC_PRESSURE / BB_GC_CRITICAL (percent of the budget): the
            // trigger, soft and hard marks fixed instead (tests).
            static const auto percent = [](const char* name) -> u64 {
                const char* env = std::getenv(name);
                return env && *env ? std::strtoull(env, nullptr, 10) : 0;
            };
            static const u64 trig_pct = percent("BB_GC_TRIGGER");
            static const u64 soft_pct = percent("BB_GC_PRESSURE");
            static const u64 hard_pct = percent("BB_GC_CRITICAL");
            if (trig_pct != 0) {
                gc_marks.trigger = gc_marks.budget / 100 * trig_pct;
            }
            if (soft_pct != 0) {
                gc_marks.soft = gc_marks.budget / 100 * soft_pct;
            }
            if (hard_pct != 0) {
                gc_marks.hard = gc_marks.budget / 100 * hard_pct;
            }
            trigger_gc_memory = gc_marks.trigger;
            pressure_gc_memory = gc_marks.soft;
            critical_gc_memory = gc_marks.hard;
        }
        total_used_memory = GcPolicy::EffectiveUsage(
            usage, instance.GetDeviceBlockSlack(),
            gc_pending_free_bytes.load(std::memory_order_relaxed));
        // bbport: the driver's own count too (GcPolicy::DriverTight): VMA block slack, which the
        // effective usage takes off, still counts against the budget. BB_GC_DRIVER_LEVEL=0: the
        // effective usage alone, as before.
        static const bool driver_level = [] {
            const char* env = std::getenv("BB_GC_DRIVER_LEVEL");
            return !(env && env[0] == '0');
        }();
        gc_driver_usage = usage;
        gc_driver_tight = driver_level && GcPolicy::DriverTight(gc_driver_tight, usage, gc_marks);
    } else if (!instance.CanReportMemoryUsage() && gc_marks.budget == 0) {
        // No usage from the driver: the image bytes against shadPS4's fixed marks.
        gc_marks.soft = pressure_gc_memory;
        gc_marks.hard = critical_gc_memory;
        gc_marks.budget = critical_gc_memory + critical_gc_memory / 16;
    }
    BbStats::gc_used_bytes.store(total_used_memory, std::memory_order_relaxed);
    BbStats::gc_trigger_bytes.store(gc_marks.trigger, std::memory_order_relaxed);
    if (BbToggle::Disabled(BbToggle::TextureCollector)) {
        return;
    }
    // bbport: at least the hard level while the driver's count is tight (GcPolicy::LevelOnDriver).
    const GcPolicy::Level driver_floor =
        GcPolicy::LevelOnDriver(GcPolicy::Level::None, gc_driver_tight);
    const GcPolicy::Level level =
        std::max(GcPolicy::LevelFor(total_used_memory, gc_marks), driver_floor);
    BbStats::gc_level.store(u32(level), std::memory_order_relaxed);
    // bbport: under the trigger mark the background rule (GcPolicy::BackgroundRule): textures
    // unused for BB_GC_BACKGROUND_SECONDS (default 120; 0: nothing goes there, as before) go a
    // couple per frame. Only images the GPU never wrote, never a write-back.
    static const u32 background_seconds = [] {
        const char* env = std::getenv("BB_GC_BACKGROUND_SECONDS");
        const u32 seconds = GcPolicy::BackgroundSeconds(
            env && *env ? std::strtoull(env, nullptr, 10) : GcPolicy::BackgroundIdleSeconds);
        if (seconds != 0) {
            std::printf("Texture cache: with room in video memory too, textures unused for %u s "
                        "are freed, %u a frame at most (BB_GC_BACKGROUND_SECONDS=0: only under "
                        "memory pressure)\n",
                        seconds, GcPolicy::BackgroundRule(seconds).images_per_frame);
        } else {
            std::printf("Texture cache: textures are freed only under memory pressure "
                        "(BB_GC_BACKGROUND_SECONDS=0)\n");
        }
        return seconds;
    }();
    const bool background = level == GcPolicy::Level::None;
    static const u32 idle_seconds = [] {
        const char* env = std::getenv("BB_GC_IDLE_SECONDS");
        return u32(std::clamp<u64>(env ? std::strtoull(env, nullptr, 10) : 20, 1, 63));
    }();
    static const u32 pressure_seconds = [] {
        const char* env = std::getenv("BB_GC_PRESSURE_IDLE_SECONDS");
        return u32(std::clamp<u64>(env ? std::strtoull(env, nullptr, 10) : 5, 1, 63));
    }();
    const GcPolicy::Rule rule =
        GcPolicy::RuleAt(level, idle_seconds, pressure_seconds, background_seconds);
    gc_quota.Begin(frame, gc_tick);
    if (!gc_quota.Left(rule)) {
        return;
    }
    // Unused for the rule's seconds (the tick at the start of that second; 0 while the game has
    // not run that long: nothing that old) and not used in its last frames, whichever is older.
    const u64 seconds_tick = rule.idle_seconds == 0
                                 ? gc_tick
                                 : gc_tick_at_second.TickSecondsAgo(second, rule.idle_seconds);
    const u64 below_tick =
        GcPolicy::BelowTick(seconds_tick, gc_frame_ticks.TickFramesAgo(rule.protect_frames));
    if (below_tick == 0) {
        return;
    }

    std::scoped_lock lock{mutex};
    // Lantern Engine: GPU-written tiled images are stored into guest memory (StoreTiledImage)
    // before they are freed. BB_IMAGE_WRITEBACK_GC=0: kept resident instead.
    static const bool store_tiled = [] {
        const char* env = std::getenv("BB_IMAGE_WRITEBACK_GC");
        return !(env && env[0] == '0');
    }();
    // bbport (GPU hang guard): the submission tick GcRecentFrames() frames ago; images accessed
    // at or after it are in use. 0: the guard is off. Until that many frames have passed, every
    // image counts as recent. The LRU alone misses them: the memo hits that bind most images do
    // not touch it.
    const u64 recent_frames = GcRecentFrames();
    const u64 recent_tick =
        recent_frames == 0
            ? 0
            : (gc_tick >= recent_frames
                   ? std::max<u64>(sched_tick_at_gc[(gc_tick - recent_frames) %
                                                    sched_tick_at_gc.size()],
                                   1)
                   : ~0ull);
    // bbport: the tick at the start of the second GcEvict's idle_long counts from (0: unknown yet).
    constexpr u32 StaleSeconds = 60;
    const u64 idle_long_tick = gc_tick_at_second.TickSecondsAgo(second, StaleSeconds);
    u32 visited = 0;
    u32 superseded_checks = 0;
    lru_cache.ForEachItemBelow(below_tick, [&](ImageId image_id) {
        // Images that cannot go now (bound, in use, GPU-written) are passed over but still count
        // here.
        if (!gc_quota.Left(rule) || ++visited > 512) {
            return true;
        }
        auto& image = slot_images[image_id];
        const auto keep = [&] {
            lru_cache.Touch(image.lru_id, gc_tick);
            BbStats::gc_kept_images.fetch_add(1, std::memory_order_relaxed);
            return false;
        };
        // Bound to the draw being recorded, a render/depth target of it, or a presented surface
        // (from Mrsuss60/bloodborne_pc_windows_port 89f05218 by Mrsuss60), or used in the last
        // frames or by GPU work not finished yet (GPU hang guard): never evicted.
        if (image.binding.is_bound || image.binding.is_target || image.usage.vo_surface) {
            return keep();
        }
        if (recent_tick != 0 && (image.tick_accessed_last >= recent_tick ||
                                 !scheduler.IsFree(image.tick_accessed_last))) {
            if (!background) {
                ++gc_recent_kept; // the pressure report's
            }
            return keep();
        }
        // bbport: the background rule frees only what the GPU never wrote (render and depth
        // targets, compute outputs stay), before anything below can touch the image's flags.
        // A render target of a layout the game has left goes at every level and is never written
        // back: its memory is other images' now. After 16 checks the pass ends, the next one (tens
        // a frame) goes on from here: passed over instead, the rest would wait for the rule's idle
        // time again.
        bool superseded = false;
        if (GcDropSuperseded() && idle_long_tick != 0 && image.lru_touched_tick < idle_long_tick &&
            True(image.flags & ImageFlagBits::GpuModified)) {
            if (superseded_checks++ == 16) {
                return true;
            }
            superseded = IsSuperseded(image_id);
        }
        if (background && !superseded &&
            !GcPolicy::BackgroundMayFree(True(image.flags & ImageFlagBits::GpuModified))) {
            return keep();
        }
        // bbport (visy 080567ecc): an edge write means the guest reused the memory since: nothing
        // of the GPU's to keep there.
        if (!superseded && GcVerify()) {
            MarkDirtyIfEdgesModified(image);
        }
        // bbport: GPU-written but not clean (the guest wrote into its memory): freeing it would
        // restore stale guest bytes over what only the GPU held (GcEvict::Decide).
        if (!superseded && GcKeepGpuWritten()) {
            const bool gpu_written = True(image.flags & ImageFlagBits::GpuModified);
            const GcEvict::Verdict verdict = GcEvict::Decide(
                {.gpu_modified = gpu_written,
                 .is_depth = image.info.props.is_depth,
                 .clean = image.SafeToDownload(),
                 .gpu_dirty = True(image.flags & ImageFlagBits::GpuDirty),
                 .cpu_dirty = True(image.flags & (ImageFlagBits::CpuDirty |
                                                  ImageFlagBits::MaybeCpuDirty)),
                 .idle_long = idle_long_tick != 0 && image.lru_touched_tick < idle_long_tick});
            if (verdict == GcEvict::Verdict::Keep) {
                ++gc_kept_dirty;
                return keep();
            }
            if (gpu_written && !image.info.props.is_depth && !image.SafeToDownload()) {
                ++gc_dropped_dirty;
            }
        }
        // Depth/stencil targets and shadow maps are GPU-only and never read back by the CPU: they
        // go without a write-back (from Mrsuss60/bloodborne_pc_windows_port PR #89 by ALuaNegra).
        if (!superseded && image.SafeToDownload() && !image.info.props.is_depth) {
            // GPU-written: their contents exist only here, and a write-back waits for the GPU
            // (the frame stalls). They stay until the usage is past the budget itself; then one a
            // frame is written back and goes.
            if (!rule.write_back || gc_quota.write_backs != 0) {
                ++gc_kept_gpu;
                return keep();
            }
            // bbport (visy 080567ecc, Mrsuss60 d81d63be, shadPS4 GC part 2): a write-back only of
            // what reads back as the guest's data (single sample, no stencil, compatible format)
            // and that the buffer cache did not write over since; else the image stays. If the
            // buffer's data over it is the newer, it goes without a write-back.
            // A tiled image waiting for its next store try stays (before the checks below, which
            // may flush the buffer cache).
            if (image.info.IsTiled() && (!store_tiled || gc_tick < image.store_retry_tick)) {
                ++gc_kept_gpu;
                return keep();
            }
            bool verified_drop = false;
            if (GcVerify()) {
                if (!image.CanBeDownloaded()) {
                    g_vfy.gated.fetch_add(1, std::memory_order_relaxed);
                    ++gc_kept_gpu;
                    return keep();
                }
                if (True(image.flags & ImageFlagBits::MaybeGpuDirty)) {
                    if (image.gpu_hash == 0) {
                        // Written over by a buffer too big to hash: cannot tell whose data is
                        // newer.
                        g_vfy.unverifiable.fetch_add(1, std::memory_order_relaxed);
                        ++gc_kept_gpu;
                        return keep();
                    }
                    // The buffer cache's GPU-written bytes over the image go to guest memory
                    // first; if they changed it, the image's contents are older than the buffer's.
                    buffer_cache.ReadMemory(image.info.guest_address, image.info.guest_size, false,
                                            true);
                    verified_drop = HashBackingMemory(image.info.guest_address,
                                                      image.info.guest_size) != image.gpu_hash;
                    g_vfy.overlap_checked.fetch_add(1, std::memory_order_relaxed);
                    if (verified_drop) {
                        g_vfy.overlap_freed.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            }
            if (verified_drop) {
                // Nothing to write back: freed below.
            } else if (image.info.IsTiled()) {
                // Freed only once its contents are in guest memory, tiled (StoreTiledImage). One
                // that could not be stored waits 60 ticks before the next try, twice as long
                // after each further failure (up to 1920).
                if (!store_tiled || gc_tick < image.store_retry_tick) {
                    ++gc_kept_gpu;
                    return keep();
                }
                ++gc_quota.write_backs;
                if (GcVerify()) {
                    // The GPU-written bytes of the pages the image shares with others.
                    g_vfy.edge_flushes.fetch_add(buffer_cache.ReadEdgeImagePages(image),
                                                 std::memory_order_relaxed);
                }
                if (!StoreTiledImage(image_id)) {
                    image.store_retry_tick =
                        gc_tick + (u64{60} << std::min<u8>(image.store_failures, 5));
                    image.store_failures = static_cast<u8>(std::min(image.store_failures + 1, 255));
                    ++gc_kept_gpu;
                    return keep();
                }
                image.store_failures = 0;
                ++gc_tiled_written;
            } else {
                if (GcVerify()) {
                    // The GPU-written bytes of the pages the image shares with others.
                    g_vfy.edge_flushes.fetch_add(buffer_cache.ReadEdgeImagePages(image),
                                                 std::memory_order_relaxed);
                }
                // Synchronously, while the image still protects its pages. A deferred write-back
                // landed after FreeImage had unprotected them, over whatever the game had
                // meanwhile stored there (e.g. its heap after unloading an area).
                DownloadImageMemory(image_id, true);
                ++gc_quota.write_backs;
                ++gc_downloads;
            }
            if (!verified_drop) {
                if (GcVerify()) {
                    // The image's data is the newest in the range now: older buffer-cache copies
                    // of it must not be read back over it later.
                    g_vfy.verified_write_backs.fetch_add(1, std::memory_order_relaxed);
                    buffer_cache.UnmarkRegionAsGpuModified(image.info.guest_address,
                                                           image.info.guest_size);
                }
                BbStats::gc_write_backs_total.fetch_add(1, std::memory_order_relaxed);
            }
        }
        const u64 bytes = image.backing ? image.GetHostImageSize() : 0;
        gc_quota.Take(bytes);
        if (superseded) {
            RememberSuperseded(image);
            // The metadata records stay (DeleteImage takes them out): a newer target may use the
            // same surface, and a clear of it by the game would be missed.
            image.info.meta_info = {};
            BbStats::gc_superseded_freed.fetch_add(1, std::memory_order_relaxed);
            BbStats::gc_superseded_freed_bytes.fetch_add(bytes, std::memory_order_relaxed);
        }
        if (background) {
            // Not the pressure report's: the per-minute "GPU memory:" line's.
            BbStats::gc_background_freed.fetch_add(1, std::memory_order_relaxed);
            BbStats::gc_background_freed_bytes.fetch_add(bytes, std::memory_order_relaxed);
        } else {
            ++gc_evictions;
            gc_freed_bytes += bytes;
        }
        BbStats::gc_freed_images.fetch_add(1, std::memory_order_relaxed);
        BbStats::gc_freed_total.fetch_add(1, std::memory_order_relaxed);
        BbStats::gc_freed_bytes_total.fetch_add(bytes, std::memory_order_relaxed);
        if (gc_freed_at.size() >= 8192) {
            std::erase_if(gc_freed_at, [&](const auto& e) { return second - e.second > 60; });
        }
        gc_freed_at[image.info.guest_address ^ (u64(image.info.guest_size) << 40)] = u32(second);
        FreeImage(image_id);
        // Below the mark this rule started at: the rest waits for the next pass and its rule.
        // bbport: while the driver's count is tight, the quota ends the pass instead (the raw
        // count is measured once a frame).
        return level >= GcPolicy::Level::Soft &&
               std::max(GcPolicy::LevelFor(total_used_memory, gc_marks), driver_floor) < level;
    });
    // bbport: evictions under memory pressure, at most every 5 s (BB_FRAME_STATS or not).
    if (level >= GcPolicy::Level::Soft || gc_downloads != 0 || gc_tiled_written != 0) {
        const auto now = std::chrono::steady_clock::now();
        if (now - gc_report_time >= std::chrono::seconds(5)) {
            std::printf("Texture cache: memory pressure, %llu of %llu MiB budget (driver %llu%s; "
                        "gradual from %llu, hard %llu): %llu images evicted (%llu MiB), %llu "
                        "written back, %llu tiled written back, %llu GPU-written kept, %llu in use "
                        "kept since the last report; GPU-written with guest writes: %llu kept, "
                        "%llu freed after 60 s idle\n",
                        (unsigned long long)(total_used_memory >> 20),
                        (unsigned long long)(gc_marks.budget >> 20),
                        (unsigned long long)(gc_driver_usage >> 20),
                        gc_driver_tight ? ", tight" : "",
                        (unsigned long long)(gc_marks.soft >> 20),
                        (unsigned long long)(gc_marks.hard >> 20),
                        (unsigned long long)gc_evictions,
                        (unsigned long long)(gc_freed_bytes >> 20),
                        (unsigned long long)gc_downloads, (unsigned long long)gc_tiled_written,
                        (unsigned long long)gc_kept_gpu, (unsigned long long)gc_recent_kept,
                        (unsigned long long)gc_kept_dirty, (unsigned long long)gc_dropped_dirty);
            if (GcVerify()) {
                std::printf("Texture cache: verify (BB_GC_VERIFY) totals: %llu marked "
                            "maybe-GPU-dirty, %llu write-backs refused (not downloadable), %llu "
                            "kept (no hash), %llu buffer-overlap checks (%llu freed without "
                            "write-back), %llu verified write-backs (%llu edge-page flushes), %llu "
                            "edge-page rewrites seen\n",
                            (unsigned long long)g_vfy.marked.load(),
                            (unsigned long long)g_vfy.gated.load(),
                            (unsigned long long)g_vfy.unverifiable.load(),
                            (unsigned long long)g_vfy.overlap_checked.load(),
                            (unsigned long long)g_vfy.overlap_freed.load(),
                            (unsigned long long)g_vfy.verified_write_backs.load(),
                            (unsigned long long)g_vfy.edge_flushes.load(),
                            (unsigned long long)g_vfy.edge_dirty.load());
            }
            gc_report_time = now;
            gc_evictions = gc_downloads = gc_tiled_written = gc_kept_gpu = gc_recent_kept =
                gc_freed_bytes = gc_kept_dirty = gc_dropped_dirty = 0;
        }
    }
}

void TextureCache::GarbageCollectSamplers() {
    total_used_samplers = samplers.size();
    if (total_used_samplers < trigger_gc_samplers) {
        return;
    }
    std::scoped_lock lock{samplers_mutex};
    bool pressured = false;
    bool aggresive = false;
    u64 ticks_to_destroy = 0;
    size_t num_deletions = 0;

    const auto configure = [&](bool allow_aggressive) {
        pressured = total_used_samplers >= pressure_gc_samplers;
        aggresive = allow_aggressive && total_used_samplers >= critical_gc_samplers;
        ticks_to_destroy = aggresive ? 160 : pressured ? 80 : 16;
        ticks_to_destroy = std::min(ticks_to_destroy, gc_tick);
        num_deletions = aggresive ? 40 : pressured ? 20 : 10;
    };
    const auto clean_up = [&](u64 hash) {
        if (num_deletions == 0) {
            return true;
        }
        --num_deletions;
        const size_t lru_id = samplers.at(hash).lru_id;
        samplers.erase(hash);
        sampler_lru_cache.Free(lru_id);
        ++sampler_generation; // remembered handles may be gone (SamplerGeneration)
        return false;
    };

    // Try to remove anything old enough and not high priority.
    configure(false);
    sampler_lru_cache.ForEachItemBelow(gc_tick - ticks_to_destroy, clean_up);

    if (total_used_samplers >= critical_gc_samplers) {
        // If we are still over the critical limit, run an aggressive GC
        configure(true);
        sampler_lru_cache.ForEachItemBelow(gc_tick - ticks_to_destroy, clean_up);
    }
}

void TextureCache::RunGarbageCollector() {
    SCOPE_EXIT {
        ++gc_tick;
    };
    LogFrontUploads(); // bbport BB_FRONT_UPLOADS
    // bbport (GPU hang guard): this frame's submission tick (GcRecentFrames), and the images
    // deleted long enough ago (ImageFreeDelayFrames).
    sched_tick_at_gc[gc_tick % sched_tick_at_gc.size()] = scheduler.CurrentTick();
    FlushImageGraveyard();

    GarbageCollectImages();
    GarbageCollectSamplers();
}

void TextureCache::TouchImage(Image& image) {
    // bbport (visy 080567ecc): in use again: its contents are what the game sees.
    // bbport: GetImage calls this without `mutex` while a fault thread may set CpuDirty under it
    // (InvalidateMemory): a plain read-modify-write here could drop that bit (stale texture).
    // Atomic, and only when the bit is set. A locked |= racing it can at worst bring
    // MaybeGpuDirty back, which only costs one more hash check.
    auto* const flag_word = reinterpret_cast<u32*>(&image.flags);
    if (__atomic_load_n(flag_word, __ATOMIC_RELAXED) & ImageFlagBits::MaybeGpuDirty) {
        __atomic_fetch_and(flag_word, ~u32(ImageFlagBits::MaybeGpuDirty), __ATOMIC_RELAXED);
    }
    image.gpu_hash = 0;
    if (image.lru_touched_tick == gc_tick) {
        return;
    }
    image.lru_touched_tick = gc_tick;
    lru_cache.Touch(image.lru_id, gc_tick);
}

void TextureCache::DeleteImage(ImageId image_id) {
    Image& image = slot_images[image_id];
    ASSERT_MSG(!image.IsTracked(), "Image was not untracked");
    ASSERT_MSG(False(image.flags & ImageFlagBits::Registered), "Image was not unregistered");

    // Remove any registered meta areas.
    const auto& meta_info = image.info.meta_info;
    if (meta_info.cmask_addr) {
        surface_metas.erase(meta_info.cmask_addr);
    }
    if (meta_info.fmask_addr) {
        surface_metas.erase(meta_info.fmask_addr);
    }
    if (meta_info.htile_addr) {
        surface_metas.erase(meta_info.htile_addr);
    }

    {
        std::unique_lock lk{download_images_mutex};
        if (download_images.contains(image_id)) {
            download_images.erase(image_id);
        }
    }
    // bbport (Lantern 0.9.39 beta 31): its reduced-size proxies are released too (they stayed in
    // VRAM until a resolution change: a leak on long sessions, worst on <= 8 GB cards).
    if (image.scene_proxy && runtime.scene_targets) {
        runtime.scene_targets->Forget(image.image_uid);
    }

    // bbport (visy 90a18103): its memory counts as free for the collector until it is destroyed
    // (ReclaimImage's deferred erase), so freed images do not keep the usage over a mark.
    gc_pending_free_bytes.fetch_add(BackingBytes(image), std::memory_order_relaxed);

    // bbport (GPU hang guard): kept for ImageFreeDelayFrames() frames first (FlushImageGraveyard).
    if (ImageFreeDelayFrames() != 0) {
        std::scoped_lock lk{graveyard_mutex};
        image_graveyard.push_back({gc_tick, image_id});
        return;
    }
    ReclaimImage(image_id);
}

void TextureCache::ReclaimImage(ImageId image_id) {
    // Reclaim image and any image views it references.
    scheduler.DeferOperation([this, image_id] {
        Image& image = slot_images[image_id];
        gc_pending_free_bytes.fetch_sub(BackingBytes(image), std::memory_order_relaxed);
        for (auto& backing : image.backing_images) {
            for (const ImageViewId image_view_id : backing.image_view_ids) {
                slot_image_views.erase(image_view_id);
            }
        }
        slot_images.erase(image_id);
    });
}

void TextureCache::FlushImageGraveyard() {
    const u64 delay = ImageFreeDelayFrames();
    std::scoped_lock lk{graveyard_mutex};
    while (!image_graveyard.empty() && image_graveyard.front().gc_tick + delay <= gc_tick) {
        // Deferred again: freed once the GPU has finished everything recorded until now.
        ReclaimImage(image_graveyard.front().image_id);
        image_graveyard.pop_front();
    }
}

} // namespace VideoCore
