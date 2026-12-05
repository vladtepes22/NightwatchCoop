// bbport: render pass statistics (BB_FRAME_STATS=1): passes begun, and the code that ended a pass
// before the next one (a barrier, copy, dispatch or submission cut needs the pass closed). Each
// break costs a store and reload of the attachments on tiled GPUs and a drain on all, so the
// sites that break most are where passes could be merged. Counted per 5 s window, printed with
// the frame stats; sites are return addresses (symbolize against bb-probe.exe).
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>

#include "bbport_toggles.h"

#ifdef _WIN32
extern "C" char __ImageBase; // the module this code is linked into (lld / MinGW)
#endif

namespace BbPassStats {

inline std::atomic<std::uint64_t> begun{0};      ///< render passes started
inline std::atomic<std::uint64_t> next_pass{0};  ///< ended by the next pass (other targets)
inline std::atomic<std::uint64_t> resumed{0};    ///< continued after a command buffer cut
constexpr std::size_t Sites = 64;
inline std::array<std::atomic<std::uintptr_t>, Sites> site{};
inline std::array<std::atomic<std::uint64_t>, Sites> count{};
inline std::atomic<std::uint64_t> other_sites{0};
/// Set by a helper that ends passes for its callers (FlushBarriers): its caller is the site.
inline thread_local void* via = nullptr;
struct Via {
    explicit Via(void* at) : saved{via} { via = at; }
    ~Via() { via = saved; }
    void* saved;
};

/// A pass ended by code at `at` (not by the next pass).
inline void NoteBreak(void* at) {
    const auto key = reinterpret_cast<std::uintptr_t>(at);
    std::size_t i = (key >> 4) % Sites;
    for (std::size_t probe = 0; probe < Sites; ++probe, i = (i + 1) % Sites) {
        std::uintptr_t current = site[i].load(std::memory_order_relaxed);
        if (current == 0 && site[i].compare_exchange_strong(current, key, std::memory_order_relaxed)) {
            current = key;
        }
        if (current == key) {
            count[i].fetch_add(1, std::memory_order_relaxed);
            return;
        }
    }
    other_sites.fetch_add(1, std::memory_order_relaxed);
}

/// One line per window: passes per frame and the top break sites (module base subtracted: symbolize against the module, bb-probe.exe).
inline void Report(double frames) {
#ifdef _WIN32
    const auto image_base = reinterpret_cast<std::uintptr_t>(&__ImageBase);
#else
    const std::uintptr_t image_base = 0;
#endif
    const std::uint64_t passes = begun.exchange(0);
    if (!passes || frames <= 0) {
        return;
    }
    std::array<std::pair<std::uint64_t, std::uintptr_t>, Sites> top{};
    std::uint64_t breaks = 0;
    for (std::size_t i = 0; i < Sites; ++i) {
        const std::uint64_t n = count[i].exchange(0);
        top[i] = {n, site[i].load(std::memory_order_relaxed)};
        breaks += n;
    }
    breaks += other_sites.load();
    std::sort(top.begin(), top.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::printf("Render passes: %.1f/frame begun, %.1f resumed after a cut; ended by the next pass %.1f, "
                "by other work %.1f/frame:",
                passes / frames, resumed.exchange(0) / frames, next_pass.exchange(0) / frames,
                breaks / frames);
    for (std::size_t i = 0; i < 8 && top[i].first; ++i) {
        std::printf(" mod+%#llx %.1f;", static_cast<unsigned long long>(top[i].second - image_base),
                    top[i].first / frames);
    }
    std::printf("\n");
    other_sites.store(0);
}

} // namespace BbPassStats
