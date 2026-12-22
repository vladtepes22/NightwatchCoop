// SPDX-License-Identifier: GPL-3.0-or-later
#include "gpu/shim/engine/frame_rate.cpp"
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#ifdef _WIN32
#include <malloc.h>
#endif

namespace BbEngine {
void host_log(const char* format, ...) {
    va_list args;
    va_start(args, format);
    std::vprintf(format, args);
    va_end(args);
    std::putchar('\n');
}
}

using namespace BbEngine::FrameRate;

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
    if (!ok) { std::printf("FAIL: %s\n", what); ++failures; }
}

float FloatAt(const std::uint8_t* image, std::uint32_t offset) {
    float f;
    std::memcpy(&f, image + offset, 4);
    return f;
}
std::int32_t IntAt(const std::uint8_t* image, std::uint32_t offset) {
    std::int32_t i;
    std::memcpy(&i, image + offset, 4);
    return i;
}

void SetFloat(std::uint8_t* image, std::uint32_t offset, float f) { std::memcpy(image + offset, &f, 4); }

std::uint8_t* Image(std::size_t size) {
#ifdef _WIN32
    auto* image = static_cast<std::uint8_t*>(_aligned_malloc(size, 0x1000));
#else
    auto* image = static_cast<std::uint8_t*>(std::aligned_alloc(0x1000, size));
#endif
    std::memset(image, 0, size);
    std::memcpy(image + kFrameTimeCave, kFrameTimeCaveCode, sizeof kFrameTimeCaveCode);
    for (const Site& s : kSites) {
        if (s.checked) std::memcpy(image + s.offset - 4, s.prefix, 4);
        const std::uint32_t bits = Value(s.kind, 60.0f);
        std::memcpy(image + s.offset, &bits, 4);
    }
    // Lantern a4b92fcc6: the hitbox lanes at the 60 list's 60, the two frame-time loads and the 90 list's stat step.
    for (const Site& s : kPerSecondSites) SetFloat(image, s.offset, 60.0f);
    for (const FrameTimeSite& s : kFrameTimeSites) std::memcpy(image + s.offset, s.before, s.size);
    constexpr std::uint8_t list_step[16] = {0xc7, 0x85, 0x7c, 0xff, 0xff, 0xff, 0xcd, 0xcc, 0x4c, 0x3c,
                                            0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
    std::memcpy(image + kCharacterStep, list_step, sizeof list_step);
    return image;
}

const Site* First(SiteKind kind, bool code) {
    for (const Site& s : kSites)
        if (&s != &kSites[0] && s.kind == kind && s.code == code) return &s;
    return nullptr;
}
}

int main() {
    const std::size_t size = 0x5400000;
    Check(std::fabs(BbEngine::FrameRate::HeldRate()) < 1e-6f, "nothing held before install");
    std::uint8_t* blank = static_cast<std::uint8_t*>(std::calloc(size, 1));
    Check(!BbEngine::FrameRate::Install(blank, size), "no frame-rate list: not installed");
    std::free(blank);

    std::uint8_t* image = Image(size);
    const Site* code_step = First(SiteKind::Step, true);
    const Site* data_step = First(SiteKind::Step, false);
    const Site* sixth = First(SiteKind::CountSixth, true);
    const Site* ease = First(SiteKind::EaseDistance, false);
    Check(code_step && data_step && sixth && ease, "the table has code steps, data steps, a count and an ease");
    std::memset(image + kSites[0].offset - 4, 0xcc, kSites[0].checked ? 4 : 0);

#ifdef _WIN32
    _putenv_s("BB_FPS", "120");
#else
    setenv("BB_FPS", "120", 1);
#endif
    Check(BbEngine::FrameRate::Install(image, size), "installed over a 60 FPS list");
    Check(std::fabs(FloatAt(image, code_step->offset) - 1.0f / 120) < 1e-7f, "code step at 1/120");
    Check(std::fabs(FloatAt(image, data_step->offset) - 1.0f / 120) < 1e-7f, "data step at 1/120");
    Check(IntAt(image, sixth->offset) == 20, "a sixth of a second is 20 frames at 120");
    Check(std::fabs(FloatAt(image, ease->offset) - float(1.0 - std::pow(0.9, 0.25))) < 1e-6f, "distance ease for 120");
    Check(std::fabs(FloatAt(image, kPerSecondSites[0].offset) - 120.0f) < 1e-3f &&
              std::fabs(FloatAt(image, kPerSecondSites[7].offset) - 120.0f) < 1e-3f,
          "hitbox lanes at 120 a second at 120");
    bool loads = true;
    for (const FrameTimeSite& s : kFrameTimeSites) loads = loads && std::memcmp(image + s.offset, s.after, s.size) == 0;
    Check(loads, "the lock-on refresh and the clip drive's first path read the frame time");
    Check(std::memcmp(image + kCharacterStep, kCharacterStepLoad, sizeof kCharacterStepLoad) == 0,
          "the character's stat step loads its frame time again");
    if (kSites[0].checked)
        Check(std::fabs(FloatAt(image, kSites[0].offset) - 1.0f / 60) < 1e-7f, "a site whose code differs is left");

    SetFloat(image, kFrameTime, 1.0f / 60);
    BbEngine::FrameRate::Tick();
    Check(std::fabs(FloatAt(image, data_step->offset) - 1.0f / 60) < 1e-7f, "data step follows the frame time at once");
    Check(std::fabs(FloatAt(image, kPerSecondSites[3].offset) - 60.0f) < 1e-3f, "hitbox lanes follow the frame time");
    Check(std::fabs(FloatAt(image, code_step->offset) - 1.0f / 120) < 1e-7f, "code step waits for a held rate");
    for (int i = 0; i < 400; ++i) BbEngine::FrameRate::Tick();
    Check(std::fabs(FloatAt(image, code_step->offset) - 1.0f / 60) < 1e-6f, "code step follows a held 60");
    Check(IntAt(image, sixth->offset) == 10, "the count follows a held 60");
    Check(std::fabs(BbEngine::FrameRate::HeldRate() - 60.0f) < 1.0f, "held rate is 60");

    SetFloat(image, kFrameTime, 1.0f / 20);
    for (int i = 0; i < 400; ++i) BbEngine::FrameRate::Tick();
    Check(std::fabs(FloatAt(image, data_step->offset) - 1.0f / 30) < 1e-7f, "no step longer than 1/30");

    SetFloat(image, kFrameTime, 1.0f / 240);
    for (int i = 0; i < 400; ++i) BbEngine::FrameRate::Tick();
    Check(std::fabs(FloatAt(image, code_step->offset) - 1.0f / 120) < 1e-6f, "never past the target");

    std::uint8_t* fresh = static_cast<std::uint8_t*>(std::calloc(size, 1));
    for (const ListWrite& w : kListWrites)
        if (w.list == Ninety || w.list == Sprint) std::memcpy(fresh + w.offset, kListBlob + w.at, w.size);
    g_target = 120.0f;
    g_uncapped = false;
    ApplyLists(fresh, size);
    bool all = true;
    for (const ListWrite& w : kListWrites)
        if ((w.list == Ninety || w.list == Sprint) && std::memcmp(fresh + w.offset, kListBlob + w.at + w.size, w.size) != 0)
            all = false;
    Check(all, "the engine writes the 90 FPS code and the sprint fix over the game's own bytes");
    Check(std::memcmp(fresh + kFrameTimeCave, kFrameTimeCaveCode, sizeof kFrameTimeCaveCode) == 0,
          "the frame-time code is in place after the engine's writes");
    std::free(fresh);

    // The character preview's turn steps (both modes); the zoom column stays the game's.
    auto turn = [&](float scale) {
        bool ok = true;
        for (int i = 0; i < 9; ++i)
            ok = ok && std::fabs(FloatAt(image, kTurnTable + 4 * i) - kTurnGame[i] * (i % 3 ? scale : 1.0f)) < 1e-7f;
        return ok;
    };
    auto env = [](const char* name, const char* value) {
#ifdef _WIN32
        _putenv_s(name, value);
#else
        setenv(name, value, 1);
#endif
    };
    Check(!g_turn, "no turn steps in the image: not installed");
    std::memcpy(image + kTurnTable, kTurnGame, sizeof kTurnGame);
    InstallTurn(image, size);
    Check(!g_turn, "another reader: not installed");
    std::memcpy(image + kTurnRead, kTurnReadCode, sizeof kTurnReadCode);
    for (const char* live : {"0", "1"}) {
        env("BB_LIVE_FPS_ACTIVE", live);
        std::memcpy(image + kTurnTable, kTurnGame, sizeof kTurnGame);
        env("BB_FRAMERATE_TURN", "0");
        Check(BbEngine::FrameRate::Install(image, size), "installed for the turn, switched off");
        SetFloat(image, kFrameTime, 1.0f / 120);
        BbEngine::FrameRate::Tick();
        Check(turn(1.0f), "BB_FRAMERATE_TURN=0 keeps the game's turn");
        env("BB_FRAMERATE_TURN", "1");
        Check(BbEngine::FrameRate::Install(image, size), "installed for the turn");
        BbEngine::FrameRate::Tick();
        Check(turn(0.25f), "a quarter of the turn a frame at 120");
        SetFloat(image, kFrameTime, 1.0f / 60);
        BbEngine::FrameRate::Tick();
        Check(turn(0.5f), "half at 60");
        SetFloat(image, kFrameTime, 1.0f / 20);
        BbEngine::FrameRate::Tick();
        Check(turn(1.0f), "the game's at 30 and slower");
    }

    if (failures) return 1;
    std::puts("frame rate: ok");
    return 0;
}
