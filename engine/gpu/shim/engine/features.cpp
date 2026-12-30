// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine_hooks.h"
#include "camera.h"
#include "camera_timing.h"
#include "change_appearance.h"
#include "cheats.h"
#include "csm_cadence.h"
#include "effect_timing.h"
#include "play_time.h"
#include "engine_state.h"
#include "eye_adapt.h"
#include "frame_rate.h"
#include "live_clock.h"
#include "game_status.h"
#include "hud_bars.h"
#include "job_slots.h"
#include "light_list.h"
#include "graphics.h"
#include "loading.h"
#include "menu_memory.h"
#include "online_fixes.h"
#include "option_menu.h"
#include "ngplus.h"
#include "rebirth.h"
#include "remote_speed.h"
#include "render_guard.h"
#include "trophy_sync.h"
#include "widescreen.h"
#include "zone_blend.h"
#include "../input/input.h"
#include "../input/item_keys.h"
#include "../party/lamp_travel.h"
#include "../party/party_director.h"
#include "../party/party_isz_chalice.h"
#include "../bbport_game_menu.h"
#include "../bbport_nav_faces.h"
#include "../seamless_launcher.h"
#include "../map/map_page.h"
#include "bbport_settings.h"
#include <array>
#include <cstdlib>
#include <cstring>
#include <filesystem>

extern "C" int runtime_file_mount(const char*, const char*);
extern "C" void runtime_file_unmount(const char*);

namespace BbEngine {
namespace {
constexpr char kVerifiedImage[] = "071df19c8880086d97182dbc057bc8cb37badaca57d9112683836b24a0444c0a";

constexpr std::size_t kStepConstructor = 0x1c1cce0;
constexpr std::uint8_t kStepEntry[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56,
                                       0x53, 0x50, 0x4d, 0x89, 0xce, 0x48, 0x89, 0xfb};
constexpr std::size_t kPacerUpdate = 0x2034770;
constexpr std::uint8_t kPacerEntry[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                        0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x38};

constexpr char kDreamLayout[] = "/app0/dvdroot_ps4/map/mapstudio/m21_00_00_00.msb.dcx";

std::int64_t __attribute__((sysv_abi)) OnStep(std::uint64_t, const std::uint64_t* saved) {
    menu_steps_notify(saved);
    return 0;
}

std::int64_t __attribute__((sysv_abi)) OnFrame(std::uint64_t, const std::uint64_t* saved) {
    FrameRate::Tick();
    BbNavFaces::Tick();
    Loading::Tick(saved[5]);
    LightList::Tick();  // bbport: the game's light list for ray traced lamps (Lantern a4b92fcc6)
    // Nightwatch: the co-op tick (or, without a party, direct lamp travel's) and the game menu's
    // poll run on the game's main thread here.
    if (coop::PartyRequested()) { SeamlessLauncher::Poll(); coop::CoopTick(); }
    else coop::lamptravel::Tick();
    BbGameMenu::Poll();
    ChangeAppearance::MirrorTick();
    ChangeAppearance::Tick();
    Rebirth::Tick();
    ManualNgPlus::Tick();
    coop::iszchalice::Tick();  // every player, solo included (bbport.ini isz_chalice_fix)
    Options::Tick();
    BbInput::Tick();
    ItemKeys::Tick();
    Camera::Tick();
    Widescreen::Tick();
    Cheats::Tick();
    TrophySync::Tick();
    BbMapPage::Tick();  // the map's player position (only while the map is on)
    GameStatus::Tick();
    return 0;
}

bool frame_tick_installed = false;

bool Set(const char* name) {
    const char* v = std::getenv(name);
    return v && *v;
}
}

void Install(std::uint8_t* image, std::size_t size) {
    const auto& s = BbSettings::Get();
    const char* mirror_asset = std::getenv("BB_DREAM_MIRROR_ASSET");
    const char* identity = std::getenv("BB_ENGINE_IMAGE_SHA256");
    const bool mirror = mirror_asset && *mirror_asset;
    if (!identity && !mirror && !Set("BB_REBIRTH_ASSETS") && !s.camera_controls && !s.graphics_controls &&
        !s.pc_controls && !s.widescreen)
        return;
    if (!identity || std::strcmp(identity, kVerifiedImage) != 0) {
        host_log("engine features off: the executable was not verified");
        return;
    }
    std::array<Hook, 2> hooks;
    if (!Prepare(hooks[0], image, size, kStepConstructor, kStepEntry, OnStep) ||
        !Prepare(hooks[1], image, size, kPacerUpdate, kPacerEntry, OnFrame)) {
        for (auto& h : hooks) Discard(h);
        host_log("engine features off: the game's code is not 1.09's (or no memory for the hooks)");
        return;
    }
    LightList::Install(image);
    StateInitialize(reinterpret_cast<std::uint64_t>(image));

    std::error_code error;
    // the layout with the mirror is mounted whenever it is prepared (the launcher makes it from the layout the game would
    // load, a mod's included); Hunter's Dream Mirror turns the mirror's chr off and on live (ChangeAppearance::MirrorTick)
    const bool mounted = mirror_asset && std::filesystem::is_regular_file(mirror_asset, error) && !error &&
                         !runtime_file_mount(kDreamLayout, mirror_asset);
    const bool input = BbInput::Install(image, size);
    const bool camera = Camera::Install(image, size);
    const bool wide = Widescreen::Install(image, size);
    const bool graphics = Graphics::Install(image, size);
    const bool local_shadows = Graphics::InstallLocalShadows(image, size);
    const bool spot_shadows = Graphics::InstallSpotShadows(image, size);
    Graphics::InstallLocalShadowSoftness(image, size, local_shadows, spot_shadows);
    const bool directional_shadows = Graphics::InstallDirectionalShadows(image, size);
    const bool sun_shadows = Graphics::InstallDirectionalShadowResolution(image, size);
    const bool sun_cadence = CsmCadence::Install(image, size); // after the overlap, which checks the same entry
    const bool menus = Options::Install(image, size);
    bool editor = false;
    const bool list = ChangeAppearance::Watch(image);
    if (mounted && (menus || MenuMemory::Install(image, size)) && list) {
        ChangeAppearance::EnableEditor();
        editor = true;
        host_log("Dream mirror enabled: native appearance editor and ChrMake_BG preview (switched live by the "
                 "setting); %s", mirror_asset);
    } else if (mounted) {
        runtime_file_unmount(kDreamLayout);
        host_log("mirror off: the menu heaps are not 1.09's");
    }
    const bool rebirth = menus && Rebirth::Install(image, size);
    const bool ngplus = menus && ManualNgPlus::Install(image, size);
    const bool cheats = Cheats::Install(image, size);
    const bool online = OnlineFixes::Install(image, size);
    const bool guard = RenderGuard::Install(image, size);
    const bool timing = EffectTiming::Install(image, size);
    LiveClock::Install(image, size); // before the native rate, which stands aside while it runs
    Loading::Install(image);         // its rate depends on that clock
    const bool frame_rate = FrameRate::Install(image, size);
    EyeAdapt::Install(image, size); // after both: it looks at the frame-time code they leave
    const bool slots = JobSlots::Install(image, size);
    const bool status = GameStatus::Install(image, size);
    CameraTiming::Install(image, size);
    HudBars::Install(image, size);
    RemoteSpeed::InstallRate(image, size, FrameRate::StepsByFrame(image, size));
    RemoteSpeed::Install(image, size);
    PlayTime::Install(image, size);
    ZoneBlend::Install(image, size);
    if (!(editor || input || camera || wide || graphics || local_shadows || spot_shadows || sun_shadows || directional_shadows || sun_cadence || menus ||
          rebirth || ngplus || cheats || online || guard || timing ||
          frame_rate || slots || status)) {
        for (auto& h : hooks) Discard(h);
        host_log("engine features off: none could be prepared");
        return;
    }
    Commit(hooks);
    frame_tick_installed = true;
}
bool FrameTickInstalled() { return frame_tick_installed; }
}
