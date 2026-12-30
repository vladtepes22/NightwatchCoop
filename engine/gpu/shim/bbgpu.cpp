#include "gamedata/build.h"
#include "../../src/runtime_logdrain.h"
#include "bbport_write_log.h"
#include "bbport_gnm_hooks.h"
#include "bbport_load_speed.h"
#include "bbport_tex_prereg.h"
#include "bbport_buf_prereg.h"
#include "bbport_load_trace.h"
#include "bbport_fast_fades.h"
#include "bbport_smooth_menus.h"
#include "bbport_parts_budget.h"
#include "party/party_chalice.h"
#include "bbport_stall_probe.h"
#include "party/party_seam.h"
#include "party/world_warper.h"
#include "area_check.h"
#include "party/auto_hud.h"
#include "bbport_overlay.h"
#include "map/map_page.h"
#include "bbport_settings.h"
#include "bbport_latency.h"
#include "bbport_effect_pace.h"
#include "bbport_hifps.h"
#include "bbport_crash_guards.h"
#include "core/libraries/videoout/video_out.h"
#include "bbport_copy.h"
#ifndef _WIN32
#include <sys/resource.h>
#endif
#include "bbport_free_check.h"
#include "bbport_gx_query_guard.h"
#include "bbport_sampler.h"
#include "bbport_freeze.h"
#include "bbport_platform.h"
#include "bbport_toggles.h"
#include "engine/engine_hooks.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <iterator>
#include <boost/asio/io_context.hpp>
#include "common/polyfill_thread.h"
#include "video_core/renderdoc.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <chrono>
#include <thread>
#include <vector>
#include <SDL3/SDL.h>
#include "../bbgpu.h"
#include "../bbnet.h"
#include "common/elf_info.h"
#include "shader_recompiler/native/table_plan.h"

extern "C" void bbgpu_request_quit(void) {
    SDL_Event quit{};
    quit.type = SDL_EVENT_QUIT;
    SDL_PushEvent(&quit);
}

extern "C" void bbgpu_latency_pad_read(void) {
    BbLatency::NotePadRead();
}

extern "C" int bbgpu_pad_fresh(void) {
    return BbSettings::Get().pad_fresh.load(std::memory_order_relaxed) ? 1 : 0;
}

// Low-latency frame pacing (bbport.ini ll_pacing; after visy f1d579c6): once per submitted flip, before the game reads the
// pad for its next frame, wait until at most `depth` frames are still on their way to the display, counting the flips
// waiting for their slot and the ones the swap thread is working on (at most BB_LL_TIMEOUT_MS, default 40, so a stalled
// presenter never stalls the game for long). The pad read starts the game's frame: reading later means the frame is
// simulated from fresher input. Depth 0 (nothing ahead) gives the lowest lag but needs the game's own work to fit inside
// the limit's period with some margin; when it does not, a frame that misses its slot waits for the next and the rate
// falls. So the depth adapts: two windows in a row of 45 frames whose mean interval (each clamped to 2 periods) is over
// 1.12 periods, while the gate itself held the game for a fifth of it and the rate is still 70% of the limit or more
// (below that the game is simply slower than its limit and the depth does not matter), not in the first 20 s after the
// limit was set, raise the depth (to 2 at most) and hold it for a minute (doubling each time it has to be raised again, up
// to 8 minutes), then 0 is tried again. BB_LL_DEPTH=n pins it. Off while there is no limit (uncapped) or it is 240+.
static void LowLatencyGate() {
    static std::atomic<std::uint64_t> gated_at{~0ull};
    if (!BbSettings::Get().ll_pacing.load(std::memory_order_relaxed)) return;
    // Measured 6 Nov (60 FPS, FSR 3 frame generation): the gate saved 8 ms of 35 but cost 3-8 FPS, because the generated
    // frames share the queue it waits on; without frame generation 48 -> 16 ms at 60 FPS. So it rests while generated frames
    // are shown (BB_LL_WITH_FRAME_GEN=1 lets it run).
    static const bool with_fg = std::getenv("BB_LL_WITH_FRAME_GEN") != nullptr;
    if (!with_fg && BbSettings::Get().frame_gen_active.load(std::memory_order_relaxed)) return;
    const std::uint64_t submitted = Libraries::VideoOut::FlipsSubmitted();
    if (gated_at.exchange(submitted, std::memory_order_relaxed) == submitted) return;
    const unsigned limit = Libraries::VideoOut::PresenterLimit();
    if (!limit || limit >= 240) return;
    static const int pinned = [] { const char* e = std::getenv("BB_LL_DEPTH"); return e ? std::atoi(e) : -1; }();
    static const int timeout_ms = [] { const char* e = std::getenv("BB_LL_TIMEOUT_MS"); return e ? std::atoi(e) : 40; }();
    struct State {
        unsigned limit = 0;
        int depth = 0;
        std::int64_t last_ns = 0, hold_until_ns = 0, hold_ns = 60'000'000'000ll, since_ns = 0;
        int frames = 0, streak = 0;
        std::int64_t sum_ns = 0, wait_ns = 0;
    };
    static State st;
    const auto now_ns = [] {
        return std::int64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                std::chrono::steady_clock::now().time_since_epoch()).count());
    };
    const std::int64_t now = now_ns();
    const std::int64_t period = 1'000'000'000ll / limit;
    if (st.limit != limit) {
        st = State{};
        st.limit = limit;
        st.since_ns = now;
    } else if (st.last_ns) {
        ++st.frames;
        st.sum_ns += std::min<std::int64_t>(now - st.last_ns, 2 * period);
        if (st.frames >= 45) {
            const bool sagging = st.sum_ns * 100 > std::int64_t(st.frames) * period * 112 &&
                                 st.sum_ns * 100 < std::int64_t(st.frames) * period * 143 && st.wait_ns * 5 > st.sum_ns &&
                                 now - st.since_ns > 20'000'000'000ll;
            static const bool log_windows = std::getenv("BB_LL_LOG") != nullptr;
            if (log_windows) {
                std::printf("Low-latency pacing window: limit %u, mean interval %.2f ms (%.2f periods), gate held %.0f%%, depth %d, sagging %d\n",
                            limit, double(st.sum_ns) / st.frames / 1e6, double(st.sum_ns) / st.frames / double(period),
                            100.0 * double(st.wait_ns) / double(st.sum_ns), st.depth, sagging ? 1 : 0);
            }
            st.streak = sagging ? st.streak + 1 : 0;
            if (st.streak >= 2 && st.depth < 2) {
                st.streak = 0;
                ++st.depth;
                st.hold_until_ns = now + st.hold_ns;
                st.hold_ns = std::min<std::int64_t>(st.hold_ns * 2, 480'000'000'000ll);
                std::printf("Low-latency pacing: frames take %.1f ms against a %.1f ms limit at %u FPS, %d frame(s) may stay ahead%s\n",
                            double(st.sum_ns) / st.frames / 1e6, double(period) / 1e6, limit, st.depth,
                            pinned >= 0 ? " (BB_LL_DEPTH pins it)" : "");
            } else if (!sagging && st.depth > 0 && now >= st.hold_until_ns) {
                --st.depth;
            }
            st.frames = 0;
            st.sum_ns = st.wait_ns = 0;
        }
    }
    // Hitch-aware (visy 0.8.2 perf082, NW-69aae50): after a long frame (over 1.5 periods: a streaming hitch, a texture
    // refresh) the flips queued behind it would only turn into an extra game-thread stall, so that frame is not gated;
    // and the wait never exceeds one frame period. BB_LL_HITCH=0 restores the old gate (up to BB_LL_TIMEOUT_MS).
    static const bool hitch_aware = [] { const char* e = std::getenv("BB_LL_HITCH"); return !(e && e[0] == '0'); }();
    const bool after_hitch = hitch_aware && st.last_ns && now - st.last_ns > period + period / 2;
    st.last_ns = now;
    if (after_hitch) return;
    std::int64_t wait_us = std::int64_t(timeout_ms) * 1000;
    if (hitch_aware) wait_us = std::min<std::int64_t>(wait_us, period / 1000);
    Libraries::VideoOut::WaitFlipQueue(pinned >= 0 ? pinned : st.depth, unsigned(wait_us));
    st.wait_ns += now_ns() - now;
}

extern "C" void bbgpu_ll_pacing_gate(void) {
    LowLatencyGate();
}

[[noreturn]] void BbHardExit(int code) {
    bbnet_shutdown();
    std::fflush(nullptr);
    runtime_logdrain_flush(3000);
    std::_Exit(code);
}
#include "common/logging/log.h"
#include "common/rdtsc.h"
#include "common/signal_context.h"
#include "core/libraries/kernel/orbis_error.h"
#include "core/libraries/libs.h"
#include "core/emulator_settings.h"
#include "core/memory.h"
#include "core/signals.h"
#include "bbport_nav_faces.h"
#include "bbport_pool_guard.h"
#include "sdl_window.h"
#include "video_core/renderer_vulkan/vk_presenter.h"
#include "video_core/renderer_vulkan/vk_streamline_loader.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"

extern "C" {
int runtime_memory_is_mapped(uintptr_t address, uint64_t size);
int runtime_memory_write_backing(uintptr_t address, const void* data, uint64_t size);
void runtime_memory_read_backing(uintptr_t address, void* data, uint64_t size);
uint64_t runtime_memory_clamp(uintptr_t address, uint64_t size);
int runtime_memory_region(uintptr_t address, uintptr_t* start, uintptr_t* end, int* mapped);
const uint64_t* runtime_memory_generation(void);
void runtime_memory_gpu_protect(uintptr_t address, uint64_t size, int read, int write);
typedef void (*RuntimeGpuRange)(uintptr_t address, uint64_t size);
uint64_t runtime_process_time_us(void);
uint64_t runtime_process_time_counter(void);
uint64_t runtime_tsc_frequency(void);
int32_t* runtime_errno(void);
void runtime_memory_set_gpu_hooks(RuntimeGpuRange map, RuntimeGpuRange unmap, RuntimeGpuRange invalidate);
void runtime_memory_set_note_write_hook(RuntimeGpuRange note);
void runtime_memory_set_cpu_write_hook(RuntimeGpuRange hook);
int runtime_memory_restore_access(void* context, uintptr_t address, int repeated);
}
namespace Shader { void RegisterSrtFaultHandler(); }

Frontend::WindowSDL* g_window = nullptr;
extern std::unique_ptr<Vulkan::Presenter> presenter;

namespace Libraries::GnmDriver { void RegisterLib(Core::Loader::SymbolsResolver* sym); }
namespace Libraries::AvPlayer { void RegisterLib(Core::Loader::SymbolsResolver* sym); }
namespace Libraries::VideoOut { void RegisterLib(Core::Loader::SymbolsResolver* sym); }
namespace Libraries::Kernel { void RegisterEventQueue(Core::Loader::SymbolsResolver* sym); }

namespace {
struct Symbol {
    std::string nid, library, module;
    u64 address;
};
std::vector<Symbol> g_symbols;
u32 g_sdk_version;
}

namespace Core::Loader {
void SymbolsResolver::AddSymbol(const char* nid, const char* library, const char* module, SymbolType,
                                u64 address) {
    g_symbols.push_back({nid, library, module, address});
}
}

namespace Core {
class Emulator {
public:
    static void FillElfInfo(const BbGpuConfig& config) {
        auto& info = Common::ElfInfo::Instance();
        info.initialized = true;
        info.game_serial = config.serial ? config.serial : "UNKNOWN";
        info.title = config.title ? config.title : "";
        info.sdk_ver = config.sdk_version;
        info.psf_attributes.raw = config.psf_attributes;
        const char* app0 = std::getenv("BB_GAME_DIR");
        if (app0 && *app0) {
            info.game_folder = std::filesystem::path(app0);
            info.app_ver = "01.09";
            std::ifstream file(info.game_folder / "sce_sys/npbind.dat", std::ios::binary);
            if (file) {
                file.seekg(0, std::ios::end);
                const auto length = file.tellg();
                if (length >= 0x80 && length <= 1024 * 1024) {
                    file.seekg(0);
                    std::vector<u8> bytes(static_cast<size_t>(length));
                    if (file.read(reinterpret_cast<char*>(bytes.data()), bytes.size())) {
                        info.npCommIds.clear();
                        for (size_t at = 0x80; at + 4 <= bytes.size();) {
                            const u16 tag = u16(bytes[at] << 8 | bytes[at + 1]);
                            const u16 size = u16(bytes[at + 2] << 8 | bytes[at + 3]);
                            at += 4;
                            if (size > bytes.size() - at) break;
                            if (tag == 0x10 && size) {
                                const auto end = std::find(bytes.begin() + at, bytes.begin() + at + size, 0);
                                info.npCommIds.emplace_back(bytes.begin() + at, end);
                            }
                            at += size;
                        }
                    }
                }
            }
        }
    }
};

void MemoryManager::SetRasterizer(Vulkan::Rasterizer* rasterizer_) {
    rasterizer = rasterizer_;
    Shader::Native::TablePlan::guest_readable = [](u64 address, u64 bytes) {
        return Memory::Instance()->ClampRangeSize(address, bytes) >= bytes;
    };
    runtime_memory_set_gpu_hooks(
        [](uintptr_t address, uint64_t size) {
            auto* r = Memory::Instance()->GetRasterizer();
            r->RegisterMemory(address, size);
            r->MapMemory(address, size);
        },
        [](uintptr_t address, uint64_t size) { Memory::Instance()->GetRasterizer()->UnmapMemory(address, size); },
        [](uintptr_t address, uint64_t size) {
            Memory::Instance()->GetRasterizer()->InvalidateMemory(address, size);
        });
    runtime_memory_set_note_write_hook([](uintptr_t address, uint64_t size) {
        Memory::Instance()->GetRasterizer()->NoteAssetWrite(address, size);
    });
    runtime_memory_set_cpu_write_hook([](uintptr_t address, uint64_t size) {
        Memory::Instance()->GetRasterizer()->OnCpuWrite(address, size);
    });
}
void MemoryManager::InvalidateMemory(VAddr address, u64 size) {
    if (rasterizer) rasterizer->InvalidateMemory(address, size);
}
namespace {
struct RegionCache {
    u64 generation = 1;
    uintptr_t start = 0, end = 0;
};
thread_local RegionCache region_cache;

bool CachedMapped(VAddr address, u64 size) {
    static const uint64_t* const generation_ptr = runtime_memory_generation();
    const u64 generation = __atomic_load_n(generation_ptr, __ATOMIC_ACQUIRE);
    if (generation & 1) {
        return false;
    }
    auto& cache = region_cache;
    if (cache.generation == generation && address >= cache.start && address + size <= cache.end) {
        return true;
    }
    uintptr_t start = 0, end = 0;
    int mapped = 0;
    if (!runtime_memory_region(address, &start, &end, &mapped) || !mapped) {
        return false;
    }
    cache = {generation, start, end};
    return address + size <= end;
}
}

u64 MemoryManager::ClampRangeSize(VAddr virtual_addr, u64 size) {
    if (size && CachedMapped(virtual_addr, size)) {
        return size;
    }
    return runtime_memory_clamp(virtual_addr, size);
}
bool MemoryManager::IsValidMapping(VAddr virtual_addr, u64 size) {
    const u64 wanted = size ? size : 1;
    return virtual_addr && runtime_memory_clamp(virtual_addr, wanted) >= wanted;
}
static void CopySparseSerial(VAddr source, u8* dest, u64 size) {
    static const bool precise =
        EmulatorSettings.GetReadbacksMode() == GpuReadbacksMode::Precise;
    if (precise) {
        runtime_memory_read_backing(source, dest, size);
        return;
    }
    if (size && CachedMapped(source, size)) {
        std::memcpy(dest, reinterpret_cast<const void*>(source), size);
        return;
    }
    while (size) {
        uintptr_t start = 0, end = 0;
        int mapped = 0;
        if (!runtime_memory_region(source, &start, &end, &mapped)) {
            end = source + size;
        }
        const u64 n = std::min<u64>(size, end - source);
        if (mapped) std::memcpy(dest, reinterpret_cast<const void*>(source), n);
        else std::memset(dest, 0, n);
        source += n; dest += n; size -= n;
    }
}
void MemoryManager::CopySparseMemory(VAddr source, u8* dest, u64 size) {
    constexpr u64 Chunk = 512 * 1024;
    if (size < 4 * Chunk || !BbCopy::Enabled()) {
        return CopySparseSerial(source, dest, size);
    }
    BbCopy::ParallelFor((size + Chunk - 1) / Chunk, [&](std::size_t i) {
        const u64 offset = i * Chunk;
        CopySparseSerial(source + offset, dest + offset, std::min(Chunk, size - offset));
    });
}
void MemoryManager::ReadBacking(VAddr address, void* data, u64 size) {
    runtime_memory_read_backing(address, data, size);
}
bool MemoryManager::TryWriteBacking(void* address, const void* data, u64 size) {
    BbWriteLog::Note(reinterpret_cast<uintptr_t>(address), data, size, BbWriteLog::Backing);
    return runtime_memory_write_backing(reinterpret_cast<uintptr_t>(address), data, size) != 0;
}
void AddressSpace::Protect(VAddr virtual_addr, u64 size, MemoryPermission perms) {
    BbStats::Timer timer{BbStats::t_protect};
    const u64 pages = (size + 4095) / 4096;
    BbStats::protect_calls.fetch_add(1, std::memory_order_relaxed);
    BbStats::protect_pages.fetch_add(pages, std::memory_order_relaxed);
    if (!True(perms & MemoryPermission::Write)) {
        BbStats::protect_revoke_calls.fetch_add(1, std::memory_order_relaxed);
        BbStats::protect_revoke_pages.fetch_add(pages, std::memory_order_relaxed);
    }
    if (!BbStats::enabled) {
        runtime_memory_gpu_protect(virtual_addr, size, True(perms & MemoryPermission::Read),
                                   True(perms & MemoryPermission::Write));
        return;
    }
    const auto start = std::chrono::steady_clock::now();
    runtime_memory_gpu_protect(virtual_addr, size, True(perms & MemoryPermission::Read),
                               True(perms & MemoryPermission::Write));
    BbStats::NoteProtectNs(static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                std::chrono::steady_clock::now() - start)
                                                .count()));
}
boost::icl::interval_set<VAddr> AddressSpace::GetUsableRegions() {
    boost::icl::interval_set<VAddr> set;
    set += boost::icl::interval<VAddr>::right_open(0x10'0000'0000ULL, 0xfc'0000'0000ULL);
    return set;
}
}

namespace Libraries::Kernel {
u64 PS4_SYSV_ABI sceKernelGetTscFrequency() { return runtime_tsc_frequency(); }
u64 PS4_SYSV_ABI sceKernelReadTsc() { return Common::FencedRDTSC(); }
u64 PS4_SYSV_ABI sceKernelGetProcessTime() { return runtime_process_time_us(); }
u64 PS4_SYSV_ABI sceKernelGetProcessTimeCounter() { return runtime_process_time_counter(); }
u64 PS4_SYSV_ABI sceKernelGetProcessTimeCounterFrequency() { return 1'000'000'000; }
s32 PS4_SYSV_ABI sceKernelIsNeoMode() { return 0; }
s32 PS4_SYSV_ABI sceKernelGetCompiledSdkVersion(s32* ver) {
    if (!ver) return ORBIS_KERNEL_ERROR_EINVAL;
    *ver = s32(g_sdk_version);
    return ORBIS_OK;
}
s32 PS4_SYSV_ABI sceKernelUsleep(u32 microseconds) {
    std::this_thread::sleep_for(std::chrono::microseconds(microseconds));
    return ORBIS_OK;
}
}

namespace {
std::thread g_window_thread;
std::mutex g_window_mutex;
std::condition_variable g_window_cv;
bool g_window_ready;

long EnvMs(const char* name, long fallback) {
    const char* value = std::getenv(name);
    if (!value || !*value) {
        return fallback;
    }
    char* end = nullptr;
    const long ms = std::strtol(value, &end, 10);
    return (end && *end == '\0' && ms >= 0 && ms <= 60'000) ? ms : fallback;
}

[[noreturn]] void TerminateNow(int code) {
    std::fflush(stdout);
    runtime_logdrain_flush(3000);
    const char* mode = std::getenv("BB_EXIT_MODE");
    if (mode && std::strcmp(mode, "exit") == 0) {
        std::_Exit(code);
    }
    BbPlatform::TerminateProcessNow(static_cast<unsigned>(code));
}
}

#ifdef BB_PGO_GENERATE
#ifdef __clang__
extern "C" int __llvm_profile_write_file(void);
extern "C" void __llvm_profile_reset_counters(void);
static void ProfileDump() {
    __llvm_profile_write_file();
}
static void ProfileReset() {
    __llvm_profile_reset_counters();
}
#else
extern "C" void __gcov_dump(void);
extern "C" void __gcov_reset(void);
static void ProfileDump() {
    __gcov_dump();
}
static void ProfileReset() {
    __gcov_reset();
}
#endif
static void StartProfileWriter() {
    std::thread([] {
        Common::SetCurrentThreadName("bb:pgo");
        for (;;) {
            std::this_thread::sleep_for(std::chrono::seconds(30));
            ProfileDump();
            ProfileReset();
            std::printf("PGO: profile written\n");
        }
    }).detach();
}
#endif

extern "C" void bbgpu_party_data_start(const char* app0, const char* user_dir) {
    coop::gamedata::StartBackground(app0 ? app0 : "", user_dir ? user_dir : "");
}
extern "C" int bbgpu_init(const BbGpuConfig* config) {
    BbSettings::Load();
    Shader::RegisterSrtFaultHandler();
#ifdef BB_PGO_GENERATE
    StartProfileWriter();
#endif
    BbSampler::Start();
    BbFreeze::SetStateReporter([] {
        if (presenter) {
            presenter->ReportState();
        }
        BbPoolGuard::ReportState();
    });
    g_sdk_version = config->sdk_version;
#ifdef _WIN32
    if (config->user_dir && !std::getenv("BB_GPU_USER_DIR")) _putenv_s("BB_GPU_USER_DIR", config->user_dir);
#else
    if (config->user_dir) setenv("BB_GPU_USER_DIR", config->user_dir, 0);
#endif
    Core::Emulator::FillElfInfo(*config);
    const std::string title = config->title ? config->title : "Bloodborne";
    const s32 width = config->width, height = config->height;
    g_window_thread = std::thread([title, width, height] {
        Common::SetCurrentThreadName("bb:window");
        auto* window = new Frontend::WindowSDL(width, height, title.c_str());
        {
            std::scoped_lock lock{g_window_mutex};
            g_window = window;
            g_window_ready = true;
        }
        g_window_cv.notify_all();
        while (window->PollEvents()) {
            BbLatency::NotePump();
            SDL_WaitEventTimeout(nullptr, 2);
        }
        LOG_INFO(Frontend, "Window closed by user");
        Vulkan::Streamline::NoteExit();
        const auto exit_started = std::chrono::steady_clock::now();
        const long watchdog_ms = EnvMs("BB_EXIT_WATCHDOG_MS", 4000);
        std::thread([watchdog_ms] {
            std::this_thread::sleep_for(std::chrono::milliseconds(watchdog_ms));
            std::printf("Exit: watchdog ended the process after %ld ms\n", watchdog_ms);
            TerminateNow(0);
        }).detach();
        std::atomic<bool> cache_saved{false};
        std::thread([&cache_saved] {
            Vulkan::PipelineCache::SaveAllForShutdown();
            cache_saved.store(true, std::memory_order_release);
            cache_saved.notify_all();
        }).detach();
        if (SDL_Window* sdl_window = window->GetSDLWindow()) {
            SDL_SetWindowFullscreen(sdl_window, false);
            SDL_HideWindow(sdl_window);
        }
        if (presenter) {
            presenter->WaitForSubmittedWork(u64(EnvMs("BB_EXIT_GPU_WAIT_MS", 1500)) * 1'000'000ull);
        }
        bool saved = cache_saved.load(std::memory_order_acquire);
        while (!saved) {
            cache_saved.wait(false, std::memory_order_acquire);
            saved = cache_saved.load(std::memory_order_acquire);
        }
        std::printf("Exit: clean shutdown in %lld ms\n",
                    static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                               std::chrono::steady_clock::now() - exit_started)
                                               .count()));
        Common::Log::Flush();
        TerminateNow(0);
    });
    g_window_thread.detach();
    {
        std::unique_lock lock{g_window_mutex};
        g_window_cv.wait(lock, [] { return g_window_ready; });
    }
    Core::Loader::SymbolsResolver resolver;
    Libraries::GnmDriver::RegisterLib(&resolver);
    Libraries::VideoOut::RegisterLib(&resolver);
    return 0;
}

namespace Libraries::Kernel { void StartKernelService(); }
extern "C" void bbnet_register(void);
extern "C" void bbnet_initialize(void);
#include "../bbnet.h"
#include "party/party_director.h"
#include "party/coop_hooks.h"
#include "party/lamp_travel.h"
#include "party/hit_effects.h"
#include "party/animated_attachments.h"
#include "party/weapon_clip_groups.h"
#include "party/sounds.h"
#include "party/party_b2.h"
#include "bbport_game_menu.h"
#include "bbport_glyph_screen.h"
#include "bbport_name_entry.h"
extern "C" void bbgpu_start_online(void) {
    const char* online = std::getenv("BB_ONLINE");
    if (online && online[0] == '1') bbnet_initialize();
}
extern "C" void bbgpu_register_kernel(void) {
    Libraries::Kernel::StartKernelService();
    Core::Loader::SymbolsResolver resolver;
    Libraries::Kernel::RegisterEventQueue(&resolver);
    Libraries::AvPlayer::RegisterLib(&resolver);
    const char* online = std::getenv("BB_ONLINE");
    if (online && online[0] == '1') bbnet_register();
}

extern "C" uintptr_t bbgpu_resolve(const char* scoped_nid) {
    if (const uintptr_t party = bbnet_resolve(scoped_nid)) return party;
    const char* hash = std::strchr(scoped_nid, '#');
    const size_t length = hash ? size_t(hash - scoped_nid) : std::strlen(scoped_nid);
    for (const auto& symbol : g_symbols) {
        if (symbol.nid.size() == length && !std::memcmp(symbol.nid.data(), scoped_nid, length)) {
            return uintptr_t(symbol.address);
        }
    }
    return 0;
}

namespace {
struct RepeatedFault {
    u64 rip = 0, address = 0, last_tsc = 0;
    u32 count = 0;
};
thread_local RepeatedFault repeated_fault;

bool FaultRepeats(void* ucontext, void* address) {
    constexpr u64 RepeatCycles = 4'000'000;
    constexpr u32 RepeatLimit = 64;
    auto& r = repeated_fault;
    const u64 rip = reinterpret_cast<u64>(Common::GetRip(ucontext));
    const u64 now = Common::FencedRDTSC();
    if (rip != r.rip || reinterpret_cast<u64>(address) != r.address ||
        now - r.last_tsc > RepeatCycles) {
        r = {rip, reinterpret_cast<u64>(address), now, 0};
        return false;
    }
    r.last_tsc = now;
    if (++r.count < RepeatLimit) {
        return false;
    }
    r.count = 0;
    return true;
}
}

extern "C" int bbgpu_handle_fault(void* ucontext, void* address) {
    if (BbFreeCheck::OnTrapFault(ucontext, reinterpret_cast<std::uint64_t>(address))) {
        return 1;
    }
    if (bb_fault_recovers_only && runtime_fault_recover) {
        return 0;
    }
    if (Core::Signals::Instance()->DispatchAccessViolation(ucontext, address)) {
        if (FaultRepeats(ucontext, address)) {
            runtime_memory_restore_access(ucontext, reinterpret_cast<uintptr_t>(address), 1);
        }
        return 1;
    }
    if (BbFreeCheck::OnStaleTrapFault(reinterpret_cast<std::uint64_t>(address))) {
        return 1;
    }
    return runtime_memory_restore_access(ucontext, reinterpret_cast<uintptr_t>(address), 0);
}

extern "C" void bbnet_online_set_image(unsigned char* image, uint64_t size);
extern "C" void bbgpu_patch_image(unsigned char* image, uint64_t size) {
    bbnet_set_image(image, size);
    bbnet_online_set_image(image, size); // before the engine's hooks change the code it checks
    BbGnmHooks::PatchImage(image, size);
    BbEngine::Install(image, size);
    BbCrashGuards::PatchImage(image, size);  // visy 0.8.0: Scaleform HUD lock + text-layout guard, FMOD sound-ring guard
    coop::HooksInit(image, size);
    BbHiFps::Install();  // visy 0.8.0: high-FPS fixes from droogie/bbhost (lights' blink, water wakes, boxes' OK); after the Live clock and HooksInit
    BbEffectPace::Install();  // effects that count updates, at 30's pace (BB_SFX_PACE) and counted (BB_SFX_COUNT); both off by default
    BbGxQueryGuard::Install();  // every mode: an occlusion query without a handle is skipped (visy CL-9666e3)
    BbPoolGuard::Install();  // every mode: a release list of the graphics block pool that never ends is set aside (BB_POOL_GUARD=0 off)
    BbNavFaces::Install();  // every mode: a navigation face table's old block outlives the readers beside its growth (BB_NAV_FACES=0 off)
    BbGameMenu::PatchImage(image, size);
    BbGlyphScreen::Install();  // the community Chalice glyph list as the altar's native item-list screen
    BbNameEntry::Install();    // the Contract screen's name typed in its own row (no text window)
    BbStallProbe::Install();  // visy 0.8.1: BB_STALL_PROBE, long main-loop frames split into main work / render wait (diagnostic)
    BbLoadTrace::Install();  // visy 0.8.1: BB_LOAD_TRACE, the map load step by step with IO / GPU / CPU counters (diagnostic)
    BbLoadSpeed::Install();  // visy 0.8.1: BB_LOAD_WORKERS / BB_FAST_INFLATE, more post-processor threads, zlib-ng inflate
    BbTexPrereg::Install();  // visy 0.8.2 hitch082: textures registered when the game creates them (BB_TEX_PREREGISTER=0 off)
    BbBufPrereg::Install(); // door082: vertex / index buffers copied to VRAM ahead (BB_BUF_PREUPLOAD=0 off)
    coop::seam::Install();  // visy 0.8.1 seamless join: held / settled loading screen drop, frame-end quiet point
    coop::lamptravel::Install(image, size);
    coop::autohud::Install();  // the auto-hide HUD (visy 0.7.8; setting off by default)
    coop::warper::Install(image, size);  // visy's world warper: solo shader-cache builder, only with BB_WORLD_WARPER
    coop::areacheck::Install();  // the area check: hands-off GPU benchmark, only with BB_AREA_CHECK
    coop::b2::InstallOwnWorldTypeGuard();  // own-world chr type repair, every mode (party save played offline)
    coop::hiteffects::Install();  // 0.3.0 feature hit_effects (mods' hit overlay table; BB_HIT_EFFECTS=0: off)
    coop::clipgroups::Install();  // 0.3.0 feature weapon_clip_groups (mods' weapon clip groups; BB_WEAPON_CLIP_GROUPS=0: off)
    coop::sounds::Install();  // 0.3.0 feature sounds (mods' WAVs for game sound events; BB_SOUNDS=0: off)
    coop::attachments::Install();  // feature animated_attachments (mods' parts in model slots 15 / 16 while a SpEffect is on; BB_ANIMATED_ATTACHMENTS=0: off)
    BbSmoothMenus::Install();  // BB Vulkan c1b77effd: menus and banners between their 30 poses a second (smooth_menus, off by default; BB_SMOOTH_MENUS)
    BbFastFades::Install();  // visy 0.8.1: map load fades twice as fast (fast_fades; BB_FAST_FADES=0 off)
    BbPartsBudget::Install();  // visy 0.8.1: more map parts per frame while the loading screen is up (BB_LOAD_PARTS_BUDGET=0 off)
    if (coop::PartyRequested()) {
        coop::PartyInit(image, size);
        bbnet_start();
    } else {
        coop::chalice::InstallSolo();  // visy 0.8.1: the community Chalice glyph list (chalice_glyphdb, off by default)
    }
    coop::MarkImageHooksDone();  // the party version check hashes the installed hooks after this
}

extern "C" unsigned bbgpu_symbol_count(void) {
    return unsigned(g_symbols.size());
}

namespace Libraries::Kernel {
boost::asio::io_context io_context;
static std::mutex m_asio_req;
static std::condition_variable_any cv_asio_req;
static std::atomic<u32> asio_requests;
static std::jthread service_thread;

void KernelSignalRequest() {
    std::unique_lock lock{m_asio_req};
    ++asio_requests;
    cv_asio_req.notify_one();
}

static void KernelServiceThread(std::stop_token stoken) {
    Common::SetCurrentThreadName("bb:kernel_service");
    while (!stoken.stop_requested()) {
        {
            std::unique_lock lock{m_asio_req};
            cv_asio_req.wait(lock, stoken, [] { return asio_requests != 0; });
            asio_requests.exchange(0);
        }
        if (stoken.stop_requested()) break;
        io_context.run();
        io_context.restart();
    }
}

void StartKernelService() {
    service_thread = std::jthread{KernelServiceThread};
}

int* PS4_SYSV_ABI __Error() {
    return runtime_errno();
}
}

namespace VideoCore {
void LoadRenderDoc() {}
void StartCapture() {}
void EndCapture() {}
void TriggerCapture() {}
void SetOutputDir(const std::filesystem::path&, const std::string&) {}
bool IsRenderDocLoaded() { return false; }
void RequestScreenshot(ScreenshotRequest) {}
u32 ConsumeGameOnlyScreenshotRequests() { return 0; }
u32 ConsumeWithOverlaysScreenshotRequests() { return 0; }
ScreenshotRequests ConsumeScreenshotRequests() { return {}; }
}

extern "C" int bbgpu_overlay_captures_input(void) {
    return BbOverlay::CapturesInput() ? 1 : 0;
}

extern "C" int bbgpu_map_available(void) {
    return BbMapPage::Available() ? 1 : 0;
}

extern "C" void bbgpu_map_toggle(void) {
    BbOverlay::ToggleMap();
}

extern "C" int bbgpu_window_in_background(void) {
    return Frontend::WindowInBackground() ? 1 : 0;
}

extern "C" const char* bbgpu_ime_choices(uint32_t max_length) {
    return BbGameMenu::ImeChoices(max_length);
}

extern "C" void bbgpu_ime_closed(uint32_t max_length, const char* text, int cancelled) {
    BbGameMenu::ImeClosed(max_length, text ? text : "", cancelled != 0);
}

extern "C" int bbgpu_text_input_begin_list(const char* initial, const char* prompt, const char* choices) {
    if (!g_window) return 0;
    std::vector<Frontend::WindowSDL::TextChoice> list;
    for (const char* p = choices ? choices : ""; *p;) {
        const char* end = std::strchr(p, '\n');
        const std::string line(p, end ? size_t(end - p) : std::strlen(p));
        const size_t tab = line.find('\t');
        if (!line.empty()) {  // value TAB label [TAB tab name]
            Frontend::WindowSDL::TextChoice c;
            c.value = line.substr(0, tab);
            if (tab != std::string::npos) {
                const size_t tab2 = line.find('\t', tab + 1);
                c.label = line.substr(tab + 1, tab2 == std::string::npos ? std::string::npos : tab2 - tab - 1);
                if (tab2 != std::string::npos) c.tab = line.substr(tab2 + 1);
            }
            list.push_back(std::move(c));
        }
        if (!end) break;
        p = end + 1;
    }
    g_window->BeginTextInput(initial ? initial : "", prompt ? prompt : "Text", list);
    return 1;
}

extern "C" int bbgpu_text_input_test_queue(const char* keys) {
    if (!g_window || !keys) return 0;
    g_window->QueueTestKeys(keys);
    return 1;
}

extern "C" int bbgpu_text_input_begin(const char* initial, const char* prompt) {
    if (!g_window) return 0;
    std::string name;
    std::size_t limit = 0;
    if (BbNameEntry::Begin(&name, &limit)) {  // the Contract screen's name: typed in its own row, no window
        g_window->BeginTextInput(name, prompt ? prompt : "Text", {}, true, limit);
        return 1;
    }
    g_window->BeginTextInput(initial ? initial : "", prompt ? prompt : "Text");
    return 1;
}

extern "C" int bbgpu_text_input_begin_quiet(const char* initial) {
    if (!g_window) return 0;
    g_window->BeginTextInput(initial ? initial : "", "Search", {}, true);
    return 1;
}

extern "C" int bbgpu_text_input_is_active(void) {
    return g_window && g_window->IsTextInputActive();
}

extern "C" int bbgpu_text_input_test_type(const char* keys) {
    if(!g_window || !keys) return 0;
    g_window->TestType(keys);
    return 1;
}

extern "C" int bbgpu_text_input_poll(char* out, uint64_t size) {
    if (!g_window) return 2;
    std::string text;
    const int state = g_window->PollTextInput(text);
    if (size) {
        const size_t n = std::min<size_t>(text.size(), size - 1);
        std::memcpy(out, text.data(), n);
        out[n] = 0;
    }
    return state;
}


extern "C" const char *bbgpu_ime_preset(uint32_t max_length) { return BbGameMenu::ImePreset(max_length); }
