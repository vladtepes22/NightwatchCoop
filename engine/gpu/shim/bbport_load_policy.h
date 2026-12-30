// SPDX-License-Identifier: GPL-3.0-or-later
// Pure rules of the 0.8.1 loading speed-ups (loadux081), unit-tested in tests/test_fast_loading.cpp.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace bbport::loadpolicy {

/// Unpaced loading screen: a real frame (drawn and flipped) is due when `period_ns` have passed since the last one.
inline bool DrawDue(std::int64_t now_ns, std::int64_t last_draw_ns, std::int64_t period_ns) {
    return last_draw_ns == 0 || now_ns - last_draw_ns >= period_ns;
}

/// Resource post-processor threads when BB_LOAD_WORKERS is unset: min(4, max(3, usable CPUs - 2)) (never below the
/// game's own 3). 0 when the ini / launcher switch is off.
inline unsigned DefaultWorkers(unsigned usable_cpus, bool enabled) {
    if (!enabled) return 0;
    const unsigned spare = usable_cpus > 2 ? usable_cpus - 2 : 0;
    return std::min(4u, std::max(3u, spare));
}

/// BB_LOAD_WORKERS: unset / empty = `fallback` (the default above); "0" / "off" / "false" = 0 (the game's own);
/// a number = that many (1..8).
inline unsigned ParseWorkers(const char* v, unsigned fallback) {
    if (!v || !*v) return fallback;
    if (!std::strcmp(v, "off") || !std::strcmp(v, "false")) return 0;
    const long n = std::strtol(v, nullptr, 10);
    return n <= 0 ? 0 : unsigned(std::min<long>(n, 8));
}

/// Faster fades: a fade's remaining time counts down by the game's own step each frame. Given the remaining time seen
/// at the previous frame start (`prev`) and now (`now`), the extra amount to take off so the fade runs `factor`
/// times as fast, or 0 when this is not a running countdown (a new fade started, the same value, a jump). The
/// result never takes `now` to 0 (the game ends the fade itself) and one step never exceeds `max_step` seconds.
inline float FadeExtra(float prev, float now, float factor, float max_step) {
    if (!(factor > 1.0f) || !(prev > 0.0f) || !(now > 0.0f) || !(now < prev)) return 0.0f;
    const float step = prev - now;
    if (step > max_step) return 0.0f;
    const float extra = step * (factor - 1.0f);
    return std::min(extra, now * 0.9f);
}

/// The loading screen watchdog (bbport_load_trace.cpp): seconds a loading screen has stood still (StandStill) at which its
/// `dump_no`-th report (1..3) is due: `limit_s`, then 120 s and another 240 s later. 0 when no more reports are due.
inline double WatchDumpAt(double limit_s, int dump_no) {
    if (dump_no < 1 || dump_no > 3) return 0.0;
    return limit_s + (dump_no >= 2 ? 120.0 : 0.0) + (dump_no >= 3 ? 240.0 : 0.0);
}

/// BB_LOAD_WATCH_S: the first report's delay in seconds; unset / bad / outside 1..3600 = 40.
inline double ParseWatchLimit(const char* v) {
    if (!v || !*v) return 40.0;
    const double x = std::atof(v);
    return x >= 1.0 && x <= 3600.0 ? x : 40.0;
}

/// Since when a loading screen has stood still. Progress is: a new step of the load, a shader built, a cutscene playing over
/// it, or another MiB of game files read (a slow disk brings that many times over; a file the game opens again every
/// frame because it is damaged does not). Times in seconds, any origin.
class StandStill {
public:
    void Begin(double now) {
        since_ = now;
        first_ = true;
    }
    /// Seconds without progress, after this look.
    double Look(double now, std::uint64_t bytes, std::uint64_t compiles, int step, bool cutscene) {
        if (first_ || cutscene || step != step_ || compiles != compiles_ || bytes >= bytes_ + (1u << 20)) {
            first_ = false;
            since_ = now;
            bytes_ = bytes, compiles_ = compiles, step_ = step;
        }
        return now - since_;
    }

private:
    double since_ = 0;
    std::uint64_t bytes_ = 0, compiles_ = 0;
    int step_ = 0;
    bool first_ = true;
};

/// The watchdog without the rest of the load trace (nothing is logged unless a loading screen stands still). The one
/// switch for "on by default": BB_LOAD_WATCH=1 / 0 always wins; BB_LOAD_TRACE brings the watchdog with it.
constexpr bool kWatchByDefault = true;
inline bool WatchOn(const char* v, bool by_default = kWatchByDefault) {
    if (!v || !*v) return by_default;
    return std::strcmp(v, "0") != 0 && std::strcmp(v, "off") != 0 && std::strcmp(v, "false") != 0;
}

/// Entries of a ring queue of the game's file manager (0x1035E90: tail + size - head, modulo size); 0 for a bad one.
inline int RingCount(int head, int tail, int size) {
    if (size <= 0 || head < 0 || tail < 0 || head >= size || tail >= size) return 0;
    return (tail - head + size) % size;
}

/// What the game's file manager does with a file's result code (0xF80F26 and its table at 0xF81000): read (1, 5), go on
/// without the file (-0x100..-0xFE: not found and the like), ask for it again next frame (-0xFD, -0xFC), or nothing (2 and
/// -0xF7 are steps on the way of a healthy file; any other leaves it "loading").
enum class FileResult { kRead, kWithout, kAgain, kStep, kUnknown };
inline FileResult ClassifyFileResult(int code) {
    if (code == 1 || code == 5) return FileResult::kRead;
    if (code >= -0x100 && code <= -0xfe) return FileResult::kWithout;
    if (code == -0xfd || code == -0xfc) return FileResult::kAgain;
    if (code == 2 || code == -0xf7) return FileResult::kStep;
    return FileResult::kUnknown;
}

/// The last result code of each file (by the address of its cap), for the stuck loading screen's report. One writer (the
/// main thread), any reader; two files in one slot: the later one stays. Cheap enough for every event of a load.
class LastResults {
public:
    void Note(std::uint64_t cap, int code) {
        if (!cap) return;
        Slot& s = slots_[Index(cap)];
        s.cap.store(0, std::memory_order_relaxed);
        s.code.store(code, std::memory_order_release);
        s.cap.store(cap, std::memory_order_release);
    }
    /// 0: none seen.
    int Of(std::uint64_t cap) const {
        const Slot& s = slots_[Index(cap)];
        if (!cap || s.cap.load(std::memory_order_acquire) != cap) return 0;
        const int code = s.code.load(std::memory_order_acquire);
        return s.cap.load(std::memory_order_relaxed) == cap ? code : 0;
    }

private:
    static constexpr std::size_t kSlots = 8192;
    static std::size_t Index(std::uint64_t cap) { return std::size_t((cap >> 4) * 0x9e3779b97f4a7c15ull >> 51); }
    struct Slot {
        std::atomic<std::uint64_t> cap{0};
        std::atomic<int> code{0};
    };
    Slot slots_[kSlots];
};

/// What a last result says about a file that still counts as "loading", in the report's words.
inline const char* LastResultText(int code) {
    if (code == 0) return "none yet";
    if (code == 2) return "being read";
    if (code == -0xf7) return "the game has no memory left for it";
    switch (ClassifyFileResult(code)) {
    case FileResult::kRead: return "read";
    case FileResult::kWithout: return "goes on without it";
    case FileResult::kAgain: return "failed, asked for again";
    default: return "a result the game ignores";
    }
}

}  // namespace bbport::loadpolicy
