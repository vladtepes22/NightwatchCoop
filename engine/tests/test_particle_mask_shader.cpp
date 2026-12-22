// SPDX-License-Identifier: GPL-2.0-or-later
// The particle mask on a real device: taa.comp over a still background, then particle_mask.comp and the
// give-back (fsr4_reactive.comp), as TemporalUpscaler records them. A flake TAA all but removes comes back in
// the picture; a haze, a fog cut off by a silhouette and faint noise are left as TAA made them.
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <functional>
#include <vector>
#include "video_core/host_shaders/fsr4_reactive_comp.h"
#include "video_core/host_shaders/particle_mask_comp.h"
#include "video_core/host_shaders/taa_comp.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/image.h"
#include <vk_mem_alloc.h>

namespace {
constexpr u32 W = 40, H = 24, N = W * H;
constexpr float Background = 0.1f;
enum Img { Before, Scene, Depth, Motion, History, Output, NextHistory, Diagnostic, MaskImg, Count };
using Picture = std::vector<std::array<float, 4>>;

int failures = 0;
void Check(bool ok, const char* what, float value) {
    std::printf("%s: %s (%.4f)\n", ok ? "PASS" : "FAIL", what, value);
    failures += !ok;
}
} // namespace

int main() {
    using namespace Vulkan;
    Instance instance(-1, false);
    static vk::detail::DynamicLoader loader;
    vk::detail::DispatchLoaderDynamic d;
    d.init(loader.getProcAddress<PFN_vkGetInstanceProcAddr>("vkGetInstanceProcAddr"));
    d.init(instance.GetInstance());
    d.init(instance.GetDevice());
    const auto device = instance.GetDevice();
    Scheduler scheduler(instance);

    const auto format = [](u32 i) {
        return i == Before || i == Scene || i == Output || i == Diagnostic ? vk::Format::eR16G16B16A16Sfloat
               : i == MaskImg                                             ? vk::Format::eR8Unorm
                                                                          : vk::Format::eR32G32B32A32Sfloat;
    };
    std::array<VideoCore::UniqueImage, Count> images;
    std::array<vk::UniqueImageView, Count> views;
    // The game's targets can be larger than the scene in them.
    const auto extent = [](u32 i) { return i == Scene ? vk::Extent3D{W + 8, H + 8, 1} : vk::Extent3D{W, H, 1}; };
    for (u32 i = 0; i < Count; ++i) {
        images[i] = VideoCore::UniqueImage(device, instance.GetAllocator());
        images[i].Create({.imageType = vk::ImageType::e2D, .format = format(i), .extent = extent(i),
                          .mipLevels = 1, .arrayLayers = 1, .samples = vk::SampleCountFlagBits::e1,
                          .tiling = vk::ImageTiling::eOptimal,
                          .usage = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled |
                                   vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst});
        views[i] = device.createImageViewUnique({.image = vk::Image(images[i]), .viewType = vk::ImageViewType::e2D,
                                                 .format = format(i),
                                                 .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1}},
                                                nullptr, d).value;
    }
    const auto sampler = [&](vk::Filter filter) {
        return device.createSamplerUnique({.magFilter = filter, .minFilter = filter,
                                           .mipmapMode = vk::SamplerMipmapMode::eNearest,
                                           .addressModeU = vk::SamplerAddressMode::eClampToEdge,
                                           .addressModeV = vk::SamplerAddressMode::eClampToEdge,
                                           .addressModeW = vk::SamplerAddressMode::eClampToEdge}, nullptr, d).value;
    };
    const auto nearest = sampler(vk::Filter::eNearest), linear = sampler(vk::Filter::eLinear);

    struct Pass {
        vk::UniqueDescriptorSetLayout set;
        vk::UniquePipelineLayout layout;
        vk::UniquePipeline pipeline;
        std::vector<u32> bound;
        u32 sampled, push;
        vk::Sampler sampler;
    };
    const auto make_pass = [&](const u32* code, size_t bytes, std::vector<u32> bound, u32 sampled, u32 push_bytes,
                               vk::Sampler with) {
        Pass pass{.bound = std::move(bound), .sampled = sampled, .push = push_bytes, .sampler = with};
        std::vector<vk::DescriptorSetLayoutBinding> bindings;
        for (u32 i = 0; i < pass.bound.size(); ++i)
            bindings.push_back({.binding = i,
                                .descriptorType = i < sampled ? vk::DescriptorType::eCombinedImageSampler
                                                              : vk::DescriptorType::eStorageImage,
                                .descriptorCount = 1, .stageFlags = vk::ShaderStageFlagBits::eCompute});
        pass.set = device.createDescriptorSetLayoutUnique(
            {.flags = vk::DescriptorSetLayoutCreateFlagBits::ePushDescriptorKHR,
             .bindingCount = u32(bindings.size()), .pBindings = bindings.data()}, nullptr, d).value;
        const vk::PushConstantRange push{vk::ShaderStageFlagBits::eCompute, 0, push_bytes};
        pass.layout = device.createPipelineLayoutUnique({.setLayoutCount = 1, .pSetLayouts = &*pass.set,
                                                         .pushConstantRangeCount = 1, .pPushConstantRanges = &push},
                                                        nullptr, d).value;
        const auto module = device.createShaderModuleUnique({.codeSize = bytes, .pCode = code}, nullptr, d).value;
        pass.pipeline = device.createComputePipelineUnique(
            {}, {.stage = {.stage = vk::ShaderStageFlagBits::eCompute, .module = *module, .pName = "main"},
                 .layout = *pass.layout}, nullptr, d).value;
        return pass;
    };
    const Pass taa = make_pass(TAA_COMP, sizeof(TAA_COMP),
                               {Scene, Depth, Motion, History, Output, NextHistory, Diagnostic}, 4, 64, *nearest);
    const Pass mask = make_pass(PARTICLE_MASK_COMP, sizeof(PARTICLE_MASK_COMP), {Before, Scene, MaskImg}, 0, 12, {});
    const Pass give = make_pass(FSR4_REACTIVE_COMP, sizeof(FSR4_REACTIVE_COMP), {Scene, MaskImg, Output}, 2, 24,
                                *linear);

    VkBuffer staging{};
    VmaAllocation allocation{};
    VmaAllocationInfo ai{};
    const VkBufferCreateInfo bi{.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 1u << 20,
                                .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    const VmaAllocationCreateInfo ac{.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT |
                                              VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT,
                                     .usage = VMA_MEMORY_USAGE_AUTO,
                                     .requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT};
    assert(vmaCreateBuffer(instance.GetAllocator(), &bi, &ac, &staging, &allocation, &ai) == VK_SUCCESS);
    const auto to_half = [](float v) -> u16 {
        if (v <= 0.f) return 0;
        int e;
        const float m = std::frexp(v, &e); // 0.5..1
        assert(e > -13 && e < 17);
        const u32 bits = (u32(e + 14) << 10) + u32(std::lround((m * 2.f - 1.f) * 1024.f));
        return u16(bits);
    };
    const auto from_half = [](u16 v) {
        const int e = (v >> 10) & 31;
        const float m = float(v & 1023);
        return e == 0 ? std::ldexp(m, -24) : std::ldexp(1.f + m / 1024.f, e - 15);
    };
    const auto all = vk::PipelineStageFlagBits2::eAllCommands;
    const auto rw = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite;

    struct Result {
        std::array<float, N> picture, history, mask;
        float at(u32 x, u32 y) const { return picture[y * W + x]; }
    };
    // `before` and `scene`: grey light at a pixel. The history is the scene before the particles, converged.
    using Light = std::function<float(int, int)>;
    const auto frame = [&](const Light& before, const Light& scene, bool with_mask) {
        auto* floats = static_cast<float*>(ai.pMappedData);
        const u32 half_offset = 5 * N * 16; // after the 32-bit images
        auto* halves = reinterpret_cast<u16*>(static_cast<char*>(ai.pMappedData) + half_offset);
        for (u32 y = 0; y < H; ++y)
            for (u32 x = 0; x < W; ++x) {
                const u32 p = y * W + x;
                for (u32 c = 0; c < 4; ++c) {
                    floats[0 * N * 4 + p * 4 + c] = 0.5f;                                       // depth
                    floats[1 * N * 4 + p * 4 + c] = 0.f;                                        // motion
                    floats[2 * N * 4 + p * 4 + c] = c == 3 ? 0.5f : before(int(x), int(y));     // history
                    halves[p * 4 + c] = to_half(c == 3 ? 1.f : before(int(x), int(y)));
                }
            }
        for (u32 y = 0; y < H + 8; ++y)
            for (u32 x = 0; x < W + 8; ++x)
                for (u32 c = 0; c < 4; ++c) // outside the scene: bright, so a wrong lookup shows
                    halves[N * 4 + (y * (W + 8) + x) * 4 + c] =
                        to_half(c == 3 ? 1.f : x < W && y < H ? scene(int(x), int(y)) : 50.f);
        const auto cmd = scheduler.CommandBuffer();
        std::array<vk::ImageMemoryBarrier2, Count> transitions{};
        for (u32 i = 0; i < Count; ++i)
            transitions[i] = {.srcStageMask = all, .srcAccessMask = rw, .dstStageMask = all, .dstAccessMask = rw,
                              .oldLayout = vk::ImageLayout::eUndefined, .newLayout = vk::ImageLayout::eGeneral,
                              .image = vk::Image(images[i]),
                              .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1}};
        cmd.pipelineBarrier2({.imageMemoryBarrierCount = Count, .pImageMemoryBarriers = transitions.data()}, d);
        const auto barrier = [&] {
            const vk::MemoryBarrier2 b{.srcStageMask = all, .srcAccessMask = rw, .dstStageMask = all,
                                       .dstAccessMask = rw};
            cmd.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &b}, d);
        };
        const auto upload = [&](u32 image, u32 offset) {
            const vk::BufferImageCopy region{.bufferOffset = offset,
                                             .imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
                                             .imageExtent = extent(image)};
            cmd.copyBufferToImage(staging, vk::Image(images[image]), vk::ImageLayout::eGeneral, region, d);
        };
        upload(Depth, 0);
        upload(Motion, N * 16);
        upload(History, 2 * N * 16);
        upload(Before, half_offset);
        upload(Scene, half_offset + N * 8);
        barrier();
        const auto run = [&](const Pass& pass, const void* push) {
            std::vector<vk::DescriptorImageInfo> infos(pass.bound.size());
            std::vector<vk::WriteDescriptorSet> writes(pass.bound.size());
            for (u32 i = 0; i < pass.bound.size(); ++i) {
                infos[i] = {.sampler = i < pass.sampled ? pass.sampler : vk::Sampler{},
                            .imageView = *views[pass.bound[i]], .imageLayout = vk::ImageLayout::eGeneral};
                writes[i] = {.dstBinding = i, .descriptorCount = 1,
                             .descriptorType = i < pass.sampled ? vk::DescriptorType::eCombinedImageSampler
                                                                : vk::DescriptorType::eStorageImage,
                             .pImageInfo = &infos[i]};
            }
            cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *pass.pipeline, d);
            cmd.pushDescriptorSetKHR(vk::PipelineBindPoint::eCompute, *pass.layout, 0, writes, d);
            cmd.pushConstants(*pass.layout, vk::ShaderStageFlagBits::eCompute, 0, pass.push, push, d);
            cmd.dispatch((W + 7) / 8, (H + 7) / 8, 1, d);
            barrier();
        };
        const struct {
            float x = 0, y = 0;
            u32 reset = 0, pad = 0;
            std::array<float, 4> proj{1, 1, 1, -0.05f}, prev_proj{1, 1, 1, -0.05f}, previous_z{0, 0, 1, 0};
        } taa_push;
        run(taa, &taa_push);
        if (with_mask) {
            const std::array<float, 3> mask_push{2.0f, 1.0f, 0.05f}; // as RecordReactive under TAA
            run(mask, mask_push.data());
            const std::array<float, 6> give_push{float(W), float(H), 0, 0, 1, 1};
            run(give, give_push.data());
        }
        const auto download = [&](u32 image, u32 offset) {
            const vk::BufferImageCopy region{.bufferOffset = offset,
                                             .imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
                                             .imageExtent = {W, H, 1}};
            cmd.copyImageToBuffer(vk::Image(images[image]), vk::ImageLayout::eGeneral, staging, region, d);
        };
        static_assert(5 * N * 16 + N * 8 + (W + 8) * (H + 8) * 8 <= (1u << 20));
        download(NextHistory, 0);
        download(Output, N * 16);
        if (with_mask) download(MaskImg, N * 24);
        barrier();
        scheduler.Finish();
        Result r{};
        const auto* bytes = static_cast<const u8*>(ai.pMappedData);
        for (u32 p = 0; p < N; ++p) {
            r.history[p] = reinterpret_cast<const float*>(bytes)[p * 4];
            r.picture[p] = from_half(reinterpret_cast<const u16*>(bytes + N * 16)[p * 4]);
            r.mask[p] = with_mask ? float(bytes[N * 24 + p]) / 255.f : 0.f;
        }
        return r;
    };
    const auto highest = [](const std::array<float, N>& a) {
        float m = 0;
        for (const float v : a) m = std::max(m, v);
        return m;
    };
    const auto furthest = [](const std::array<float, N>& a, const std::array<float, N>& b) {
        float m = 0;
        for (u32 p = 0; p < N; ++p) m = std::max(m, std::abs(a[p] - b[p]));
        return m;
    };
    const Light still = [](int, int) { return Background; };

    {
        const Light flake = [](int x, int y) { return x == 20 && y == 12 ? 1.0f : Background; };
        const auto off = frame(still, flake, false), on = frame(still, flake, true);
        Check(std::abs(off.at(20, 12) - (Background + 0.02f * 0.9f)) < 0.002f, "TAA keeps 2 % of a new flake",
              off.at(20, 12));
        Check(on.at(20, 12) > 0.99f, "the flake is back in the picture", on.at(20, 12));
        Check(furthest(off.history, on.history) == 0.f, "never in the history", furthest(off.history, on.history));
        Check(on.at(21, 12) == off.at(21, 12), "the pixel beside it is TAA's", on.at(21, 12));
    }
    {
        // Three pixels wide, softer at the rim: all of it counts.
        const Light soft = [](int x, int y) {
            const int r = std::max(std::abs(x - 20), std::abs(y - 12));
            return r == 0 ? 0.8f : r == 1 ? 0.4f : Background;
        };
        const auto on = frame(still, soft, true);
        Check(on.at(20, 12) > 0.79f, "a 3x3 flake, its middle", on.at(20, 12));
        Check(on.at(21, 13) > 0.39f, "a 3x3 flake, its corner", on.at(21, 13));
    }
    {
        const Light spark = [](int x, int y) { return y == 12 && x >= 10 && x < 30 ? 1.0f : Background; };
        const auto on = frame(still, spark, true);
        Check(on.at(20, 12) > 0.99f, "a spark's long streak", on.at(20, 12));
    }
    {
        const Light haze = [](int x, int y) { return Background + 0.2f + 0.004f * float(x) + 0.002f * float(y); };
        const auto off = frame(still, haze, false), on = frame(still, haze, true);
        Check(highest(on.mask) == 0.f, "a haze is not in the mask", highest(on.mask));
        Check(furthest(off.picture, on.picture) == 0.f, "a haze is TAA's", furthest(off.picture, on.picture));
    }
    {
        // Fog behind a wall and a roof line: its light stops at their edges.
        const Light wall = [](int x, int) { return x < 15 ? Background + 0.3f : Background; };
        const Light roof = [](int x, int y) { return y < 4 + x / 2 ? Background + 0.3f : Background; };
        for (const auto& [shape, name] : {std::pair{&wall, "a fog's straight edge"},
                                          std::pair{&roof, "a fog's slanted edge"}}) {
            const auto on = frame(still, *shape, true);
            Check(highest(on.mask) == 0.f, name, highest(on.mask));
        }
    }
    {
        const Light noise = [](int x, int y) { return Background + 0.2f + 0.003f * float((x * 7 + y * 13) % 3); };
        const auto on = frame(still, noise, true);
        Check(highest(on.mask) == 0.f, "a fog's faint noise", highest(on.mask));
    }
    {
        // A flake in front of a haze still comes back.
        const Light both = [](int x, int y) { return x == 20 && y == 12 ? 1.2f : Background + 0.2f; };
        const auto on = frame(still, both, true);
        Check(on.at(20, 12) > 1.15f, "a flake inside a haze", on.at(20, 12));
    }
    {
        // Darker than the background: left alone.
        const Light soot = [](int x, int y) { return x == 20 && y == 12 ? 0.02f : Background; };
        const auto off = frame(still, soot, false), on = frame(still, soot, true);
        Check(furthest(off.picture, on.picture) == 0.f, "a dark fleck is TAA's",
              furthest(off.picture, on.picture));
    }
    vmaDestroyBuffer(instance.GetAllocator(), staging, allocation);
    std::fflush(stdout);
    return failures != 0;
}
