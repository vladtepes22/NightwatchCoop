// SPDX-License-Identifier: GPL-3.0-or-later
// Quick items and personal effects on keys of their own. The idea, and the personal effect request's fields, from BB
// Vulkan (lapothecary, 0d1265c6a and ae423554b, bbport_gameplay_hotkeys.cpp; GPL-2.0-or-later). Ours needs no hook in the
// pad code: the game's own request is made on the main thread, as its menu makes it, and Square is pressed on the pad.
//
// Offsets checked in the 1.09 eboot:
//   PlayerGameData (GameDataMan 0x553b130 +8): quick slots' inventory indices +0x3ec + 8 * slot, the selected one
//     +0x418; personal effects' +0x420 + 8 * slot (0x14e8d6d); the item asked for by a menu +0x458 (-1 none)
//   Switch Item 0x165bb12: +0x418 = the next filled slot's index, then the HUD's three "changed" bytes
//   Use in the personal effects menu 0x1c18f20: MenuMan (0x5562878) +0x1e8 = 1, +0x5b0 = how many,
//     PlayerGameData +0x458 = the index. PadManipulator (0x1527b52) turns +0x1e8 into the use action and sets +0x1c0
//   0x16e4f00(index): the menu's "Use" row is live: goods only, the item's own conditions (0x157f200: areas, co-op,
//     PvP, attributes ...), nothing being used, and the hunter able to act (0x16e38d0)
// The count goes down in the game's own code when the animation gets there; nothing here writes one.
//
// Co-op: it does what the game's buttons and menu do on this PC, nothing more. BB_ITEM_KEYS=0: off.
#include "item_keys.h"
#include "item_keys_rules.h"
#include "input.h"
#include "../bbport_overlay.h"
#include "../bbport_settings.h"
#include "../party/coop_hooks.h"
#include "../party/game_state.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace ItemKeys {
namespace {
using coop::Guest;
using coop::SafeGet;
using coop::SafeWrite;
using u64 = std::uint64_t;

constexpr u64 kGameDataMan = 0x553b130, kMenuMan = 0x5562878, kWorldChrMan = 0x553e878, kWorldTalkMan = 0x5540508;
constexpr u64 kQuickIndex = 0x3ec, kQuickSelected = 0x418, kPersonalIndex = 0x420, kAskedIndex = 0x458;
constexpr u64 kAsk = 0x1e8, kAskCount = 0x5b0, kInUse = 0x1c0;
constexpr u64 kHudChanged[] = {0x5595468, 0x553ea18, 0x553ea1b};
constexpr u64 kMenuBits = 0x176b7e0, kUsable = 0x16e4f00;
constexpr int kAskFrames = 10;  // an ask the game did not take by then is withdrawn

std::mutex g_lock;  // the input read against the tick
Presses g_presses;
Tap g_tap;
std::atomic<std::uint32_t> g_fresh{0};
std::atomic<bool> g_overlay{false}, g_square{false};
std::atomic<int> g_square_reads{0};  // for the test aid's log
int g_ask_frames = 0;           // main thread, as all below
std::int32_t g_ask_index = -1;

template <class T>
T Get(u64 at, T missing) {
    T v{};
    return at && SafeGet(at, &v) ? v : missing;
}
u64 Ptr(u64 at) { return Get<u64>(at, 0); }
template <class T>
bool Put(u64 at, T v) { return SafeWrite(at, &v, sizeof v); }

bool CodeOk() {
    using coop::MatchesOriginal;
    return MatchesOriginal(kMenuBits, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x53, 0x48, 0x83, 0xec, 0x48}) &&
           MatchesOriginal(kUsable, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48,
                                     0x83, 0xec, 0x38}) &&
           // the menu's request, and the pad code that takes it
           MatchesOriginal(0x1c18f39, {0xc7, 0x80, 0xe8, 0x01, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x8b, 0x8b, 0x80, 0x00,
                                       0x00, 0x00, 0x89, 0x88, 0xb0, 0x05, 0x00, 0x00}) &&
           MatchesOriginal(0x1c18f60, {0x89, 0x88, 0x58, 0x04, 0x00, 0x00}) &&
           MatchesOriginal(0x1527bc0, {0xc7, 0x80, 0xe8, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc7, 0x80, 0xc0, 0x01,
                                       0x00, 0x00, 0x01, 0x00, 0x00, 0x00}) &&
           // Switch Item's selection and its three bytes
           MatchesOriginal(0x165bb32, {0xc6, 0x05, 0x2f, 0x99, 0xf3, 0x03, 0x01, 0x48, 0x8d, 0x05, 0xd8, 0x2e, 0xee, 0x03,
                                       0xc6, 0x00, 0x01, 0x48, 0x8d, 0x05, 0xd1, 0x2e, 0xee, 0x03, 0xc6, 0x00, 0x01});
}

bool Ready() {
    static int state = -1;
    if (state < 0) {
        if (!coop::Image()) return false;
        const char* env = std::getenv("BB_ITEM_KEYS");
        if (env && env[0] == '0') {
            host_log("item keys off (BB_ITEM_KEYS=0)");
            state = 0;
        } else {
            state = CodeOk() ? 1 : 0;
            if (!state) host_log("item keys off: the game's code is not 1.09's");
        }
    }
    return state == 1;
}

/// Why no quick item can be selected now, or null: no hunter, a menu, a cutscene, dead. Switch Item is the HUD's, not the
/// hunter's, so it works while the hunter takes no buttons (the second after a throw).
const char* SelectBlocked() {
    const u64 menu = Ptr(Guest(kMenuMan)), player = Ptr(Ptr(Guest(kWorldChrMan)) + 0x60);
    if (!menu || !player || !Ptr(Ptr(Guest(kGameDataMan)) + 8)) return "no world";
    if (coop::CutscenePlaying()) return "a cutscene";
    const auto bits = reinterpret_cast<std::uint32_t(BB_COOP_SYSV*)()>(Guest(kMenuBits))();
    if (!MenusClear(bits, Get<int>(menu + 0x78, -1))) return "a menu or a loading screen";
    const u64 modules = Ptr(player + 0x3b0);
    const u64 data = modules ? Ptr(modules + 0x20) : 0;
    if (!data || !Ptr(modules + 0x88)) return "no hunter";
    if (Get<int>(data + 0xf8, 0) <= 0) return "the hunter is dead";
    return nullptr;
}

/// Why the hunter takes no buttons now, or null: with the above all that PadManipulator (0x1527979 .. 0x1527a4a) asks
/// before it reads them.
const char* Blocked() {
    if (const char* why = SelectBlocked()) return why;
    const u64 modules = Ptr(Ptr(Ptr(Guest(kWorldChrMan)) + 0x60) + 0x3b0);
    const u64 data = Ptr(modules + 0x20), thrown = Ptr(modules + 0x88);
    if (const u64 talk = Ptr(Guest(kWorldTalkMan)); talk && Get<float>(talk + 0x400c, 0.0f) > 0.0f)
        return "the buttons are held back";
    if (Get<std::uint16_t>(data + 0x200, 0xffff) & 0x20) return "the buttons are off";
    if (const u64 pair = Ptr(thrown + 0x28)) {
        const std::uint8_t kind = Get<std::uint8_t>(pair + 0x20, 0);
        if ((kind == 1 || kind == 2) && Get<std::uint8_t>(pair + 0x64, 0)) return "a grab or a visceral attack";
    }
    return nullptr;
}

const char* Quick(int slot, bool use) {
    const u64 rec = Ptr(Ptr(Guest(kGameDataMan)) + 8);
    const std::int32_t index = Get<std::int32_t>(rec + kQuickIndex + 8ull * unsigned(slot), -1);
    if (index < 0) return "empty";
    if (Get<std::int32_t>(rec + kQuickSelected, -1) != index) {
        if (!Put(rec + kQuickSelected, index)) return "not written";
        for (const u64 changed : kHudChanged) Put<std::uint8_t>(Guest(changed), 1);
    }
    if (use) {
        std::scoped_lock lock(g_lock);
        g_tap.Begin(g_square.load(std::memory_order_relaxed));
    }
    return nullptr;
}

const char* Personal(int slot) {
    const u64 rec = Ptr(Ptr(Guest(kGameDataMan)) + 8), menu = Ptr(Guest(kMenuMan));
    const std::int32_t index = Get<std::int32_t>(rec + kPersonalIndex + 8ull * unsigned(slot), -1);
    if (index < 0) return "empty";
    if (Get<int>(menu + kAsk, 1) != 0) return "another item is asked for";
    if (!reinterpret_cast<std::uint8_t(BB_COOP_SYSV*)(std::int32_t)>(Guest(kUsable))(index)) return "not usable now";
    if (!Put<std::int32_t>(menu + kAskCount, 1) || !Put(rec + kAskedIndex, index) || !Put<std::int32_t>(menu + kAsk, 1))
        return "not written";
    g_ask_index = index;
    g_ask_frames = kAskFrames;
    return nullptr;
}

/// An ask still there after kAskFrames (the pad code stopped running: a load began) must not fire later.
void WatchAsk() {
    if (!g_ask_frames) return;
    const u64 rec = Ptr(Ptr(Guest(kGameDataMan)) + 8), menu = Ptr(Guest(kMenuMan));
    if (Get<int>(menu + kAsk, 0) == 0) {
        g_ask_frames = 0;
    } else if (--g_ask_frames == 0 && menu) {
        Put<std::int32_t>(menu + kAsk, 0);
        if (rec && Get<std::int32_t>(rec + kAskedIndex, -1) == g_ask_index) Put<std::int32_t>(rec + kAskedIndex, -1);
        host_log("item keys: the game did not take the item, withdrawn");
    }
}

// Test aid, BB_ITEM_KEYS_TEST="3:setquick2=1230x5,6:quick2,20:use=1,..." (seconds since the hunter first took buttons):
// setquickN / setpersonalN=GOODSxCOUNT (given, put in the slot), quickN / personalN (the key, down for 0.2 s), use=0/1.
struct Step {
    double at;
    std::string what;
};
struct Test {
    std::vector<Step> steps;
    std::size_t next = 0;
    std::int64_t began = 0, key_until = 0, said = 0;
    std::uint32_t key = 0;
    std::string last;
};

int g_use_frames = 0;  // game frames with the use action asked of the hunter (bit 7, by Square or a menu)

std::int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

std::string TestState(bool hunter) {  // hunter: there is one the game's test (0x157f200) can ask about
    const u64 rec = Ptr(Ptr(Guest(kGameDataMan)) + 8), menu = Ptr(Guest(kMenuMan));
    const std::int32_t selected = Get<std::int32_t>(rec + kQuickSelected, -1);
    std::string text = "selected";
    int slot = -1;
    for (int s = 0; s < kSlots; ++s)
        if (selected >= 0 && Get<std::int32_t>(rec + kQuickIndex + 8ull * unsigned(s), -1) == selected) slot = s + 1;
    text += slot < 0 ? " none" : " slot " + std::to_string(slot);
    text += ", in use " + std::to_string(Get<int>(menu + kInUse, -1)) + ", counts";
    for (const coop::InventoryEntry& e : coop::InventoryEntries()) {
        for (int s = 0; s < 2 * kSlots; ++s) {
            const u64 at = (s < kSlots ? kQuickIndex : kPersonalIndex) + 8ull * unsigned(s % kSlots);
            if (Get<std::int32_t>(rec + at, -1) == e.index)
                text += (s < kSlots ? " quick" : " personal") + std::to_string(s % kSlots + 1) + "=" +
                        std::to_string(e.item & 0x0fffffffu) + "x" + std::to_string(e.count) +
                        (!hunter || reinterpret_cast<std::uint8_t(BB_COOP_SYSV*)(std::int32_t)>(Guest(kUsable))(e.index) ? "" : "(no)");
        }
    }
    return text + ", Square reads " + std::to_string(g_square_reads.load()) + ", use action frames " +
           std::to_string(g_use_frames);
}

void RunTest(const char* script, const char* blocked) {
    static Test t;
    const std::int64_t now = NowMs();
    if (!t.began) {
        if (blocked) return;
        t.began = now;
        for (const char* p = script; *p;) {
            char* end = nullptr;
            const double at = std::strtod(p, &end);
            const std::size_t n = std::strcspn(end, ",");
            if (*end == ':') t.steps.push_back({at, std::string(end + 1, n - 1)});
            p = end + n + (end[n] == ',');
        }
        host_log("item keys test: %d steps", int(t.steps.size()));
    }
    if (t.next < t.steps.size() && double(now - t.began) / 1000 >= t.steps[t.next].at) {
        const std::string what = t.steps[t.next++].what;
        int slot = 0, goods = 0, count = 1, use = 0;
        const bool quick = std::sscanf(what.c_str(), "setquick%d=%dx%d", &slot, &goods, &count) >= 2;
        if (quick || std::sscanf(what.c_str(), "setpersonal%d=%dx%d", &slot, &goods, &count) >= 2) {
            coop::GiveGoods(std::uint32_t(goods), count);
            const u64 rec = Ptr(Ptr(Guest(kGameDataMan)) + 8);
            for (const coop::InventoryEntry& e : coop::InventoryEntries())
                if (e.item == (coop::kItemGoods | std::uint32_t(goods)) && slot >= 1 && slot <= kSlots)
                    Put<std::int32_t>(rec + (quick ? kQuickIndex : kPersonalIndex) + 8ull * unsigned(slot - 1), e.index);
        } else if (std::sscanf(what.c_str(), "use=%d", &use) == 1) {
            BbSettings::Get().item_keys_use = use != 0;
        } else if (std::sscanf(what.c_str(), "quick%d", &slot) == 1 && slot >= 1 && slot <= kSlots) {
            t.key = 1u << (slot - 1);
            t.key_until = now + 200;
        } else if (std::sscanf(what.c_str(), "personal%d", &slot) == 1 && slot >= 1 && slot <= kSlots) {
            t.key = 1u << (kSlots + slot - 1);
            t.key_until = now + 200;
        }
        host_log("item keys test: %.1f s %s", double(now - t.began) / 1000, what.c_str());
    }
    // Only while a step's key is down, and once after: a read of the real keys must not see them let go every frame.
    if (const std::uint32_t key = now < t.key_until ? t.key : 0; key || t.key) {
        Held(key, false);
        t.key = key;
    }
    if (const u64 modules = Ptr(Ptr(Ptr(Guest(kWorldChrMan)) + 0x60) + 0x3b0))
        g_use_frames += (Get<std::uint8_t>(Ptr(modules + 0x80) + 0x20, 0) & 0x80) != 0;
    if (now - t.said >= 100) {
        t.said = now;
        std::string state = TestState(!blocked) + (blocked ? std::string(", blocked: ") + blocked : std::string());
        if (state != t.last) host_log("item keys test: %.1f s %s", double(now - t.began) / 1000, state.c_str());
        t.last = std::move(state);
    }
}
}  // namespace

void Held(std::uint32_t mask, bool blocked) {
    std::scoped_lock lock(g_lock);
    // the overlay was open: no read came through here meanwhile
    if (g_overlay.exchange(false, std::memory_order_relaxed)) blocked = true;
    if (const std::uint32_t fresh = g_presses.Step(mask, blocked)) g_fresh.fetch_or(fresh, std::memory_order_relaxed);
}

void Tick() {
    if (!Ready()) return;
    const bool captured = BbOverlay::CapturesInput();
    if (captured) g_overlay.store(true, std::memory_order_relaxed);
    static const char* test = std::getenv("BB_ITEM_KEYS_TEST");
    if (test && *test) RunTest(test, Blocked());
    WatchAsk();
    const std::uint32_t fresh = g_fresh.exchange(0, std::memory_order_relaxed);
    if (captured) { // the map or our menu opened on it: the pad is not read meanwhile, so the tap would wait and use the
        std::scoped_lock lock(g_lock); // item when it closes
        g_tap.Cancel();
        return;
    }
    bool tapping;
    {
        std::scoped_lock lock(g_lock);
        g_tap.Frame();
        tapping = g_tap.frame != 0;
    }
    if (!fresh && !tapping) return;
    const char* blocked = Blocked();
    if (blocked) {
        std::scoped_lock lock(g_lock);
        g_tap.Cancel();  // Square is a menu button too
    }
    const Action a = First(fresh);
    if (a.slot < 0) return;
    const bool use = !a.personal && BbSettings::Get().item_keys_use && !blocked;
    const char* why = a.personal ? blocked : SelectBlocked();
    if (!why) why = a.personal ? Personal(a.slot) : Quick(a.slot, use);
    static int told = 0;
    if (told < 40) {
        ++told;
        host_log("item key: %s %d%s%s", a.personal ? "personal effect" : "quick item", a.slot + 1,
                 why ? ": nothing, " : a.personal || use ? ": asked to use" : ": selected", why ? why : "");
    }
}
}  // namespace ItemKeys

/// The pad as the game gets it (src/runtime_pad.c, the read's end): Square for an item key that also uses.
extern "C" std::uint32_t bbgpu_item_keys_buttons(std::uint32_t buttons) {
    std::scoped_lock lock(ItemKeys::g_lock);
    ItemKeys::g_square.store((buttons & PadBits::kSquare) != 0, std::memory_order_relaxed);
    const std::uint32_t out = ItemKeys::g_tap.Apply(buttons);
    if (out & PadBits::kSquare) ItemKeys::g_square_reads.fetch_add(1, std::memory_order_relaxed);
    return out;
}
