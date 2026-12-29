// SPDX-License-Identifier: GPL-3.0-or-later
// Probe for the arena's sparse binds (BufferCache::SubmitPendingArenaBinds): what a vkQueueBindSparse
// between two submissions costs the GPU, on every GPU of the PC. Two submissions of a few milliseconds
// each go out back to back, the bind between them; timestamps give the time the GPU stood still. The
// bound block is one the first submission does not touch; the second one reads it, and the bytes
// are checked. No window.
//   none            no bind
//   wait-last       the bind waits for the first submission (what the engine does today)
//   wait-done       the bind waits for a submission that is long finished, on the graphics queue
//   no-wait         the bind waits for nothing, on the graphics queue
//   other-*         the same two on a queue of another family with VK_QUEUE_SPARSE_BINDING_BIT
// Build (CLANG64): clang++ -O2 -std=c++20 sparse_bind_probe.cpp -o bb-sparse-bind-probe.exe -lvulkan-1
#include <vulkan/vulkan.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#define CHECK(x)                                                                                   \
    do {                                                                                           \
        const VkResult r_ = (x);                                                                   \
        if (r_ != VK_SUCCESS) {                                                                    \
            std::printf("FAIL line %d: %s -> %d\n", __LINE__, #x, r_);                             \
            std::exit(1);                                                                          \
        }                                                                                          \
    } while (0)

static constexpr VkDeviceSize Block = 64 << 10, Arena = 1024 * Block, Load = 64 << 20;
static constexpr int Rounds = 60;

static double Median(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

static void Run(VkPhysicalDevice gpu) {
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpu, &props);
    uint32_t n = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, nullptr);
    std::vector<VkQueueFamilyProperties> families(n);
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, families.data());
    uint32_t gfx = ~0u, other = ~0u;
    for (uint32_t i = 0; i < n; ++i) {
        const auto flags = families[i].queueFlags;
        if ((flags & VK_QUEUE_GRAPHICS_BIT) && gfx == ~0u) {
            gfx = i;
        } else if (!(flags & VK_QUEUE_GRAPHICS_BIT) && (flags & VK_QUEUE_COMPUTE_BIT) &&
                   (flags & VK_QUEUE_SPARSE_BINDING_BIT) && other == ~0u) {
            other = i;
        }
    }
    VkPhysicalDeviceFeatures have;
    vkGetPhysicalDeviceFeatures(gpu, &have);
    std::printf("== %s (graphics family %u, other sparse family %d)\n", props.deviceName, gfx, int(other));
    if (gfx == ~0u || !have.sparseBinding || !have.sparseResidencyBuffer) {
        std::printf("no sparse buffers\n");
        return;
    }
    const float priority = 1.0f;
    std::vector<VkDeviceQueueCreateInfo> queues{
        {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, gfx, 1, &priority}};
    if (other != ~0u) {
        queues.push_back({VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, other, 1, &priority});
    }
    VkPhysicalDeviceFeatures want{};
    want.sparseBinding = want.sparseResidencyBuffer = VK_TRUE;
    VkPhysicalDeviceVulkan12Features v12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    v12.timelineSemaphore = VK_TRUE;
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &v12};
    dci.queueCreateInfoCount = uint32_t(queues.size());
    dci.pQueueCreateInfos = queues.data();
    dci.pEnabledFeatures = &want;
    VkDevice dev;
    CHECK(vkCreateDevice(gpu, &dci, nullptr, &dev));
    VkQueue gq, oq = VK_NULL_HANDLE;
    vkGetDeviceQueue(dev, gfx, 0, &gq);
    if (other != ~0u) {
        vkGetDeviceQueue(dev, other, 0, &oq);
    }
    VkPhysicalDeviceMemoryProperties mem;
    vkGetPhysicalDeviceMemoryProperties(gpu, &mem);
    const auto allocate = [&](VkDeviceSize size, uint32_t bits, VkMemoryPropertyFlags flags) {
        uint32_t type = 0;
        while (type < mem.memoryTypeCount && !((bits >> type & 1) &&
                                               (mem.memoryTypes[type].propertyFlags & flags) == flags)) {
            ++type;
        }
        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, size, type};
        VkDeviceMemory memory;
        CHECK(vkAllocateMemory(dev, &mai, nullptr, &memory));
        return memory;
    };
    const auto buffer = [&](VkDeviceSize size, VkBufferCreateFlags flags) {
        VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, flags, size,
                               VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
        VkBuffer b;
        CHECK(vkCreateBuffer(dev, &bci, nullptr, &b));
        return b;
    };
    const auto backed = [&](VkDeviceSize size, VkMemoryPropertyFlags flags, VkDeviceMemory* out) {
        const VkBuffer b = buffer(size, 0);
        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(dev, b, &req);
        *out = allocate(req.size, req.memoryTypeBits, flags);
        CHECK(vkBindBufferMemory(dev, b, *out, 0));
        return b;
    };
    VkDeviceMemory load_memory, result_memory;
    const VkBuffer load = backed(Load, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &load_memory);
    const VkBuffer result = backed(
        Block, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &result_memory);
    uint32_t* bytes;
    CHECK(vkMapMemory(dev, result_memory, 0, VK_WHOLE_SIZE, 0, reinterpret_cast<void**>(&bytes)));
    const VkBuffer arena = buffer(
        Arena, VK_BUFFER_CREATE_SPARSE_BINDING_BIT | VK_BUFFER_CREATE_SPARSE_RESIDENCY_BIT);
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, arena, &req);
    // Block 0 swaps between two backings; block 1 stays and is used by every submission.
    const VkDeviceMemory backing = allocate(3 * Block, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

    VkSemaphoreTypeCreateInfo stci{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, nullptr,
                                   VK_SEMAPHORE_TYPE_TIMELINE, 0};
    VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &stci};
    VkSemaphore work, bound;
    CHECK(vkCreateSemaphore(dev, &sci, nullptr, &work));
    CHECK(vkCreateSemaphore(dev, &sci, nullptr, &bound));
    uint64_t work_tick = 0, bind_tick = 0;
    VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr,
                                 VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, gfx};
    VkCommandPool pool;
    CHECK(vkCreateCommandPool(dev, &cpci, nullptr, &pool));
    VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool,
                                     VK_COMMAND_BUFFER_LEVEL_PRIMARY, 2};
    VkCommandBuffer cmds[2];
    CHECK(vkAllocateCommandBuffers(dev, &cbai, cmds));
    VkQueryPoolCreateInfo qci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, nullptr, 0, VK_QUERY_TYPE_TIMESTAMP, 4, 0};
    VkQueryPool stamps;
    CHECK(vkCreateQueryPool(dev, &qci, nullptr, &stamps));

    const auto bind = [&](VkQueue queue, VkDeviceSize block, VkDeviceSize slot, uint64_t wait) {
        const VkSparseMemoryBind range{block * Block, Block, backing, slot * Block, 0};
        const VkSparseBufferMemoryBindInfo buffers{arena, 1, &range};
        const uint64_t signal = ++bind_tick;
        VkTimelineSemaphoreSubmitInfo tl{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO, nullptr,
                                         wait ? 1u : 0u, &wait, 1, &signal};
        VkBindSparseInfo info{VK_STRUCTURE_TYPE_BIND_SPARSE_INFO, &tl, wait ? 1u : 0u, &work, 1, &buffers,
                              0, nullptr, 0, nullptr, 1, &bound};
        const auto from = std::chrono::steady_clock::now();
        CHECK(vkQueueBindSparse(queue, 1, &info, VK_NULL_HANDLE));
        return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - from).count();
    };
    const auto submit = [&](VkCommandBuffer cmd, bool after_bind) {
        const uint64_t signal = ++work_tick;
        const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        VkTimelineSemaphoreSubmitInfo tl{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO, nullptr,
                                         after_bind ? 1u : 0u, &bind_tick, 1, &signal};
        VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO, &tl, after_bind ? 1u : 0u, &bound, &stage, 1, &cmd, 1, &work};
        CHECK(vkQueueSubmit(gq, 1, &info, VK_NULL_HANDLE));
    };
    const auto wait_idle = [&] { CHECK(vkDeviceWaitIdle(dev)); };
    const auto barrier = [&](VkCommandBuffer cmd) {
        VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT,
                          VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &b, 0,
                             nullptr, 0, nullptr);
    };
    const auto record = [&](int which, bool read, int fills) {
        const VkCommandBuffer cmd = cmds[which];
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        CHECK(vkBeginCommandBuffer(cmd, &begin));
        vkCmdResetQueryPool(cmd, stamps, which * 2, 2);
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, stamps, which * 2);
        if (read) {
            const VkBufferCopy copy{0, 0, Block};
            vkCmdCopyBuffer(cmd, arena, result, 1, &copy);
        }
        for (int i = 0; i < fills; ++i) {
            vkCmdFillBuffer(cmd, load, 0, VK_WHOLE_SIZE, uint32_t(i));
            barrier(cmd);
        }
        vkCmdFillBuffer(cmd, arena, Block, Block, 7u); // the block that stays
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, stamps, which * 2 + 1);
        CHECK(vkEndCommandBuffer(cmd));
    };
    // The two backings of block 0: 0xA0 and 0xA1 in every word.
    bind(gq, 1, 2, 0);
    for (uint32_t slot = 0; slot < 2; ++slot) {
        bind(gq, 0, slot, 0);
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        CHECK(vkBeginCommandBuffer(cmds[0], &begin));
        vkCmdFillBuffer(cmds[0], arena, 0, Block, 0xA0u + slot);
        CHECK(vkEndCommandBuffer(cmds[0]));
        submit(cmds[0], true);
        wait_idle();
    }
    const double ns = props.limits.timestampPeriod;
    // A load of about 3 ms a submission.
    int fills = 8;
    for (int i = 0; i < 8; ++i) {
        record(0, false, fills);
        submit(cmds[0], false);
        wait_idle();
        uint64_t t[2];
        CHECK(vkGetQueryPoolResults(dev, stamps, 0, 2, sizeof(t), t, 8, VK_QUERY_RESULT_64_BIT));
        const double ms = double(t[1] - t[0]) * ns / 1e6;
        if (ms > 2.0) {
            break;
        }
        fills = std::min(fills * 2, 4096);
    }
    struct Case {
        const char* name;
        bool bind, other;
        int wait; // 0 nothing, 1 the last submission, 2 a finished one
    };
    static constexpr Case Cases[] = {{"none", false, false, 0},         {"wait-last", true, false, 1},
                                     {"wait-done", true, false, 2},     {"no-wait", true, false, 0},
                                     {"other-wait-last", true, true, 1}, {"other-wait-done", true, true, 2},
                                     {"other-no-wait", true, true, 0}};
    constexpr int NumCases = int(sizeof(Cases) / sizeof(Cases[0]));
    std::vector<double> gaps[NumCases], calls[NumCases], first[NumCases];
    int wrong[NumCases]{};
    uint32_t slot = 1;
    record(0, false, fills);
    record(1, true, fills);
    for (int round = 0; round < Rounds; ++round) {
        for (int c = 0; c < NumCases; ++c) { // interleaved: clocks drift
            const Case& what = Cases[c];
            if (what.other && !oq) {
                continue;
            }
            const uint64_t done = work_tick;
            submit(cmds[0], false);
            if (what.bind) {
                slot ^= 1;
                calls[c].push_back(bind(what.other ? oq : gq, 0, slot,
                                        what.wait == 1 ? work_tick : what.wait == 2 ? done : 0));
            }
            submit(cmds[1], what.bind);
            wait_idle();
            uint64_t t[4];
            CHECK(vkGetQueryPoolResults(dev, stamps, 0, 4, sizeof(t), t, 8, VK_QUERY_RESULT_64_BIT));
            gaps[c].push_back((double(t[2]) - double(t[1])) * ns / 1e3);
            first[c].push_back(double(t[1] - t[0]) * ns / 1e6);
            for (VkDeviceSize i = 0; i < Block / 4; ++i) {
                if (bytes[i] != 0xA0u + slot) {
                    ++wrong[c];
                    break;
                }
            }
        }
    }
    for (int c = 0; c < NumCases; ++c) {
        if (gaps[c].empty()) {
            continue;
        }
        auto sorted = gaps[c];
        std::sort(sorted.begin(), sorted.end());
        std::printf("%-16s GPU idle between the two: median %7.1f us (10 %% %7.1f, 90 %% %7.1f); first submission "
                    "%.2f ms; vkQueueBindSparse %6.1f us; wrong bytes in %d of %zu\n",
                    Cases[c].name, Median(sorted), sorted[sorted.size() / 10], sorted[sorted.size() * 9 / 10],
                    Median(first[c]), calls[c].empty() ? 0.0 : Median(calls[c]), wrong[c], gaps[c].size());
    }
    std::fflush(stdout);
    vkDeviceWaitIdle(dev);
    // The process ends here: the driver frees the objects.
}

int main() {
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr, "sparsebind", 1, nullptr, 0, VK_API_VERSION_1_3};
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, nullptr, 0, &app};
    VkInstance instance;
    CHECK(vkCreateInstance(&ici, nullptr, &instance));
    uint32_t n = 0;
    CHECK(vkEnumeratePhysicalDevices(instance, &n, nullptr));
    std::vector<VkPhysicalDevice> gpus(n);
    CHECK(vkEnumeratePhysicalDevices(instance, &n, gpus.data()));
    for (const auto gpu : gpus) {
        Run(gpu);
    }
    return 0;
}
