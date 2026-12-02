// SPDX-License-Identifier: GPL-3.0-or-later
#include "ngplus.h"
#include "engine_state.h"
#include "bbport_settings.h"
#include "prepared_assets.h"
#include "../../../tools/engine/ngplus_script.h"
#include <cstdlib>

namespace BbEngine::ManualNgPlus {
namespace {
constexpr const char* kDoll = "dvdroot_ps4/script/talk/m21_00_00_00.talkesdbnd.dcx";
constexpr const char* kEvents = "dvdroot_ps4/event/m21_00_00_00.emevd.dcx";
bool g_on = false;
}

bool Install(std::uint8_t*, std::size_t) {
    const char* assets = std::getenv("BB_REBIRTH_ASSETS");
    const char* game = std::getenv("BB_GAME_DIR");
    if (!assets || !*assets || !game || !*game || !std::getenv("BB_PC_MENU_ASSETS")) return false;
    // Without the Doll's row an ending kept waiting could never be taken on: no events without it.
    if (!PreparedMounted(kDoll, assets)) {
        host_log("manual NG+ off: the Doll's prepared talk scripts are not the ones the game loads");
        return false;
    }
    if (!MountPrepared(kEvents, assets, game, "manual NG+: the Dream's events")) {
        host_log("manual NG+ off");
        return false;
    }
    g_on = true;
    host_log("manual NG+: an ending waits in the Dream for the Doll (while the setting is on, live)");
    return true;
}

// The edited events read kOn when an ending plays, so the setting reaches the next ending.
void Tick() {
    if (!g_on) return;
    std::uint32_t map = 0;
    if (!world_player_block(&map)) return;
    const bool want = BbSettings::Get().manual_ng_plus;
    bool now = false;
    if (event_flag_get(ngplus::kOn, &now) && now != want) event_flag_set(ngplus::kOn, want);
}
}
