// SPDX-License-Identifier: GPL-3.0-or-later
// Smooth menus: Scaleform steps its movies 30 times a second whatever the frame rate, so menus, area titles and banners
// jump between 30 poses. Between two steps the capture gets a blend of the last two poses, and right after it the nodes
// have the game's own pose again: the game's code and the next step never see a blended one. What moves is therefore
// shown up to one movie frame (1/30 s) late; what the game's code sets itself (cursor, bars, text) is not delayed.
// From BB Vulkan c1b77effd (its HUD bars are not part of this); the rules and how nodes are found: _rules.h.
//
//   BB_SMOOTH_MENUS=0/1    over bbport.ini smooth_menus (off by default)
//   BB_SMOOTH_MENUS_LOG=1  a line every 10 s, and every change of a movie another thread has locked
//
// Safety: only movies whose lock this thread holds (the Advance job +0x1f58e50 takes the wrapper's mutex; the HUD update
// takes it too, BB_SF_MOVIE_LOCK); code that takes no lock is kept out of a movie's nodes for the length of a blend
// (Gate); and the first thing that is not as expected ends the blending for this run.
#include "bbport_smooth_menus.h"

#include "bbport_crash_guards.h"
#include "bbport_settings.h"
#include "bbport_smooth_menus_rules.h"
#include "party/coop_hooks.h"
#include "party/game_state.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace BbSmoothMenus {
namespace {
using ull = unsigned long long;

constexpr u64 kStepCall = 0x217a6, kAdvanceFrame = 0x227c0; // MovieImpl::Advance's step to the next frame
constexpr u64 kCaptureCall = 0x219ba, kCapture = 0x21a70;   // and its capture
constexpr u64 kSetMatrix = 0xde6a0;
// A node made, about to change, put on the list for the capture's propagate pass, destroyed.
constexpr u64 kCreate = 0x848d0, kGetWritable = 0x82a70, kPropagate = 0x82a40, kDestroy = 0x82790;
constexpr u64 kMovieRoot = 0x88, kMovieRemainder = 0x270, kMovieFrameTime = 0x274, kMovieContext = 0x5350;

using StepFn = void(BB_COOP_SYSV*)(u64 movie, u8 next, float position);
using CaptureFn = void(BB_COOP_SYSV*)(u64 movie, u8 wait);
using SetMatrixFn = void(BB_COOP_SYSV*)(u64 entry, const float* matrix);
using WritableFn = u8*(BB_COOP_SYSV*)(u64 entry, u32 changes);
using CreateFn = u64(BB_COOP_SYSV*)(u64 ctx, u64 data);
using EntryFn = void(BB_COOP_SYSV*)(u64 entry);
WritableFn writable_game = nullptr;
CreateFn create_game = nullptr;
EntryFn destroy_game = nullptr, propagate_game = nullptr;

std::atomic<bool> installed{false}, broken{false};
bool log_on = false;

bool Wanted() {
    return installed.load(std::memory_order_acquire) && !broken.load(std::memory_order_relaxed) &&
           BbSettings::Get().smooth_menus.load(std::memory_order_relaxed);
}
void Break(const char* what) {
    if (broken.exchange(true)) return;
    std::printf("Smooth menus: OFF for this run: %s is not as expected\n", what);
    std::fflush(stdout);
}

struct Gate;
bool Enter(Gate& g);
void Leave(Gate& g);
Gate& GateOf(u64 ctx);

struct Game {
    Gate* gate = nullptr;
    bool Hold(u64 ctx) {
        gate = &GateOf(ctx);
        return Enter(*gate);
    }
    void Release() { Leave(*gate); }
    bool SafeRead(u64 at, void* to, std::size_t n) { return coop::SafeRead(at, to, n); }
    void SetPlace(u64 entry, const float (&place)[8]) {
        reinterpret_cast<SetMatrixFn>(coop::Guest(kSetMatrix))(entry, place);
    }
    void SetColour(u64 entry, const float (&colour)[8]) { // as the game writes it (+0x762)
        if (u8* data = writable_game(entry, kChangeColour)) std::memcpy(data + kDataColour, colour, sizeof colour);
    }
};

// ---- The movies. A state is used under its movie's lock; a movie gone leaves its state until the sweep. ----
struct State {
    Movie movie;
    u64 used = 0;
};
std::mutex states_mutex;
std::unordered_map<u64, std::shared_ptr<State>> states;
u64 uses = 0;

std::shared_ptr<State> StateOf(u64 movie, bool make) {
    std::scoped_lock lock(states_mutex);
    const auto it = states.find(movie);
    if (it == states.end() && !make) return nullptr;
    if (it == states.end() && states.size() >= 64)
        std::erase_if(states, [](const auto& s) { return s.second->used + 4096 < uses; });
    auto& s = it != states.end() ? it->second : states[movie];
    if (!s) s = std::make_shared<State>();
    s->used = ++uses;
    return s;
}
bool Locked(u64 movie) {
    return BbCrashGuards::MovieLock(movie) == int(BbScaleform::LockResult::kAlreadyHeld);
}

// ---- One thread at a time in a movie's nodes. The movie's lock is not enough: some menu code changes texts and shows or
// hides clips without it while the Advance job runs (seen in the first test run: 1 change in 10,000). The game's four ways
// to make, change, list and destroy a node wait for a blend of their movie, and a blend waits for them. A wait that
// does not end (a lock order we do not know) goes ahead and turns the blending off. ----
struct Gate {
    std::atomic<const void*> owner{nullptr};
    int depth = 0; // the owner's
};
Gate gates[64];
thread_local char this_thread;
std::atomic<u64> gate_waits{0};
constexpr auto kGateWait = std::chrono::milliseconds(100);

Gate& GateOf(u64 ctx) { return gates[(ctx >> 4) * 0x9e3779b97f4a7c15ull >> 58]; }

bool Enter(Gate& g) {
    if (g.owner.load(std::memory_order_relaxed) != &this_thread) {
        const void* none = nullptr;
        if (!g.owner.compare_exchange_strong(none, &this_thread, std::memory_order_acquire)) {
            gate_waits.fetch_add(1, std::memory_order_relaxed);
            const auto until = std::chrono::steady_clock::now() + kGateWait;
            do {
                if (std::chrono::steady_clock::now() > until) return false;
                std::this_thread::yield();
                none = nullptr;
            } while (!g.owner.compare_exchange_weak(none, &this_thread, std::memory_order_acquire));
        }
    }
    ++g.depth;
    return true;
}
void Leave(Gate& g) {
    if (--g.depth == 0) g.owner.store(nullptr, std::memory_order_release);
}

/// Around one of the game's own node calls.
struct NodeCall {
    Gate& gate;
    bool in;
    explicit NodeCall(u64 ctx) : gate(GateOf(ctx)), in(Enter(gate)) {
        if (!in) Break("how long a movie is held");
    }
    ~NodeCall() {
        if (in) Leave(gate);
    }
    NodeCall(const NodeCall&) = delete;
};

std::atomic<u64> total_steps{0}, total_captures{0}, total_nodes{0}, total_jumps{0}, total_dropped{0}, total_kept{0},
    unlocked{0}, blend_ns{0}, blend_max_ns{0}, foreign{0}, checked{0};

void Add(const Counts& c) {
    total_steps += c.steps, total_captures += c.captures, total_nodes += c.nodes, total_jumps += c.jumps;
    total_dropped += c.dropped, total_kept += c.kept;
}
void Report() {
    std::printf("Smooth menus: %llu timeline steps, %llu captures blended (%llu nodes); %llu jumps left as they are, %llu "
                "nodes let go, %llu changed during a capture; %llu steps without the movie's lock left alone; %.1f us a "
                "blended capture (longest %.0f), the game's own included; %llu waits for a movie's nodes%s\n",
                ull(total_steps), ull(total_captures), ull(total_nodes), ull(total_jumps), ull(total_dropped),
                ull(total_kept), ull(unlocked), total_captures ? double(blend_ns) / 1000.0 / double(total_captures) : 0.0,
                double(blend_max_ns) / 1000.0, ull(gate_waits),
                broken ? "; OFF since something was not as expected" : "");
    if (log_on)
        std::printf("Smooth menus: %llu node changes checked, %llu while another thread had the movie's lock\n",
                    ull(checked), ull(foreign));
    std::fflush(stdout);
}
void Tick() {
    if (!log_on) return;
    static std::atomic<long long> last{0};
    const long long now =
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    long long was = last.load(std::memory_order_relaxed);
    if (now - was >= 10 && last.compare_exchange_strong(was, now) && was) Report();
}

// ---- The hooks ----
BB_COOP_SYSV void StepHook(u64 movie, u8 next, float position) {
    const auto run = [&] { reinterpret_cast<StepFn>(coop::Guest(kAdvanceFrame))(movie, next, position); };
    if (!Wanted()) return run();
    if (!Locked(movie)) {
        unlocked.fetch_add(1, std::memory_order_relaxed);
        return run();
    }
    const auto state = StateOf(movie, true);
    Game game;
    Counts counts;
    if (const char* wrong = state->movie.Step(game, movie + kMovieContext, Rd(movie + kMovieRoot), counts, run)) Break(wrong);
    Add(counts);
}

BB_COOP_SYSV void CaptureHook(u64 movie, u8 wait) {
    const auto run = [&] { reinterpret_cast<CaptureFn>(coop::Guest(kCapture))(movie, wait); };
    if (!Wanted()) return run();
    const auto state = StateOf(movie, false);
    if (!state || !Locked(movie)) return run();
    float remainder, frame_time;
    std::memcpy(&remainder, Bytes(movie + kMovieRemainder), 4);
    std::memcpy(&frame_time, Bytes(movie + kMovieFrameTime), 4);
    Game game;
    Counts counts;
    const auto start = std::chrono::steady_clock::now();
    if (const char* wrong = state->movie.Capture(game, movie + kMovieContext, remainder, frame_time, counts, run)) Break(wrong);
    if (counts.captures) {
        const u64 ns = u64(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
        blend_ns += ns;
        u64 longest = blend_max_ns.load(std::memory_order_relaxed);
        while (ns > longest && !blend_max_ns.compare_exchange_weak(longest, ns)) {}
    }
    if (counts.captures && total_captures == 0) {
        std::printf("Smooth menus: movie %#llx is the first shown between two of its frames\n", ull(movie));
        std::fflush(stdout);
    }
    Add(counts);
    Tick();
}

u64 ContextOf(u64 entry) { return Rd(Rd((entry & BbScaleform::kPageMask) + kPageSnapshot) + kSnapshotContext); }

BB_COOP_SYSV u8* WritableHook(u64 entry, u32 changes) {
    const u64 ctx = ContextOf(entry);
    if (log_on) {
        checked.fetch_add(1, std::memory_order_relaxed);
        if (BbCrashGuards::MovieLock(ctx - kMovieContext) == int(BbScaleform::LockResult::kTimedOut)) {
            const u64 n = foreign.fetch_add(1) + 1;
            if (n <= 16 || (n & (n - 1)) == 0) {
                std::printf("Smooth menus: a node of movie %#llx changed (%#x) from guest +0x%llx while another thread "
                            "has its lock (%llu so far)\n", ull(ctx - kMovieContext), changes,
                            ull(reinterpret_cast<u64>(__builtin_return_address(0)) - coop::Guest(0)), ull(n));
            }
        }
    }
    const NodeCall call(ctx);
    return writable_game(entry, changes);
}
BB_COOP_SYSV u64 CreateHook(u64 ctx, u64 data) {
    const NodeCall call(ctx);
    return create_game(ctx, data);
}
BB_COOP_SYSV void DestroyHook(u64 entry) {
    const NodeCall call(ContextOf(entry));
    destroy_game(entry);
}
BB_COOP_SYSV void PropagateHook(u64 entry) {
    const NodeCall call(ContextOf(entry));
    propagate_game(entry);
}

/// The code the layout was read from is the one we know.
bool SitesMatch() {
    return coop::CallsTo(kStepCall, kAdvanceFrame) && coop::CallsTo(kCaptureCall, kCapture) &&
           coop::MatchesOriginal(0x2179a, {0xbe, 0x01, 0x00, 0x00, 0x00, 0x4c, 0x89, 0xf7, 0xc5, 0xf8, 0x28, 0xc1}) &&
           coop::MatchesOriginal(0x219c5, {0xc4, 0xc1, 0x7a, 0x10, 0x86, 0x74, 0x02, 0x00, 0x00}) &&
           coop::MatchesOriginal(0x84bf0, {0x48, 0x8b, 0x8f, 0xd0, 0x00, 0x00, 0x00, 0x48, 0x8b, 0x41, 0x28}) &&
           coop::MatchesOriginal(0x82aa2, {0x4c, 0x8b, 0x68, 0x20, 0x48, 0x8b, 0x0b}) &&
           coop::MatchesOriginal(kSetMatrix, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53, 0x48, 0x89, 0xf3, 0x49, 0x89, 0xfe});
}
} // namespace

bool Running() { return installed.load(std::memory_order_acquire) && !broken.load(std::memory_order_relaxed); }

void Install() {
    if (!BbSettings::Get().smooth_menus) {
        std::printf("Smooth menus: off\n");
        return;
    }
    const char* e = std::getenv("BB_SMOOTH_MENUS_LOG");
    log_on = e && e[0] == '1';
    if (!BbCrashGuards::MovieLockOn()) {
        std::printf("Smooth menus: off: they need the movie lock (BB_SF_MOVIE_LOCK)\n");
        return;
    }
    if (!SitesMatch()) {
        std::printf("Smooth menus: off: the game's executable differs\n");
        return;
    }
    // "hifps:": presentation only, so not part of what a party compares (party_link.cpp).
    const bool ok =
        coop::ReplacePrologue(kGetWritable, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x50},
                              reinterpret_cast<const void*>(&WritableHook), reinterpret_cast<void**>(&writable_game),
                              "hifps: smooth menus: node change") &&
        coop::ReplacePrologue(kCreate, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x50},
                              reinterpret_cast<const void*>(&CreateHook), reinterpret_cast<void**>(&create_game),
                              "hifps: smooth menus: node made") &&
        coop::ReplacePrologue(kDestroy, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53,
                                         0x48, 0x83, 0xec, 0x18},
                              reinterpret_cast<const void*>(&DestroyHook), reinterpret_cast<void**>(&destroy_game),
                              "hifps: smooth menus: node destroyed") &&
        coop::ReplacePrologue(kPropagate, {0x48, 0x89, 0xf8, 0x48, 0x25, 0x00, 0xf0, 0xff, 0xff, 0x48, 0x8b, 0x40, 0x18},
                              reinterpret_cast<const void*>(&PropagateHook), reinterpret_cast<void**>(&propagate_game),
                              "hifps: smooth menus: node listed") &&
        coop::HookCallSite(kCaptureCall, kCapture, reinterpret_cast<const void*>(&CaptureHook), "hifps: smooth menus: capture") &&
        coop::HookCallSite(kStepCall, kAdvanceFrame, reinterpret_cast<const void*>(&StepHook), "hifps: smooth menus: step");
    // Hooks that went in without the others only pass the game's calls on.
    installed.store(ok, std::memory_order_release);
    if (ok) std::atexit(&Report);
    std::printf("Smooth menus: %s\n", ok ? "on (shown up to one 30 FPS frame later)" : "NOT hooked: off");
}

} // namespace BbSmoothMenus
