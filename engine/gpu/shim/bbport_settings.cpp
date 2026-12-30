#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
// SPDX-License-Identifier: GPL-2.0-or-later
#include "bbport_settings.h"
#include "bbport_menu_i18n.h"
#include "dlss_rules.h"
#include "engine/texture_quality_rules.h"
#include "input/ini_bindings.h"
#include "input/menu_key.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <mutex>
#include <optional>
#include "party/party_splitscreen_rules.h"
#include "party/party_traversal.h"
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace BbSettings {

const PartySwitch PartySwitches[] = {
    {"party_host_revive", "BB_PARTY_B2_HOST_REVIVE", &Values::party_host_revive},
    {"party_host_limbo_revive", "BB_PARTY_HOST_LIMBO_REVIVE", &Values::party_host_limbo_revive},
    {"party_guest_revive_inplace", "BB_PARTY_GUEST_REVIVE_INPLACE", &Values::party_guest_revive_inplace},
    {"party_guest_respawn", "BB_PARTY_GUEST_RESPAWN", &Values::party_guest_respawn},
    {"party_guest_refill", "BB_PARTY_GUEST_REFILL", &Values::party_guest_refill},
    {"party_chalice_rejoin", "BB_PARTY_CHALICE_REJOIN", &Values::party_chalice_rejoin},
    {"party_guest_mark", "BB_PARTY_GUEST_MARK", &Values::party_guest_mark},
    {"party_full_rewards", "BB_PARTY_FULL_REWARDS", &Values::party_full_rewards},
    {"party_items", "BB_PARTY_ITEMS", &Values::party_items},
    {"party_grant_bells", "BB_PARTY_GRANT_BELLS", &Values::party_grant_bells},
    {"party_open_world", "BB_PARTY_OPEN_WORLD", &Values::party_open_world},
    {"party_progress", "BB_PARTY_PROGRESS", &Values::party_progress},
    {"party_progress_npc", "BB_PARTY_PROGRESS_NPC", &Values::party_progress_npc},
    {"party_story", "BB_PARTY_STORY", &Values::party_story},
    {"party_story_mirror", "BB_PARTY_STORY_MIRROR", &Values::party_story_mirror},
    // 0.7.1: read live from Values (BB_PARTY_GATHER is also the director's pre-ring lamp gather,
    // BB_PARTY_KEY_ITEMS_SUMMONED=1 means more without the key view: never exported).
    {"party_kill_record", "BB_PARTY_KILL_RECORD", &Values::party_kill_record, false},
    {"party_npc_mirror", "BB_PARTY_NPC_MIRROR", &Values::party_npc_mirror, false},
    {"party_gather", "BB_PARTY_GATHER", &Values::party_gather, false},
    {"party_guest_gather", "BB_PARTY_GUEST_GATHER", &Values::party_guest_gather, false},  // 0.7.7, CL-a3a9e6
    {"party_layer_travel", "BB_PARTY_LAYER_TRAVEL", &Values::party_layer_travel, false},  // 0.7.7, CL-48ee07
    {"party_glyph_list", "BB_PARTY_GLYPH_LIST", &Values::party_glyph_list, false},  // 0.7.8, CL-420d9f
    {"party_guest_altar", "BB_PARTY_GUEST_ALTAR", &Values::party_guest_altar, false},  // 0.7.9, CL-13f7d1
    {"party_member_gifts", "BB_PARTY_MEMBER_GIFTS", &Values::party_member_gifts, false},  // Nightwatch, NW-a01f393
    {"chalice_glyphdb", "BB_CHALICE_GLYPHDB", &Values::chalice_glyphdb, false},  // visy 0.8.1, glyphdb081
    {"chalice_glyph_browser", "BB_CHALICE_GLYPH_BROWSER", &Values::chalice_glyph_browser, false},  // Nightwatch
    {"chalice_glyphdb", "BB_CHALICE_GLYPHDB", &Values::chalice_glyphdb, false},  // 0.8.1, glyphdb081
    {"absolution", "BB_ABSOLUTION", &Values::absolution, false},  // 0.8.3, absol083 (solo and party; read live)
    {"party_title_room_hold", "BB_PARTY_TITLE_ROOM_HOLD", &Values::party_title_room_hold, true},  // 0.7.9, gdrf079
    {"party_covenant_per_player", "BB_PARTY_COVENANT_PER_PLAYER", &Values::party_covenant_per_player, false},
    // 0.7.3: lamp travel voting (party_vote.h reads it live; the host's rule, off by default).
    {"party_travel_vote", "BB_PARTY_TRAVEL_VOTE", &Values::party_travel_vote, false},
    {"party_boss_share", "BB_PARTY_BOSS_SHARE", &Values::party_boss_share, false},  // 0.7.7, bosstarget
    {"party_npc_fights", "BB_PARTY_NPC_FIGHTS", &Values::party_npc_fights, false},  // 0.7.3, D11
    {"party_skip_prologue", "BB_PARTY_SKIP_PROLOGUE", &Values::party_skip_prologue, false},  // 0.7.5
    {"party_any_kidnap", "BB_PARTY_ANY_KIDNAP", &Values::party_any_kidnap, false},  // 0.7.3, kidnapall
    // 0.7.5 (levelsync): the host's rules for what a joined hunter keeps of its stats
    {"party_level_sync", "BB_PARTY_LEVEL_SYNC", &Values::party_level_sync, false},
    {"party_phantom_hp", "BB_PARTY_PHANTOM_HP", &Values::party_phantom_hp, false},
    {"party_pvp_full_hp", "BB_PARTY_PVP_FULL_HP", &Values::party_pvp_full_hp, false},  // 0.7.6, pvphp
    {"party_boss_drops", "BB_PARTY_BOSS_DROPS", &Values::party_boss_drops, false},  // 0.7.6, bossdrops
    {"party_key_view", "BB_PARTY_KEY_VIEW", &Values::party_key_view, false},
    {"party_key_items_summoned", "BB_PARTY_KEY_ITEMS_SUMMONED", &Values::party_key_items_summoned, false},
    // 0.7.2: the rot cleanses (party_balance reads them live; host's rules).
    {"party_rot_cleanse_boss", "BB_PARTY_ROT_CLEANSE_BOSS", &Values::party_rot_cleanse_boss, false},
    {"party_rot_cleanse_killer", "BB_PARTY_ROT_CLEANSE_KILLER", &Values::party_rot_cleanse_killer, false},
    {"party_rot_cleanse_echoes", "BB_PARTY_ROT_CLEANSE_ECHOES", &Values::party_rot_cleanse_echoes, false},
    {"party_rot_extra", "BB_PARTY_ROT_EXTRA", &Values::party_rot_extra, false},
};
const int PartySwitchCount = int(std::size(PartySwitches));

const char* GuestInsightName(int mode) {
    return mode == 1 ? "full" : mode == 2 ? "0" : "parity";
}

namespace {

std::mutex g_vpn_mu;
std::string g_vpn_name;  // party_vpn when it names an adapter

// party_vpn's value: "auto" (empty too), "off", else an adapter name (net_socket vpn_pref_normalize).
std::string VpnPref(const std::string& value) {
    std::size_t b = 0, e = value.size();
    while (b < e && std::isspace(static_cast<unsigned char>(value[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(value[e - 1]))) --e;
    const std::string t = value.substr(b, e - b);
    std::string l;
    for (char c : t) l += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (l.empty() || l == "auto" || l == "on" || l == "1") return "auto";
    if (l == "off" || l == "0" || l == "none" || l == "no") return "off";
    return t;
}

int ParseGuestInsight(const std::string& value) {
    return value == "full" ? 1 : value == "0" || value == "off" ? 2 : 0;
}

void PutEnv(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value);
#else
    setenv(name, value, 1);
#endif
}
// The HDR presets' settings (hdr_preset1..3 in lantern.ini: "key=value;key=value..."), and
// whether the file had a preset choice (a file from before the presets).
std::mutex hdr_slot_mutex;
std::array<std::string, HdrPresetCount - 1> hdr_slots;
bool loaded_hdr_preset = false;

const char* Path() {
    const char* env = std::getenv("BB_CONFIG");
    return env && env[0] ? env : "bbport.ini";
}

float Clamp(float v, float lo, float hi) {
    return std::clamp(v, lo, hi);
}

int CheatValue(const std::string& key, const std::string& value) {
    if (value == "off" || value == "0") {
        return CheatOff;
    }
    if (value == "infinite") {
        return CheatInfinite;
    }
    char* end = nullptr;
    const long amount = std::strtol(value.c_str(), &end, 10);
    if (!value.empty() && end && *end == '\0' && amount >= 1 && amount <= CheatMaxAmount) {
        return int(amount);
    }
    std::printf("Settings: unknown %s '%s' (expected off, infinite or 1-%d); off\n", key.c_str(),
                value.c_str(), CheatMaxAmount);
    return CheatOff;
}

std::string CheatText(int value) {
    return value == CheatInfinite ? "infinite"
           : value >= 1 && value <= CheatMaxAmount ? std::to_string(value)
                                                   : "off";
}

template <std::size_t N>
int CheatChoice(const std::string& key, const std::string& value, const int (&choices)[N], const char* expected) {
    if (value == "off") {
        return choices[0];
    }
    char* end = nullptr;
    const long v = std::strtol(value.c_str(), &end, 10);
    if (!value.empty() && end && *end == '\0' && std::find(choices, choices + N, int(v)) != choices + N) {
        return int(v);
    }
    std::printf("Settings: unknown %s '%s' (expected %s); %d\n", key.c_str(), value.c_str(), expected, choices[0]);
    return choices[0];
}

struct MenuKeyStore {
    std::mutex mutex;
    std::string name{BbMenuKey::kDefaultName};
    std::atomic<std::uint32_t> serial{0};
};

MenuKeyStore& MenuKeyStored() {
    static MenuKeyStore store;
    return store;
}

void Set(Values& v, const std::string& key, const std::string& value) {
    const float f = float(std::atof(value.c_str()));
    const int i = std::atoi(value.c_str());
    if (key == "menu_key") {
        SetMenuKeyName(value);
    } else if (key == "menu_language") {
        if (value == "zh" || value == "zh-CN" || value == "zh_CN") {
            v.menu_language = MenuLanguage::ChineseSimplified;
            return;
        }
        bool known = false;
        for (int l = 0; l < MenuLanguageCount; ++l) {
            if (value == MenuLanguageCodes[l]) {
                v.menu_language = MenuLanguage(l);
                known = true;
            }
        }
        if (!known) {
            std::printf("Settings: unknown menu_language '%s' (expected en, ru, es, pt_BR, fr, de, it, pl "
                        "or tr, zh_CN)\n",
                        value.c_str());
        }
    } else if (const auto sw = std::find_if(std::begin(PartySwitches), std::end(PartySwitches),
                                            [&](const PartySwitch& p) { return key == p.key; });
               sw != std::end(PartySwitches)) {
        v.*(sw->member) = i != 0;
    } else if (key == "party_toasts") {
        v.party_toasts = i != 0;
    } else if (key == "party_hud") {
        v.party_hud = i != 0;
    } else if (key == "party_discovery") {
        v.party_discovery = i != 0;
    } else if (key == "party_vpn_lobby") {
        v.party_vpn_lobby = i != 0;
    } else if (key == "party_open") {
        v.party_open = i != 0;
    } else if (key == "party_open_any_level") {
        v.party_open_any_level = i != 0 || value == "on" || value == "true";
    } else if (key == "party_invaders") {
        v.party_invaders = i != 0 || value == "on" || value == "true";
    } else if (key == "party_max_invaders") {
        v.party_max_invaders = std::clamp(i, 1, 2);
    } else if (key == "party_splitscreen") {
        v.party_splitscreen = i != 0 || value == "on" || value == "true";
    } else if (key == "party_stay") {
        v.party_stay = i != 0 || value == "on" || value == "true";
    } else if (key == "party_messages") {
        v.party_messages = static_cast<int>(coop::splitscreen::ParseMessages(value));
    } else if (key == "party_conn_warnings") {
        v.party_conn_warnings = i != 0;
    } else if (key == "party_give_items") {
        v.party_give_items = i != 0;
    } else if (key == "party_give_gear") {
        v.party_give_gear = i != 0;
    } else if (key == "party_item_notices") {
        v.party_item_notices = i != 0;
    } else if (key == "party_guest_lamps") {
        v.party_guest_lamps = i != 0;
    } else if (key == "party_rot") {
        v.party_rot = i != 0;
    } else if (key == "settings_rev") {
        v.settings_rev = i;
    } else if (key == "party_boss_hp") {
        v.party_boss_hp = std::clamp(i, 0, 400);
    } else if (key == "party_boss_damage") {
        v.party_boss_damage = std::clamp(i, 0, 100);
    } else if (key == "party_boss_poise") {
        v.party_boss_poise = std::clamp(i, 0, 300);  // below 0 staggered less (2026-10-21)
    } else if (key == "party_enemy_hp") {
        v.party_enemy_hp = std::clamp(i, 0, 400);
    } else if (key == "party_enemy_damage") {
        v.party_enemy_damage = std::clamp(i, 0, 100);
    } else if (key == "party_enemy_poise") {
        v.party_enemy_poise = std::clamp(i, 0, 300);
    } else if (key == "party_name_tags") {
        v.party_name_tags = i != 0;
    } else if (key == "party_glow_off") {
        v.party_glow_off = i != 0;
    } else if (key == "party_npc_talk") {
        v.party_npc_talk = i != 0;
    } else if (key == "party_chat") {
        v.party_chat = i != 0;
    } else if (key == "party_chat_receive") {
        v.party_chat_receive = i != 0;
    } else if (key == "party_hide_bad_names") {
        v.party_hide_bad_names = i != 0;
    } else if (key == "party_pings") {
        v.party_pings = i != 0;
    } else if (key == "party_name_colours") {
        v.party_name_colours = i != 0;
    } else if (key == "party_look_sync") {
        v.party_look_sync = i != 0;
    } else if (key == "party_parallel_follow") {
        v.party_parallel_follow = i != 0;
    } else if (key == "party_settled_drop") {
        v.party_settled_drop = i != 0;
    } else if (key == "party_load_beside") {
        v.party_load_beside = i != 0;
    } else if (key == "party_nw_direct") {
        v.party_nw_direct = i != 0;
    } else if (key == "party_quick_rejoin") {
        v.party_quick_rejoin = i != 0;
    } else if (key == "party_cheat_watch") {
        v.party_cheat_watch = i != 0;
    } else if (key == "party_map_marks") {
        v.party_map_marks = i != 0;
    } else if (key == "party_through_walls") {
        v.party_through_walls = i != 0;
    } else if (key == "party_hud_ping") {
        v.party_hud_ping = i != 0;
    } else if (key == "party_stain_marker") {
        v.party_stain_marker = i != 0;
    } else if (key == "auto_hide_hud") {
        v.auto_hide_hud = i != 0;
    } else if (key == "party_friendly_fire") {
        v.party_friendly_fire = i != 0;
    } else if (key == "party_share_lamps") {
        v.party_share_lamps = i != 0;
    } else if (key == "party_guests_bring_lamps") {
        v.party_guests_bring_lamps = i != 0;
    } else if (key == "party_rendezvous") {
        v.party_rendezvous = party::traversal::rendezvous_switch(value.c_str(), false);
    } else if (key == "party_member_relay") {
        v.party_member_relay = party::traversal::rendezvous_switch(value.c_str(), true);
    } else if (key == "party_server_relay") {  // Nightwatch: the relay of last resort (party/online_relay.h)
        v.party_server_relay = party::traversal::rendezvous_switch(value.c_str(), true);
    } else if (key == "party_ipv6") {
        v.party_ipv6 = party::traversal::rendezvous_switch(value.c_str(), false);
    } else if (key == "party_vpn") {
        const std::string pref = VpnPref(value);
        v.party_vpn = pref == "auto" ? 0 : pref == "off" ? 1 : 2;
        {
            std::lock_guard<std::mutex> lk(g_vpn_mu);
            g_vpn_name = v.party_vpn == 2 ? pref : std::string();
        }
        // The network library reads BB_PARTY_VPN (an explicit variable wins: it is not replaced).
        if (!std::getenv("BB_PARTY_VPN")) PutEnv("BB_PARTY_VPN", pref.c_str());
    } else if (key == "party_npc_talk_range") {
        v.party_npc_talk_range = std::clamp(i, 0, 500);
    } else if (key == "party_guest_insight") {
        v.party_guest_insight = ParseGuestInsight(value);
    } else if (key == "party_overhead") {
        v.party_overhead = std::clamp(i, 0, 5);
    } else if (key == "upscaler") {
        for (int u = 0; u < UpscalerCount; ++u) {
            if (value == UpscalerName(u)) {
                v.upscaler = u;
            }
        }
    } else if (key == "frame_gen") {
        v.frame_gen = value == "dlss"                     ? FrameGenDlss
                      : value == "fsr"                    ? FrameGenFsr
                      : (value == "fsr3" || value == "1") ? FrameGenFsr3
                                                          : FrameGenOff;
    } else if (key == "frame_gen_cap") {
        v.frame_gen_cap = i != 0;
    } else if (key == "pad_fresh") {
        v.pad_fresh = i != 0;
    } else if (key == "ll_pacing") {
        v.ll_pacing = i != 0;
    } else if (key == "vrr") {
        v.vrr = i != 0;
    } else if (key == "frame_gen_frames") {
        v.frame_gen_frames = std::clamp(i, 1, FrameGenFramesMax);
    } else if (key == "reflex") {
        int mode = -1;
        for (int m = 0; m < ReflexCount; ++m) {
            if (value == ReflexNames[m] || value == std::to_string(m)) {
                mode = m;
            }
        }
        if (mode < 0) {
            std::printf("Settings: unknown reflex '%s' (expected off, on or boost); on\n", value.c_str());
        }
        v.reflex = mode < 0 ? ReflexOn : mode;
    } else if (key == "render_scale") {
        v.render_scale = Clamp(std::isfinite(f) && f > 0.0f ? f : 1.3f, RenderScaleMin, RenderScaleMax);
    } else if (key == "mip_bias") {
        v.mip_bias = Clamp(std::isfinite(f) ? f : 0.0f, MipBiasMin, MipBiasMax);
    } else if (key == "dlss_auto_exposure") {
        v.dlss_auto_exposure = i != 0;
    } else if (key == "preset") {
        v.preset = std::clamp(i, 0, PresetCount - 1);
    } else if (key == "sharpen") {
        v.sharpen = i != 0;
    } else if (key == "sharpness") {
        v.sharpness = Clamp(f, 0.0f, 2.0f);
    } else if (key == "jitter") {
        v.jitter = i != 0;
    } else if (key == "reactive") {
        v.reactive = i != 0;
    } else if (key == "particle_mask") {
        v.particle_mask = std::clamp(i, -1, 1);
    } else if (key == "object_motion") {
        v.object_motion = i != 0;
    } else if (key == "reactive_scale") {
        v.reactive_scale = Clamp(f, 0.0f, 16.0f);
    } else if (key == "reactive_threshold") {
        v.reactive_threshold = Clamp(f, 0.0f, 1.0f);
    } else if (key == "reactive_max") {
        v.reactive_max = Clamp(f, 0.0f, 1.0f);
    } else if (key == "frame_gen_dynamic") {
        v.frame_gen_dynamic = i != 0;
    } else if (key == "frame_gen_target_fps") {
        v.frame_gen_target_fps = std::clamp(i, 0, 1000);
    } else if (key == "live_fps") {
        v.live_fps = i != 0;
    } else if (key == "smooth_menus") {
        v.smooth_menus = i != 0;
    } else if (key == "target_fps") {
        v.target_fps = (value == "uncap" || i == 0) ? 0 : std::clamp(i, 30, 239);
    } else if (key == "max_dt_hz") {
        v.max_dt_hz = std::clamp(i, 10, 240);
    } else if (key == "fsr3_velocity_factor") {
        v.fsr3_velocity_factor = Clamp(f, 0.0f, 1.0f);
    } else if (key == "fsr3_reactiveness_scale") {
        v.fsr3_reactiveness_scale = Clamp(f, 0.0f, 4.0f);
    } else if (key == "fsr3_shading_change_scale") {
        v.fsr3_shading_change_scale = Clamp(f, 0.0f, 4.0f);
    } else if (key == "fsr3_accumulation") {
        v.fsr3_accumulation = Clamp(f, 0.0f, 1.0f);
    } else if (key == "fsr3_min_disocclusion") {
        v.fsr3_min_disocclusion = Clamp(f, -1.0f, 1.0f);
    } else if (key == "debug_view") {
    } else if (key == "show_fps") {
        v.show_fps = i != 0;
    } else if (key == "show_fps_rate") {
        v.show_fps_rate = i != 0;
    } else if (key == "show_fps_frame_time") {
        v.show_fps_frame_time = i != 0;
    } else if (key == "show_fps_upscaler") {
        v.show_fps_upscaler = i != 0;
    } else if (key == "show_fps_cpu") {
        v.show_fps_cpu = i != 0;
    } else if (key == "show_fps_gpu") {
        v.show_fps_gpu = i != 0;
    } else if (key == "show_fps_vram") {
        v.show_fps_vram = i != 0;
    } else if (key == "show_fps_clock") {
        v.show_fps_clock = i != 0;
    } else if (key == "compile_note") {
        v.show_compile_note = i != 0;
    } else if (key == "fps_position") {
        v.fps_position = std::clamp(i, 0, FpsPositionCount - 1);
    } else if (key == "fps_scale") {
        v.fps_scale = Clamp(f, 0.75f, 2.0f);
    } else if (key == "fps_text_color" || key == "fps_bg_color") {
        const char* hex = value.c_str() + (value.starts_with('#') ? 1 : 0);
        char* end = nullptr;
        const unsigned long rgb = std::strtoul(hex, &end, 16);
        if (end && end != hex && *end == '\0' && rgb <= 0xFFFFFFul) {
            (key == "fps_text_color" ? v.fps_text_color : v.fps_bg_color) = unsigned(rgb);
        }
    } else if (key == "fps_bg_opacity") {
        v.fps_bg_opacity = Clamp(f, 0.0f, 1.0f);
    } else if (key == "fps_text_opacity") {
        v.fps_text_opacity = Clamp(f, 0.1f, 1.0f);
    } else if (key == "fps_border") {
        v.fps_border = i != 0;
    } else if (key == "hide_cursor") {
        v.hide_cursor = i != 0;
    } else if (key == "map_pickups") {
        v.map_pickups = i != 0;
    } else if (key == "map_pickups_healing") {
        v.map_pickups_healing = i != 0;
    } else if (key == "map_pickups_insight") {
        v.map_pickups_insight = i != 0;
    } else if (key == "map_pickups_equipment") {
        v.map_pickups_equipment = i != 0;
    } else if (key == "map_pickups_coldblood") {
        v.map_pickups_coldblood = i != 0;
    } else if (key == "map_travel") {
        v.map_travel = i != 0;
    } else if (key == "map_boss_reveal") {
        v.map_boss_reveal = i != 0;
    } else if (key == "map_npcs") {
        v.map_npcs = value == "new_dialogue" ? 1 : value == "none" ? 2 : 0;
    } else if (key == "menu_pos") {
        float x = -1.0f, y = -1.0f;
        if (std::sscanf(value.c_str(), "%f,%f", &x, &y) == 2 && x >= 0.0f && x <= 1.0f && y >= 0.0f &&
            y <= 1.0f) {
            v.menu_x = x;
            v.menu_y = y;
        }
    } else if (key == "dlss_preset") {
        v.dlss_preset = DlssPresetFromText(value.c_str());
    } else if (key == "dlss_mip_bias") {
        v.dlss_mip_bias = i != 0;
    } else if (key == "optiscaler_compat") {
        v.optiscaler_compat = i != 0;
    } else if (key == "optiscaler_ngx_lock") {
        v.optiscaler_ngx_lock = i != 0;
    } else if (key == "optiscaler_clean_thread") {
        v.optiscaler_clean_thread = i != 0;
    } else if (key == "optiscaler_sync_submit") {
        v.optiscaler_sync_submit = value == "1" ? OptiSubmitOn : value == "0" ? OptiSubmitOff : OptiSubmitAuto;
    } else if (key == "fsr4_auto_exposure") {
        v.fsr4_auto_exposure = i != 0;
    } else if (key == "fsr4_invert_jitter") {
        v.fsr4_invert_jitter = i != 0;
    } else if (key == "widescreen") {
        v.widescreen=i!=0;
    } else if (key == "pc_controls") {
        v.pc_controls=i!=0;
    } else if (key == "mouse_camera") {
        v.mouse_camera=i!=0;
    } else if (key == "mouse_menu") {
        v.mouse_menu=i!=0;
    } else if (key == "menu_move") {
        v.menu_move=i!=0;
    } else if (key == "item_keys_use") {
        v.item_keys_use=i!=0;
    } else if (key == "mouse_invert_x") {
        v.mouse_invert_x=i!=0;
    } else if (key == "mouse_invert_y") {
        v.mouse_invert_y=i!=0;
    } else if (key == "mouse_auto_rotation") {
        v.mouse_auto_rotation=i!=0;
    } else if (key == "pc_menus") {
        v.pc_menus=i!=0;
    } else if (key == "settings_screen") {
        v.settings_screen=i!=0;
    } else if (key == "button_prompts") {
        int mode = -1;
        for (int m = 0; m < PromptsCount; ++m) {
            if (value == ButtonPromptsNames[m]) {
                mode = m;
            }
        }
        if (mode < 0) {
            std::printf("Settings: unknown button_prompts '%s' (expected auto, keyboard or controller); auto\n",
                        value.c_str());
        }
        v.button_prompts = mode < 0 ? PromptsAuto : mode;
    } else if (key == "pad_icons") {
        int mode = -1;
        for (int m = 0; m < PadIconsCount; ++m) {
            if (value == PadIconsNames[m]) {
                mode = m;
            }
        }
        if (mode < 0) {
            std::printf("Settings: unknown pad_icons '%s' (expected auto, playstation or xbox); auto\n",
                        value.c_str());
        }
        v.pad_icons = mode < 0 ? PadIconsAuto : mode;
    } else if (key == "mouse_sensitivity") {
        v.mouse_sensitivity=std::clamp(i,-10,20);
    } else if (key == "camera_controls") {
        v.camera_controls = i != 0;
    } else if (key == "change_appearance") {
        v.change_appearance = i != 0;
    } else if (key == "rebirth") {
        v.rebirth = i != 0;
    } else if (key == "manual_ng_plus") {
        v.manual_ng_plus = i != 0;
    } else if (key == "isz_chalice_fix") {
        v.isz_chalice_fix = i != 0;
    } else if (key == "camera_fov_scale") {
        v.camera_fov_scale = Clamp(std::isfinite(f) ? f : 1.0f, 1.0f, 1.5f);
    } else if (key == "camera_distance_scale") {
        v.camera_distance_scale = Clamp(std::isfinite(f) ? f : 1.0f, 0.5f, 1.5f);
    } else if (key == "camera_height_scale") {
        v.camera_height_scale = Clamp(std::isfinite(f) ? f : 1.0f, 0.5f, 1.5f);
    } else if (key == "graphics_controls") {
        v.graphics_controls=i!=0;
    } else if (key == "graphics_vignette") {
        v.graphics_vignette=i!=0;
    } else if (key == "graphics_ao_strength") {
        v.graphics_ao_strength=Clamp(std::isfinite(f)?f:1.0f,0.0f,5.0f);
    } else if (key == "graphics_volumetric_intensity") {
        v.graphics_volumetric_intensity=Clamp(std::isfinite(f)?f:0.2f,0.0f,3.0f);
    } else if (key == "graphics_point_fog_intensity") {
        v.graphics_point_fog_intensity=Clamp(std::isfinite(f)?f:0.2f,0.0f,3.0f);
    } else if (key == "graphics_point_fog_glow_size") {
        v.graphics_point_fog_glow_size=PointFogGlowSize(f);
    } else if (key == "graphics_point_fog_falloff") {
        if (value != "0" && value != "1") {
            std::printf("Settings: unknown graphics_point_fog_falloff '%s' (expected 0 or 1); classic\n",
                        value.c_str());
        }
        v.graphics_point_fog_falloff = value == "1" ? PointFogFalloffInverseSquare : PointFogFalloffClassic;
    } else if (key == "graphics_gi_strength") {
        v.graphics_gi_strength=Clamp(std::isfinite(f)?f:6.0f,0.0f,12.0f);
    } else if (key == "graphics_ssr_intensity") {
        v.graphics_ssr_intensity=Clamp(std::isfinite(f)?f:1.0f,0.0f,3.0f);
    } else if (key == "graphics_shadow_scale") {
        v.graphics_shadow_scale=Clamp(std::isfinite(f)?f:1.0f,0.25f,8.0f);
    } else if (key == "graphics_bloom") {
        v.graphics_bloom=Clamp(std::isfinite(f)?f:1.0f,0.0f,10.0f);
    } else if (key == "graphics_saturation") {
        v.graphics_saturation=Clamp(std::isfinite(f)?f:1.0f,0.0f,5.0f);
    } else if (key == "graphics_fog") {
        v.graphics_fog=Clamp(std::isfinite(f)?f:1.0f,0.0f,5.0f);
    } else if (key == "graphics_brightness") {
        v.graphics_brightness=Clamp(std::isfinite(f)?f:1.0f,0.0f,5.0f);
    } else if (key == "graphics_contrast") {
        v.graphics_contrast=Clamp(std::isfinite(f)?f:1.0f,0.5f,1.5f);
    } else if (key == "graphics_hue") {
        v.graphics_hue=Clamp(std::isfinite(f)?f:0.0f,-180.0f,180.0f);
    } else if (key == "model_lod") {
        // 2 (the community patch "Model LOD 2 (Lowest)") is read as 1: the game draws nothing
        // for a model without a third detail level, and some floors have none (the Lecture
        // Building's floor showed the background through it). -2 (the community patch "Model
        // LOD -2 (Highest)") is an opt-in: its bias reaches only one of the game's three model draw
        // paths, and many objects past their nearest detail distance (10-15 m) were then not drawn
        // at all, so Central Yharnam's corpses popped in close and vanished again further away.
        // A -2 saved before settings_rev 2 is turned into 0 once (Load).
        v.model_lod = i == -2 ? -2 : std::clamp(i, 0, 1);
    } else if (key == "graphics_shadow_resolution") {
        v.graphics_shadow_resolution = std::clamp(i, 0, 2);
    } else if (key == "graphics_local_shadow_resolution") {
        v.graphics_local_shadow_resolution = std::clamp(i, 0, 2);
    } else if (key == "graphics_motion_blur_quality") {
        v.graphics_motion_blur_quality = std::clamp(i, 0, 1);
    } else if (key == "graphics_smooth_normals") {
        v.graphics_smooth_normals = i != 0 ? 1 : 0;
    } else if (key == "graphics_ao_quality") {
        if (value != "0" && value != "1") {
            std::printf("Settings: unknown graphics_ao_quality '%s' (expected 0 or 1); regular GTAO\n",
                        value.c_str());
        }
        v.graphics_ao_quality = value == "1" ? 1 : 0;
    } else if (key == "texture_quality") {
        // A name in any case ("Half"); anything else keeps the value (auto by default).
        if (const int q = TextureQuality::Parse(value.c_str()); q >= 0) v.texture_quality = q;
    } else if (key == "fullscreen") {
        v.fullscreen = i != 0;
    } else if (key == "hdr") {
        v.hdr = i != 0;
    } else if (key == "hdr_paper_white") {
        v.hdr_paper_white = Clamp(std::isfinite(f) ? f : HdrPaperWhiteDefault, HdrPaperWhiteMin,
                                  HdrPaperWhiteMax);
    } else if (key == "hdr_peak") {
        v.hdr_peak = Clamp(std::isfinite(f) ? f : HdrPeakDefault, HdrPeakMin, HdrPeakMax);
    } else if (key == "hdr_peak_auto") {
        v.hdr_peak_auto = i != 0;
    } else if (key == "hdr_preset") {
        if (!value.empty()) v.hdr_preset = std::clamp(i, 0, HdrPresetCount - 1);
        loaded_hdr_preset = true;
    } else if (key == "hdr_settings_mode") {
        if (!value.empty()) v.hdr_settings_mode = std::clamp(i, 0, 2);
    } else if (key.size() == 11 && key.starts_with("hdr_preset") && key[10] >= '1' &&
               key[10] <= '0' + HdrPresetCount - 1) {
        std::scoped_lock lock{hdr_slot_mutex};
        hdr_slots[key[10] - '1'] = value;
    } else if (key == "hdr_boost") {
        v.hdr_boost = Clamp(std::isfinite(f) ? f : HdrBoostDefault, 0.0f, 1.0f);
    } else if (key == "hdr_ui_nits") {
        v.hdr_ui_nits = Clamp(std::isfinite(f) ? f : HdrUiNitsDefault, HdrUiNitsMin, HdrUiNitsMax);
    } else if (key == "hdr_ui_brightness") {
        // The earlier setting, times paper white (written after it): in nits. hdr_ui_nits, when
        // the same text has it, comes later and wins.
        const float ratio = Clamp(std::isfinite(f) ? f : 1.0f, HdrUiBrightnessMin, HdrUiBrightnessMax);
        v.hdr_ui_nits = Clamp(std::round(ratio * v.hdr_paper_white.load()), HdrUiNitsMin, HdrUiNitsMax);
    } else if (key == "hdr_ui_color") {
        v.hdr_ui_color = Clamp(std::isfinite(f) ? f : HdrUiColorDefault, 0.0f, 1.0f);
    } else if (key == "hdr_mode") {
        // Native+'s name before 0.9.38.2 is still read (and written back as nativeplus).
        int mode = value == "psychov30" ? int(HdrModePsychoV30) : -1;
        for (int m = 0; m < HdrModeCount; ++m) {
            if (value == HdrModeNames[m]) {
                mode = m;
            }
        }
        if (mode < 0) {
            std::printf("Settings: unknown hdr_mode '%s' (expected native, expand or nativeplus); "
                        "native\n", value.c_str());
        }
        v.hdr_mode = mode < 0 ? HdrModeNative : mode;
    } else if (key == "hdr_exposure") {
        v.hdr_exposure = Clamp(std::isfinite(f) ? f : 1.0f, 0.0f, 2.0f);
    } else if (key == "hdr_contrast") {
        v.hdr_contrast = Clamp(std::isfinite(f) ? f : 50.0f, 0.0f, 100.0f);
    } else if (key == "hdr_grade_highlights") {
        v.hdr_grade_highlights = Clamp(std::isfinite(f) ? f : 50.0f, 0.0f, 100.0f);
    } else if (key == "hdr_shadows") {
        v.hdr_shadows = Clamp(std::isfinite(f) ? f : 50.0f, 0.0f, 100.0f);
    } else if (key == "hdr_saturation") {
        v.hdr_saturation = Clamp(std::isfinite(f) ? f : 50.0f, 0.0f, 100.0f);
    } else if (key == "hdr_bloom") {
        v.hdr_bloom = Clamp(std::isfinite(f) ? f : 50.0f, 0.0f, 100.0f);
    } else if (key == "hdr_scene_grading") {
        v.hdr_scene_grading = Clamp(std::isfinite(f) ? f : 100.0f, 0.0f, 100.0f);
    } else if (key == "hdr_black_floor") {
        v.hdr_black_floor = Clamp(std::isfinite(f) ? f : 0.0f, 0.0f, 2.0f);
    } else if (key == "hdr_hue_correction") {
        // Below 0 (a test build's "not set") or not a number: left as it is (the default, or
        // 100 % from hdr_tonemapper=7 read before it).
        if (std::isfinite(f) && f >= 0.0f) {
            v.hdr_hue_correction = Clamp(f, 0.0f, 100.0f);
        }
    } else if (key == "hdr_vplus_highlights") {
        v.hdr_vplus_highlights = Clamp(std::isfinite(f) ? f : 0.0f, 0.0f, 100.0f);
    } else if (key == "hdr_tonemapper") {
        // PsychoV or Vanilla+. 7, 0.9.38.2's PsychoV (Vanilla+'s curve above mid grey and its
        // hues), is PsychoV with both sliders at 100 %; the earlier Vanilla, Hybrid, Neutwo and
        // PsychoV-17 read as Vanilla+.
        if (i == HdrToneMapperPsychoVPlus) {
            v.hdr_vplus_highlights = 100.0f;
            v.hdr_hue_correction = 100.0f;
        }
        v.hdr_tonemapper = i == HdrToneMapperPsychoV || i == HdrToneMapperPsychoVPlus
                               ? HdrToneMapperPsychoV
                               : HdrToneMapperVanillaPlus;
    } else if (key == "hdr_compare") {
        v.hdr_compare = std::clamp(i, 0, 1);
    } else if (key == "live_resolution") {
        v.live_resolution = value == "auto" ? -1 : std::clamp(i, 0, 1);
    } else if (key == "cheat_vials") {
        v.cheat_vials = CheatValue(key, value);
    } else if (key == "cheat_bullets") {
        v.cheat_bullets = CheatValue(key, value);
    } else if (key == "cheat_stamina") {
        v.cheat_stamina = i != 0;
    } else if (key == "cheat_stamina_idle") {
        v.cheat_stamina_idle = i != 0;
    } else if (key == "cheat_stealth") {
        v.cheat_stealth = i != 0;
    } else if (key == "cheat_keep_echoes") {
        v.cheat_keep_echoes = i != 0;
    } else if (key == "cheat_no_durability") {
        v.cheat_no_durability = i != 0;
    } else if (key == "cheat_consumables") {
        v.cheat_consumables = i != 0;
    } else if (key == "fast_fades") {
        v.fast_fades = i != 0;
    } else if (key == "load_workers") {
        v.load_workers = i != 0;
    } else if (key == "cheat_gun_range") {
        v.cheat_gun_range = CheatChoice(key, value, CheatGunRanges, "off, 150, 200 or 300");
    } else if (key == "cheat_echo_multiplier") {
        v.cheat_echo_multiplier = CheatChoice(key, value, CheatEchoMultipliers, "1, 2, 5 or 10");
    } else if (key == "output_res") {
        int w = 0, h = 0;
        char tail = 0;
        if (value == "auto") {
            v.output_res = OutputAuto;
        } else if (std::sscanf(value.c_str(), "%dx%d%c", &w, &h, &tail) == 2 && ValidOutputSize(w, h)) {
            v.output_res = OutputCustom;
            v.custom_output_w = w & ~1;
            v.custom_output_h = h & ~1;
        }
        for (int r = 0; r < OutputAuto; ++r) {
            if (value == std::to_string(OutputWidths[r]) + "x" + std::to_string(OutputHeights[r])) {
                v.output_res = r;
            }
        }
    } else {
        for (int e = 0; e < EffectCount; ++e) {
            if (key == Effects[e].key) {
                v.effects[e] = i != 0 && EffectAvailable(e);
            }
        }
    }
}

MenuLanguage LanguageOfLocale(const char* lang) {
    if (!lang || !lang[0] || !lang[1]) {
        return MenuLanguage::English;
    }
    const auto lower = [lang](int i) { return char(std::tolower(static_cast<unsigned char>(lang[i]))); };
    if (lower(0) == 'p' && lower(1) == 't') {
        return (lang[2] == '_' || lang[2] == '-') && lower(3) == 'b' && lower(4) == 'r'
                   ? MenuLanguage::PortugueseBrazil
                   : MenuLanguage::English;
    }
    for (int l = 0; l < MenuLanguageCount; ++l) {
        const char* code = MenuLanguageCodes[l];
        if (code[2] == '\0' && lower(0) == code[0] && lower(1) == code[1]) {
            return MenuLanguage(l);
        }
    }
    return MenuLanguage::English;
}

// The Native+ settings a preset holds, as lantern.ini writes them, separated by `sep`.
std::string HdrText(const Values& v, char sep) {
    std::string out;
    char item[64];
    const auto add = [&](const char* format, auto... args) {
        std::snprintf(item, sizeof(item), format, args...);
        out += item;
        out += sep;
    };
    add("hdr_paper_white=%.0f", v.hdr_paper_white.load());
    add("hdr_peak=%.0f", v.hdr_peak.load());
    add("hdr_peak_auto=%d", v.hdr_peak_auto.load() ? 1 : 0);
    add("hdr_ui_nits=%.0f", v.hdr_ui_nits.load());
    add("hdr_tonemapper=%d", v.hdr_tonemapper.load());
    add("hdr_exposure=%.2f", v.hdr_exposure.load());
    add("hdr_contrast=%.0f", v.hdr_contrast.load());
    add("hdr_grade_highlights=%.0f", v.hdr_grade_highlights.load());
    add("hdr_shadows=%.0f", v.hdr_shadows.load());
    add("hdr_saturation=%.0f", v.hdr_saturation.load());
    add("hdr_bloom=%.0f", v.hdr_bloom.load());
    add("hdr_scene_grading=%.0f", v.hdr_scene_grading.load());
    add("hdr_black_floor=%.2f", v.hdr_black_floor.load());
    add("hdr_hue_correction=%.0f", v.hdr_hue_correction.load());
    add("hdr_vplus_highlights=%.0f", v.hdr_vplus_highlights.load());
    return out;
}

// A preset's text applied to the settings (HdrText with ';').
void ApplyHdrText(Values& v, const std::string& text) {
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find(';', start);
        if (end == std::string::npos) end = text.size();
        const std::string item = text.substr(start, end - start);
        if (const auto eq = item.find('=');
            eq != std::string::npos && item.compare(0, 4, "hdr_") == 0 &&
            item.compare(0, 10, "hdr_preset") != 0) {
            Set(v, item.substr(0, eq), item.substr(eq + 1));
        }
        start = end + 1;
    }
}

void ResetHdr(Values& v) {
    v.hdr_paper_white = DefaultGameNits();
    v.hdr_peak = DefaultPeakNits();
    v.hdr_peak_auto = true; // the display's peak when it reports one
    v.hdr_ui_nits = HdrUiNitsDefault;
    v.hdr_tonemapper = HdrToneMapperVanillaPlus;
    v.hdr_exposure = 1.0f;
    v.hdr_contrast = 50.0f;
    v.hdr_grade_highlights = 50.0f;
    v.hdr_shadows = 50.0f;
    v.hdr_saturation = 50.0f;
    v.hdr_bloom = 50.0f;
    v.hdr_scene_grading = 100.0f;
    v.hdr_black_floor = 0.0f;
    v.hdr_hue_correction = 0.0f;
    v.hdr_vplus_highlights = 0.0f;
}

} // namespace

void SelectHdrPreset(int preset) {
    auto& v = Get();
    preset = std::clamp(preset, 0, HdrPresetCount - 1);
    const int previous = v.hdr_preset;
    if (preset == previous) {
        return;
    }
    std::string text;
    {
        std::scoped_lock lock{hdr_slot_mutex};
        if (previous > 0) {
            hdr_slots[previous - 1] = HdrText(v, ';');
        }
        if (preset > 0) {
            text = hdr_slots[preset - 1];
        }
    }
    if (preset > 0) {
        ResetHdr(v); // a preset never saved starts from the defaults; a saved one sets them all
        ApplyHdrText(v, text);
    }
    v.hdr_preset = preset;
}

void ResetHdr() {
    ResetHdr(Get());
}

float DisplayPeak() {
    return Get().hdr_display_peak.load();
}

float DefaultPeakNits() {
    const float peak = DisplayPeak();
    return peak >= HdrPeakMin ? std::clamp(std::round(peak), 200.0f, HdrPeakMax) : HdrPeakDefault;
}

float DefaultGameNits() {
    // BT.2408's HDR reference white, whatever the display's peak.
    return HdrPaperWhiteDefault;
}

float HueCorrectionPercent() {
    return std::clamp(Get().hdr_hue_correction.load(), 0.0f, 100.0f);
}

float VanillaPlusHighlightsPercent() {
    return std::clamp(Get().hdr_vplus_highlights.load(), 0.0f, 100.0f);
}

void SetDisplayPeak(float nits) {
    Get().hdr_display_peak = nits > 0.0f ? nits : 0.0f;
}

// The display's size for output_res = auto: BB_DISPLAY_SIZE ("WxH", from run_windows.py), even
// (the game has half-resolution buffers); 1920x1080 without it.
static std::pair<int, int> DisplaySize() {
    static const std::pair<int, int> size = [] {
        int w = 0, h = 0;
        const char* env = std::getenv("BB_DISPLAY_SIZE");
        if (env && std::sscanf(env, "%dx%d", &w, &h) == 2 && w >= 640 && h >= 360 && w <= 16384 &&
            h <= 8640) {
            return std::pair<int, int>{w & ~1, h & ~1};
        }
        return std::pair<int, int>{1920, 1080};
    }();
    return size;
}

bool ValidOutputSize(int w, int h) {
    return w >= 640 && h >= 360 && w <= 16384 && h <= 8640;
}

int OutputWidth(int index) {
    index = std::clamp(index, 0, OutputCount - 1);
    if (index == OutputCustom) return Get().custom_output_w;
    return index == OutputAuto ? DisplaySize().first : OutputWidths[index];
}

int OutputHeight(int index) {
    index = std::clamp(index, 0, OutputCount - 1);
    if (index == OutputCustom) return Get().custom_output_h;
    return index == OutputAuto ? DisplaySize().second : OutputHeights[index];
}

Values& Get() {
    static Values values;
    return values;
}

std::string MenuKeyName() {
    MenuKeyStore& store = MenuKeyStored();
    const std::scoped_lock lock{store.mutex};
    return store.name;
}

void SetMenuKeyName(std::string_view name) {
    std::string text = BbMenuKey::Stored(name);
    MenuKeyStore& store = MenuKeyStored();
    {
        const std::scoped_lock lock{store.mutex};
        if (store.name == text) return;
        store.name = std::move(text);
    }
    store.serial.fetch_add(1, std::memory_order_release);
}

std::uint32_t MenuKeySerial() {
    return MenuKeyStored().serial.load(std::memory_order_acquire);
}

const char* MenuText(const char* english, const char* russian) {
    switch (const MenuLanguage language = Get().menu_language) {
    case MenuLanguage::English: return english;
    case MenuLanguage::Russian: return russian;
    default: return MenuTranslation(language, english);
    }
}

void Load() {
    auto& v = Get();
    for (int e = 0; e < EffectCount; ++e) {
        v.effects[e] = Effects[e].default_on;
    }
    {
        const char* lang = std::getenv("BB_MENU_LANGUAGE");
        if (!lang || !*lang) {
            for (const char* key : {"LC_ALL", "LC_MESSAGES", "LANG", "LANGUAGE"}) {
                if (const char* value = std::getenv(key); value && *value) {
                    lang = value;
                    break;
                }
            }
        }
        v.menu_language = LanguageOfLocale(lang);
    }
    v.settings_rev = 0;
    bool have_file = false;
    loaded_hdr_preset = false;
    {
        std::scoped_lock lock{hdr_slot_mutex};
        hdr_slots = {};
    }
    if (FILE* file = std::fopen(Path(), "r")) {
        have_file = true;
        char line[2048]; // the HDR presets' lines are long
        while (std::fgets(line, sizeof(line), file)) {
            std::string text{line};
            text.erase(text.find_last_not_of(" \t\r\n") + 1);
            const auto eq = text.find('=');
            if (text.empty() || text[0] == '#' || eq == std::string::npos) {
                continue;
            }
            Set(v, text.substr(0, eq), text.substr(eq + 1));
        }
        std::fclose(file);
        std::printf("Settings: %s\n", Path());
    }
    // One-time changes of saved settings (kSettingsRev; the launcher does the same when it starts
    // first). A new bbport.ini starts at the current revision.
    if (!have_file) {
        v.settings_rev = kSettingsRev;
    } else if (v.settings_rev < kSettingsRev) {
        const int was = v.settings_rev.load();
        if (was < 1) v.party_rot = false;  // rev 1 (0.7.2): rot off by default, the old saved 1 was the old default
        if (was < 2 && v.model_lod == -2) v.model_lod = 0;  // rev 2: Highest became an opt-in
        if (was < 3) v.change_appearance = v.rebirth = true;  // rev 3 (0.2.5): mirror and Rebirth on by default
        if (was < 4) {  // rev 4 (0.3.0): the new party defaults, once; each can be switched back off afterwards
            for (std::atomic<bool> Values::*on :
                 {&Values::party_guest_gather, &Values::party_layer_travel, &Values::party_chat, &Values::party_give_items,
                  &Values::party_give_gear, &Values::party_look_sync, &Values::party_map_marks, &Values::party_glyph_list,
                  &Values::party_guest_altar})
                v.*on = true;
            v.party_phantom_hp = false;
        }
        if (was < 5) v.ll_pacing = false;  // rev 5 (0.3.2): low-latency pacing off by default (NW-69aae50)
        // rev 6 (0.3.2, visy 0.8.2): Hold the screen until smooth became on by default; the saves before wrote an
        // explicit 0 for everyone. Turn it on once; a later 0 stays.
        if (was < 6) v.party_settled_drop = true;
        // rev 7 (0.3.4 beta 4): Rebirth at the Doll off once for everyone and off by default (user, 7 Dec 2026).
        if (was < 7) v.rebirth = false;
        v.settings_rev = kSettingsRev;
        std::printf("Settings: bbport.ini settings_rev %d -> %d (one-time changes)\n", was, kSettingsRev);
        Save();  // every saved key rewritten with its value (the ones changed above too), settings_rev with it
    }
    // A file from before the HDR presets: the HDR settings it has become Preset #1.
    if (!loaded_hdr_preset) {
        v.hdr_preset = 1;
        std::scoped_lock lock{hdr_slot_mutex};
        if (hdr_slots[0].empty()) {
            hdr_slots[0] = HdrText(v, ';');
        }
    }
    // Environment overrides (scripts, A/B tests).
    if (const char* env = std::getenv("BB_UPSCALER")) {
        v.upscaler = UpscalerOff;
        for (int u = 0; u < UpscalerCount; ++u) {
            if (std::strcmp(env, UpscalerName(u)) == 0) v.upscaler = u;
        }
    }
    const std::pair<const char*, const char*> env_keys[] = {
        {"BB_PARTY_VPN", "party_vpn"},  {"BB_PARTY_DISCOVERY", "party_discovery"}, {"BB_PARTY_HIDE_BAD_NAMES", "party_hide_bad_names"}, {"BB_PARTY_VPN_LOBBY", "party_vpn_lobby"},
        {"BB_TEXTURE_QUALITY", "texture_quality"},
        {"BB_LIVE_FPS", "live_fps"}, {"BB_SMOOTH_MENUS", "smooth_menus"}, {"BB_MAX_DT_HZ", "max_dt_hz"}, {"BB_PARTY_INVADERS", "party_invaders"}, {"BB_PARTY_MAX_INVADERS", "party_max_invaders"},
        {"BB_AUTO_HUD", "auto_hide_hud"}, {"BB_PARTY_NAME_COLOURS", "party_name_colours"}, {"BB_PARTY_LOOK_SYNC", "party_look_sync"}, {"BB_PARTY_MAP_MARKS", "party_map_marks"},
        {"BB_PARTY_PARALLEL_FOLLOW", "party_parallel_follow"}, {"BB_PARTY_SETTLED_DROP", "party_settled_drop"}, {"BB_PARTY_LOAD_BESIDE", "party_load_beside"},
        {"BB_PARTY_QUICK_REJOIN", "party_quick_rejoin"}, {"BB_PARTY_NW_DIRECT", "party_nw_direct"}, {"BB_PARTY_CHEAT_WATCH", "party_cheat_watch"},
        {"BB_PARTY_OPEN", "party_open"}, {"BB_PARTY_OPEN_ANY_LEVEL", "party_open_any_level"}, {"BB_PARTY_SPLITSCREEN", "party_splitscreen"}, {"BB_PARTY_STAY", "party_stay"}, {"BB_PARTY_MESSAGES", "party_messages"},  // visy 0.7.5 (2179ec17, 51fb67e9)
        {"BB_FSR_SHARPNESS", "sharpness"},        {"BB_JITTER", "jitter"},
        {"BB_REACTIVE", "reactive"},              {"BB_REACTIVE_SCALE", "reactive_scale"},
        {"BB_PARTICLE_MASK", "particle_mask"},
        {"BB_REACTIVE_THRESHOLD", "reactive_threshold"}, {"BB_REACTIVE_MAX", "reactive_max"},
        {"BB_UPSCALE_PRESET", "preset"},            {"BB_OBJECT_MOTION", "object_motion"},
        {"BB_HDR", "hdr"},                          {"BB_HDR_PAPER_WHITE", "hdr_paper_white"},
        {"BB_HDR_PEAK", "hdr_peak"},                {"BB_HDR_BOOST", "hdr_boost"},
        {"BB_HDR_MODE", "hdr_mode"},                {"BB_FRAME_GEN", "frame_gen"},
        {"BB_FRAME_GEN_CAP", "frame_gen_cap"},     {"BB_DLSS_PRESET", "dlss_preset"},
        {"BB_DLSS_MIP_BIAS", "dlss_mip_bias"},   {"BB_FRAME_GEN_FRAMES", "frame_gen_frames"},
        {"BB_REFLEX", "reflex"},                   {"BB_RENDER_SCALE", "render_scale"},
        {"BB_MIP_BIAS", "mip_bias"},                {"BB_PAD_FRESH", "pad_fresh"}, {"BB_LL_PACING", "ll_pacing"}, {"BB_VRR", "vrr"},
    };
    for (const auto& [env, key] : env_keys) {
        if (const char* value = std::getenv(env)) {
            Set(v, key, value);
        }
    }
    // The DHT rendezvous opt-in: the launcher's Party tab (BB_PARTY_RENDEZVOUS) wins over the ini.
    v.party_rendezvous = party::traversal::rendezvous_switch(std::getenv("BB_PARTY_RENDEZVOUS"), v.party_rendezvous);
    // F2 (0.7.1): the member relay and IPv6 (on by default): the launcher's Party tab wins over the ini.
    v.party_member_relay = party::traversal::rendezvous_switch(std::getenv("BB_PARTY_MEMBER_RELAY"), v.party_member_relay);
    v.party_ipv6 = party::traversal::rendezvous_switch(std::getenv("BB_PARTY_IPV6"), v.party_ipv6);
    // I1 friendly fire (tests, scripted hosts): BB_PARTY_FRIENDLY_FIRE=0/1 wins over the ini.
    if (const char* ff = std::getenv("BB_PARTY_FRIENDLY_FIRE"); ff && (ff[0] == '0' || ff[0] == '1'))
        v.party_friendly_fire = ff[0] == '1';
    if (const char* sl = std::getenv("BB_PARTY_SHARE_LAMPS"); sl && (sl[0] == '0' || sl[0] == '1'))
        v.party_share_lamps = sl[0] == '1';
    if (const char* gb = std::getenv("BB_PARTY_GUESTS_BRING_LAMPS"); gb && (gb[0] == '0' || gb[0] == '1'))
        v.party_guests_bring_lamps = gb[0] == '1';
    // C4 rot (tests, scripted hosts): BB_PARTY_ROT=0/1 wins over the ini.
    if (const char* ro = std::getenv("BB_PARTY_ROT"); ro && (ro[0] == '0' || ro[0] == '1')) v.party_rot = ro[0] == '1';
    // The party gameplay switches: BB_PARTY_*=0/1 (tools/mp, scripts) wins over the ini; an unset
    // variable gets the ini's value, for the party modules that read their switch at start.
    // BB_PARTY_SWITCH_ENV lists the variables put there: a restart from the menu (runtime_restart
    // inherits this environment) reads the ini again instead of the old exported values.
    {
        const char* exported_before = std::getenv("BB_PARTY_SWITCH_ENV");
        const std::string before = exported_before ? "," + std::string(exported_before) + "," : "";
        std::string exported;
        const auto take = [&](const char* env, auto&& apply, const std::string& ini_value) {
            const char* e = std::getenv(env);
            if (e && e[0] && before.find("," + std::string(env) + ",") == std::string::npos) {
                apply(e);
                return;
            }
            PutEnv(env, ini_value.c_str());
            exported += (exported.empty() ? "" : ",") + std::string(env);
        };
        for (const PartySwitch& sw : PartySwitches) {
            if (!sw.env_export) {
                if (const char* e = std::getenv(sw.env); e && e[0]) v.*(sw.member) = e[0] != '0';
                continue;
            }
            take(sw.env, [&](const char* e) { v.*(sw.member) = e[0] != '0'; },
                 (v.*(sw.member)).load() ? "1" : "0");
        }
        take("BB_PARTY_GUEST_INSIGHT", [&](const char* e) { v.party_guest_insight = ParseGuestInsight(e); },
             GuestInsightName(v.party_guest_insight));
        PutEnv("BB_PARTY_SWITCH_ENV", exported.c_str());
    }
    if (std::getenv("BB_HDR_PEAK")) {
        v.hdr_peak_auto = false;
    }
    v.startup_preset = v.preset;
    v.startup_render_scale = v.render_scale;
    v.startup_frame_gen = v.frame_gen;
    v.startup_upscaler = v.upscaler;
    v.startup_object_motion = v.object_motion;
    for (int e = 0; e < EffectCount; ++e) {
        v.startup_effects[e] = v.effects[e];
    }
    v.startup_model_lod = v.model_lod;
    v.startup_texture_quality = v.texture_quality;
    v.startup_shadow_resolution = v.graphics_shadow_resolution;
    v.startup_local_shadow_resolution = v.graphics_local_shadow_resolution;
    v.startup_motion_blur_quality = v.graphics_motion_blur_quality;
    v.startup_ao_quality = v.graphics_ao_quality;
    v.startup_smooth_normals = v.graphics_smooth_normals;
    v.startup_output_res = v.output_res;
    v.startup_live_resolution = v.live_resolution;
    v.startup_hdr = v.hdr;
    v.startup_optiscaler = {v.optiscaler_compat, v.optiscaler_ngx_lock, v.optiscaler_clean_thread,
                            v.optiscaler_sync_submit};
    v.startup_psychov30 = v.startup_hdr && v.hdr_mode == HdrModePsychoV30;
}

void ConfigureUpscalerSupport(bool fsr4, bool fsr411, bool dlss, bool fsr_sdk, bool fsr4_to_sdk) {
    auto& v = Get();
    v.fsr4_supported = fsr4 && !(fsr4_to_sdk && fsr_sdk);
    v.fsr411_supported = fsr4 && fsr411;
    v.dlss_supported = dlss;
    v.fsr_sdk_supported = fsr_sdk;
    const int requested = v.upscaler;
    if (requested == UpscalerFsr4 && fsr4_to_sdk && fsr_sdk) {
        std::printf("Upscaler: fsr4 runs through AMD's FSR SDK on this GPU: the built-in FSR 4 model is "
                    "far slower on Radeon (BB_FSR4_BUILTIN_AMD=1 keeps it)\n");
        v.upscaler = UpscalerFsr;
    } else if (requested == UpscalerFsr && !fsr_sdk) {
        v.fsr4_problem = "FSR needs the AMD FSR SDK files (engine/fsr_sdk); using FSR 3.1";
        std::printf("Upscaler: fsr unavailable (AMD FSR SDK files missing or GPU unsupported); falling back to FSR 3.1 before the first frame\n");
        v.upscaler = UpscalerFsr3;
    } else if (requested == UpscalerDlss && !dlss) {
        v.fsr4_problem = "DLSS needs an NVIDIA RTX GPU, its driver's NGX and nvngx_dlss; using FSR 3.1";
        std::printf("Upscaler: dlss unavailable; falling back to FSR 3.1 before the first frame\n");
        v.upscaler = UpscalerFsr3;
    } else if (requested == UpscalerFsr411 && !v.fsr411_supported && v.fsr4_supported) {
        v.fsr4_problem = "FSR 4.1.1 needs its fsr4_411 files and a GPU that runs its shaders; using FSR 4";
        std::printf("Upscaler: fsr411 unavailable (GPU or fsr4_411 files); falling back to FSR 4 before the first frame\n");
        v.upscaler = UpscalerFsr4;
    } else if ((requested == UpscalerFsr4 && !v.fsr4_supported) ||
        (requested == UpscalerFsr411 && !v.fsr411_supported)) {
        v.fsr4_problem = "GPU does not support the selected FSR 4 shaders; using FSR 3.1";
        std::printf("Upscaler: %s unsupported on this GPU; falling back to FSR 3.1 before the first frame\n",
                    UpscalerName(requested));
        v.upscaler = UpscalerFsr3;
    }
}

bool FixedRenderSession() {
    const char* size = std::getenv("BB_RENDER_RES");
    return size && size[0];
}

int RenderPreset() {
    const auto& v = Get();
    return FixedRenderSession() ? v.startup_preset :
        v.upscaler == UpscalerTaa ? NativeAA : v.preset.load();
}

bool ResolutionNeedsRestart() {
    const auto& v = Get();
    return FixedRenderSession() &&
        (v.preset != v.startup_preset || v.output_res != v.startup_output_res ||
         (v.preset == PresetCustom && v.render_scale != v.startup_render_scale) ||
         (v.upscaler == UpscalerOff) != (v.startup_upscaler == UpscalerOff) ||
         (v.upscaler == UpscalerTaa) != (v.startup_upscaler == UpscalerTaa));
}


std::vector<std::pair<std::string, std::string>> ReadLines(const std::string& prefix) {
    std::vector<std::pair<std::string, std::string>> lines;
    if (FILE* file = std::fopen(Path(), "r")) {
        char line[512];
        while (std::fgets(line, sizeof(line), file)) {
            std::string text{line};
            text.erase(text.find_last_not_of(" \t\r\n") + 1);
            const auto eq = text.find('=');
            if (text.empty() || text[0] == '#' || eq == std::string::npos) {
                continue;
            }
            std::string key = text.substr(0, eq);
            key.erase(key.find_last_not_of(" \t") + 1);
            key.erase(0, key.find_first_not_of(" \t"));
            if (key.compare(0, prefix.size(), prefix) == 0) {
                lines.emplace_back(key, text.substr(eq + 1));
            }
        }
        std::fclose(file);
    }
    return lines;
}

void Save() {
    static std::mutex save_mutex;
    std::lock_guard lock(save_mutex);
    const auto& v = Get();
    std::vector<std::pair<std::string, std::string>> keys;
    const auto put = [&](const char* key, std::string value) { keys.emplace_back(key, std::move(value)); };
    const auto fixed = [](float value, int digits) {
        char text[32];
        std::snprintf(text, sizeof(text), "%.*f", digits, value);
        return std::string(text);
    };
    const auto flag = [](bool value) { return std::string(value ? "1" : "0"); };
    put("menu_language", MenuLanguageCodes[int(v.menu_language.load())]);
    put("party_toasts", flag(v.party_toasts));
    put("party_hud", flag(v.party_hud));
    put("party_discovery", flag(v.party_discovery));
    put("party_vpn_lobby", flag(v.party_vpn_lobby));
    put("party_open", flag(v.party_open));
    put("party_open_any_level", flag(v.party_open_any_level));
    put("party_invaders", flag(v.party_invaders));
    put("party_max_invaders", std::to_string(std::clamp(v.party_max_invaders.load(), 1, 2)));
    put("party_splitscreen", flag(v.party_splitscreen));
    put("party_stay", flag(v.party_stay));
    put("party_messages", coop::splitscreen::MessagesName(coop::splitscreen::ClampMessages(v.party_messages.load())));
    put("party_conn_warnings", flag(v.party_conn_warnings));
    put("party_give_items", flag(v.party_give_items));
    put("party_give_gear", flag(v.party_give_gear));
    put("party_item_notices", flag(v.party_item_notices));
    put("party_name_tags", flag(v.party_name_tags));
    put("party_glow_off", flag(v.party_glow_off));
    put("party_npc_talk", flag(v.party_npc_talk));
    put("party_pings", flag(v.party_pings));
    put("party_chat", flag(v.party_chat));
    put("party_chat_receive", flag(v.party_chat_receive));
    put("party_hide_bad_names", flag(v.party_hide_bad_names));
    put("party_name_colours", flag(v.party_name_colours));
    put("party_look_sync", flag(v.party_look_sync));
    put("party_parallel_follow", flag(v.party_parallel_follow));
    put("party_settled_drop", flag(v.party_settled_drop));
    put("party_load_beside", flag(v.party_load_beside));
    put("party_quick_rejoin", flag(v.party_quick_rejoin));
    put("party_nw_direct", flag(v.party_nw_direct));
    put("party_map_marks", flag(v.party_map_marks));
    put("party_cheat_watch", flag(v.party_cheat_watch));
    put("party_through_walls", flag(v.party_through_walls));
    put("party_stain_marker", flag(v.party_stain_marker));
    put("auto_hide_hud", flag(v.auto_hide_hud));
    put("party_hud_ping", flag(v.party_hud_ping));
    put("party_friendly_fire", flag(v.party_friendly_fire));
    put("party_share_lamps", flag(v.party_share_lamps));
    put("party_guests_bring_lamps", flag(v.party_guests_bring_lamps));
    put("party_rendezvous", flag(v.party_rendezvous));
    put("party_member_relay", flag(v.party_member_relay));
    put("party_server_relay", flag(v.party_server_relay));
    put("party_ipv6", flag(v.party_ipv6));
    {
        std::lock_guard<std::mutex> lk(g_vpn_mu);
        put("party_vpn", v.party_vpn == 0 ? "auto" : v.party_vpn == 1 ? "off" : g_vpn_name);
    }
    for (const PartySwitch& sw : PartySwitches) put(sw.key, flag(v.*(sw.member)));
    put("party_guest_insight", GuestInsightName(v.party_guest_insight));
    put("party_npc_talk_range", std::to_string(v.party_npc_talk_range.load()));
    put("party_guest_lamps", flag(v.party_guest_lamps));
    put("party_rot", flag(v.party_rot));
    put("settings_rev", std::to_string(v.settings_rev.load()));
    put("party_boss_hp", std::to_string(v.party_boss_hp.load()));
    put("party_boss_damage", std::to_string(v.party_boss_damage.load()));
    put("party_boss_poise", std::to_string(v.party_boss_poise.load()));
    put("party_enemy_hp", std::to_string(v.party_enemy_hp.load()));
    put("party_enemy_damage", std::to_string(v.party_enemy_damage.load()));
    put("party_enemy_poise", std::to_string(v.party_enemy_poise.load()));
    put("party_overhead", std::to_string(v.party_overhead.load()));
    put("upscaler", UpscalerName(v.upscaler));
    put("preset", std::to_string(v.preset.load()));
    put("frame_gen", FrameGenNames[std::clamp(v.frame_gen.load(), 0, FrameGenCount - 1)]);
    put("frame_gen_cap", flag(v.frame_gen_cap));
    put("frame_gen_frames", std::to_string(std::clamp(v.frame_gen_frames.load(), 1, FrameGenFramesMax)));
    put("reflex", ReflexNames[std::clamp(v.reflex.load(), 0, ReflexCount - 1)]);
    put("pad_fresh", flag(v.pad_fresh));
    put("ll_pacing", flag(v.ll_pacing));
    put("vrr", flag(v.vrr));
    put("render_scale", fixed(v.render_scale, 2));
    put("mip_bias", fixed(v.mip_bias, 2));
    put("sharpen", flag(v.sharpen));
    put("sharpness", fixed(v.sharpness, 2));
    put("jitter", flag(v.jitter));
    put("reactive", flag(v.reactive));
    put("particle_mask", std::to_string(v.particle_mask.load()));
    put("object_motion", flag(v.object_motion));
    put("reactive_scale", fixed(v.reactive_scale, 2));
    put("reactive_threshold", fixed(v.reactive_threshold, 2));
    put("reactive_max", fixed(v.reactive_max, 2));
    put("frame_gen_dynamic", flag(v.frame_gen_dynamic));
    put("frame_gen_target_fps", std::to_string(v.frame_gen_target_fps.load()));
    // Live FPS (engine/live_clock.cpp): live_fps read by the start, target_fps live by the clock.
    put("live_fps", flag(v.live_fps));
    put("smooth_menus", flag(v.smooth_menus));
    put("target_fps", v.target_fps.load() <= 0 ? "uncap" : std::to_string(v.target_fps.load()));
    put("max_dt_hz", std::to_string(v.max_dt_hz.load()));
    put("fsr3_velocity_factor", fixed(v.fsr3_velocity_factor, 3));
    put("fsr3_reactiveness_scale", fixed(v.fsr3_reactiveness_scale, 3));
    put("fsr3_shading_change_scale", fixed(v.fsr3_shading_change_scale, 3));
    put("fsr3_accumulation", fixed(v.fsr3_accumulation, 3));
    put("fsr3_min_disocclusion", fixed(v.fsr3_min_disocclusion, 3));
    put("show_fps", flag(v.show_fps));
    put("show_fps_rate", flag(v.show_fps_rate));
    put("show_fps_frame_time", flag(v.show_fps_frame_time));
    put("show_fps_upscaler", flag(v.show_fps_upscaler));
    put("show_fps_cpu", flag(v.show_fps_cpu));
    put("show_fps_gpu", flag(v.show_fps_gpu));
    put("show_fps_vram", flag(v.show_fps_vram));
    put("show_fps_clock", flag(v.show_fps_clock));
    put("compile_note", flag(v.show_compile_note));
    const auto colour = [](unsigned rgb) {
        char text[8];
        std::snprintf(text, sizeof(text), "#%06X", rgb & 0xFFFFFFu);
        return std::string(text);
    };
    put("fps_position", std::to_string(v.fps_position.load()));
    put("fps_scale", fixed(v.fps_scale, 2));
    put("fps_text_color", colour(v.fps_text_color));
    put("fps_bg_color", colour(v.fps_bg_color));
    put("fps_bg_opacity", fixed(v.fps_bg_opacity, 2));
    put("fps_text_opacity", fixed(v.fps_text_opacity, 2));
    put("fps_border", flag(v.fps_border));
    put("hide_cursor", flag(v.hide_cursor));
    put("map_pickups", flag(v.map_pickups));
    put("map_pickups_healing", flag(v.map_pickups_healing));
    put("map_pickups_insight", flag(v.map_pickups_insight));
    put("map_pickups_equipment", flag(v.map_pickups_equipment));
    put("map_pickups_coldblood", flag(v.map_pickups_coldblood));
    put("map_boss_reveal", flag(v.map_boss_reveal));
    put("map_travel", flag(v.map_travel));
    put("map_npcs", v.map_npcs == 1 ? "new_dialogue" : v.map_npcs == 2 ? "none" : "all");
    put("fsr4_auto_exposure", flag(v.fsr4_auto_exposure));
    put("fsr4_invert_jitter", flag(v.fsr4_invert_jitter));
    put("dlss_preset", DlssPresetText(v.dlss_preset));
    put("dlss_mip_bias", flag(v.dlss_mip_bias));
    put("dlss_auto_exposure", flag(v.dlss_auto_exposure));
    put("optiscaler_compat", flag(v.optiscaler_compat));
    put("optiscaler_ngx_lock", flag(v.optiscaler_ngx_lock));
    put("optiscaler_clean_thread", flag(v.optiscaler_clean_thread));
    put("optiscaler_sync_submit", v.optiscaler_sync_submit == OptiSubmitAuto ? std::string("auto")
                                                                            : flag(v.optiscaler_sync_submit != 0));
    for (int e = 0; e < EffectCount; ++e) {
        if (!EffectAvailable(e)) {
            continue;
        }
        put(Effects[e].key, flag(v.effects[e]));
    }
    put("fullscreen", flag(v.fullscreen));
    put("hdr", flag(v.hdr));
    put("hdr_paper_white", fixed(v.hdr_paper_white, 0));
    put("hdr_peak", fixed(v.hdr_peak, 0));
    put("hdr_peak_auto", flag(v.hdr_peak_auto));
    put("hdr_boost", fixed(v.hdr_boost, 2));
    put("hdr_ui_nits", fixed(v.hdr_ui_nits, 0));
    put("hdr_ui_color", fixed(v.hdr_ui_color, 2));
    put("hdr_exposure", fixed(v.hdr_exposure, 3));
    put("hdr_contrast", fixed(v.hdr_contrast, 3));
    put("hdr_grade_highlights", fixed(v.hdr_grade_highlights, 3));
    put("hdr_shadows", fixed(v.hdr_shadows, 3));
    put("hdr_saturation", fixed(v.hdr_saturation, 3));
    put("hdr_bloom", fixed(v.hdr_bloom, 3));
    put("hdr_scene_grading", fixed(v.hdr_scene_grading, 3));
    put("hdr_black_floor", fixed(v.hdr_black_floor, 3));
    put("hdr_hue_correction", fixed(v.hdr_hue_correction, 0));
    put("hdr_vplus_highlights", fixed(v.hdr_vplus_highlights, 0));
    put("hdr_tonemapper", std::to_string(v.hdr_tonemapper.load()));
    put("hdr_mode", HdrModeNames[std::clamp(v.hdr_mode.load(), 0, HdrModeCount - 1)]);
    // The HDR presets (in-game menu): the selected one holds the settings above.
    put("hdr_preset", std::to_string(v.hdr_preset.load()));
    put("hdr_settings_mode", std::to_string(v.hdr_settings_mode.load()));
    {
        std::scoped_lock lock{hdr_slot_mutex};
        if (const int preset = v.hdr_preset; preset > 0) {
            hdr_slots[preset - 1] = HdrText(v, ';');
        }
        static constexpr const char* slot_keys[] = {"hdr_preset1", "hdr_preset2", "hdr_preset3"};
        static_assert(std::size(slot_keys) == HdrPresetCount - 1);
        for (size_t s = 0; s < hdr_slots.size(); ++s) {
            if (!hdr_slots[s].empty()) {
                put(slot_keys[s], hdr_slots[s]);
            }
        }
    }
    put("graphics_controls",flag(v.graphics_controls));
    put("graphics_vignette",flag(v.graphics_vignette));
    put("graphics_ao_strength",fixed(v.graphics_ao_strength,2));
    put("graphics_volumetric_intensity",fixed(v.graphics_volumetric_intensity,2));
    put("graphics_point_fog_intensity",fixed(v.graphics_point_fog_intensity,2));
    put("graphics_point_fog_glow_size",fixed(PointFogGlowSize(v.graphics_point_fog_glow_size),3));
    put("graphics_point_fog_falloff",std::to_string(std::clamp(v.graphics_point_fog_falloff.load(),0,1)));
    put("graphics_shadow_scale",fixed(v.graphics_shadow_scale,2));
    put("graphics_gi_strength",fixed(v.graphics_gi_strength,2));
    put("graphics_ssr_intensity",fixed(v.graphics_ssr_intensity,2));
    put("graphics_bloom",fixed(v.graphics_bloom,2));
    put("graphics_saturation",fixed(v.graphics_saturation,2));
    put("graphics_fog",fixed(v.graphics_fog,2));
    put("graphics_brightness",fixed(v.graphics_brightness,2));
    put("graphics_contrast",fixed(v.graphics_contrast,2));
    put("graphics_hue",fixed(v.graphics_hue,0));
    put("camera_controls", flag(v.camera_controls));
    put("widescreen",flag(v.widescreen));
    // Only the launcher edits pc_controls, menu_key and item_keys_use, also while the game runs:
    // never written here, so its choice for the next start stays in the file.
    put("mouse_camera",flag(v.mouse_camera));
    put("mouse_menu",flag(v.mouse_menu));
    put("menu_move",flag(v.menu_move));
    put("mouse_invert_x",flag(v.mouse_invert_x));
    put("mouse_invert_y",flag(v.mouse_invert_y));
    put("mouse_auto_rotation",flag(v.mouse_auto_rotation));
    put("pc_menus",flag(v.pc_menus));
    put("settings_screen",flag(v.settings_screen));
    put("mouse_sensitivity",std::to_string(v.mouse_sensitivity.load()));
    put("button_prompts", ButtonPromptsNames[std::clamp(v.button_prompts.load(), 0, PromptsCount - 1)]);
    put("pad_icons", PadIconsNames[std::clamp(v.pad_icons.load(), 0, PadIconsCount - 1)]);
    put("change_appearance", flag(v.change_appearance));
    put("rebirth", flag(v.rebirth));
    put("manual_ng_plus", flag(v.manual_ng_plus));
    put("isz_chalice_fix", flag(v.isz_chalice_fix));
    put("camera_fov_scale", fixed(v.camera_fov_scale, 2));
    put("camera_distance_scale", fixed(v.camera_distance_scale, 2));
    put("camera_height_scale", fixed(v.camera_height_scale, 2));
    put("model_lod", std::to_string(v.model_lod.load()));
    put("texture_quality", TextureQuality::Name(v.texture_quality.load()));
    put("graphics_shadow_resolution", std::to_string(std::clamp(v.graphics_shadow_resolution.load(), 0, 2)));
    put("graphics_local_shadow_resolution",
        std::to_string(std::clamp(v.graphics_local_shadow_resolution.load(), 0, 2)));
    put("graphics_motion_blur_quality", std::to_string(std::clamp(v.graphics_motion_blur_quality.load(), 0, 1)));
    put("graphics_ao_quality", std::to_string(std::clamp(v.graphics_ao_quality.load(), 0, 1)));
    put("graphics_smooth_normals", v.graphics_smooth_normals.load() != 0 ? "1" : "0");
    put("cheat_vials", CheatText(v.cheat_vials));
    put("cheat_bullets", CheatText(v.cheat_bullets));
    put("cheat_stamina", flag(v.cheat_stamina));
    put("cheat_stamina_idle", flag(v.cheat_stamina_idle));
    put("cheat_stealth", flag(v.cheat_stealth));
    put("cheat_gun_range", v.cheat_gun_range == 0 ? "off" : std::to_string(v.cheat_gun_range.load()));
    put("cheat_keep_echoes", flag(v.cheat_keep_echoes));
    put("cheat_echo_multiplier", std::to_string(v.cheat_echo_multiplier.load()));
    put("cheat_no_durability", flag(v.cheat_no_durability));
    put("cheat_consumables", flag(v.cheat_consumables));
    put("fast_fades", flag(v.fast_fades));
    put("load_workers", flag(v.load_workers));
    put("output_res", v.output_res == OutputAuto ? std::string("auto")
                                                  : std::to_string(OutputWidth(v.output_res)) + "x" +
                                                        std::to_string(OutputHeight(v.output_res)));
    put("live_resolution", v.live_resolution < 0 ? "auto" : flag(v.live_resolution != 0));
    if (v.menu_x >= 0.0f && v.menu_y >= 0.0f) {
        put("menu_pos", fixed(v.menu_x, 4) + "," + fixed(v.menu_y, 4));
    }

    auto bindings = BbInputConfig::Append(keys);
    std::string out;
    bool had_lines = false;
    std::vector<bool> written(keys.size());
    if (FILE* file = std::fopen(Path(), "r")) {
        char line[2048]; // the HDR presets' lines are long
        while (std::fgets(line, sizeof(line), file)) {
            had_lines = true;
            std::string text{line};
            text.erase(text.find_last_not_of("\r\n") + 1);
            const auto eq = text.find('=');
            if (!text.empty() && text[0] != '#' && eq != std::string::npos) {
                std::string key = text.substr(0, eq);
                key.erase(key.find_last_not_of(" \t") + 1);
                key.erase(0, key.find_first_not_of(" \t"));
                // Replaced by hdr_ui_nits (read and converted at load): not written back.
                if (key == "hdr_ui_brightness") {
                    continue;
                }
                const auto it = std::find_if(keys.begin(), keys.end(),
                                             [&](const auto& k) { return k.first == key; });
                if (it != keys.end()) {
                    out += it->first + "=" + it->second + "\n";
                    written[size_t(it - keys.begin())] = true;
                    continue;
                }
            }
            out += text + "\n";
        }
        std::fclose(file);
    }
    if (!had_lines) {
        out = "# bbport settings (in-game menu: menu_key (Insert by default) / L3+R3)\n";
    }
    for (size_t k = 0; k < keys.size(); ++k) {
        if (!written[k]) {
            out += keys[k].first + "=" + keys[k].second + "\n";
        }
    }
    const std::string temporary = std::string(Path()) + ".tmp";
    FILE* file = std::fopen(temporary.c_str(), "w");
    bool ok = file && std::fwrite(out.data(), 1, out.size(), file) == out.size();
    ok = file && std::fclose(file) == 0 && ok;
#ifdef _WIN32
    // The launcher reads the file every 2 s, and Windows refuses to replace a file that is open: try again.
    bool replaced = false;
    for (int attempt = 0; ok && !replaced && attempt < 5; ++attempt) {
        if (attempt != 0) {
            Sleep(20);
        }
        replaced = MoveFileExA(temporary.c_str(), Path(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
        if (const DWORD error = GetLastError();
            !replaced && error != ERROR_ACCESS_DENIED && error != ERROR_SHARING_VIOLATION) {
            break;
        }
    }
#else
    const bool replaced = ok && std::rename(temporary.c_str(), Path()) == 0;
#endif
    if (!replaced) {
        std::printf("Settings: cannot write %s\n", Path());
    } else {
        BbInputConfig::saved_bindings = std::move(bindings);
    }
}

float PresetScale(int preset) {
    static constexpr float scales[PresetCustom] = {1.0f, 1.5f, 1.7f, 2.0f, 3.0f};
    if (preset == PresetCustom) {
        const auto& v = Get();
        const float scale = FixedRenderSession() ? v.startup_render_scale : v.render_scale.load();
        return std::clamp(std::isfinite(scale) ? scale : 1.0f, RenderScaleMin, RenderScaleMax);
    }
    return scales[std::clamp(preset, 0, PresetCustom - 1)];
}

const char* PresetName(int preset) {
    static constexpr const char* names[PresetCount] = {"Native AA", "Quality", "Balanced",
                                                       "Performance", "Ultra Performance", "Custom"};
    return names[std::clamp(preset, 0, PresetCount - 1)];
}

int ModelPreset(int preset) {
    if (preset != PresetCustom) {
        return std::clamp(preset, 0, PresetCustom - 1);
    }
    const float scale = PresetScale(preset);
    int nearest = NativeAA;
    for (int p = NativeAA; p < PresetCustom; ++p) {
        if (std::abs(PresetScale(p) - scale) < std::abs(PresetScale(nearest) - scale)) {
            nearest = p;
        }
    }
    return nearest;
}

bool DlssPresetValid(int preset) {
    return preset == DlssPresetDefault || preset == 5 || preset == 6 || (preset >= 10 && preset <= 13);
}

int DlssPresetFromText(const char* text) {
    if (!text || std::strcmp(text, "default") == 0) {
        return DlssPresetDefault;
    }
    if (std::strcmp(text, "auto") == 0) {
        return DlssPresetAuto;
    }
    const char letter = char(std::tolower(static_cast<unsigned char>(text[0])));
    if (letter >= 'a' && letter <= 'z' && text[1] == '\0') {
        const int preset = letter - 'a' + 1;
        // NVIDIA retired presets E and F (dlss_rules.h): a saved one runs as auto.
        // BB_DLSS_PRESET_RULES=0 keeps them.
        static const bool rules = !(std::getenv("BB_DLSS_PRESET_RULES") && std::getenv("BB_DLSS_PRESET_RULES")[0] == '0');
        if (rules && BbDlss::Deprecated(preset)) {
            std::printf("Settings: DLSS preset '%s' is deprecated by NVIDIA; auto\n", text);
            return BbDlss::FromSaved(preset);
        }
        if (!DlssPresetValid(preset)) {
            std::printf("Settings: DLSS preset '%s' is not in NVIDIA's DLSS 310.9 (%s); k\n", text,
                        rules ? "J, K, L, M" : "E, F, J, K, L, M");
            return DlssPresetK;
        }
        return preset;
    }
    std::printf("Settings: unknown dlss_preset '%s' (expected default or a letter); k\n", text);
    return DlssPresetK;
}

const char* DlssPresetText(int preset) {
    static constexpr const char* letters[DlssPresetMax] = {"a", "b", "c", "d", "e", "f", "g", "h", "i",
                                                           "j", "k", "l", "m", "n", "o", "p", "q", "r",
                                                           "s", "t", "u", "v", "w", "x", "y", "z"};
    if (preset == DlssPresetAuto) {
        return "auto";
    }
    return preset >= 1 && preset <= DlssPresetMax ? letters[preset - 1] : "default";
}

const char* UpscalerName(int upscaler) {
    static constexpr const char* names[UpscalerCount] = {"off", "fsr3", "fsr4", "fsr411", "taa",
                                                                  "dlss", "fsr"};
    return names[std::clamp(upscaler, 0, UpscalerCount - 1)];
}

}
