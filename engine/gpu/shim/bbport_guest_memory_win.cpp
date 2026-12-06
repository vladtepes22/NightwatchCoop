// SPDX-License-Identifier: GPL-3.0-or-later
#ifdef _WIN32
#include "bbport_guest_memory.h"
#include "bbport_preload_rules.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <thread>
#include <windows.h>
#include "video_core/renderer_vulkan/vk_instance.h"

extern "C" unsigned char* runtime_memory_backing(uint64_t* direct_size);
extern "C" int win_mem_commit(uint64_t phys, uint64_t size);

namespace BbGuestMemory {
namespace {
using u64 = std::uint64_t;
constexpr u64 ChunkSize = u64(256) << 20;
constexpr std::size_t MaxChunks = 256;

const Vulkan::Instance* vk_instance = nullptr;
std::uint32_t import_types = 0;
std::mutex mutex;
std::array<Chunk*, MaxChunks> chunks{};
std::array<bool, MaxChunks> failed{};
std::atomic<u64> chunk_bytes{0};

// BB_GUEST_PRELOAD: 0 = each chunk only on first use (0.3.4 beta 3); otherwise (default) the import thread also takes
// the chunks the game has not asked for yet, in order, while free RAM allows (bbport_preload_rules.h).
bool PreloadWanted() {
    const char* v = std::getenv("BB_GUEST_PRELOAD");
    return !(v && v[0] == '0');
}

std::uint32_t PickType(std::uint32_t bits) {
    const auto props = vk_instance->GetPhysicalDevice().getMemoryProperties();
    for (std::uint32_t i = 0; i < props.memoryTypeCount; ++i) {
        if ((bits & (1u << i)) &&
            (props.memoryTypes[i].propertyFlags & vk::MemoryPropertyFlagBits::eHostVisible)) {
            return i;
        }
    }
    return ~0u;
}

bool Import(void* pointer, u64 size, vk::Buffer& buffer, vk::DeviceMemory& memory,
            const char** failed_step) {
    const vk::Device dev = vk_instance->GetDevice();
    const auto [props_result, props] = dev.getMemoryHostPointerPropertiesEXT(
        vk::ExternalMemoryHandleTypeFlagBits::eHostAllocationEXT, pointer);
    const std::uint32_t type = props_result == vk::Result::eSuccess
                                   ? PickType(props.memoryTypeBits & (import_types ? import_types : ~0u))
                                   : ~0u;
    if (type == ~0u) {
        *failed_step = "the driver's host pointer check";
        return false;
    }
    const vk::ExternalMemoryBufferCreateInfo external{
        .handleTypes = vk::ExternalMemoryHandleTypeFlagBits::eHostAllocationEXT,
    };
    const auto [buffer_result, made] = dev.createBuffer({
        .pNext = &external,
        .size = size,
        .usage = ChunkUsage,
        .sharingMode = vk::SharingMode::eExclusive,
    });
    if (buffer_result != vk::Result::eSuccess) {
        *failed_step = "buffer creation";
        return false;
    }
    const vk::ImportMemoryHostPointerInfoEXT import_info{
        .handleType = vk::ExternalMemoryHandleTypeFlagBits::eHostAllocationEXT,
        .pHostPointer = pointer,
    };
    const auto [memory_result, imported] = dev.allocateMemory({
        .pNext = &import_info,
        .allocationSize = size,
        .memoryTypeIndex = type,
    });
    if (memory_result != vk::Result::eSuccess) {
        dev.destroyBuffer(made);
        *failed_step = "the import";
        return false;
    }
    if (dev.bindBufferMemory(made, imported, 0) != vk::Result::eSuccess) {
        dev.freeMemory(imported);
        dev.destroyBuffer(made);
        *failed_step = "binding";
        return false;
    }
    buffer = made;
    memory = imported;
    return true;
}
}

vk::ExternalMemoryHandleTypeFlagBits ChunkHandleType() {
    return vk::ExternalMemoryHandleTypeFlagBits::eHostAllocationEXT;
}

bool PcModelGpu(const Vulkan::Instance& instance) {
    static const bool ok = [&] {
        if (instance.GetVendorID() == 0x1002 && !instance.IsVertexInputDynamicState()) {
            const char* force = std::getenv("BB_GUEST_IN_PLACE_LEGACY_AMD");
            if (!(force && force[0] == '1')) {
                std::printf("Guest memory: AMD's legacy driver (Polaris, Vega, older APUs) draws "
                            "wrong lights and vertices with the PC memory model "
                            "(BB_GUEST_IN_PLACE_LEGACY_AMD=1 keeps it on)\n");
                return false;
            }
        }
        if (instance.IsIntegrated()) {
            // NW-42f3f92: lamp lights flicker frame to frame on a UMA iGPU (Radeon 8060S) with the
            // model on; copies in VRAM fix it. Cause not proven, so the default is off.
            const char* force = std::getenv("BB_GUEST_IN_PLACE_INTEGRATED");
            if (!(force && force[0] == '1')) {
                std::printf("Guest memory: an integrated GPU uses copies in VRAM, not the PC memory "
                            "model (BB_GUEST_IN_PLACE_INTEGRATED=1 keeps it on)\n");
                return false;
            }
        }
        if (instance.GetVendorID() != 0x1002) {
            std::printf("Guest memory: the PC memory model on this GPU (vendor 0x%04x) is new; "
                        "\"Write fault sites\" name writers its hooks miss\n",
                        instance.GetVendorID());
        }
        return true;
    }();
    return ok;
}

bool Usable(const Vulkan::Instance& instance) {
    static const bool usable = [&] {
        if (!instance.IsGuestMemoryImportSupported()) {
            std::printf("Guest memory: the driver cannot import system memory "
                        "(VK_EXT_external_memory_host)\n");
            return false;
        }
        vk_instance = &instance;
        constexpr u64 Size = 2 << 20;
        HANDLE section = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                            DWORD(Size), nullptr);
        void* view = section ? MapViewOfFile(section, FILE_MAP_ALL_ACCESS, 0, 0, Size) : nullptr;
        vk::Buffer buffer;
        vk::DeviceMemory memory;
        const char* step = "mapping a test section";
        const bool imported = view && Import(view, Size, buffer, memory, &step);
        if (imported) {
            const vk::Device dev = instance.GetDevice();
            const auto [arena_result, arena] = dev.createBuffer({
                .flags = vk::BufferCreateFlagBits::eSparseBinding |
                         vk::BufferCreateFlagBits::eSparseResidency,
                .size = u64(1) << 30,
                .usage = ChunkUsage,
                .sharingMode = vk::SharingMode::eExclusive,
            });
            if (arena_result == vk::Result::eSuccess) {
                const auto arena_types = dev.getBufferMemoryRequirements(arena).memoryTypeBits;
                const auto [props_result, props] = dev.getMemoryHostPointerPropertiesEXT(
                    vk::ExternalMemoryHandleTypeFlagBits::eHostAllocationEXT, view);
                import_types = props_result == vk::Result::eSuccess ? props.memoryTypeBits : 0;
                if ((arena_types & import_types) == 0) {
                    std::printf("Guest memory: the arena lists no memory type a host import may "
                                "use (0x%x, imports 0x%x): its blocks are bound to imports anyway, "
                                "outside the Vulkan spec\n",
                                arena_types, import_types);
                }
                dev.destroyBuffer(arena);
            }
            dev.destroyBuffer(buffer);
            dev.freeMemory(memory);
        } else {
            std::printf("Guest memory: importing a section view failed at %s\n", step);
            vk_instance = nullptr;
        }
        if (view) {
            UnmapViewOfFile(view);
        }
        if (section) {
            CloseHandle(section);
        }
        return imported;
    }();
    return usable;
}

void Install(const Vulkan::Instance& instance) {
    const char* in_place = std::getenv("BB_GUEST_IN_PLACE");
    if (!(in_place && in_place[0] == '1') || !PcModelGpu(instance) || !Usable(instance)) {
        return;
    }
    std::printf("Guest memory: the GPU imports the game's memory in %llu MiB chunks "
                "(VK_EXT_external_memory_host), its pages read in first; %s\n",
                (unsigned long long)(ChunkSize >> 20),
                PreloadWanted() ? "first use first, then the rest ahead while free RAM allows"
                                : "each as it is first used (BB_GUEST_PRELOAD=0)");
}

namespace {
std::array<bool, MaxChunks> queued{};
// One thread imports the chunks in the order the GPU first asks for them: imports at once only queue on the
// driver's lock, each holding the GPU side up longer.
std::deque<u64> pending;
std::condition_variable wake;

void ImportChunk(u64 n);

// NW-beab6c6: on some PCs the import still holds the GPU side 70-190 ms after the read-in (3-7 ms on the bench), a
// hitch wherever the game first touches a chunk, the first time a session passes there. So with nothing asked for,
// the thread imports the next chunk the game has not touched yet, while Windows' commit and the free RAM stay above
// the margins of bbport_preload_rules.h (imported chunks are locked RAM: all of them were 9152 MiB per game).
bool PreloadFits(u64 size) {
    MEMORYSTATUSEX st{.dwLength = sizeof(st)};
    return GlobalMemoryStatusEx(&st) &&
           GuestPreload::Fits(size, st.ullAvailPageFile, st.ullAvailPhys, st.ullTotalPhys);
}

u64 ChunkCount(u64 direct_size) {
    return std::min<u64>(MaxChunks, (direct_size + ChunkSize - 1) / ChunkSize);
}

// The next chunk to import ahead (under the mutex, marked queued), or MaxChunks when none is left or RAM is short.
u64 NextAhead(u64& next, u64 direct_size, bool& short_ram) {
    for (; next < ChunkCount(direct_size); ++next) {
        if (chunks[next] || failed[next] || queued[next]) {
            continue;
        }
        if (!PreloadFits(std::min(ChunkSize, direct_size - next * ChunkSize))) {
            short_ram = true;
            return MaxChunks;
        }
        queued[next] = true;
        return next++;
    }
    return MaxChunks;
}

void ImportThread() {
    bool ahead = PreloadWanted();
    u64 direct_size = 0;
    runtime_memory_backing(&direct_size);
    u64 next = 0;
    u64 ahead_count = 0;
    const auto started = std::chrono::steady_clock::now();
    for (;;) {
        u64 n = MaxChunks;
        {
            std::unique_lock lk{mutex};
            if (pending.empty() && ahead) {
                bool short_ram = false;
                n = NextAhead(next, direct_size, short_ram);
                if (n == MaxChunks) {
                    // Done, or RAM short: from here on chunks wait for first use (no second try, so a PC that
                    // frees RAM later is not filled up behind the player's back).
                    ahead = false;
                    u64 left = 0;
                    for (u64 i = 0; i < ChunkCount(direct_size); ++i) {
                        left += !(chunks[i] || failed[i] || queued[i]);
                    }
                    const auto s = std::chrono::duration_cast<std::chrono::seconds>(
                                       std::chrono::steady_clock::now() - started)
                                       .count();
                    std::printf("Guest memory: %llu chunks imported ahead in %lld s, %llu left to first use%s\n",
                                (unsigned long long)ahead_count, (long long)s, (unsigned long long)left,
                                short_ram ? " (free RAM or Windows commit under the margin)" : "");
                } else {
                    ++ahead_count;
                }
            }
            if (n == MaxChunks) {
                wake.wait(lk, [] { return !pending.empty(); });
                n = pending.front();
                pending.pop_front();
            }
        }
        ImportChunk(n);
    }
}

// NW-69aae50 / NW-19d9e7d: the driver's import faults in every page of the chunk that was never touched while it
// holds a lock the GPU side's submits wait on: 55-118 ms per 256 MiB chunk, the fixed-spot hitches. Read first, one
// byte per page in 1 MiB slices that yield, the pages are resident and the import holds that lock 3-7 ms alone
// (RTX 5060 bench; submits wait 0.03 ms during the reads), 33-123 ms in a running game. A read changes nothing in the
// game's memory. Headless new game x3 vs first use x2 / start-up import of all x2: 5-6 frames over 60 ms
// (365-463 ms) vs 12-35 (1.6-4.8 s) / 23-48 (2.6-7.5 s). The rest are imported ahead only while free RAM allows
// (ImportThread; importing all of them at start-up locked the whole 9152 MiB pool in RAM per game).
void ReadIn(const unsigned char* pages, u64 size) {
    constexpr u64 Page = 4096;
    constexpr u64 Slice = u64(1) << 20;
    unsigned sum = 0;
    for (u64 at = 0; at < size; at += Slice) {
        const u64 end = std::min(size, at + Slice);
        for (u64 page = at; page < end; page += Page) {
            sum += static_cast<const volatile unsigned char*>(pages)[page];
        }
        SwitchToThread();
    }
    static volatile unsigned sink;
    sink = sum;
}

void ImportChunk(u64 n) {
    const auto started = std::chrono::steady_clock::now();
    u64 direct_size = 0;
    unsigned char* backing = runtime_memory_backing(&direct_size);
    const u64 size = std::min(ChunkSize, direct_size - n * ChunkSize);
    vk::Buffer buffer;
    vk::DeviceMemory memory;
    const char* step = "committing its pages";
    const bool committed = win_mem_commit(n * ChunkSize, size) == 0;
    if (committed) {
        ReadIn(backing + n * ChunkSize, size);
    }
    const auto read_in = std::chrono::steady_clock::now();
    if (!committed || !Import(backing + n * ChunkSize, size, buffer, memory, &step)) {
        {
            std::scoped_lock lk{mutex};
            failed[n] = true;
        }
        static std::atomic<int> reports{0};
        if (reports++ < 4) {
            std::fprintf(stderr, "Guest memory: importing direct memory %#llx+%llu MiB failed at "
                         "%s; it stays copied as before\n",
                         (unsigned long long)(n * ChunkSize), (unsigned long long)(size >> 20), step);
        }
        return;
    }
    auto* chunk = new Chunk{n * ChunkSize, size, buffer, memory, 0};
    {
        std::scoped_lock lk{mutex};
        static std::uint32_t next_index = 0;
        chunk->index = next_index++;
        chunks[n] = chunk;
    }
    const u64 total = chunk_bytes.fetch_add(size) + size;
    using std::chrono::milliseconds;
    const auto read_ms = std::chrono::duration_cast<milliseconds>(read_in - started).count();
    const auto import_ms =
        std::chrono::duration_cast<milliseconds>(std::chrono::steady_clock::now() - read_in).count();
    std::printf("Guest memory: direct memory %#llx+%llu MiB imported for the GPU (pages read in %lld ms, "
                "import %lld ms), %llu MiB so far\n",
                (unsigned long long)(n * ChunkSize), (unsigned long long)(size >> 20), (long long)read_ms,
                (long long)import_ms, (unsigned long long)(total >> 20));
}
}

const Chunk* Find(std::uint64_t phys) {
    if (!vk_instance) {
        return nullptr;
    }
    const u64 n = phys / ChunkSize;
    if (n >= MaxChunks) {
        return nullptr;
    }
    std::scoped_lock lk{mutex};
    if (chunks[n] || failed[n] || queued[n]) {
        return chunks[n];
    }
    u64 direct_size = 0;
    if (!runtime_memory_backing(&direct_size) || n * ChunkSize >= direct_size) {
        return nullptr;
    }
    queued[n] = true;
    pending.push_back(n);
    static const bool started = [] {
        std::thread(ImportThread).detach();
        return true;
    }();
    (void)started;
    wake.notify_one();
    return nullptr;
}
}
#endif
