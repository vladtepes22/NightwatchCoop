// SPDX-License-Identifier: GPL-3.0-or-later
// BB_CSM_RATE=<Hz>: the main view's far sun shadow cascades (2 and 3) are drawn at most <Hz> times a second,
// at most one of them a frame, and at once when the camera, the light, the splits or the atlas changed
// (csm_cadence_rules.h; idea, thresholds and addresses: bbhost d30c49734). Off unless set: no hook is placed.
//
// The game draws the four cascades in a loop into a 2x2 atlas and clears the whole atlas at cascade 0. A
// cascade left out keeps its quadrant, and its matrix in the shadow manager (+0x750, world to atlas; the
// shadow pass joins it with the current camera), as both are written by its own turn of the loop only. So the
// clear becomes one of the drawn quadrant alone: a packet in the command stream (bbport_csm_clear.h).
//
// Offsets are plain eboot.elf addresses (first PT_LOAD at VA 0).
#include "csm_cadence.h"
#include "bbport_csm_clear.h"
#include "bbport_settings.h"
#include "csm_cadence_rules.h"
#include "engine_hooks.h"
#include "engine_state.h"
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <span>

namespace BbEngine::CsmCadence {
namespace {
#define GUEST_ABI __attribute__((sysv_abi))

// The cascades' draw: r8 the view, r9d its index (0 = the main view).
constexpr std::size_t kDraw = 0x229cb70;
constexpr std::uint8_t kDrawEntry[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                       0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0xd8, 0x09, 0x00, 0x00};
// The top of its loop: mov rdx, [rbp-0x998]; vmovaps xmm0, [rdx]; vmovaps [rbp-0xc0], xmm0. The loop's one
// branch back goes to its first byte.
constexpr std::size_t kLoopTop = 0x229cfc0, kLoopExit = 0x229d26d;
constexpr std::uint8_t kLoopTopCode[] = {0x48, 0x8b, 0x95, 0x68, 0xf6, 0xff, 0xff, 0xc5, 0xf8, 0x28,
                                         0x02, 0xc5, 0xf8, 0x29, 0x85, 0x40, 0xff, 0xff, 0xff};
constexpr std::uint8_t kLoopEndCode[] = {0x41, 0x83, 0xfe, 0x04, 0x0f, 0x85, 0x53, 0xfd, 0xff, 0xff};
constexpr std::size_t kLoopEnd = 0x229d263;
// The cascade range function (rdi manager, rdx the view's camera, rcx the light's direction, r8d cascade):
// its first call in the loop has this frame's splits and camera. graphics.cpp's overlap hook sits at its tail.
constexpr std::size_t kRange = 0xeac540;
constexpr std::uint8_t kRangeEntry[] = {0xc5, 0xf8, 0x28, 0x02, 0xc5, 0xf8, 0x29, 0x06, 0xc5,
                                        0xf8, 0x28, 0x42, 0x10, 0xc5, 0xf8, 0x29, 0x46, 0x10};
constexpr std::size_t kRangeCall = 0x229d064;
constexpr std::uint8_t kRangeCallCode[] = {0xe8, 0xd7, 0xf4, 0xc0, 0xfe};
// A projector's set-up (rdi projector, rsi the pass' state, GX context at +8): matrices, then with
// projector +0x118 set the whole clear of its atlas. 0xeacbe5 sets +0x118 for cascade 0 alone.
constexpr std::size_t kProjector = 0xeb0d90;
constexpr std::uint8_t kProjectorEntry[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                            0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x88, 0x00, 0x00, 0x00};
constexpr std::size_t kClearSet = 0xeacbe5;
constexpr std::uint8_t kClearSetCode[] = {0x0f, 0x94, 0x87, 0x18, 0x01, 0x00, 0x00};
constexpr std::size_t kProjectorCall = 0xeacbf9;
constexpr std::uint8_t kProjectorCallCode[] = {0xe8, 0x92, 0x41, 0x00, 0x00};
// The texture's depth view by slice (rdi texture, esi slice), as the whole clear gets it.
constexpr std::size_t kDepthView = 0x219f700;
constexpr std::uint8_t kDepthViewEntry[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53, 0x41, 0x89, 0xf6, 0x48, 0x89, 0xfb};

constexpr std::size_t kManagerOfView = 0x1320, kSunShadows = 0x296c;          // in the view
constexpr std::size_t kProjectors = 0x130, kSplits = 0x6d0;                   // in the manager
constexpr std::size_t kAtlasW = 0xf0, kAtlasH = 0xf4, kTexture = 0x100, kClear = 0x118, kShift = 0x119; // projector
constexpr std::size_t kContextOfPass = 8, kCommands = 0x10, kClearDepth = 0xb650; // GX context: DCB, HTILE's clear depth
constexpr std::size_t kTargetOfView = 0x10;                                   // the Gnm depth target's registers

SkipData g_skip;
std::unique_ptr<Cadence> g_cadence;
std::uint64_t g_image = 0;
std::atomic<std::uint64_t> g_manager{0}, g_texture{0};
std::atomic<bool> g_off{false};
std::atomic<std::uint64_t> g_asked{0};
std::uint64_t g_lost_seen = 0;
int g_lost_streak = 0;
constexpr int kLostStreak = 120;

struct Counts {
    std::uint64_t frames = 0, why[2][WhyCount] = {};
} g_counts;
double g_reported = 0;
constexpr double kReportSeconds = 30;

template <typename T> T Read(std::uint64_t at) {
    T v;
    std::memcpy(&v, reinterpret_cast<const void*>(at), sizeof v);
    return v;
}
double Now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
void TurnOff(const char* why) {
    if (!g_off.exchange(true)) host_log("Sun shadow cadence: off for this run, every cascade every frame again: %s", why);
}

void Report(double now) {
    if (g_reported == 0) g_reported = now;
    const double seconds = now - g_reported;
    if (seconds < kReportSeconds) return;
    const auto& s = BbCsm::Shared();
    const auto n = [](std::uint64_t v) { return static_cast<unsigned long long>(v); };
    host_log("Sun shadow cadence: %llu frames in %.0f s (%.0f a second)", n(g_counts.frames), seconds,
             double(g_counts.frames) / seconds);
    for (int i = 0; i < 2; ++i) {
        const auto& w = g_counts.why[i];
        host_log("Sun shadow cadence: cascade %d drawn %llu (due %llu, overdue %llu, camera moved %llu, changed %llu), "
                 "left out %llu (still fresh %llu, the other one's turn %llu)",
                 i + 2, n(w[Due] + w[Overdue] + w[Moved] + w[Changed]), n(w[Due]), n(w[Overdue]), n(w[Moved]),
                 n(w[Changed]), n(w[Fresh] + w[Waits]), n(w[Fresh]), n(w[Waits]));
    }
    host_log("Sun shadow cadence: since the start %llu quadrant clears asked, %llu done, atlas image replaced %llu times, "
             "cleared whole %llu times", n(g_asked.load()), n(s.cleared.load()), n(s.lost.load()), n(s.whole.load()));
    g_counts = {};
    g_reported = now;
}

GUEST_ABI std::int64_t OnDraw(std::uint64_t, const std::uint64_t* saved) {
    const std::uint64_t view = saved[1];
    if (!view) return 0;
    const std::uint64_t manager = view + kManagerOfView;
    if (std::uint32_t(saved[0]) != 0) {
        const std::uint64_t main = g_texture.load(std::memory_order_relaxed);
        if (main && manager != g_manager.load(std::memory_order_relaxed) && Read<std::uint8_t>(view + kSunShadows)) {
            const auto projector = Read<std::uint64_t>(manager + kProjectors);
            if (projector && Read<std::uint64_t>(projector + kTexture) == main)
                TurnOff("another view draws into the main view's shadow atlas");
        }
        return 0;
    }
    std::memset(g_skip.skip, 0, sizeof g_skip.skip);
    g_skip.manager = manager;
    g_manager.store(manager, std::memory_order_release);
    return 0;
}

GUEST_ABI std::int64_t OnRange(std::uint64_t, const std::uint64_t* saved) {
    const std::uint64_t manager = saved[5], camera = saved[3], light = saved[2];
    if (std::uint32_t(saved[1]) != 0 || !manager || manager != g_skip.manager || !camera || !light) return 0;
    if (g_off.load(std::memory_order_relaxed)) return 0;
    const auto& status = BbCsm::Shared();
    if (status.bad.load(std::memory_order_relaxed)) return TurnOff("the renderer refused a quadrant's clear"), 0;
    const auto projector = Read<std::uint64_t>(manager + kProjectors);
    if (!projector || Read<std::uint8_t>(projector + kShift) != 1) return 0; // no 2x2 atlas (yet)
    Frame f;
    f.now = Now();
    f.camera = {Read<Vec3>(camera), Read<Vec3>(camera + 0x20), Read<Vec3>(camera + 0x30)};
    f.light = Read<Vec3>(light);
    f.splits = Read<std::array<float, 6>>(manager + kSplits);
    f.atlas_w = Read<std::uint32_t>(projector + kAtlasW);
    f.atlas_h = Read<std::uint32_t>(projector + kAtlasH);
    f.texture = Read<std::uint64_t>(projector + kTexture);
    // A whole clear by the game (seen once at a map load) takes the kept cascades with it, as a new image does: all are
    // drawn again. Every frame for a while: off, below.
    f.lost = status.lost.load(std::memory_order_relaxed) + status.whole.load(std::memory_order_relaxed);
    if (!f.texture) return 0;
    g_lost_streak = f.lost != g_lost_seen ? g_lost_streak + 1 : 0;
    g_lost_seen = f.lost;
    if (g_lost_streak >= kLostStreak) return TurnOff("the atlas does not last from frame to frame"), 0;
    g_texture.store(f.texture, std::memory_order_relaxed);
    const auto why = g_cadence->Decide(f);
    ++g_counts.frames;
    for (int i = 0; i < 2; ++i) {
        g_skip.skip[2 + i] = !Draws(why[i]);
        ++g_counts.why[i][why[i]];
    }
    Report(f.now);
    return 0;
}

/// The packet into the context's command buffer {begin, end, next, callback, its argument}, with the game's own
/// way to get more room.
bool Write(std::uint64_t commands, const std::array<std::uint32_t, BbCsm::kPacketWords>& packet) {
    const auto room = [&] {
        const auto end = Read<std::uint64_t>(commands + 8), next = Read<std::uint64_t>(commands + 0x10);
        return next && end >= next && (end - next) / 4 >= packet.size();
    };
    if (!room()) {
        const auto more = Read<std::uint64_t>(commands + 0x18);
        if (!more || !(Call(more, commands, packet.size(), Read<std::uint64_t>(commands + 0x20)) & 0xff) || !room())
            return false;
    }
    const auto next = Read<std::uint64_t>(commands + 0x10);
    std::memcpy(reinterpret_cast<void*>(next), packet.data(), sizeof packet);
    const std::uint64_t after = next + sizeof packet;
    std::memcpy(reinterpret_cast<void*>(commands + 0x10), &after, sizeof after);
    return true;
}

GUEST_ABI std::int64_t OnProjector(std::uint64_t, const std::uint64_t* saved) {
    const std::uint64_t projector = saved[5], pass = saved[4];
    const std::uint64_t manager = g_manager.load(std::memory_order_acquire);
    if (!projector || !pass || !manager || g_off.load(std::memory_order_relaxed)) return 0;
    unsigned cascade = 0;
    while (cascade < 4 && Read<std::uint64_t>(manager + kProjectors + 8 * cascade) != projector) ++cascade;
    if (cascade == 4 || Read<std::uint8_t>(projector + kShift) != 1) return 0;
    const auto texture = Read<std::uint64_t>(projector + kTexture);
    // Nothing decided for this atlas yet: the game's own clear, and every cascade is drawn.
    if (!texture || texture != g_texture.load(std::memory_order_relaxed)) return 0;
    const auto w = Read<std::uint32_t>(projector + kAtlasW), h = Read<std::uint32_t>(projector + kAtlasH);
    const auto context = Read<std::uint64_t>(pass + kContextOfPass);
    const auto view = std::uint64_t(Call(g_image + kDepthView, texture, 0));
    if (!context || !view || w > 0xffff || h > 0xffff) return TurnOff("the atlas has no depth view"), 0;
    const auto target = Read<std::array<std::uint32_t, 11>>(view + kTargetOfView);
    if (!(target[0] >> 29 & 1) || (target[8] & 0x7ff) != 0 || (target[8] >> 13 & 0x7ff) != 0)
        return TurnOff("the atlas is not one layer with HTILE"), 0;
    const Quadrant q = QuadrantOf(cascade, w, h);
    const BbCsm::ClearRect rect{std::uint64_t(target[2]) << 8, std::uint64_t(target[9]) << 8,
                                std::uint16_t(w), std::uint16_t(h), q.x, q.y, q.w, q.h,
                                Read<float>(context + kClearDepth)};
    if (!BbCsm::Valid(rect)) return TurnOff("the atlas' depth target is not as expected"), 0;
    if (!Write(context + kCommands, BbCsm::Encode(rect))) return TurnOff("no room in the command buffer"), 0;
    const std::uint8_t none = 0;
    std::memcpy(reinterpret_cast<void*>(projector + kClear), &none, 1);
    g_asked.fetch_add(1, std::memory_order_relaxed);
    return 0;
}

template <std::size_t N> bool Same(const std::uint8_t* image, std::size_t size, std::size_t at, const std::uint8_t (&code)[N]) {
    return at <= size && N <= size - at && std::memcmp(image + at, code, N) == 0;
}
}

bool Install(std::uint8_t* image, std::size_t size) {
    const char* wanted = std::getenv("BB_CSM_RATE");
    const int rate = ParseRate(wanted);
    if (rate == 0) {
        if (wanted && *wanted && std::strcmp(wanted, "0")) host_log("Sun shadow cadence: BB_CSM_RATE=%s is no rate; off", wanted);
        return false;
    }
    // Ray traced lighting takes its casters from the cascades' draws (Rasterizer's shadow_pass): one left out
    // would drop them from that frame's scene. It can only start with the game.
    if (BbSettings::Get().startup_effects[BbSettings::EffectRayTracing]) {
        host_log("Sun shadow cadence: off, ray traced lighting takes its casters from every cascade");
        return false;
    }
    if (!image || !Same(image, size, kLoopTop, kLoopTopCode) || !Same(image, size, kLoopEnd, kLoopEndCode) ||
        !Same(image, size, kRangeCall, kRangeCallCode) || !Same(image, size, kClearSet, kClearSetCode) ||
        !Same(image, size, kProjectorCall, kProjectorCallCode) || !Same(image, size, kDepthView, kDepthViewEntry)) {
        host_log("Sun shadow cadence: off, the game's code is not 1.09's");
        return false;
    }
    const auto at = [&](std::size_t offset) { return reinterpret_cast<std::uint64_t>(image + offset); };
    const auto stub = LoopStub(&g_skip, kLoopTopCode, sizeof kLoopTopCode, at(kLoopTop + sizeof kLoopTopCode),
                               at(kLoopTop), at(kLoopExit));
    std::array<Hook, 4> hooks;
    const bool ready = Prepare(hooks[0], image, size, kDraw, kDrawEntry, OnDraw) &&
                       Prepare(hooks[1], image, size, kRange, kRangeEntry, OnRange) &&
                       Prepare(hooks[2], image, size, kProjector, kProjectorEntry, OnProjector) &&
                       (hooks[3] = {image + kLoopTop, CodeStub(stub), sizeof kLoopTopCode}).stub;
    if (!ready) {
        for (auto& hook : hooks) Discard(hook);
        host_log("Sun shadow cadence: off, the game's code is not 1.09's (or no memory for the hooks)");
        return false;
    }
    g_image = reinterpret_cast<std::uint64_t>(image);
    g_cadence = std::make_unique<Cadence>(double(rate));
    Commit(hooks);
    host_log("Sun shadow cadence: far cascades (2, 3) drawn at most %d times a second, one a frame, and at once when the "
             "camera, light, splits or atlas change (BB_CSM_RATE)", rate);
    return true;
}
}
