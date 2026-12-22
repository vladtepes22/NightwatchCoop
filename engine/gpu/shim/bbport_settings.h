// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace BbSettings {
/// hdr_tonemapper: 5 Vanilla+ (the default; souperman9's, from his RenoDX Bloodborne mod) or
/// 4 PsychoV (RenoDX's PsychoV-30 with Vanilla+'s bloom; its Vanilla+ Highlights and Hue
/// Correction sliders take it towards Vanilla+'s curve and hues), both on the scene in the
/// composite, BT.2020: the final pass only encodes (HdrChannel::Tonemapper reports
/// HdrToneMapperPsychoScene). 7, 0.9.38.2's PsychoV, reads as PsychoV with both sliders at 100 %;
/// any other value (6 was PsychoV-17) as Vanilla+. HdrToneMapperVanilla (the game's own look) is
/// the HDR preset Off's, not a choice.
inline constexpr int HdrToneMapperVanilla = 2, HdrToneMapperPsychoScene = 3;
inline constexpr int HdrToneMapperPsychoV = 4;
inline constexpr int HdrToneMapperVanillaPlus = 5;
inline constexpr int HdrToneMapperPsychoVPlus = 7; ///< read as PsychoV, both sliders at 100 %


enum Upscaler : int { UpscalerOff = 0, UpscalerFsr3 = 1, UpscalerFsr4 = 2, UpscalerFsr411 = 3,
                      UpscalerTaa = 4, UpscalerDlss = 5, UpscalerFsr = 6, UpscalerCount };
inline bool IsFsr4(int upscaler) {
    return upscaler == UpscalerFsr4 || upscaler == UpscalerFsr411 || upscaler == UpscalerFsr;
}
inline bool IsFrameUpscaler(int upscaler) {
    return IsFsr4(upscaler) || upscaler == UpscalerDlss;
}
/// FrameGenFsr3 is the menus' one FSR entry: the built-in FSR 3.1 frame generation, or AMD's SDK one where that
/// gives FSR 4 frame generation (decided at the start, FsrFgRules::SdkAtStart). FrameGenFsr: AMD FSR Frame
/// Generation through the AMD FSR SDK's DLLs on any GPU (vk_fsr_framegen, Lantern a4b92fcc6); bbport.ini only,
/// no menu entry.
enum FrameGen : int { FrameGenOff = 0, FrameGenFsr3 = 1, FrameGenDlss = 2, FrameGenFsr = 3, FrameGenCount };
inline constexpr const char* FrameGenNames[] = {"off", "fsr3", "dlss", "fsr"};
static_assert(sizeof(FrameGenNames) / sizeof(FrameGenNames[0]) == FrameGenCount);
inline constexpr int FrameGenFramesMax = 5;
/// AMD's swapchain and DLSS FG load at start: switching to them, or away from the setting a running AMD one was
/// started with, needs a restart.
inline bool FrameGenNeedsRestart(int chosen, int startup, bool fsr_running) {
    if (fsr_running) {
        return chosen != startup;
    }
    return (chosen == FrameGenFsr || chosen == FrameGenDlss) && chosen != startup;
}
/// The frame rate that stays inside a VRR window (the figure NVIDIA and Blur Busters give): refresh - refresh^2/3600
/// (60 -> 59, 120 -> 116, 144 -> 138, 240 -> 224). 0 when the refresh rate is unknown or below 30.
inline constexpr unsigned VrrCap(unsigned refresh_hz) {
    return refresh_hz < 30 ? 0u : refresh_hz - (refresh_hz * refresh_hz + 3599u) / 3600u;
}
enum Reflex : int { ReflexOff = 0, ReflexOn = 1, ReflexBoost = 2, ReflexCount };
inline constexpr const char* ReflexNames[] = {"off", "on", "boost"};
static_assert(sizeof(ReflexNames) / sizeof(ReflexNames[0]) == ReflexCount);
enum Preset : int { NativeAA = 0, Quality, Balanced, Performance, UltraPerformance, PresetCustom, PresetCount };
inline constexpr float RenderScaleMin = 1.0f, RenderScaleMax = 3.0f;
inline constexpr float MipBiasMin = -2.0f, MipBiasMax = 1.0f;
enum FpsPosition : int { FpsTopRight = 0, FpsTopLeft, FpsBottomRight, FpsBottomLeft, FpsTopCentre, FpsPositionCount };
enum DebugView : int { DebugNone = 0, DebugReactive = 1, DebugMotion = 2, DebugViewCount };
enum class MenuLanguage {
    English, Russian, Spanish, PortugueseBrazil, French, German, Italian, Polish, Turkish, ChineseSimplified
};
inline constexpr const char* MenuLanguageCodes[] = {"en", "ru", "es", "pt_BR", "fr", "de", "it", "pl", "tr", "zh_CN"};
inline constexpr int MenuLanguageCount = int(sizeof(MenuLanguageCodes) / sizeof(MenuLanguageCodes[0]));
static_assert(MenuLanguageCount == int(MenuLanguage::ChineseSimplified) + 1);

struct Effect {
    const char* key;
    const char* label;
    const char* label_ru;
    bool default_on;
};
inline constexpr Effect Effects[] = {
    {"effect_chromatic_aberration", "Chromatic aberration", "Хроматическая аберрация", false},
    {"effect_dof", "Depth of field (DoF)", "Глубина резкости (DoF)", false},
    {"effect_motion_blur", "Motion blur", "Размытие в движении", false},
    {"effect_ssao", "Ambient occlusion (SSAO)", "Затенение SSAO", true},
    {"effect_game_aa", "Game's own anti-aliasing", "Собственное сглаживание игры", false},
    {"effect_dynamic_shadows", "Shadows from dynamic lights", "Тени от динамических источников", true},
    {"effect_ssr", "Screen-space reflections (not in original game)", "Отражения SSR (не было в игре)", false},
    {"skip_intro", "Skip startup intros", "Пропуск заставок при запуске", false},
    {"debug_camera", "Free camera (Cross + L3)", "Свободная камера (Cross + L3)", false},
    {"debug_menu", "Debug menu (requires font files)", "Debug menu (нужны файлы шрифтов)", false},
    // bbport: optional lighting (rows and indices as upstream 0.9.43; all off by default).
    {"effect_gtao", "Ground-truth ambient occlusion (GTAO, experimental)", "Затенение GTAO (эксперимент)", false},
    {"effect_modern_ssr", "Improved reflections", "Улучшенные отражения", false},
    {"effect_pom_cavity", "Deeper parallax surfaces", "Глубокие параллакс-поверхности", false},
    {"effect_contact_shadows", "Contact shadows", "Контактные тени", false},
    {"effect_pcss", "Soft sun shadows (PCSS)", "Мягкие тени солнца (PCSS)", false},
    {"effect_gi", "Indirect lighting (GI)", "Непрямое освещение (GI)", false},
    {"effect_volumetric_light", "Volumetric sunlight", "Объёмный солнечный свет", false},
    {"effect_point_fog", "Fog around lamps", "Туман вокруг ламп", false},
    {"effect_point_shadows", "Point light shadows (experimental)", "Тени от точечных источников (эксперимент)", false},
    {"effect_ray_tracing", "Ray traced lighting (experimental)", "Трассированное освещение (эксперимент)", false},
};
inline constexpr int EffectCount = int(sizeof(Effects) / sizeof(Effects[0]));
inline constexpr int EffectFirstLighting = 10;
inline constexpr int EffectSsr = 6;
inline constexpr int EffectGtao = 10;
inline constexpr int EffectModernSsr = 11;
inline constexpr int EffectPomCavity = 12;
inline constexpr int EffectContactShadows = 13;
inline constexpr int EffectPcss = 14;
inline constexpr int EffectGi = 15;
inline constexpr int EffectVolumetricLight = 16;
inline constexpr int EffectPointFog = 17;
inline constexpr int EffectPointShadows = 18;
inline constexpr int EffectRayTracing = 19;
static_assert(EffectCount == EffectRayTracing + 1);
/// A lighting row exists in the build only once its pass is in: until then it is not shown, not
/// read from bbport.ini and not written to it, so it can never be on. All ten are in now.
inline constexpr bool EffectAvailable(int effect) {
    return effect >= 0 && effect < EffectCount;
}
/// Lighting passes from contact shadows on switch while the game runs; the rest are built into
/// cached pipelines at start. Ray tracing needs its device extensions, so turning it on restarts.
inline constexpr bool EffectIsLive(int effect) { return effect >= EffectContactShadows; }
inline constexpr bool EffectChangeNeedsRestart(int effect, bool now, bool at_start) {
    return now != at_start && (!EffectIsLive(effect) || (effect == EffectRayTracing && now));
}
/// Lamp fog's shader (graphics_point_fog_falloff): classic (1 - d/r)^2 or the inverse-square glow,
/// whose core is graphics_point_fog_glow_size of each light's radius.
inline constexpr int PointFogFalloffClassic = 0;
inline constexpr int PointFogFalloffInverseSquare = 1;
inline constexpr float PointFogGlowSizeMin = 0.03f, PointFogGlowSizeMax = 0.20f, PointFogGlowSizeDefault = 0.08f;
inline constexpr float PointFogGlowSize(float value) {
    return value >= PointFogGlowSizeMin && value <= PointFogGlowSizeMax ? value
           : value > PointFogGlowSizeMax                                ? PointFogGlowSizeMax
           : value < PointFogGlowSizeMin                                ? PointFogGlowSizeMin
                                                                        : PointFogGlowSizeDefault;
}
inline constexpr int OutputWidths[] = {1280,1600,1920,2560,3840,2560,3440,3840,3840,5120,5120,7680,0,0};
inline constexpr int OutputHeights[] = {720,900,1080,1440,2160,1080,1440,1600,1080,1440,2160,2160,0,0};
inline constexpr int OutputCount = 14;
inline constexpr int OutputAuto = 12;
inline constexpr int OutputCustom = 13;
bool ValidOutputSize(int w, int h);
inline constexpr int OutputDefault = 2;
static_assert(sizeof(OutputWidths) / sizeof(OutputWidths[0]) == OutputCount &&
              sizeof(OutputHeights) / sizeof(OutputHeights[0]) == OutputCount);
int OutputWidth(int index);
int OutputHeight(int index);
inline constexpr int CheatOff = 0, CheatInfinite = -1, CheatMaxAmount = 99;
inline constexpr int CheatGunRanges[] = {0, 150, 200, 300};
inline constexpr int CheatEchoMultipliers[] = {1, 2, 5, 10};
/// HDR output (hdr_paper_white / hdr_peak in nits, hdr_boost 0..1): defaults and ranges.
inline constexpr float HdrPaperWhiteDefault = 203.0f, HdrPaperWhiteMin = 10.0f, HdrPaperWhiteMax = 500.0f;
inline constexpr float HdrPeakDefault = 1000.0f, HdrPeakMin = 10.0f, HdrPeakMax = 4000.0f;
inline constexpr float HdrBoostDefault = 0.25f;
/// Native mode and PsychoV30: the game's UI (HUD, menus) at hdr_ui_nits, as RenoDX's UI Brightness
/// (48 .. 500 nits, 203 by default), whatever Game Brightness; hdr_ui_color (native mode) of the
/// way from sRGB's colours (0) to a wide-gamut SDR monitor's (1, DCI-P3). hdr_ui_brightness, the
/// earlier setting (times paper white, 0.5 .. 2), is still read and converted.
inline constexpr float HdrUiNitsDefault = 203.0f, HdrUiNitsMin = 48.0f, HdrUiNitsMax = 500.0f;
inline constexpr float HdrUiBrightnessMin = 0.5f, HdrUiBrightnessMax = 2.0f, HdrUiColorDefault = 1.0f;
enum HdrOutput : int { HdrOutputOff = 0, HdrOutputHdr10 = 1, HdrOutputScRgb = 2 };
/// hdr_mode in lantern.ini (docs/hdr.md). Native: the highlights' brightness from the game's own
/// HDR scene (vk_hdr_native.h), expand where a frame has none (menus, loading, movies). Expand:
/// the SDR picture's highlights stretched towards the peak. Native+ ("nativeplus"; "psychov30" before 0.9.38.2):
/// the 16-bit chain.
enum HdrMode : int { HdrModeNative = 0, HdrModeExpand = 1, HdrModePsychoV30 = 2, HdrModeCount };
inline constexpr const char* HdrModeNames[] = {"native", "expand", "nativeplus"};
static_assert(sizeof(HdrModeNames) / sizeof(HdrModeNames[0]) == HdrModeCount);

inline constexpr int DlssPresetDefault = 0, DlssPresetK = 11, DlssPresetMax = 26;
inline constexpr int DlssPresetAuto = -1, DlssPresetL = 12, DlssPresetM = 13;
int DlssPresetFromText(const char* text);
const char* DlssPresetText(int preset);

enum OptiSubmit : int { OptiSubmitAuto = -1, OptiSubmitOff = 0, OptiSubmitOn = 1 };

enum ButtonPrompts : int { PromptsAuto = 0, PromptsKeyboard = 1, PromptsController = 2, PromptsCount };
inline constexpr const char* ButtonPromptsNames[] = {"auto", "keyboard", "controller"};
static_assert(sizeof(ButtonPromptsNames) / sizeof(ButtonPromptsNames[0]) == PromptsCount);

enum PadIcons : int { PadIconsAuto = 0, PadIconsPlayStation = 1, PadIconsXbox = 2, PadIconsCount };
inline constexpr const char* PadIconsNames[] = {"auto", "playstation", "xbox"};
static_assert(sizeof(PadIconsNames) / sizeof(PadIconsNames[0]) == PadIconsCount);

struct Values {
    /// Party mode: short join / leave / travel notices in a top corner (ini party_toasts). Live.
    std::atomic<bool> party_toasts{true};
    /// Party mode: the party HUD, companions' names / health / whereabouts in the bottom left
    /// corner (party_hud.h; ini party_hud). Never shown solo. Live.
    std::atomic<bool> party_hud{true};
    /// Party mode: guests may use world lamps and Dream headstones too; their use moves the whole
    /// party, host-led (ini party_guest_lamps; env BB_PARTY_GUEST_LAMPS overrides). On restart.
    std::atomic<bool> party_guest_lamps{true};
    /// Party rules (party_balance.h; the host's values are the party's, sent to every guest. Live).
    /// C4: the death debuff "rot": each death stacks one of five penalties (5 stacks), a lamp rest
    /// cleanses it (ini party_rot; env BB_PARTY_ROT=0/1 overrides at start). Off by default (user
    /// decision 2026-10-22; on 0.6.0 - 0.7.1): only an unset key is off, a saved value stays.
    std::atomic<bool> party_rot{false};
    /// bbport.ini settings_rev: the one-time changes of saved settings done so far (kSettingsRev),
    /// shared with the launcher (launcher.py migrate_ini_rev; whichever starts first does them).
    std::atomic<int> settings_rev{0};
    /// D7: enemy scaling per extra hunter (coop::balance::Rules): HP / poise in % of Bloodborne's
    /// boss step (100 = vanilla), damage + % (ini party_boss_hp ... party_enemy_poise).
    std::atomic<int> party_boss_hp{150}, party_boss_damage{10}, party_boss_poise{100};
    std::atomic<int> party_enemy_hp{50}, party_enemy_damage{0}, party_enemy_poise{0};
    /// E2: what is shown above party members (coop::balance::Overhead: 0 off, 1 name, 2 name +
    /// level, 3 name + health bar, 4 name + deaths; ini party_overhead). Live, local.
    std::atomic<int> party_overhead{3};
    /// Party name tags: on (default) = in a party our name plate replaces the game's phantom plate
    /// (which hides behind any occluder); off = the game's own plate as in vanilla, ours not drawn
    /// (ini party_name_tags; env BB_PARTY_HUD_GAME_PLATE=1 keeps the game's plate for tests). Live.
    std::atomic<bool> party_name_tags{true};
    /// Companions drawn as plain hunters: on (default) = the other players' characters on this
    /// screen without the game's blue, glowing phantom look; off = that look as in vanilla
    /// (ini party_glow_off; env BB_PARTY_GLOW_OFF=0/1 overrides). Display only: nothing about the
    /// game's cooperator state changes. Live, local.
    std::atomic<bool> party_glow_off{true};
    /// D8: a party member's NPC conversation (subtitles, voice, choices, gifts) is shared with the
    /// members near it (ini party_npc_talk; env BB_PARTY_NPC_TALK overrides). Live, local.
    std::atomic<bool> party_npc_talk{true};
    /// I2: pings - hold the touchpad and press R3 (or V) to mark the spot looked at for the party;
    /// everyone sees it through walls with its distance for 10 s (ini party_pings; env
    /// BB_PARTY_PINGS overrides). Live, local: off = no combo, no sending, others' pings not drawn.
    std::atomic<bool> party_pings{true};
    /// Party text chat (0.7.8, party_chat.h): the chat key (T) or touchpad + L1 opens a box / preset list; lines reach every
    /// member in a small fading log in the sender's colour. On by default (settings_rev 4): off = no key, no sending, others' lines
    /// ignored (ini party_chat; env BB_PARTY_CHAT overrides). Live, local.
    std::atomic<bool> party_chat{true};
    /// Chat on: show the lines of the other members (ini party_chat_receive, default on); off = they are dropped on arrival.
    std::atomic<bool> party_chat_receive{true};
    /// Hateful member names (slurs, hate codes; party/name_filter.h) are shown as "Hunter 3F2" on this PC: the party
    /// list, name tags, notices. Display only: the party itself still sees the real name. ini party_hide_bad_names,
    /// env BB_PARTY_HIDE_BAD_NAMES. Live. ON by default (safety), unlike other new party features.
    std::atomic<bool> party_hide_bad_names{true};
    /// Overhead name tags in each member's party colour (the party panel's / chat's MemberColour) with a strong outline,
    /// instead of the plate's blue (ini party_name_colours; off by default, 0.7.8). Live, local.
    std::atomic<bool> party_name_colours{false};
    /// H5 look sync: a change of this player's appearance data (any editor, not only the Dream mirror's close)
    /// re-sends the player record and the peers rebuild this hunter's chr (ini party_look_sync; env
    /// BB_PARTY_LOOK_SYNC=0/1 over it; 0.8.0, on by default since settings_rev 4). Live, local.
    std::atomic<bool> party_look_sync{true};
    /// 0.8.1 seamless join A: at the host's party lamp travel this guest loads the same lamp at once, in parallel
    /// with the host, behind one loading screen (party_seam.cpp; ini party_parallel_follow; env
    /// BB_PARTY_PARALLEL_FOLLOW=0/1 over it; on by default since 0.8.1). Live, local (a guest's own load).
    std::atomic<bool> party_parallel_follow{true};
    /// 0.8.1 seamless join B: in a party, the loading screen stays up after a load until the frames ran under 50 ms
    /// for 1 s without a break (at most 3 s), and the drop runs at the frame end's quiet point (party_seam.cpp; ini
    /// party_settled_drop; env BB_PARTY_SETTLED_DROP=0/1 over it; on by default since 0.8.2). Live, local.
    std::atomic<bool> party_settled_drop{true};
    /// 0.8.1 seamless join C: a guest's follow load writes the spot beside the host into the summoned placement, so
    /// the load itself puts it there (no warp after the screen drops unless it landed elsewhere) (ini
    /// party_load_beside; env BB_PARTY_LOAD_BESIDE=0/1 over it; on by default since 0.8.1). Live, local.
    std::atomic<bool> party_load_beside{true};
    /// 0.8.1 seamless join D: Party > Rejoin pressed while in the host's world reloads beside the host with one loading
    /// screen (no Leave, no trip home) (ini party_quick_rejoin; env BB_PARTY_QUICK_REJOIN=0/1 over it; on by
    /// default since 0.8.1). Live, local.
    std::atomic<bool> party_quick_rejoin{true};
    /// 0.8.1 (CL-4a20f7): over the Nightwatch VPN, allow a direct connection to a party member who allows it too, used
    /// only when clearly faster than the tunnel (party/party_nwdirect.h; ini party_nw_direct; env BB_PARTY_NW_DIRECT=0/1
    /// over it; off by default). The peer sees your public IP. Read when the party link comes up.
    std::atomic<bool> party_nw_direct{false};
    /// I7/E3 map markers: a spot a player puts on the in-game map (right click / R3 / P) is seen on every party
    /// member's map (party_ping.h; ini party_map_marks; env BB_PARTY_MAP_MARKS=0/1 over it; 0.8.0, on by default since settings_rev 4). Live.
    std::atomic<bool> party_map_marks{true};
    /// Host: the log names a member whose vitals no unmodified game shows (party/party_cheat_watch.h; ini party_cheat_watch;
    /// env BB_PARTY_CHEAT_WATCH=0/1 over it; off by default). Report only, never kicks. Read when the host starts.
    std::atomic<bool> party_cheat_watch{false};
    /// I2: every party member on this map drawn through walls as a small marker with its distance
    /// in its colour (ini party_through_walls; off by default: busy next to the name plates). Live.
    std::atomic<bool> party_through_walls{false};
    /// The marker on this player's own lost-echoes bloodstain in the host's world ("Blood Echoes N"
    /// with the distance, through walls; party_ping StainMark). Off by default (user decision
    /// 2026-10-20); the bloodstain and its echoes are there either way (ini party_stain_marker; env
    /// BB_PARTY_STAIN_MARKER overrides). Live, local.
    std::atomic<bool> party_stain_marker{false};
    /// Auto-hide HUD (visy 0.7.8, CL-7d51fe; party/auto_hud.h): the game's HP / stamina bars, item slots and the echoes /
    /// Insight counters fade out while nothing happens and come back on damage, stamina use, a fight, a lock-on, an
    /// equipment change or a menu, like Elden Ring's "HUD: Auto". Off by default (ini auto_hide_hud; env BB_AUTO_HUD=0/1). Live.
    std::atomic<bool> auto_hide_hud{false};
    /// The party HUD board shows each member's round-trip time in ms after the name, green / yellow / red
    /// by quality (ini party_hud_ping, default on). Live, local.
    std::atomic<bool> party_hud_ping{true};
    /// I1: friendly fire / PvP - party members can hurt each other (party_pvp.h). A party rule: the
    /// host's value is sent to every guest, a guest's own value never counts. Off by default (ini
    /// party_friendly_fire; env BB_PARTY_FRIENDLY_FIRE=0/1 overrides at start). Live.
    std::atomic<bool> party_friendly_fire{false};
    /// Statsaudit finding 5: lamps are shared by the whole party (a lamp any member lit is lit for
    /// everyone, in each member's own save too). A party rule: the host's value counts. On by
    /// default (ini party_share_lamps; env BB_PARTY_SHARE_LAMPS=0/1 overrides at start).
    std::atomic<bool> party_share_lamps{true};
    /// 0.7.2 (user decision 2026-10-21: "host state saves lamps, anybody can light them"): a guest's
    /// lamps from its own world light up in the host's world when it joins (needs Shared lamps). A
    /// party rule: the host's value counts. Off by default (ini party_guests_bring_lamps; env
    /// BB_PARTY_GUESTS_BRING_LAMPS=0/1 overrides at start).
    std::atomic<bool> party_guests_bring_lamps{false};
    /// ... within this many metres of the NPC (0 = anywhere on the same map; ini
    /// party_npc_talk_range; env BB_PARTY_NPC_TALK_RANGE overrides). Live, local.
    std::atomic<int> party_npc_talk_range{25};
    /// F2: the automatic hole-punching rendezvous over the public BitTorrent DHT (party_rdv.h):
    /// OPT-IN, off by default (it posts the guest's IP on the DHT; user decision 2026-10-14). Both
    /// host and guest need it on. ini party_rendezvous; env BB_PARTY_RENDEZVOUS (the launcher's
    /// Party tab) overrides at start. Read when the party starts (System > Party members).
    std::atomic<bool> party_rendezvous{false};
    /// F2 (0.7.1, network_robustness.md 4a): relay for a party member that cannot reach the host
    /// (and use such a member when we cannot): party members only, capped. On by default. ini
    /// party_member_relay; env BB_PARTY_MEMBER_RELAY overrides at start. Serving follows it live.
    std::atomic<bool> party_member_relay{true};
    /// Nightwatch: the relay of last resort (party/online_relay.h): with a token from the launcher, a guest that reaches
    /// its host no other way joins through it, and a host registers with it. On by default. ini party_server_relay;
    /// env BB_PARTY_SERVER_RELAY (the launcher's "party_relay" option) wins. Read when the party starts.
    std::atomic<bool> party_server_relay{true};
    /// F2 (0.7.1): IPv6 for the party link and the game's UDP when both PCs have a global IPv6
    /// address (tried before any relay). OFF by default (user decision 0.7.1: the party code would
    /// carry the PC's IPv6 address). ini party_ipv6; env BB_PARTY_IPV6 overrides at start. Read when
    /// the party starts.
    std::atomic<bool> party_ipv6{false};
    /// 0.7.5: host over a VPN (Radmin, Hamachi, ZeroTier, Tailscale): 0 auto (a VPN adapter that is
    /// up, else the usual address), 1 off, 2 a named adapter (party_vpn_name). ini party_vpn =
    /// auto|off|<adapter name>; env BB_PARTY_VPN overrides. The host's choice; read when the game
    /// starts (the address is chosen once). The name itself lives in bbnet (set_vpn_preference).
    std::atomic<int> party_vpn{0};
    /// 0.7.5: party discovery (net/party_discovery.h): the host announces itself on the VPN and LAN adapters
    /// only; the launcher's Join page lists what it hears. ini party_discovery, env BB_PARTY_DISCOVERY. Live.
    std::atomic<bool> party_discovery{true};
    /// 0.7.7: Nightwatch VPN lobby (net/party_vpnlobby.h): a host with a password on the Nightwatch VPN (a 10.8.0.x
    /// address) announces its character name, slots and version to the lobby on the VPN server, so VPN players
    /// see the game in the launcher's Join list. ini party_vpn_lobby, env BB_PARTY_VPN_LOBBY. Live. Off by default.
    std::atomic<bool> party_vpn_lobby{false};
    /// The open party (party/party_open_rules.h): a host with no password also takes plain-address joins from its LAN
    /// and VPN subnets. ini party_open, env BB_PARTY_OPEN. Live. Off by default, so hosting with no password stays
    /// code only until the player asks for it.
    std::atomic<bool> party_open{false};
    /// 0.7.9: "Any level can join my open game" (party_invade_rules.h OpenLevelOk): the HOST skips the vanilla co-op level range
    /// for an open public join (no password, plain address), at the gate and in the later recheck. Invaders keep their range;
    /// a password or party code never had one. ini party_open_any_level, env BB_PARTY_OPEN_ANY_LEVEL. Live. On by default (user, 7 Nov; visy ships it off).
    std::atomic<bool> party_open_any_level{true};
    /// 0.7.8 (CL-4cc63c): "Allow invaders" (party/party_invade_rules.h, docs/party/invasions.md): the HOST lets other players
    /// join its world as hostile phantoms from the public lists (VPN lobby / LAN discovery). Only the host's value counts. ini
    /// party_invaders, env BB_PARTY_INVADERS. Live. Off by default.
    std::atomic<bool> party_invaders{false};
    /// 0.7.9 (CL-7e748c): "Max invaders": how many invaders the host lets in at once, 1 or 2 (party_invade_rules.h). The HOST's
    /// value only; both count against Max players and the game's four slots. ini party_max_invaders, env
    /// BB_PARTY_MAX_INVADERS. Live. Default 1 (the 0.7.8 behaviour).
    std::atomic<int> party_max_invaders{1};
    /// 0.7.7 (CL-2eec68): splitscreen mode for several windows on one screen (party/party_splitscreen_rules.h): the party
    /// HUD shows only the compass, no name tags, party messages cut to errors. Each player's own. ini
    /// party_splitscreen, env BB_PARTY_SPLITSCREEN. Live. Off by default.
    std::atomic<bool> party_splitscreen{false};
    /// 0.7.7 (CL-adeb50): "Stay in my world" (party/party_stayhome_rules.h): a guest pauses the automatic joining (no bell,
    /// no gather, not asked to travel or vote) and stays in its own world, still in the party. Per player (guest).
    /// ini party_stay, env BB_PARTY_STAY. Live. Off by default.
    std::atomic<bool> party_stay{false};
    /// 0.7.7: which party messages show (0 All, 1 Errors only, 2 Off; coop::splitscreen::Messages). Splitscreen forces
    /// All to Errors only. Per player. ini party_messages = all|errors|off, env BB_PARTY_MESSAGES. Live.
    std::atomic<int> party_messages{0};
    /// 0.7.6: connection warnings (party/party_connwarn.h): an on-screen notice when the firewall, the router or a
    /// wrong address keeps the party from working. Per player. ini party_conn_warnings. Live.
    std::atomic<bool> party_conn_warnings{true};
    /// 0.7.7: the notice "<item>: shared with the party" on the screen when a shared item (key / unique item, weapon,
    /// rune) is given (party/party_item_notice_rules.h). Per player; shows only while the party notices
    /// (party_toasts) are on. ini party_item_notices. Live.
    std::atomic<bool> party_item_notices{true};
    /// 0.7.8: give items to a party member (party/party_give_rules.h): the Insert menu's Party tab lists the own
    /// consumables and sends one to a member through a two-phase transfer. The giver's switch shows the list, the
    /// receiver's is its consent. Per player. ON by default (settings_rev 4). ini party_give_items; env BB_PARTY_GIVE_ITEMS wins.
    std::atomic<bool> party_give_items{true};
    /// 0.7.9 (givegear079, CL-1b3b98): the same for weapons and armor (a weapon moves with its upgrade level and blood gems).
    /// Its own switch, separate from party_give_items: gear is worth more than a stack of bullets, so a hunter can take
    /// consumables and still refuse gear. The giver's switch adds Give to a weapon's / armor's menu, the receiver's is its
    /// consent. Per player. ON by default (settings_rev 4). ini party_give_gear; env BB_PARTY_GIVE_GEAR wins.
    std::atomic<bool> party_give_gear{true};
    /// Party gameplay switches (the launcher's Party Rules / My Party tabs, the game's party pages in
    /// System; PartySwitches below): ini key = the member's name, env BB_PARTY_* = 0/1 wins at start.
    /// On by default. Load puts each value into the process environment when its variable is unset,
    /// so the party modules that read their switch once at start see the ini's value (the rows of
    /// those say "next start"); the revive switches are read live from here (party_b2).
    /// The host's own (its death; shown read-only to guests through party_balance's rules):
    std::atomic<bool> party_host_revive{true};       ///< the host gets up at its lamp without a load
    std::atomic<bool> party_host_limbo_revive{true}; ///< the host gets up in the arena after a boss kill
    /// 0.7.2, what else cleanses rot (party_rot_rules.h; only while rot is on; read live):
    std::atomic<bool> party_rot_cleanse_boss{true};   ///< a boss's death: all of it, for the whole party
    std::atomic<bool> party_rot_cleanse_killer{true}; ///< your killer's death: that death's stack
    std::atomic<bool> party_rot_cleanse_echoes{true}; ///< your bloodstain picked up: its death's stack
    std::atomic<bool> party_rot_extra{false};         ///< 0.8.0 (C4): the rot may also take stamina recovery (host's rule)
    /// Each player's own (applies while it is a guest, or to its own world):
    std::atomic<bool> party_guest_revive_inplace{true}; ///< a guest gets up at the lamp without a load
    std::atomic<bool> party_guest_respawn{true};  ///< a dead guest comes back at the host's lamp
    std::atomic<bool> party_guest_refill{true};   ///< vials / bullets refilled with the host's
    std::atomic<bool> party_chalice_rejoin{true}; ///< a guest stays with / comes back to the host's Chalice Dungeon
    std::atomic<bool> party_guest_mark{true};     ///< guests can use the Hunter's Mark
    std::atomic<bool> party_full_rewards{true};   ///< full echoes and drops for guests
    std::atomic<bool> party_items{true};          ///< the host's item rewards given to guests
    std::atomic<bool> party_grant_bells{true};    ///< the bells after the prologue
    std::atomic<bool> party_open_world{true};     ///< no co-op area walls
    std::atomic<bool> party_progress{true};       ///< story progress copied into guests' saves
    std::atomic<bool> party_progress_npc{true};   ///< ... with NPC quest choices
    std::atomic<bool> party_story{true};          ///< cutscenes, time of day, endings shared
    std::atomic<bool> party_story_mirror{true};   ///< ... played live with the host
    /// 0.7.1 (user rule: every party gameplay switch in the menu, the launcher and the ini). Not put
    /// into the environment (PartySwitch::env_export false): read live from here; an explicit env
    /// variable still wins at start. The host's (party_balance Rules; a guest follows the host's):
    std::atomic<bool> party_kill_record{true};  ///< enemies stay dead for the party (party_kill_record.h)
    std::atomic<bool> party_npc_mirror{true};   ///< an NPC gone from the host's world is gone on guests
    std::atomic<bool> party_gather{true};       ///< I5: the host may gather the party (party_gather.h)
    /// 0.7.7 (CL-a3a9e6): guests may gather the party too (party_gather.h, a guest asks the host, which asks the others).
    /// The host's rule, sent to the guests; ON by default (settings_rev 4).
    std::atomic<bool> party_guest_gather{true};
    /// 0.7.7 (CL-48ee07): a Chalice Dungeon lamp lists the dungeon's other lit lamps (layers) and the host's choice
    /// takes the whole party there (lamp_travel.h). The host's rule, sent to the guests; ON by default (settings_rev 4).
    std::atomic<bool> party_layer_travel{true};
    /// 0.7.8 (CL-420d9f): the Ritual Altar's "Search by Chalice Glyph" shows the party's glyphs as a pick list before the
    /// code keyboard (party_chalice_glyphs.h). This player's own, read live; ON by default (settings_rev 4).
    std::atomic<bool> party_glyph_list{true};
    /// 0.7.9 (CL-13f7d1): a summoned guest can use the Ritual Altar in the host's Dream (conduct a ritual with its own
    /// chalice and materials, enter its dungeons). This player's own, read live; ON by default (settings_rev 4).
    std::atomic<bool> party_guest_altar{true};
    /// The party members' gestures (party_gestures.h) and fixed chalices (party_chalice.h) reach this player's own
    /// save. Off: none is taken (its own still go to the others). This player's own, read live; ON by default.
    std::atomic<bool> party_member_gifts{true};
    /// visy 0.8.1 (glyphdb081): Noxde's community Chalice glyph list at the Ritual Altar (solo and party host; the
    /// launcher fetches it). ON by default (Nightwatch 0.3.1; visy: off).
    std::atomic<bool> chalice_glyphdb{true};
    /// Nightwatch: the Chalice Glyph Browser (bbport_glyph_screen.h): with the community list on, the altar's glyph
    /// search opens a card list with tabs, a search bar and a controller keyboard instead of the text list. On by
    /// default (it replaces the text list; off is the fallback to it); read live (each time the search opens). Env
    /// BB_CHALICE_GLYPH_BROWSER=0/1.
    std::atomic<bool> chalice_glyph_browser{true};
    /// visy 0.8.1 loading speed-ups, on by default, read at start: map load fades twice as fast (fast_fades,
    /// BB_FAST_FADES=0 off), 4 resource worker threads instead of 3 on a PC with 6+ CPUs (load_workers,
    /// BB_LOAD_WORKERS=0 off). His unpaced loading screen is not taken (engine/loading.cpp paces ours).
    std::atomic<bool> fast_fades{true};
    std::atomic<bool> load_workers{true};
    /// 0.8.3 (absol083): Absolution. An NPC this player turned hostile by hitting it goes back to the quest step it was
    /// at when the player next wakes in the Hunter's Dream (party/absolution.h). Solo and party, this player's own,
    /// read live; OFF by default (ini absolution; env BB_ABSOLUTION=0/1).
    std::atomic<bool> absolution{false};
    /// 0.7.9 (gdrf079): a host whose game would close its empty room (~5 s after the last member left) keeps it open
    /// while a title join (a restarted guest) is being served. The host's own, read live; ON by default (a bug fix).
    std::atomic<bool> party_title_room_hold{true};
    /// 0.7.3 (user decision 2026-10-22): covenant outcomes (Annalise, Alfred, Valtr) stay in each
    /// player's own save (party_progress Category::covenant_outcome). The host's; on by default.
    std::atomic<bool> party_covenant_per_player{true};
    /// 0.7.3: a party travel by lamp, headstone or Hunter's Mark runs only once every member voted
    /// YES (party_vote.h). The host's rule; OFF by default.
    std::atomic<bool> party_travel_vote{false};
    /// 0.7.5: Party starts = skip the prologue (party_start.h StartMode::SkipPrologue): a NEW character
    /// begins as after the prologue. The host's rule; OFF by default.
    std::atomic<bool> party_skip_prologue{false};
    /// 0.7.7 (bosstarget): bosses share their attention between the players in reach instead of keeping one
    /// target (party_enemyai_rules.h PickAttention). Acts on the AI owner's game (the host). On by default.
    std::atomic<bool> party_boss_share{true};
    std::atomic<bool> party_npc_fights{true};   ///< D11 (0.7.3): NPC hunters fight the whole party (party_npcfight_rules.h)
    std::atomic<bool> party_any_kidnap{true};   ///< 0.7.3: a Snatcher grabbing a guest takes the party to the Gaol (party_kidnap_rules.h)
    /// 0.7.5 (levelsync, party_levelsync_rules.h): the host's rules, both ON = Bloodborne's own co-op.
    /// Level sync: a hunter above the host's level is scaled down (max HP, stamina, defence, resistances)
    /// as in password co-op; phantom health: a hunter joining a party has 30 % less max HP (off by default since
    /// settings_rev 4: full health for everyone).
    std::atomic<bool> party_level_sync{true};
    std::atomic<bool> party_phantom_hp{false};
    /// 0.7.6 (pvphp): the host's rule "Full health in PvP": no phantom health cut while friendly fire is on.
    std::atomic<bool> party_pvp_full_hp{true};
    /// 0.7.6 (bossdrops): the host's rule: a world boss's item drop also goes to the guests present at the kill.
    std::atomic<bool> party_boss_drops{true};
    /// Each player's own (while it is a guest; party_items):
    std::atomic<bool> party_key_view{true};     ///< the own key items while summoned (next start)
    std::atomic<bool> party_key_items_summoned{true}; ///< a host-world key item given at once (needs key_view)
    /// Insight a guest gets for a boss the host kills (party_phantom InsightMode): 0 same as the
    /// host (parity), 1 full bonus, 2 the game's own +1 (ini party_guest_insight parity|full|0; env
    /// BB_PARTY_GUEST_INSIGHT). Next start.
    std::atomic<int> party_guest_insight{0};

    std::atomic<MenuLanguage> menu_language{MenuLanguage::English};
    std::atomic<int> upscaler{UpscalerOff};  // Nightwatch: off unless chosen (bbport.ini upscaler=)
    std::atomic<int> preset{NativeAA};
    std::atomic<int> frame_gen{FrameGenOff};
    std::atomic<bool> frame_gen_cap{true};
    std::atomic<bool> frame_gen_active{false};
    std::atomic<float> frame_gen_shown_fps{0.0f}, frame_gen_game_fps{0.0f};
    /// Built-in FSR 3.1 frame generation (Lantern a4b92fcc6): the share of generated frames that reached the
    /// swapchain, percent (FPS counter; -1 before any), and the flip period while the flip loop is locked to the
    /// display's vblanks with frame generation on (ns; 0 unlocked): the real frame's slot (vk_frame_generation.cpp).
    std::atomic<float> frame_gen_reached_pct{-1.0f};
    std::atomic<long long> frame_gen_locked_period_ns{0};
    std::atomic<int> frame_gen_multiplier{2};
    std::atomic<int> frame_gen_frames{1};
    std::atomic<bool> frame_gen_dynamic{false};
    std::atomic<int> frame_gen_target_fps{0};
    /// Live FPS clock (visy 0.7.8 18907808, from Mrsuss60 a7cbfae6 / 83a168ee; engine/live_clock.cpp): the
    /// "60 FPS++ (Deltatime)" patch and a measured-frame-time step instead of the native frame rate.
    /// live_fps is read at start (ini live_fps, BB_LIVE_FPS wins; on by default as in visy's tree);
    /// target_fps (30..239, 0 = uncapped) changes live (the launcher's BB_FPS / BB_FPS_LIMIT set it at
    /// start); max_dt_hz is the step's upper clamp (30: 1/30 s, as the game).
    std::atomic<bool> live_fps{true};
    /// Smooth menus (bbport_smooth_menus.cpp, idea from BB Vulkan c1b77effd): the game's menus, area titles and banners
    /// blended between their 30 poses a second, shown up to 1/30 s later. Off by default; on is read at start (ini
    /// smooth_menus, BB_SMOOTH_MENUS wins), off acts at once.
    std::atomic<bool> smooth_menus{false};
    std::atomic<int> target_fps{60};
    std::atomic<int> max_dt_hz{30};
    std::atomic<bool> dlss_fg_dynamic_supported{false};
    std::atomic<int> reflex{ReflexOn};
    /// The game's pad read updates the SDL gamepads first (ini pad_fresh, BB_PAD_FRESH; runtime_pad.c). Live.
    std::atomic<bool> pad_fresh{true};
    /// Low-latency frame pacing (ini ll_pacing, BB_LL_PACING; live): the game's pad read waits until the frames before it
    /// have gone out (bbgpu.cpp LowLatencyGate), so the frame is simulated from fresher input. Rests while frame generation
    /// shows generated frames. After visy f1d579c6; default off since 0.3.2 beta 2 (settings_rev 5): on a 14900 / 60 FPS it
    /// let streaming spikes through, 88 stalls over 40 ms on one route against 50 with it off (NW-69aae50).
    std::atomic<bool> ll_pacing{false};
    /// Variable refresh rate display (ini vrr, BB_VRR; default off, a program cannot see whether VRR is active): the frame
    /// rate is held at VrrCap(refresh) so the display refreshes when a frame arrives and never at its top. At start.
    std::atomic<bool> vrr{false};
    std::atomic<bool> streamline_loaded{false}, dlss_fg_supported{false};
    std::atomic<int> dlss_fg_max_frames{0};
    std::atomic<const char*> dlss_fg_problem{nullptr};
    /// AMD FSR Frame Generation (FrameGenFsr): its swapchain runs; why it could not; the SDK's version text.
    std::atomic<bool> fsr_fg_running{false};
    std::atomic<const char*> fsr_fg_problem{nullptr};
    std::atomic<const char*> fsr_fg_version{nullptr};
    std::atomic<bool> sharpen{true};
    std::atomic<float> sharpness{0.3f};
    std::atomic<bool> jitter{true};
    std::atomic<bool> reactive{false};
    /// Small particles (snow, ash, sparks) an upscaler averaged away go back into the picture
    /// (ini particle_mask, BB_PARTICLE_MASK; docs/upscaler.md): 0 off, 1 on, -1 on where it was measured to
    /// help (TAA, FSR 4). Read it through ParticleMaskOn().
    std::atomic<int> particle_mask{-1};
    [[nodiscard]] bool ParticleMaskOn() const {
        const int v = particle_mask, u = upscaler;
        return v < 0 ? u == UpscalerTaa || IsFsr4(u) : v != 0;
    }
    std::atomic<bool> object_motion{true};
    std::atomic<float> reactive_scale{1.0f};
    std::atomic<float> reactive_threshold{0.2f};
    std::atomic<float> reactive_max{0.9f};
    std::atomic<float> fsr3_velocity_factor{1.0f}, fsr3_reactiveness_scale{1.0f},
        fsr3_shading_change_scale{1.0f}, fsr3_accumulation{0.333f}, fsr3_min_disocclusion{-0.333f};
    std::atomic<int> debug_view{DebugNone};
    std::atomic<bool> show_fps{false};
    std::atomic<bool> show_fps_rate{true};
    std::atomic<bool> show_fps_frame_time{true};
    std::atomic<bool> show_fps_upscaler{true};
    std::atomic<bool> show_fps_cpu{false};
    std::atomic<bool> show_fps_gpu{false};
    std::atomic<bool> show_fps_vram{false};
    std::atomic<bool> show_fps_clock{false};
    std::atomic<bool> show_compile_note{true};
    std::atomic<int> fps_position{0};
    std::atomic<float> fps_scale{1.0f};
    std::atomic<unsigned> fps_text_color{0xFFFFFFu};
    std::atomic<unsigned> fps_bg_color{0x0F0F0Fu};
    std::atomic<float> fps_bg_opacity{0.5f};
    std::atomic<float> fps_text_opacity{1.0f};
    std::atomic<bool> fps_border{true};
    /// The map's extras (map_* in bbport.ini; live; map/map_page.cpp), off as in Hunter's Atlas: the
    /// pickups still lying there and which kinds, areas hidden until their boss is dead, and the NPC
    /// conversation sites (MapNpcs: all, new dialogue only, none).
    std::atomic<bool> map_pickups{false};
    std::atomic<bool> map_pickups_healing{true}, map_pickups_insight{true}, map_pickups_equipment{true},
        map_pickups_coldblood{true};
    std::atomic<bool> map_boss_reveal{false};
    /// Travel to a lamp selected on the map view (map_travel; needs direct lamp travel on).
    std::atomic<bool> map_travel{true};
    std::atomic<int> map_npcs{0};
    /// The mouse cursor hidden over the game 2 s after the mouse last moved (window.cpp).
    std::atomic<bool> hide_cursor{true};
    std::atomic<float> menu_x{-1.0f}, menu_y{-1.0f};
    std::atomic<bool> fsr4_auto_exposure{true};
    std::atomic<bool> fsr4_invert_jitter{false};
    std::atomic<int> active_render_width{1920}, active_render_height{1080};
    std::atomic<bool> motion_blur_held{false};
    std::atomic<bool> effects[EffectCount]{};
    std::atomic<bool> camera_controls{false};
    std::atomic<bool> widescreen{true},pc_controls{true},mouse_camera{true},mouse_menu{true};
    std::atomic<bool> menu_move{false};
    /// A quick item key (bind.quick_item_1 .., pad.quick_item_1 ..) also uses the item it selects (input/item_keys.cpp).
    std::atomic<bool> item_keys_use{false};
    std::atomic<bool> mouse_invert_x{false},mouse_invert_y{false},mouse_auto_rotation{false};
    std::atomic<bool> pc_menus{true};
    /// The pause menu's Settings screen (bbport_settings_screen.cpp) instead of the System list with the PC pages;
    /// only with pc_menus on. Read at start; env BB_SETTINGS_SCREEN=0/1 overrides it.
    std::atomic<bool> settings_screen{true};
    std::atomic<int> mouse_sensitivity{5};
    std::atomic<int> button_prompts{PromptsAuto};
    std::atomic<int> pad_icons{PadIconsAuto};
    std::atomic<bool> change_appearance{true};  // on by default since 0.2.5 (settings_rev 3)
    std::atomic<bool> rebirth{false};  // on by default 0.2.5 - 0.3.4 beta 3; off since beta 4 (settings_rev 7)
    std::atomic<bool> manual_ng_plus{false};  // an ending waits in the Dream; the Doll starts the next cycle. Off by default since 0.3.4 (user, 10 Dec 2026); a saved 1 stays
    /// Isz chalice fix: sets flags 5290/5291 in the player's own save once per load (party_isz_chalice_rules.h).
    std::atomic<bool> isz_chalice_fix{false};
    std::atomic<bool> graphics_controls{false}, graphics_vignette{true};
    std::atomic<float> graphics_ao_strength{1},graphics_shadow_scale{1},graphics_bloom{1},graphics_saturation{1};
    /// Volumetric sunlight and lamp fog strengths (0-3), lamp fog's falloff and glow size (live).
    std::atomic<float> graphics_volumetric_intensity{0.2f}, graphics_point_fog_intensity{0.2f};
    std::atomic<float> graphics_point_fog_glow_size{PointFogGlowSizeDefault};
    std::atomic<int> graphics_point_fog_falloff{PointFogFalloffClassic};
    /// Indirect lighting (effect_gi) strength, 0-12 (vk_ssgi.cpp multiplies its base 8 by it).
    std::atomic<float> graphics_gi_strength{6};
    std::atomic<float> graphics_ssr_intensity{1}; ///< Improved reflections' strength, 0-3 (live)
    std::atomic<float> graphics_fog{1},graphics_brightness{1},graphics_contrast{1},graphics_hue{0};
    std::atomic<float> camera_fov_scale{1.0f}, camera_distance_scale{1.0f}, camera_height_scale{1.0f};
    std::atomic<int> model_lod{0};
    /// texture_quality (BB_TEXTURE_QUALITY; after a restart): TextureQuality::Quality, auto = half
    /// on cards with 4.25 GB or less (engine/texture_quality_rules.h; visy c55cd33d, 0.8.3 vram083).
    std::atomic<int> texture_quality{0};
    /// graphics_shadow_resolution / graphics_local_shadow_resolution (after a restart; 0 game, 1 high,
    /// 2 highest): the sun's shadow atlas 2048 -> 4096 / 8192 and the lamps' point and spotlight
    /// shadow maps x2 / x4 (engine/graphics.cpp; Lantern 4889a8a8b). More video memory.
    std::atomic<int> graphics_shadow_resolution{0}, graphics_local_shadow_resolution{0};
    /// graphics_motion_blur_quality (after a restart; 0 game, 1 high): the game's motion blur shader is
    /// swapped for one with up to 16 taps per side (vk_effect_shaders.cpp; Lantern 4889a8a8b).
    std::atomic<int> graphics_motion_blur_quality{0};
    /// graphics_ao_quality (after a restart; 0 regular GTAO, 1 high: three directions, denoised, full internal
    /// resolution): which gtao.frag replaces the game's SSAO shader (vk_effect_shaders.cpp).
    std::atomic<int> graphics_ao_quality{0};
    /// graphics_smooth_normals (after a restart; 0 off, 1 on; BBFSS 2bcc33d): GTAO and indirect lighting
    /// use a normal averaged over a few pixels of the same surface: the SMOOTH_NORMALS shader modules
    /// (vk_effect_shaders.cpp, vk_ao_spatial.cpp, vk_ssgi.cpp). An int so the game's Options page can
    /// show it as a choice (engine/option_lighting.h).
    std::atomic<int> graphics_smooth_normals{0};
    std::atomic<int> output_res{OutputDefault};
    int custom_output_w = 1920, custom_output_h = 1080;
    std::atomic<int> cheat_vials{CheatOff}, cheat_bullets{CheatOff};
    std::atomic<bool> cheat_stamina{false}, cheat_stamina_idle{false}, cheat_stealth{false}, cheat_keep_echoes{false},
        cheat_no_durability{false}, cheat_consumables{false};
    std::atomic<int> cheat_gun_range{0}, cheat_echo_multiplier{1};
    std::atomic<bool> fullscreen{false};
    std::atomic<bool> hdr{false};
    std::atomic<float> hdr_paper_white{HdrPaperWhiteDefault}, hdr_peak{HdrPeakDefault},
        hdr_boost{HdrBoostDefault};
    std::atomic<bool> hdr_peak_auto{true};
    std::atomic<float> hdr_display_peak{0.0f};
    std::atomic<bool> hdr_compare{false}; ///< Native / Expand: the left half as SDR
    std::atomic<float> hdr_ui_nits{HdrUiNitsDefault}, hdr_ui_color{HdrUiColorDefault};
    /// HdrMode (hdr_mode, BB_HDR_MODE); live. In native mode boost is the share of the scene's
    /// highlight range shown: sqrt(boost) of it in log2 (0.25: half, 1: all of it).
    std::atomic<int> hdr_mode{HdrModeNative};
    std::atomic<int> hdr_output{HdrOutputOff};
    std::atomic<int> live_resolution{0};
    std::atomic<const char*> fsr4_problem{nullptr};
    std::atomic<bool> fsr4_supported{false}, fsr411_supported{false}, dlss_supported{false},
        fsr_sdk_supported{false};
    std::atomic<int> dlss_preset{DlssPresetK}, dlss_applied_preset{-1};
    /// Bumped when a load ends or the local hunter is stood up / moved after a death: the upscaler
    /// drops its history (a lamp warp or respawn is a cut, not motion). BB_UPSCALER_HISTORY_CUT=0 ignores it.
    std::atomic<unsigned> history_cuts{0};
    std::atomic<bool> dlss_mip_bias{true};
    std::atomic<bool> dlss_auto_exposure{false};
    std::atomic<float> render_scale{1.3f};
    std::atomic<float> mip_bias{0.0f};
    std::atomic<bool> optiscaler_compat{true}, optiscaler_ngx_lock{true}, optiscaler_clean_thread{true};
    std::atomic<int> optiscaler_sync_submit{OptiSubmitAuto};
    struct OptiScalerSwitches {
        bool compat = true, ngx_lock = true, clean_thread = true;
        int sync_submit = OptiSubmitAuto;
    } startup_optiscaler;

    int startup_preset = NativeAA;
    float startup_render_scale = 1.3f;
    int startup_frame_gen = FrameGenOff;
    int startup_upscaler = UpscalerFsr3;
    bool startup_object_motion = true;
    bool startup_effects[EffectCount]{};
    /// Set by the renderer when effect_ray_tracing was on at start but cannot run on this GPU or
    /// driver (no ray query, or no vertex shader stores). Never read from or written to bbport.ini.
    std::atomic<bool> ray_tracing_unavailable{false};
    int startup_model_lod = 0;
    int startup_texture_quality = 0;
    int startup_shadow_resolution = 0, startup_local_shadow_resolution = 0, startup_motion_blur_quality = 0;
    int startup_ao_quality = 0;
    int startup_smooth_normals = 0;
    int startup_output_res = OutputDefault;
    int startup_live_resolution = 0;
    std::atomic<float> hdr_exposure{1.0f};
    std::atomic<float> hdr_contrast{50.0f};
    std::atomic<float> hdr_grade_highlights{50.0f};
    std::atomic<float> hdr_shadows{50.0f};
    std::atomic<float> hdr_saturation{50.0f};
    /// PsychoV: how far its hues go to Vanilla+'s (Hue Correction), 0..100 %.
    std::atomic<float> hdr_hue_correction{0.0f};
    /// PsychoV: how far its highlights take Vanilla+'s curve above mid grey (Vanilla+
    /// Highlights), 0..100 %.
    std::atomic<float> hdr_vplus_highlights{0.0f};
    std::atomic<float> hdr_highlight_saturation{50.0f};
    std::atomic<float> hdr_blowout{0.0f};
    std::atomic<float> hdr_bloom{50.0f};    ///< the game's bloom, 0..100, 50 as drawn
    std::atomic<float> hdr_scene_grading{100.0f}; ///< the game's color table, 0..100 % (mode 5)
    std::atomic<float> hdr_vignette{50.0f}; ///< the game's vignettes, 0..100, 50 as drawn
    std::atomic<float> hdr_black_floor{0.0f}; ///< nits of the game's black taken down to 0 (0..2)
    std::atomic<float> hdr_knee{60.0f}; ///< mode 5: % of the game's white where HDR starts
    /// Set by the presenter: the frame is sent in HDR10 (the menu shows the HDR section).
    /// Set by the presenter: the all-areas HDR highlights are on (strength and boost apply).
    std::atomic<bool> hdr_highlights{false};
    /// Set by the presenter: a frame generation swapchain (Streamline's DLSS-G) keeps the HDR
    /// switch for the restart (hdr_live_rules.h; after Lantern a4b92fcc6).
    std::atomic<bool> hdr_live_blocked{false};
    // HDR tests (in-game menu, this session only; BB_HDR_DEBUG / BB_HDR_TEST_PATTERN at start).
    enum HdrCompare : int { HdrCompareHdr = 0, HdrCompareSdr = 1, HdrCompareCount };
    std::atomic<int> hdr16_compare{HdrCompareHdr}; ///< Native+: F9 cycles HDR / the game's SDR
    std::atomic<int> hdr_debug{0};               ///< 1 gain as colors, 2 pixels taken as UI
    std::atomic<bool> hdr_test_pattern{false};
    std::atomic<int> hdr_native16_decode{0}; ///< mode 5 test: 0 auto, 1 linear, 2 sRGB signal
    std::atomic<int> hdr_native16_probe{0};  ///< mode 5 test: chain stage shown in magenta
    std::atomic<bool> hdr_chain_trace{false}; ///< mode 5 test: log one frame of the 16-bit chain
    // Set by the renderer, shown by the menu.
    std::atomic<bool> hdr_channel_live{false};   ///< this frame has HDR highlights
    std::atomic<bool> hdr_native16_live{false}; ///< this frame is the 16-bit chain's
    std::atomic<unsigned> hdr_variant{0};        ///< last composite with the HDR pass
    std::atomic<int> hdr_tonemapper{HdrToneMapperVanillaPlus};
    /// The in-game menu's HDR preset (PsychoV30), as RenoDX's: 0 Off (the game's own look),
    /// 1..3 the player's own settings, each kept in bbport.ini (hdr_preset1..3); the sliders
    /// change the one selected.
    std::atomic<int> hdr_preset{1};
    /// The in-game menu's Settings Mode (RenoDX's): 0 Simple, 1 Intermediate, 2 Advanced.
    std::atomic<int> hdr_settings_mode{0};
    bool startup_psychov30 = false;

    bool startup_hdr = false;
};

/// The party gameplay switches (Values::party_host_revive ... party_story_mirror): ini key, the
/// environment variable, the member.
struct PartySwitch {
    const char* key;
    const char* env;
    std::atomic<bool> Values::*member;
    /// Load puts the ini's value into `env` when it is unset (for modules reading it at start);
    /// false: the module reads the member, only an explicit variable is taken (never exported).
    bool env_export = true;
};
extern const PartySwitch PartySwitches[];
/// bbport.ini settings_rev (the launcher's INI_SETTINGS_REV is the same number):
///   1 (0.7.2): party_rot = 0 once. Rot became off by default, and 0.6.0 - 0.7.1 games wrote their
///              default party_rot=1 at every settings save, chosen or not (coordinator decision
///              2026-10-22: turn it off once; a later explicit 1 stays).
///   2 (0.2.1 beta 2): model_lod -2 -> 0 once. Highest came back as an opt-in; files saved before
///              still hold the old -2 that 0.2.1 beta 1 read as 0, so it is not switched on silently.
///   3 (0.2.5): change_appearance = rebirth = 1 once (the Dream mirror and Rebirth became on by default).
///   4 (0.3.0): once, these party settings became the defaults (user decision 2026-11-11; each can be
///              switched back off afterwards): on = party_guest_gather, party_layer_travel, party_chat,
///              party_give_items, party_give_gear, party_look_sync, party_map_marks, party_glyph_list,
///              party_guest_altar; off = party_phantom_hp.
///   5 (0.3.2): ll_pacing off once (it was on by default and every save wrote its 1; NW-69aae50).
///   6 (0.3.2, visy 0.8.2): party_settled_drop on once (on by default now; older saves wrote its 0).
///   7 (0.3.4 beta 4): rebirth off once for everyone, and off by default (user, 7 Dec 2026); it can be switched back on.
constexpr int kSettingsRev = 7;
extern const int PartySwitchCount;
/// party_guest_insight's ini / env values by index (parity, full, 0).
const char* GuestInsightName(int mode);

Values& Get();
/// The built-in FSR 3.1 frame generation is the one chosen: not AMD's SDK one, which the same menu entry starts on
/// some cards and which paces its own frames.
inline bool BuiltInFsr3FrameGen(const Values& v) {
    return v.frame_gen.load(std::memory_order_relaxed) == FrameGenFsr3 &&
           !v.fsr_fg_running.load(std::memory_order_relaxed);
}
/// bbport.ini menu_key: the key (an SDL scancode name, "Insert" when empty) that opens the in-game menu; Insert
/// always works too. The text as saved; input/menu_key.h resolves it. The serial changes when the name does.
[[nodiscard]] std::string MenuKeyName();
void SetMenuKeyName(std::string_view name);
[[nodiscard]] std::uint32_t MenuKeySerial();
inline float HdrPeakNits(const Values& v) {
    const float display = v.hdr_display_peak.load(std::memory_order_relaxed);
    const float peak = v.hdr_peak_auto.load(std::memory_order_relaxed) && display >= HdrPeakMin
                           ? display
                           : v.hdr_peak.load(std::memory_order_relaxed);
    return peak < HdrPeakMin ? HdrPeakMin : peak > HdrPeakMax ? HdrPeakMax : peak;
}
const char* MenuText(const char* english, const char* russian);
inline const char* MenuText(const char* english) { return MenuText(english, english); }

void Load();
void ConfigureUpscalerSupport(bool fsr4, bool fsr411, bool dlss = false, bool fsr_sdk = false,
                              bool fsr4_to_sdk = false);
bool FixedRenderSession();
int RenderPreset();
bool ResolutionNeedsRestart();
/// Writes the file (menu changes). With an HDR preset selected, it also keeps the HDR settings
/// as that preset's.
void Save();
/// The file's lines whose key starts with `prefix` (key, value), in file order.
std::vector<std::pair<std::string, std::string>> ReadLines(const std::string& prefix);

inline constexpr int HdrPresetCount = 4; ///< Off and three of the player's
/// Selects an HDR preset: the HDR settings go to the one selected before, and those of the new
/// one (1..3) are loaded; a preset never saved starts from the defaults. 0 (Off) keeps them.
void SelectHdrPreset(int preset);
/// The PsychoV30 HDR settings of the selected preset back to the defaults (the menu's Reset all).
void ResetHdr();
/// The display's peak luminance (hdr_display_peak, 0: unknown; window.cpp sets it, tests too).
void SetDisplayPeak(float nits);
float DisplayPeak();
/// PsychoV's Hue Correction and Vanilla+ Highlights in effect, 0..100 %.
float HueCorrectionPercent();
float VanillaPlusHighlightsPercent();
/// Peak Brightness default: the display's peak, else 1000 nits.
float DefaultPeakNits();
/// Game Brightness default: 203 nits (BT.2408's reference white), for every display.
float DefaultGameNits();

/// Render resolution divisor of a preset (1.0 native, 1.5 quality, ...).
float PresetScale(int preset);
const char* PresetName(int preset);
int ModelPreset(int preset);
bool DlssPresetValid(int preset);
const char* UpscalerName(int upscaler);

}
