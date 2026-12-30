// SPDX-License-Identifier: GPL-2.0-or-later
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <filesystem>
#include <chrono>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include "gpu/shim/bbport_settings.h"
#include "gpu/shim/input/ini_bindings.h"
#include "gpu/shadps4/video_core/renderer_vulkan/lighting_rules.h"

static std::string Read(const char* path) {
    std::ifstream file(path);
    std::stringstream text;
    text << file.rdbuf();
    return text.str();
}

static int bb_test_setenv(const char* name, const char* value) {
#ifdef _WIN32
    return _putenv_s(name, value);
#else
    return setenv(name, value, 1);
#endif
}

int main() {
    const auto temporary = std::filesystem::temp_directory_path() /
        ("bbport-settings-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const std::string filename = temporary.string();
    const char* path = filename.c_str();
    const char ini[] = "# launcher\nupscaler=fsr3\nkey.cross=X, Space\npad.circle=a\nshow_fps=0\n"
                       "fullscreen_hint=1\n";
    { std::ofstream file(path); file << ini; assert(file.good()); }
#ifdef _WIN32
    _putenv_s("BB_CONFIG", path);
#else
    setenv("BB_CONFIG", path, 1);
#endif

    {
        // texture_quality (visy c55cd33d): auto by default, a bad value ignored, saved by name.
        auto& d = BbSettings::Get();
        assert(d.texture_quality == 0);
        { std::ofstream file(path); file << "texture_quality=half\ntexture_quality=bogus\n"; }
        BbSettings::Load();
        assert(d.texture_quality == 2 && d.startup_texture_quality == 2);
        BbSettings::Save();
        assert(Read(path).find("texture_quality=half\n") != std::string::npos);
        // A name typed in another case is read too (it was ignored: auto).
        { std::ofstream file(path); file << "texture_quality=Quarter\n"; }
        BbSettings::Load();
        assert(d.texture_quality == 3);
        d.texture_quality = 0;
        { std::ofstream file(path); file << ""; }
        BbSettings::Load();
    }
    {
        // Shadow map sizes (Lantern 4889a8a8b): game default, clamped to 0-2, kept for the restart check.
        auto& d = BbSettings::Get();
        assert(d.graphics_shadow_resolution == 0 && d.graphics_local_shadow_resolution == 0);
        { std::ofstream file(path); file << "graphics_shadow_resolution=9\ngraphics_local_shadow_resolution=1\n"; }
        BbSettings::Load();
        assert(d.graphics_shadow_resolution == 2 && d.startup_shadow_resolution == 2);
        assert(d.graphics_local_shadow_resolution == 1 && d.startup_local_shadow_resolution == 1);
        BbSettings::Save();
        assert(Read(path).find("graphics_shadow_resolution=2\n") != std::string::npos);
        assert(Read(path).find("graphics_local_shadow_resolution=1\n") != std::string::npos);
        d.graphics_shadow_resolution = 0;
        d.graphics_local_shadow_resolution = 0;
        { std::ofstream file(path); file << ""; }
        BbSettings::Load();
    }
    {
        // GTAO quality: 0 regular (default) or 1 high; anything else is regular. Frozen at start
        // for the restart check; the GTAO row is in the build and starts the lighting hooks.
        auto& d = BbSettings::Get();
        assert(d.graphics_ao_quality == 0 && d.startup_ao_quality == 0);
        assert(BbSettings::EffectAvailable(BbSettings::EffectGtao));
        { std::ofstream file(path); file << "graphics_ao_quality=1\neffect_gtao=1\n"; }
        BbSettings::Load();
        assert(d.graphics_ao_quality == 1 && d.startup_ao_quality == 1);
        assert(d.effects[BbSettings::EffectGtao] && d.startup_effects[BbSettings::EffectGtao]);
        BbSettings::Save();
        assert(Read(path).find("graphics_ao_quality=1\n") != std::string::npos);
        assert(Read(path).find("effect_gtao=1\n") != std::string::npos);
        d.graphics_ao_quality = 0;
        assert(d.graphics_ao_quality != d.startup_ao_quality); // the overlay asks for a restart
        { std::ofstream file(path); file << "graphics_ao_quality=7\n"; }
        BbSettings::Load();
        assert(d.graphics_ao_quality == 0 && d.startup_ao_quality == 0);
        { std::ofstream file(path); file << "graphics_ao_quality=1\n"; }
        BbSettings::Load();
        assert(d.graphics_ao_quality == 1);
        { std::ofstream file(path); file << ""; }
        BbSettings::Load();
        assert(d.graphics_ao_quality == 1); // a missing key keeps the value, as the other settings do
        d.graphics_ao_quality = 0;
        d.startup_ao_quality = 0;
        d.effects[BbSettings::EffectGtao] = false;
        d.startup_effects[BbSettings::EffectGtao] = false;
    }
    {
        // Smooth normals for GTAO and indirect lighting (BBFSS 2bcc33d): off by default; any non-zero
        // number is on; frozen at start (the shader modules are picked once) for the restart check.
        auto& d = BbSettings::Get();
        assert(d.graphics_smooth_normals == 0 && d.startup_smooth_normals == 0);
        { std::ofstream file(path); file << "graphics_smooth_normals=1\n"; }
        BbSettings::Load();
        assert(d.graphics_smooth_normals == 1 && d.startup_smooth_normals == 1);
        BbSettings::Save();
        assert(Read(path).find("graphics_smooth_normals=1\n") != std::string::npos);
        d.graphics_smooth_normals = 0;
        assert(d.graphics_smooth_normals != d.startup_smooth_normals); // the overlay asks for a restart
        BbSettings::Save();
        assert(Read(path).find("graphics_smooth_normals=0\n") != std::string::npos);
        { std::ofstream file(path); file << "graphics_smooth_normals=7\n"; }
        BbSettings::Load();
        assert(d.graphics_smooth_normals == 1);
        { std::ofstream file(path); file << "graphics_smooth_normals=0\n"; }
        BbSettings::Load();
        assert(d.graphics_smooth_normals == 0 && d.startup_smooth_normals == 0);
    }
    {
        // The keys from visy 0.7.5: defaults first, then each one read from and written to bbport.ini.
        auto& d = BbSettings::Get();
        assert(d.party_level_sync && !d.party_phantom_hp && d.party_pvp_full_hp && d.party_boss_drops && !d.party_skip_prologue && d.party_vpn == 0 &&
               d.party_discovery && d.party_hud_ping);
        { std::ofstream file(path); file << "settings_rev=7\nparty_level_sync=0\nparty_phantom_hp=1\nparty_skip_prologue=1\n"
                                             "party_vpn=Radmin VPN\nparty_discovery=0\nparty_hud_ping=0\n"; }
        BbSettings::Load();
        assert(!d.party_level_sync && d.party_phantom_hp && d.party_skip_prologue && d.party_vpn == 2 &&
               !d.party_discovery && !d.party_hud_ping);
        BbSettings::Save();
        const std::string text = Read(path);
        for (const char* line : {"party_level_sync=0\n", "party_phantom_hp=1\n", "party_skip_prologue=1\n",
                                 "party_vpn=Radmin VPN\n", "party_discovery=0\n", "party_hud_ping=0\n"})
            assert(text.find(line) != std::string::npos);
        // Load put the value into BB_PARTY_VPN for the network library; an explicit variable wins.
        assert(std::getenv("BB_PARTY_VPN") && std::string(std::getenv("BB_PARTY_VPN")) == "Radmin VPN");
#ifdef _WIN32
        _putenv_s("BB_PARTY_VPN", "");
#else
        unsetenv("BB_PARTY_VPN");
#endif
        { std::ofstream file(path); file << "party_vpn=OFF\n"; }
        BbSettings::Load();
        assert(d.party_vpn == 1);
        d.party_level_sync = true;
        d.party_phantom_hp = false;
        d.party_skip_prologue = false;
        d.party_vpn = 0;
        d.party_discovery = true;
        d.party_hud_ping = true;
        { std::ofstream file(path); file << ini; assert(file.good()); }
    }
    {
        // visy 0.7.7 host rules (CL-a3a9e6 guest gather, CL-48ee07 Chalice layer travel): on by default
        // (settings_rev 4), read from and written to bbport.ini, and an explicit variable wins over the ini.
        auto& d = BbSettings::Get();
        assert(d.party_guest_gather && d.party_layer_travel);
        { std::ofstream file(path); file << "settings_rev=7\nparty_guest_gather=0\nparty_layer_travel=0\n"; }
        BbSettings::Load();
        assert(!d.party_guest_gather && !d.party_layer_travel);
        BbSettings::Save();
        const std::string text = Read(path);
        assert(text.find("party_guest_gather=0\n") != std::string::npos);
        assert(text.find("party_layer_travel=0\n") != std::string::npos);
#ifdef _WIN32
        _putenv_s("BB_PARTY_GUEST_GATHER", "1");
        _putenv_s("BB_PARTY_LAYER_TRAVEL", "1");
#else
        setenv("BB_PARTY_GUEST_GATHER", "1", 1);
        setenv("BB_PARTY_LAYER_TRAVEL", "1", 1);
#endif
        BbSettings::Load();
        assert(d.party_guest_gather && d.party_layer_travel);
#ifdef _WIN32
        _putenv_s("BB_PARTY_GUEST_GATHER", "");
        _putenv_s("BB_PARTY_LAYER_TRAVEL", "");
#else
        unsetenv("BB_PARTY_GUEST_GATHER");
        unsetenv("BB_PARTY_LAYER_TRAVEL");
#endif
        d.party_guest_gather = true;
        d.party_layer_travel = true;
        { std::ofstream file(path); file << ini; assert(file.good()); }
    }
    BbSettings::Load();
    auto& s = BbSettings::Get();
    assert(s.upscaler == BbSettings::UpscalerFsr3 && !s.show_fps && s.menu_x < 0.0f);
    assert(!s.show_fps_clock && !s.show_fps_vram);  // the counter's Clock and Video memory lines start off
    s.show_fps_clock = true;
    s.show_fps_vram = true;
    s.show_fps = true;
    s.upscaler = BbSettings::UpscalerFsr411;
    s.menu_x = 0.625f;
    s.menu_y = 0.125f;
    s.fullscreen = true;
    BbSettings::Save();

    const std::string saved = Read(path);
    assert(saved.find("# launcher\nupscaler=fsr411\nkey.cross=X, Space\npad.circle=a\nshow_fps=1\n"
                      "fullscreen_hint=1\n") == 0);
    assert(saved.find("menu_pos=0.6250,0.1250\n") != std::string::npos);
    assert(saved.find("upscaler=fsr3") == std::string::npos);
    assert(saved.find("fullscreen=1\n") != std::string::npos);
    assert(saved.find("show_fps_clock=1\n") != std::string::npos && saved.find("show_fps_vram=1\n") != std::string::npos);

    s.menu_x = -1.0f;
    s.menu_y = -1.0f;
    BbSettings::Load();
    assert(s.menu_x == 0.625f && s.menu_y == 0.125f && s.upscaler == BbSettings::UpscalerFsr411);
    s.upscaler = BbSettings::UpscalerDlss;
    BbSettings::Save();
    assert(Read(path).find("upscaler=dlss\n") != std::string::npos);
    assert(Read(path).find("key.cross=X, Space\n") != std::string::npos);
    BbSettings::ConfigureUpscalerSupport(false, false, false);
    assert(s.upscaler == BbSettings::UpscalerFsr3 && !s.dlss_supported);
    s.upscaler = BbSettings::UpscalerDlss;
    BbSettings::ConfigureUpscalerSupport(false, false, true);
    assert(s.upscaler == BbSettings::UpscalerDlss && s.dlss_supported);
    s.upscaler = BbSettings::UpscalerFsr411;
    BbSettings::ConfigureUpscalerSupport(true, false, false);
    assert(s.upscaler == BbSettings::UpscalerFsr4);
    s.upscaler = BbSettings::UpscalerFsr411;
    BbSettings::ConfigureUpscalerSupport(false, false, false);
    assert(s.upscaler == BbSettings::UpscalerFsr3);
    s.camera_controls = true;
    s.camera_fov_scale = 1.25f;
    s.camera_distance_scale = 0.80f;
    s.camera_height_scale = 1.10f;
    BbSettings::Save();
    s.camera_controls = false;
    s.camera_fov_scale = s.camera_distance_scale = s.camera_height_scale = 1.0f;
    BbSettings::Load();
    assert(s.camera_controls && s.camera_fov_scale == 1.25f);
    assert(s.camera_distance_scale == 0.80f && s.camera_height_scale == 1.10f);
    s.change_appearance=true;s.rebirth=true;s.graphics_controls=true;
    s.graphics_bloom=0.7f;s.graphics_shadow_scale=1.4f;
    BbSettings::Save();
    s.rebirth=false;s.graphics_bloom=1.0f;
    BbSettings::Load();
    assert(s.change_appearance && s.rebirth && s.graphics_controls && s.graphics_bloom==0.7f && s.graphics_shadow_scale==1.4f);
    { std::ofstream file(path); file << "camera_fov_scale=nan\ncamera_distance_scale=-10\ncamera_height_scale=inf\n"; }
    BbSettings::Load();
    assert(s.camera_fov_scale == 1.0f && s.camera_distance_scale == 0.5f && s.camera_height_scale == 1.0f);
    { std::ofstream file(path); file << "menu_language=pt_BR\n"; }
    BbSettings::Load();
    assert(s.menu_language == BbSettings::MenuLanguage::PortugueseBrazil);
    assert(std::string(BbSettings::MenuText("Close", "Закрыть")) == "Fechar");
    assert(std::string(BbSettings::MenuText("Not in the tables", "x")) == "Not in the tables");
    BbSettings::Save();
    assert(Read(path).find("menu_language=pt_BR\n") != std::string::npos);
    s.menu_language = BbSettings::MenuLanguage::Turkish;
    assert(std::string(BbSettings::MenuText("Close", "Закрыть")) == "Kapat");
    s.menu_language = BbSettings::MenuLanguage::Russian;
    assert(std::string(BbSettings::MenuText("Close", "Закрыть")) == "Закрыть");
    { std::ofstream file(path); file << "cheat_vials=infinite\ncheat_bullets=50\n"; }
    BbSettings::Load();
    assert(s.cheat_vials == BbSettings::CheatInfinite && s.cheat_bullets == 50);
    BbSettings::Save();
    assert(Read(path).find("cheat_vials=infinite\n") != std::string::npos);
    assert(Read(path).find("cheat_bullets=50\n") != std::string::npos);
    { std::ofstream file(path); file << "cheat_vials=100\ncheat_bullets=lots\n"; }
    BbSettings::Load();
    assert(s.cheat_vials == BbSettings::CheatOff && s.cheat_bullets == BbSettings::CheatOff);
    BbSettings::Save();
    assert(Read(path).find("cheat_vials=off\n") != std::string::npos);
    assert(Read(path).find("cheat_gun_range=off\n") != std::string::npos);
    assert(Read(path).find("cheat_echo_multiplier=1\n") != std::string::npos);
    assert(Read(path).find("cheat_stamina=0\n") != std::string::npos);
    {
        std::ofstream file(path);
        file << "cheat_stamina=1\ncheat_stamina_idle=1\ncheat_stealth=1\ncheat_gun_range=200\ncheat_keep_echoes=1\n"
                "cheat_echo_multiplier=5\ncheat_no_durability=1\ncheat_consumables=1\n";
    }
    BbSettings::Load();
    assert(s.cheat_stamina && s.cheat_stamina_idle && s.cheat_stealth && s.cheat_keep_echoes && s.cheat_no_durability && s.cheat_consumables);
    assert(s.cheat_gun_range == 200 && s.cheat_echo_multiplier == 5);
    BbSettings::Save();
    for (const char* line : {"cheat_stamina=1\n", "cheat_stamina_idle=1\n", "cheat_stealth=1\n", "cheat_gun_range=200\n", "cheat_keep_echoes=1\n",
                             "cheat_echo_multiplier=5\n", "cheat_no_durability=1\n", "cheat_consumables=1\n"}) {
        assert(Read(path).find(line) != std::string::npos);
    }
    {
        std::ofstream file(path);
        file << "cheat_stamina=0\ncheat_stamina_idle=0\ncheat_stealth=0\ncheat_gun_range=250\ncheat_keep_echoes=0\n"
                "cheat_echo_multiplier=3\ncheat_no_durability=0\ncheat_consumables=0\n";
    }
    BbSettings::Load();
    assert(!s.cheat_stamina && !s.cheat_stamina_idle && !s.cheat_stealth && !s.cheat_keep_echoes && !s.cheat_no_durability && !s.cheat_consumables);
    assert(s.cheat_gun_range == 0 && s.cheat_echo_multiplier == 1);
    { std::ofstream file(path); file << "cheat_gun_range=300\ncheat_echo_multiplier=10\n"; }
    BbSettings::Load();
    assert(s.cheat_gun_range == 300 && s.cheat_echo_multiplier == 10);
    { std::ofstream file(path); file << "cheat_gun_range=off\ncheat_echo_multiplier=x2\n"; }
    BbSettings::Load();
    assert(s.cheat_gun_range == 0 && s.cheat_echo_multiplier == 1);
    BbSettings::Save();
    assert(Read(path).find("cheat_gun_range=off\n") != std::string::npos);
    assert(Read(path).find("cheat_echo_multiplier=1\n") != std::string::npos);
    assert(Read(path).find("hdr=0\n") != std::string::npos);
    assert(Read(path).find("hdr_paper_white=203\n") != std::string::npos);
    assert(Read(path).find("hdr_peak=1000\n") != std::string::npos);
    assert(Read(path).find("hdr_boost=0.25\n") != std::string::npos);
    assert(s.hdr_mode == BbSettings::HdrModeNative);
    assert(Read(path).find("hdr_mode=native\n") != std::string::npos);
    { std::ofstream file(path); file << "hdr=1\nhdr_paper_white=250\nhdr_peak=20000\nhdr_boost=0.75\n"
                                        "hdr_mode=expand\n"; }
    BbSettings::Load();
    assert(s.hdr && s.startup_hdr && s.hdr_paper_white == 250.0f && s.hdr_peak == 4000.0f &&
           s.hdr_boost == 0.75f && s.hdr_mode == BbSettings::HdrModeExpand);
    BbSettings::Save();
    for (const char* line : {"hdr=1\n", "hdr_paper_white=250\n", "hdr_peak=4000\n", "hdr_boost=0.75\n",
                             "hdr_mode=expand\n"}) {
        assert(Read(path).find(line) != std::string::npos);
    }
    assert(Read(path).find("hdr_mode=native\n") == std::string::npos);
    { std::ofstream file(path); file << "hdr=0\nhdr_paper_white=10\nhdr_peak=nan\nhdr_boost=-1\n"
                                        "hdr_mode=bright\n"; }
    BbSettings::Load();
    assert(!s.hdr && !s.startup_hdr && s.hdr_paper_white == 10.0f && s.hdr_peak == 1000.0f &&
           s.hdr_boost == 0.0f && s.hdr_mode == BbSettings::HdrModeNative);
    { std::ofstream file(path); file << "hdr_mode=expand\n"; }
    BbSettings::Load();
    assert(s.hdr_mode == BbSettings::HdrModeExpand);
    { std::ofstream file(path); file << "hdr_mode=native\n"; }
    BbSettings::Load();
    assert(s.hdr_mode == BbSettings::HdrModeNative);
#ifdef _WIN32
    _putenv_s("BB_HDR", "1");
    _putenv_s("BB_HDR_PEAK", "600");
    _putenv_s("BB_HDR_MODE", "expand");
#else
    setenv("BB_HDR", "1", 1);
    setenv("BB_HDR_PEAK", "600", 1);
    setenv("BB_HDR_MODE", "expand", 1);
#endif
    BbSettings::Load();
    assert(s.hdr && s.startup_hdr && s.hdr_peak == 600.0f && s.hdr_paper_white == 10.0f &&
           s.hdr_mode == BbSettings::HdrModeExpand);
#ifdef _WIN32
    _putenv_s("BB_HDR", "");
    _putenv_s("BB_HDR_PEAK", "");
    _putenv_s("BB_HDR_MODE", "");
#else
    unsetenv("BB_HDR");
    unsetenv("BB_HDR_PEAK");
    unsetenv("BB_HDR_MODE");
#endif
    BbSettings::Load();
    assert(s.hdr_mode == BbSettings::HdrModeNative);
    // The environment's values never reach the file: the one-time settings_rev save (this file
    // has no settings_rev) wrote the file's own values, so its peak and Auto are back.
    assert(s.hdr_peak == 1000.0f && s.hdr_peak_auto);
    assert(Read(path).find("hdr_peak=600") == std::string::npos);
    { std::ofstream file(path); file << "hdr_peak=800\nhdr_peak_auto=1\n"; }
    BbSettings::Load();
    assert(s.hdr_peak_auto && s.hdr_peak == 800.0f);
    s.hdr_display_peak = 450.0f;
    assert(BbSettings::HdrPeakNits(s) == 450.0f);
    s.hdr_display_peak = 5.0f;
    assert(BbSettings::HdrPeakNits(s) == 800.0f);
    s.hdr_display_peak = 9000.0f;
    assert(BbSettings::HdrPeakNits(s) == BbSettings::HdrPeakMax);
    s.hdr_peak_auto = false;
    s.hdr_display_peak = 450.0f;
    assert(BbSettings::HdrPeakNits(s) == 800.0f);
    BbSettings::Save();
    assert(Read(path).find("hdr_peak_auto=0\n") != std::string::npos);
    { std::ofstream file(path); file << "hdr_peak_auto=1\n"; }
    BbSettings::Load();
    assert(s.hdr_peak_auto);
    BbSettings::Save();
    assert(Read(path).find("hdr_peak_auto=1\n") != std::string::npos);
    s.hdr_compare = true;
    BbSettings::Save();
    assert(Read(path).find("hdr_compare") == std::string::npos);
    s.hdr_compare = false;
    s.hdr_display_peak = 0.0f;
    {
        std::ofstream file(path);
        file << "dlss_preset=e\ndlss_mip_bias=0\noptiscaler_compat=0\noptiscaler_sync_submit=1\n";
    }
    BbSettings::Load();
    assert(s.dlss_preset == BbSettings::DlssPresetAuto && !s.dlss_mip_bias && !s.optiscaler_compat &&
           s.optiscaler_sync_submit == BbSettings::OptiSubmitOn);
    assert(!s.startup_optiscaler.compat && s.startup_optiscaler.sync_submit == BbSettings::OptiSubmitOn);
    s.dlss_preset = BbSettings::DlssPresetDefault;
    s.optiscaler_compat = true;
    s.optiscaler_sync_submit = BbSettings::OptiSubmitAuto;
    BbSettings::Save();
    {
        const std::string text = Read(path);
        assert(text.find("dlss_preset=default\n") != std::string::npos);
        assert(text.find("dlss_mip_bias=0\n") != std::string::npos);
        assert(text.find("optiscaler_compat=1\n") != std::string::npos);
        assert(text.find("optiscaler_sync_submit=auto\n") != std::string::npos);
    }
    assert(!s.startup_optiscaler.compat);
#ifdef _WIN32
    _putenv_s("BB_DLSS_PRESET", "K");
#else
    setenv("BB_DLSS_PRESET", "K", 1);
#endif
    BbSettings::Load();
    assert(s.dlss_preset == BbSettings::DlssPresetK && s.optiscaler_compat && s.startup_optiscaler.compat);
#ifdef _WIN32
    _putenv_s("BB_DLSS_PRESET", "");
#else
    unsetenv("BB_DLSS_PRESET");
#endif
    assert(BbSettings::DlssPresetFromText("m") == 13 && std::string(BbSettings::DlssPresetText(13)) == "m");
    assert(std::string(BbSettings::DlssPresetText(BbSettings::DlssPresetDefault)) == "default");
    assert(BbSettings::DlssPresetFromText("a") == BbSettings::DlssPresetK);
    assert(BbSettings::DlssPresetFromText("h") == BbSettings::DlssPresetK);
    assert(BbSettings::DlssPresetFromText("j") == 10 && BbSettings::DlssPresetFromText("f") == BbSettings::DlssPresetAuto);
    {
        std::ofstream file(path);
        file << "frame_gen=dlss\nframe_gen_frames=9\nreflex=boost\npreset=5\nrender_scale=1.3\n"
                "mip_bias=-5\ndlss_auto_exposure=1\npad_fresh=0\nll_pacing=0\nvrr=1\n";
    }
    assert(s.pad_fresh); // default on (runtime_pad.c fresh_pad_update)
    assert(!s.ll_pacing); // default off since settings_rev 5 (bbgpu.cpp LowLatencyGate)
    assert(!s.vrr);      // default off: a program cannot see whether VRR is active
    assert(BbSettings::VrrCap(60) == 59 && BbSettings::VrrCap(120) == 116 && BbSettings::VrrCap(144) == 138 &&
           BbSettings::VrrCap(240) == 224 && BbSettings::VrrCap(0) == 0 && BbSettings::VrrCap(29) == 0);
    BbSettings::Load();
    assert(s.frame_gen == BbSettings::FrameGenDlss && s.startup_frame_gen == BbSettings::FrameGenDlss);
    assert(s.frame_gen_frames == BbSettings::FrameGenFramesMax && s.reflex == BbSettings::ReflexBoost);
    assert(!s.pad_fresh && !s.ll_pacing && s.vrr);
    assert(s.preset == BbSettings::PresetCustom && s.render_scale == 1.3f && s.dlss_auto_exposure);
    assert(s.mip_bias == BbSettings::MipBiasMin);
    assert(BbSettings::PresetScale(BbSettings::PresetCustom) == 1.3f);
    assert(BbSettings::ModelPreset(BbSettings::PresetCustom) == BbSettings::Quality);
    assert(BbSettings::ModelPreset(BbSettings::Performance) == BbSettings::Performance);
    s.render_scale = 1.1f;
    assert(BbSettings::ModelPreset(BbSettings::PresetCustom) == BbSettings::NativeAA);
    BbSettings::Save();
    {
        const std::string text = Read(path);
        assert(text.find("frame_gen=dlss\n") != std::string::npos);
        assert(text.find("frame_gen_frames=5\n") != std::string::npos);
        assert(text.find("reflex=boost\n") != std::string::npos);
        assert(text.find("pad_fresh=0\n") != std::string::npos);
        assert(text.find("ll_pacing=0\n") != std::string::npos);
        assert(text.find("vrr=1\n") != std::string::npos);
        assert(text.find("render_scale=1.10\n") != std::string::npos);
        assert(text.find("mip_bias=-2.00\n") != std::string::npos);
        assert(text.find("dlss_auto_exposure=1\n") != std::string::npos);
    }
    { std::ofstream file(path); file << "frame_gen=fsr3\nreflex=sometimes\nrender_scale=9\n"; }
    BbSettings::Load();
    assert(s.frame_gen == BbSettings::FrameGenFsr3 && s.reflex == BbSettings::ReflexOn &&
           s.render_scale == BbSettings::RenderScaleMax);
    // AMD FSR Frame Generation (frame_gen=fsr, Lantern a4b92fcc6): read, and needs a restart to switch to or away from.
    { std::ofstream file(path); file << "frame_gen=fsr\n"; }
    BbSettings::Load();
    assert(s.frame_gen == BbSettings::FrameGenFsr && s.startup_frame_gen == BbSettings::FrameGenFsr);
    assert(std::string(BbSettings::FrameGenNames[BbSettings::FrameGenFsr]) == "fsr");
    assert(BbSettings::FrameGenNeedsRestart(BbSettings::FrameGenFsr, BbSettings::FrameGenOff, false));
    assert(!BbSettings::FrameGenNeedsRestart(BbSettings::FrameGenFsr3, BbSettings::FrameGenFsr, false));
    assert(BbSettings::FrameGenNeedsRestart(BbSettings::FrameGenFsr3, BbSettings::FrameGenFsr, true));
    assert(!BbSettings::FrameGenNeedsRestart(BbSettings::FrameGenFsr, BbSettings::FrameGenFsr, true));
    // The one FSR entry on a GPU that took AMD's SDK for it: choosing it again is no change, leaving it is.
    assert(!BbSettings::FrameGenNeedsRestart(BbSettings::FrameGenFsr3, BbSettings::FrameGenFsr3, true));
    assert(BbSettings::FrameGenNeedsRestart(BbSettings::FrameGenOff, BbSettings::FrameGenFsr3, true));
    assert(!BbSettings::FrameGenNeedsRestart(BbSettings::FrameGenFsr3, BbSettings::FrameGenOff, false));
    // Native+ (hdr_mode=nativeplus; the earlier psychov30 read and written back as nativeplus).
    { std::ofstream file(path); file << "hdr=1\nhdr_mode=psychov30\nhdr_tonemapper=4\n"
        "hdr_exposure=1.25\nhdr_scene_grading=75\nhdr_bloom=40\n"; }
    BbSettings::Load();
    assert(s.startup_psychov30 && s.hdr_mode == BbSettings::HdrModePsychoV30);
    assert(s.hdr_tonemapper == BbSettings::HdrToneMapperPsychoV &&
           s.hdr_exposure == 1.25f && s.hdr_scene_grading == 75.0f && s.hdr_bloom == 40.0f);
    BbSettings::Save();
    assert(Read(path).find("hdr_mode=nativeplus\n") != std::string::npos);
    BbSettings::Load();
    assert(s.startup_psychov30 && s.hdr_exposure == 1.25f && s.hdr_bloom == 40.0f);
    { std::ofstream file(path); file << "hdr=0\nhdr_mode=psychov30\nhdr_tonemapper=99\n"
        "hdr_exposure=nan\nhdr_bloom=999\nhdr_scene_grading=-5\n"; }
    BbSettings::Load();
    assert(!s.startup_psychov30 && s.hdr_tonemapper == BbSettings::HdrToneMapperVanillaPlus);
    assert(s.hdr_exposure == 1.0f && s.hdr_bloom == 100.0f && s.hdr_scene_grading == 0.0f);
    // HDR presets (PsychoV30 menu): a file from before them becomes Preset #1; another preset
    // starts from the defaults; each keeps its own settings through a save and a reload.
    { std::ofstream file(path); file << "hdr=1\nhdr_mode=nativeplus\nhdr_exposure=1.40\n"
        "hdr_contrast=70\nhdr_paper_white=180\n"; }
    BbSettings::Load();
    assert(s.hdr_preset == 1 && s.hdr_exposure == 1.4f && s.hdr_contrast == 70.0f);
    BbSettings::SelectHdrPreset(2);
    assert(s.hdr_preset == 2 && s.hdr_exposure == 1.0f && s.hdr_contrast == 50.0f);
    s.hdr_saturation = 65.0f;
    s.hdr_settings_mode = 2;
    BbSettings::SelectHdrPreset(1);
    assert(s.hdr_exposure == 1.4f && s.hdr_contrast == 70.0f && s.hdr_saturation == 50.0f &&
           s.hdr_paper_white == 180.0f);
    BbSettings::Save();
    assert(Read(path).find("hdr_preset=1\n") != std::string::npos);
    assert(Read(path).find("hdr_settings_mode=2\n") != std::string::npos);
    assert(Read(path).find("hdr_preset2=") != std::string::npos);
    BbSettings::Load();
    assert(s.hdr_preset == 1 && s.hdr_exposure == 1.4f && s.hdr_settings_mode == 2);
    BbSettings::SelectHdrPreset(2);
    assert(s.hdr_saturation == 65.0f && s.hdr_exposure == 1.0f);
    BbSettings::ResetHdr();
    assert(s.hdr_saturation == 50.0f && s.hdr_tonemapper == BbSettings::HdrToneMapperVanillaPlus);
    // Game Brightness: 203 whatever the display's peak; the peak follows the display's.
    BbSettings::SetDisplayPeak(600.0f);
    BbSettings::ResetHdr();
    assert(s.hdr_paper_white == 203.0f && s.hdr_peak == 600.0f);
    BbSettings::SetDisplayPeak(0.0f);
    BbSettings::SelectHdrPreset(0); // Off keeps the values; the renderer shows the game's look
    assert(s.hdr_preset == 0 && s.hdr_saturation == 50.0f);
    // Tone mappers: Vanilla+ by default; PsychoV (4) saved, read back and kept per preset; 0.9.38.2's
    // PsychoV (7) read as PsychoV with Vanilla+ Highlights and Hue Correction at 100 %; the earlier
    // Vanilla (2), Hybrid (3), Neutwo (0) and PsychoV-17 (6) read as Vanilla+. The removed
    // settings (target gamut, gamut compression, compression, colour-table bridge) are ignored.
    { std::ofstream file(path); file << "hdr=1\nhdr_mode=psychov30\n"; }
    BbSettings::Load();
    assert(s.hdr_tonemapper == BbSettings::HdrToneMapperVanillaPlus);
    s.hdr_tonemapper = BbSettings::HdrToneMapperPsychoV;
    BbSettings::Save();
    assert(Read(path).find("hdr_tonemapper=4\n") != std::string::npos);
    assert(Read(path).find("hdr_gamut") == std::string::npos &&
           Read(path).find("hdr_lut_bridge") == std::string::npos &&
           Read(path).find("hdr_compression") == std::string::npos);
    BbSettings::Load();
    assert(s.hdr_tonemapper == BbSettings::HdrToneMapperPsychoV);
    BbSettings::SelectHdrPreset(2);
    assert(s.hdr_tonemapper == BbSettings::HdrToneMapperVanillaPlus);
    BbSettings::SelectHdrPreset(1);
    assert(s.hdr_tonemapper == BbSettings::HdrToneMapperPsychoV);
    BbSettings::ResetHdr();
    { std::ofstream file(path); file << "hdr=1\nhdr_mode=nativeplus\nhdr_hue_correction=-1\n"
                                        "hdr_tonemapper=7\n"; }
    BbSettings::Load();
    assert(s.hdr_tonemapper == BbSettings::HdrToneMapperPsychoV &&
           s.hdr_vplus_highlights == 100.0f && s.hdr_hue_correction == 100.0f);
    BbSettings::Save();
    assert(Read(path).find("hdr_tonemapper=4\n") != std::string::npos &&
           Read(path).find("hdr_vplus_highlights=100\n") != std::string::npos &&
           Read(path).find("hdr_hue_correction=100\n") != std::string::npos);
    for (const char* earlier : {"0", "2", "3", "6"}) {
        { std::ofstream file(path); file << "hdr=1\nhdr_mode=psychov30\nhdr_tonemapper=" << earlier
                                         << "\nhdr_gamut=bt709\nhdr_lut_bridge=renodx\n"
                                            "hdr_compression=0\nhdr_gamut_compression=0.5\n"; }
        BbSettings::Load();
        assert(s.hdr_tonemapper == BbSettings::HdrToneMapperVanillaPlus);
    }
    // PsychoV's Vanilla+ Highlights and Hue Correction: 0 by default, kept per preset, saved and
    // read back, clamped to 0..100; a Hue Correction below 0 (a test build's "not set") is ignored.
    BbSettings::ResetHdr();
    assert(s.hdr_hue_correction == 0.0f && s.hdr_vplus_highlights == 0.0f);
    s.hdr_tonemapper = BbSettings::HdrToneMapperPsychoV;
    s.hdr_hue_correction = 40.0f;
    s.hdr_vplus_highlights = 65.0f;
    assert(BbSettings::HueCorrectionPercent() == 40.0f &&
           BbSettings::VanillaPlusHighlightsPercent() == 65.0f);
    BbSettings::Save();
    assert(Read(path).find("hdr_hue_correction=40\n") != std::string::npos &&
           Read(path).find("hdr_vplus_highlights=65\n") != std::string::npos);
    BbSettings::Load();
    assert(s.hdr_hue_correction == 40.0f && s.hdr_vplus_highlights == 65.0f);
    BbSettings::SelectHdrPreset(2);
    assert(s.hdr_hue_correction == 0.0f && s.hdr_vplus_highlights == 0.0f);
    BbSettings::SelectHdrPreset(1);
    assert(s.hdr_hue_correction == 40.0f && s.hdr_vplus_highlights == 65.0f);
    for (const char* text : {"-5", "nan"}) {
        { std::ofstream file(path); file << "hdr=1\nhdr_mode=nativeplus\nhdr_hue_correction="
                                         << text << "\nhdr_vplus_highlights=" << text << "\n"; }
        s.hdr_hue_correction = 30.0f;
        BbSettings::Load();
        assert(s.hdr_hue_correction == 30.0f && s.hdr_vplus_highlights == 0.0f);
    }
    { std::ofstream file(path); file << "hdr=1\nhdr_mode=nativeplus\nhdr_hue_correction=250\n"
                                        "hdr_vplus_highlights=250\n"; }
    BbSettings::Load();
    assert(s.hdr_hue_correction == 100.0f && s.hdr_vplus_highlights == 100.0f);
    BbSettings::ResetHdr();
    assert(s.hdr_hue_correction == 0.0f && s.hdr_vplus_highlights == 0.0f);
   // UI Brightness in nits (203 by default, 48..500); the earlier ratio converted with the
    // paper white written before it, and not written back.
    assert(s.hdr_ui_nits == 203.0f);
    { std::ofstream file(path); file << "hdr=1\nhdr_mode=psychov30\nhdr_paper_white=180\n"
                                        "hdr_ui_brightness=1.25\n"; }
    BbSettings::Load();
    assert(s.hdr_ui_nits == 225.0f);
    BbSettings::Save();
    assert(Read(path).find("hdr_ui_nits=225\n") != std::string::npos);
    assert(Read(path).find("hdr_ui_brightness") == std::string::npos);
    { std::ofstream file(path); file << "hdr=1\nhdr_mode=psychov30\nhdr_ui_nits=9999\n"; }
    BbSettings::Load();
    assert(s.hdr_ui_nits == 500.0f);
    s.hdr_ui_nits = 150.0f;
    BbSettings::SelectHdrPreset(2);
    assert(s.hdr_ui_nits == 203.0f);
    BbSettings::SelectHdrPreset(1);
    assert(s.hdr_ui_nits == 150.0f);
    // 0.7.8 (CL-420d9f): the Chalice glyph pick list: this player's own, ON by default (settings_rev 4), ini key + variable
    assert(bb_test_setenv("BB_PARTY_GLYPH_LIST", "") == 0);
    BbSettings::Load();
    assert(s.party_glyph_list);
    s.party_glyph_list = false;
    BbSettings::Save();
    assert(Read(path).find("party_glyph_list=0\n") != std::string::npos);
    BbSettings::Load();
    assert(!s.party_glyph_list);
    assert(bb_test_setenv("BB_PARTY_GLYPH_LIST", "1") == 0);
    BbSettings::Load();
    assert(s.party_glyph_list);
    assert(bb_test_setenv("BB_PARTY_GLYPH_LIST", "") == 0);
    s.party_glyph_list = true;
    // 0.7.9 (CL-13f7d1): the Ritual Altar as a guest: this player's own, ON by default (settings_rev 4), ini key + variable
    assert(bb_test_setenv("BB_PARTY_GUEST_ALTAR", "") == 0);
    BbSettings::Load();
    assert(s.party_guest_altar);
    s.party_guest_altar = false;
    BbSettings::Save();
    assert(Read(path).find("party_guest_altar=0\n") != std::string::npos);
    BbSettings::Load();
    assert(!s.party_guest_altar);
    assert(bb_test_setenv("BB_PARTY_GUEST_ALTAR", "1") == 0);
    BbSettings::Load();
    assert(s.party_guest_altar);
    assert(bb_test_setenv("BB_PARTY_GUEST_ALTAR", "") == 0);
    s.party_guest_altar = true;
    // NW-a01f393: the members' gestures and chalices: this player's own, ON by default, ini key + variable
    assert(bb_test_setenv("BB_PARTY_MEMBER_GIFTS", "") == 0);
    BbSettings::Load();
    assert(s.party_member_gifts);
    s.party_member_gifts = false;
    BbSettings::Save();
    assert(Read(path).find("party_member_gifts=0\n") != std::string::npos);
    BbSettings::Load();
    assert(!s.party_member_gifts);
    assert(bb_test_setenv("BB_PARTY_MEMBER_GIFTS", "1") == 0);
    BbSettings::Load();
    assert(s.party_member_gifts);
    assert(bb_test_setenv("BB_PARTY_MEMBER_GIFTS", "") == 0);
    s.party_member_gifts = true;
    // visy 0.8.1 (glyphdb081): Noxde's community glyph list: ON by default (Nightwatch 0.3.1), ini key + variable
    assert(bb_test_setenv("BB_CHALICE_GLYPHDB", "") == 0);
    BbSettings::Load();
    assert(s.chalice_glyphdb);
    s.chalice_glyphdb = false;
    BbSettings::Save();
    assert(Read(path).find("chalice_glyphdb=0\n") != std::string::npos);
    BbSettings::Load();
    assert(!s.chalice_glyphdb);
    assert(bb_test_setenv("BB_CHALICE_GLYPHDB", "1") == 0);
    BbSettings::Load();
    assert(s.chalice_glyphdb);
    assert(bb_test_setenv("BB_CHALICE_GLYPHDB", "") == 0);
    s.chalice_glyphdb = true;
    // 0.8.3 (absol083): Absolution: OFF by default, ini key + variable
    assert(bb_test_setenv("BB_ABSOLUTION", "") == 0);
    BbSettings::Load();
    assert(!s.absolution);
    s.absolution = true;
    BbSettings::Save();
    assert(Read(path).find("absolution=1\n") != std::string::npos);
    BbSettings::Load();
    assert(s.absolution);
    assert(bb_test_setenv("BB_ABSOLUTION", "0") == 0);
    BbSettings::Load();
    assert(!s.absolution);
    assert(bb_test_setenv("BB_ABSOLUTION", "") == 0);
    s.absolution = false;
    // Smooth menus: off by default, saved and read back, BB_SMOOTH_MENUS over the file
    assert(!s.smooth_menus);
    s.smooth_menus = true;
    BbSettings::Save();
    assert(Read(path).find("smooth_menus=1\n") != std::string::npos);
    s.smooth_menus = false;
    BbSettings::Load();
    assert(s.smooth_menus);
    s.smooth_menus = false;
    BbSettings::Save();
    // visy 0.8.1 loading speed-ups: fast_fades and load_workers ON by default, saved and read back
    assert(s.fast_fades && s.load_workers);
    s.fast_fades = false;
    s.load_workers = false;
    BbSettings::Save();
    assert(Read(path).find("fast_fades=0\n") != std::string::npos && Read(path).find("load_workers=0\n") != std::string::npos);
    BbSettings::Load();
    assert(!s.fast_fades && !s.load_workers);
    s.fast_fades = true;
    s.load_workers = true;
    BbSettings::Save();
    // 0.7.9: Max invaders (the host's, 1 or 2, clamped) and Give weapons and armor (own, ON by default since settings_rev 4)
    assert(s.party_max_invaders == 1 && s.party_give_gear);
    s.party_max_invaders = 2;
    s.party_give_gear = false;
    BbSettings::Save();
    assert(Read(path).find("party_max_invaders=2\n") != std::string::npos &&
           Read(path).find("party_give_gear=0\n") != std::string::npos);
    { std::ofstream file(path); file << "settings_rev=7\nparty_max_invaders=9\n"; }
    BbSettings::Load();
    assert(s.party_max_invaders == 2 && !s.party_give_gear);  // 9 clamped; a key the file does not name keeps its value
    s.party_give_gear = true;
    s.party_max_invaders = 1;
    // settings_rev 4 (0.3.0): a file from before it gets the new party defaults once (its saved 0s, and the phantom
    // health cut's 1, were the old defaults); a file at rev 4 keeps what the player chose afterwards.
    {
        const char* keys[] = {"party_guest_gather", "party_layer_travel", "party_chat", "party_give_items", "party_give_gear",
                              "party_look_sync", "party_map_marks", "party_glyph_list", "party_guest_altar"};
        std::string old = "settings_rev=3\nparty_phantom_hp=1\nll_pacing=1\n";
        for (const char* key : keys) old += std::string(key) + "=0\n";
        { std::ofstream file(path); file << old; }
        BbSettings::Load();
        assert(s.settings_rev == BbSettings::kSettingsRev && !s.party_phantom_hp && s.party_chat && s.party_give_items &&
               s.party_give_gear && s.party_look_sync && s.party_map_marks && s.party_glyph_list && s.party_guest_altar &&
               s.party_guest_gather && s.party_layer_travel && !s.ll_pacing);
        const std::string text = Read(path);
        assert(text.find("settings_rev=7\n") != std::string::npos && text.find("ll_pacing=0\n") != std::string::npos &&
               text.find("party_phantom_hp=0\n") != std::string::npos);
        for (const char* key : keys) assert(text.find(std::string(key) + "=1\n") != std::string::npos);
        { std::ofstream file(path); file << "settings_rev=7\nparty_chat=0\nparty_phantom_hp=1\nll_pacing=1\n"; }
        BbSettings::Load();
        assert(!s.party_chat && s.party_phantom_hp && s.ll_pacing && Read(path).find("party_chat=0\n") != std::string::npos);
        s.party_chat = true;
        s.party_phantom_hp = false;
        s.ll_pacing = false;
    }
    // settings_rev 6 (visy 0.8.2): Hold the screen until smooth is on by default; an older file's 0 goes to 1 once,
    // a rev 6 file's 0 stays.
    {
        { std::ofstream file(path); file << "settings_rev=5\nparty_settled_drop=0\n"; }
        BbSettings::Load();
        assert(s.party_settled_drop && s.settings_rev == BbSettings::kSettingsRev);
        assert(Read(path).find("party_settled_drop=1\n") != std::string::npos);
        { std::ofstream file(path); file << "settings_rev=7\nparty_settled_drop=0\n"; }
        BbSettings::Load();
        assert(!s.party_settled_drop);
        s.party_settled_drop = true;
    }
    // settings_rev 7 (0.3.4 beta 4): Rebirth at the Doll off by default and off once for everyone; a rev 7 file's 1 stays.
    {
        assert(!BbSettings::Values{}.rebirth);
        assert(!BbSettings::Values{}.manual_ng_plus);  // off by default (0.3.4)
        { std::ofstream file(path); file << "settings_rev=6\nrebirth=1\n"; }
        BbSettings::Load();
        assert(!s.rebirth && s.settings_rev == BbSettings::kSettingsRev);
        assert(Read(path).find("rebirth=0\n") != std::string::npos);
        { std::ofstream file(path); file << "settings_rev=7\nrebirth=1\n"; }
        BbSettings::Load();
        assert(s.rebirth);
        s.rebirth = false;
    }
    {
        // Optional lighting rows: fixed indices, and a row whose pass is not in the build is never
        // on, never read and never written (an existing bbport.ini stays as it was).
        using namespace BbSettings;
        static_assert(std::string_view(Effects[EffectSsr].key) == "effect_ssr");
        static_assert(std::string_view(Effects[EffectGtao].key) == "effect_gtao");
        static_assert(std::string_view(Effects[EffectContactShadows].key) == "effect_contact_shadows");
        static_assert(std::string_view(Effects[EffectRayTracing].key) == "effect_ray_tracing");
        static_assert(EffectFirstLighting == EffectGtao);
        for (int e = 0; e < EffectFirstLighting; ++e) {
            assert(EffectAvailable(e));
            // The game's own effects are patched in at start: any change restarts, as before.
            assert(EffectChangeNeedsRestart(e, true, false) && EffectChangeNeedsRestart(e, false, true));
            assert(!EffectChangeNeedsRestart(e, true, true) && !EffectChangeNeedsRestart(e, false, false));
        }
        assert(EffectChangeNeedsRestart(EffectGtao, true, false));
        assert(!EffectChangeNeedsRestart(EffectContactShadows, true, false));
        assert(!EffectChangeNeedsRestart(EffectPointShadows, false, true));
        assert(EffectChangeNeedsRestart(EffectRayTracing, true, false));
        assert(!EffectChangeNeedsRestart(EffectRayTracing, false, true));
        auto& d = Get();
        std::string all;
        for (int e = EffectFirstLighting; e < EffectCount; ++e) {
            assert(!Effects[e].default_on);
            all += std::string(Effects[e].key) + "=1\n";
        }
        { std::ofstream file(path); file << all; }
        Load();
        bool on[EffectCount]{};
        for (int e = 0; e < EffectCount; ++e) {
            on[e] = d.effects[e];
            assert(e < EffectFirstLighting || EffectAvailable(e) || !on[e]);
        }
        bool expected = false;
        for (int e = EffectFirstLighting; e < EffectCount; ++e) {
            expected |= EffectAvailable(e) && e != EffectPomCavity && e != EffectModernSsr;
        }
        assert(Vulkan::LightingRules::AnyWanted(on) == expected);
        static_assert(std::string_view(Effects[EffectPomCavity].key) == "effect_pom_cavity");
        assert(EffectAvailable(EffectPomCavity) && on[EffectPomCavity]); // a row that is in the build reads its key
        assert(EffectAvailable(EffectRayTracing) && on[EffectRayTracing]); // ray traced lighting too
        assert(!Effects[EffectRayTracing].default_on && EffectIsLive(EffectRayTracing));
        assert(!d.ray_tracing_unavailable); // only the renderer sets it
        assert(!Effects[EffectPomCavity].default_on);
        assert(EffectChangeNeedsRestart(EffectPomCavity, true, false) &&
               EffectChangeNeedsRestart(EffectPomCavity, false, true)); // built into shaders at start
        {
            bool only_pom[EffectCount]{};
            only_pom[EffectPomCavity] = true;
            assert(!Vulkan::LightingRules::AnyWanted(only_pom)); // alone it starts no lighting hook
        }
        bool none[EffectCount]{};
        for (int e = 0; e < EffectFirstLighting; ++e) {
            none[e] = true; // the game's own effects never start the lighting hooks
        }
        assert(!Vulkan::LightingRules::AnyWanted(none));
        { std::ofstream file(path); file << "show_fps=0\n"; }
        Load();
        Save();
        const std::string saved = Read(path);
        for (int e = EffectFirstLighting; e < EffectCount; ++e) {
            const bool written = saved.find(std::string(Effects[e].key) + "=") != std::string::npos;
            assert(written == EffectAvailable(e));
        }
        assert(saved.find("effect_ssr=") != std::string::npos);
    }
    {
        // Indirect lighting: effect_gi is a live lighting row, graphics_gi_strength is 0-12 and 6 by
        // default; an unreadable value is the default, an out-of-range one is clamped.
        using namespace BbSettings;
        auto& d = Get();
        static_assert(std::string_view(Effects[EffectGi].key) == "effect_gi");
        assert(EffectAvailable(EffectGi) && EffectIsLive(EffectGi));
        assert(!EffectChangeNeedsRestart(EffectGi, true, false) && !EffectChangeNeedsRestart(EffectGi, false, true));
        { std::ofstream file(path); file << "show_fps=0\n"; }
        Load();
        assert(d.graphics_gi_strength == 6.0f && !d.effects[EffectGi]);
        { std::ofstream file(path); file << "graphics_gi_strength=99\n"; }
        Load();
        assert(d.graphics_gi_strength == 12.0f);
        { std::ofstream file(path); file << "graphics_gi_strength=-3\n"; }
        Load();
        assert(d.graphics_gi_strength == 0.0f);
        { std::ofstream file(path); file << "graphics_gi_strength=nan\n"; }
        Load();
        assert(d.graphics_gi_strength == 6.0f);
        { std::ofstream file(path); file << "graphics_gi_strength=7.5\neffect_gi=1\n"; }
        Load();
        assert(d.graphics_gi_strength == 7.5f && d.effects[EffectGi] && d.startup_effects[EffectGi]);
        Save();
        const std::string saved = Read(path);
        assert(saved.find("graphics_gi_strength=7.50\n") != std::string::npos);
        assert(saved.find("effect_gi=1\n") != std::string::npos);
        d.graphics_gi_strength = 6.0f;
        d.effects[EffectGi] = false;
        Load();
        assert(d.graphics_gi_strength == 7.5f && d.effects[EffectGi]);
    }
    {
        // Volumetric sunlight and lamp fog (upstream 0.9.43): rows 16 and 17 are in the build; the
        // strengths read clamped to 0-3 (1 when unreadable), the falloff 0 or 1 (classic otherwise),
        // the glow size clamped to 0.03-0.20 (0.08 when unreadable).
        using namespace BbSettings;
        static_assert(EffectAvailable(EffectVolumetricLight) && EffectAvailable(EffectPointFog));
        static_assert(std::string_view(Effects[EffectVolumetricLight].key) == "effect_volumetric_light");
        static_assert(std::string_view(Effects[EffectPointFog].key) == "effect_point_fog");
        static_assert(PointFogGlowSize(0.5f) == PointFogGlowSizeMax && PointFogGlowSize(0.0f) == PointFogGlowSizeMin);
        static_assert(PointFogGlowSize(0.15f) == 0.15f);
        auto& d = Get();
        assert(d.graphics_volumetric_intensity == 0.2f && d.graphics_point_fog_intensity == 0.2f);
        assert(d.graphics_point_fog_falloff == PointFogFalloffClassic);
        assert(d.graphics_point_fog_glow_size == PointFogGlowSizeDefault);
        { std::ofstream file(path); file << "graphics_volumetric_intensity=7\ngraphics_point_fog_intensity=-1\n"
                                            "graphics_point_fog_falloff=1\ngraphics_point_fog_glow_size=0.15\n"
                                            "effect_volumetric_light=1\neffect_point_fog=1\n"; }
        Load();
        assert(d.graphics_volumetric_intensity == 3.0f && d.graphics_point_fog_intensity == 0.0f);
        assert(d.graphics_point_fog_falloff == PointFogFalloffInverseSquare);
        assert(d.graphics_point_fog_glow_size == 0.15f);
        assert(d.effects[EffectVolumetricLight] && d.effects[EffectPointFog]);
        Save();
        const std::string saved = Read(path);
        for (const char* line : {"graphics_volumetric_intensity=3.00", "graphics_point_fog_intensity=0.00",
                                 "graphics_point_fog_falloff=1", "graphics_point_fog_glow_size=0.150",
                                 "effect_volumetric_light=1", "effect_point_fog=1"}) {
            assert(saved.find(line) != std::string::npos);
        }
        { std::ofstream file(path); file << "graphics_volumetric_intensity=x\ngraphics_point_fog_intensity=nan\n"
                                            "graphics_point_fog_falloff=2\ngraphics_point_fog_glow_size=nan\n"; }
        Load();
        assert(d.graphics_volumetric_intensity == 0.0f); // atof("x") is 0, a readable 0
        assert(d.graphics_point_fog_intensity == 0.2f);
        assert(d.graphics_point_fog_falloff == PointFogFalloffClassic);
        assert(d.graphics_point_fog_glow_size == PointFogGlowSizeDefault);
    }
    {
        // Improved reflections (upstream v0.9.43): its row is in and needs a restart either way; its
        // strength is 0-3 and 1 by default, an unreadable value is the default, an out-of-range one is
        // clamped.
        using namespace BbSettings;
        auto& d = Get();
        static_assert(std::string_view(Effects[EffectModernSsr].key) == "effect_modern_ssr");
        static_assert(EffectAvailable(EffectModernSsr) && !EffectIsLive(EffectModernSsr));
        assert(EffectChangeNeedsRestart(EffectModernSsr, true, false));
        assert(EffectChangeNeedsRestart(EffectModernSsr, false, true));
        bool only_ssr[EffectCount]{};
        only_ssr[EffectModernSsr] = true; // its hooks follow its SSR replacement, not the row
        assert(!Vulkan::LightingRules::AnyWanted(only_ssr));
        { std::ofstream file(path); file << "show_fps=0\n"; }
        Load();
        assert(d.graphics_ssr_intensity == 1.0f && !d.effects[EffectModernSsr]);
        { std::ofstream file(path); file << "graphics_ssr_intensity=7\n"; }
        Load();
        assert(d.graphics_ssr_intensity == 3.0f);
        { std::ofstream file(path); file << "graphics_ssr_intensity=-1\n"; }
        Load();
        assert(d.graphics_ssr_intensity == 0.0f);
        { std::ofstream file(path); file << "graphics_ssr_intensity=nan\n"; }
        Load();
        assert(d.graphics_ssr_intensity == 1.0f);
        { std::ofstream file(path); file << "graphics_ssr_intensity=2.5\neffect_modern_ssr=1\n"; }
        Load();
        assert(d.graphics_ssr_intensity == 2.5f && d.effects[EffectModernSsr] &&
               d.startup_effects[EffectModernSsr]);
        Save();
        const std::string saved = Read(path);
        assert(saved.find("graphics_ssr_intensity=2.50\n") != std::string::npos);
        assert(saved.find("effect_modern_ssr=1\n") != std::string::npos);
        d.graphics_ssr_intensity = 1.0f;
        d.effects[EffectModernSsr] = false;
        Load();
        assert(d.graphics_ssr_intensity == 2.5f && d.effects[EffectModernSsr]);
    }
    {
        static BbInputConfig::Items live{{"bind.roll", "Space"}, {"bind.interact", "E"}};
        BbInputConfig::RegisterBindings([](BbInputConfig::Items& out) { out = live; });
        BbSettings::Get().pc_controls = true;
        { std::ofstream file(path); file << "pc_controls=0\nbind.roll=Q\nbind.interact=E\n"; }
        BbSettings::Save();
        assert(Read(path).find("pc_controls=0\n") != std::string::npos);
        assert(Read(path).find("bind.roll=Q\n") != std::string::npos);
        live[1].second = "F";
        BbSettings::Save();
        assert(Read(path).find("bind.roll=Q\nbind.interact=F\n") != std::string::npos);
        { std::ofstream file(path); file << "bind.interact=R\n"; }
        BbSettings::Save();
        assert(Read(path).find("bind.interact=R\n") != std::string::npos);
        assert(Read(path).find("bind.roll=") == std::string::npos);
        live[1].second = "E";
        BbSettings::Save();
        assert(Read(path).find("bind.interact=E\n") != std::string::npos);
        BbInputConfig::RegisterBindings(nullptr);
    }
    {   // Only the launcher edits these; a save by the running game keeps its choice.
        BbSettings::Save();
        { std::ofstream file(path); file << "menu_key=F1\nitem_keys_use=1\n"; }
        BbSettings::Get().item_keys_use = false;
        BbSettings::Save();
        assert(Read(path).find("menu_key=F1\n") != std::string::npos);
        assert(Read(path).find("item_keys_use=1\n") != std::string::npos);
    }
#ifdef _WIN32
    {   // The launcher has the file open for a moment: the save waits for it instead of getting lost.
        { std::ofstream file(path); file << "camera_controls=0\n"; }
        BbSettings::Get().camera_controls = true;
        std::atomic<bool> open{false};
        std::thread reader([&] {
            std::ifstream file(path);
            open = true;
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
        });
        while (!open) std::this_thread::yield();
        BbSettings::Save();
        reader.join();
        assert(Read(path).find("camera_controls=1\n") != std::string::npos);
    }
#endif
    {   // Small particles: -1 (the default) is on under TAA and FSR 4 only; 0 and 1 hold under every upscaler.
        using namespace BbSettings;
        auto& d = Get();
        const int kept = d.upscaler;
        assert(Values{}.particle_mask == -1);
        const auto on = [&](int mask, int upscaler) {
            d.particle_mask = mask;
            d.upscaler = upscaler;
            return d.ParticleMaskOn();
        };
        for (const int u : {UpscalerTaa, UpscalerFsr4, UpscalerFsr411, UpscalerFsr}) assert(on(-1, u) && !on(0, u));
        for (const int u : {UpscalerOff, UpscalerFsr3, UpscalerDlss}) assert(!on(-1, u) && on(1, u));
        for (const char* line : {"particle_mask=-1\n", "particle_mask=0\n", "particle_mask=1\n"}) {
            { std::ofstream file(path); file << line; }
            Load();
            Save();
            assert(Read(path).find(line) != std::string::npos);
        }
        d.particle_mask = -1;
        d.upscaler = kept;
    }
    std::filesystem::remove(temporary);
    std::puts("PASS: settings save keeps other keys, menu position");
}
