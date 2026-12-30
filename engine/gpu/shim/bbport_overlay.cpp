// SPDX-License-Identifier: GPL-2.0-or-later
#include "party/party_chat.h"
#include "bbport_overlay.h"
#include "seamless_overlay.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <ctime>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>

#include <SDL3/SDL.h>
#include "bbport_menu_i18n.h"
#include "bbport_settings.h"
#include "hdr_live_rules.h"
#include "input/bindings.h"
#include "input/menu_key.h"
#include "bbport_usage.h"
#include "engine/cheats.h"
#include "engine/graphics.h"
#include "engine/texture_quality_rules.h"
#include "engine/live_clock.h"
#include "engine/clock_line.h"
#include "engine/fps_box.h"
#include "engine/vram_line.h"
#include "engine/loading.h"
#include "imgui.h"
#include "imgui_impl_vulkan.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_optiscaler.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "map/map_page.h"
#include "party/game_state.h"

#ifdef _WIN32
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
alignas(16) static const unsigned char bb_font_ttf[] = {
#embed BB_FONT_PATH
};
#pragma GCC diagnostic pop
static const unsigned char* const bb_font_ttf_end = bb_font_ttf + sizeof(bb_font_ttf);
#else
asm(".section .rodata\n"
    ".balign 16\n"
    ".hidden bb_font_ttf\n"
    ".global bb_font_ttf\n"
    "bb_font_ttf:\n"
    ".incbin \"" BB_FONT_PATH "\"\n"
    ".hidden bb_font_ttf_end\n"
    ".global bb_font_ttf_end\n"
    "bb_font_ttf_end:\n"
    ".previous\n");
extern "C" const unsigned char bb_font_ttf[];
extern "C" const unsigned char bb_font_ttf_end[];
#endif

#ifdef _WIN32
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
alignas(16) static const unsigned char bb_font_cjk[] = {
#embed BB_CJK_FONT_PATH
};
#pragma GCC diagnostic pop
static const unsigned char* const bb_font_cjk_end = bb_font_cjk + sizeof(bb_font_cjk);
#else
asm(".section .rodata\n"
    ".balign 16\n"
    ".hidden bb_font_cjk\n"
    ".global bb_font_cjk\n"
    "bb_font_cjk:\n"
    ".incbin \"" BB_CJK_FONT_PATH "\"\n"
    ".hidden bb_font_cjk_end\n"
    ".global bb_font_cjk_end\n"
    "bb_font_cjk_end:\n"
    ".previous\n");
extern "C" const unsigned char bb_font_cjk[];
extern "C" const unsigned char bb_font_cjk_end[];
#endif

extern "C" void runtime_restart(void);
// The damaged game file that keeps its load from ending (runtime_file.c), or null; whether that is certain; and the
// names of the damaged picture files the game goes on without.
extern "C" const char* runtime_file_damaged(void);
extern "C" int runtime_file_damaged_certain(void);
extern "C" const char* runtime_file_skipped(unsigned i);

namespace Vulkan {
extern std::atomic<u64> g_bb_compile_ns_total;
extern std::atomic<u32> g_bb_compiles_total;
}

namespace BbOverlay {

namespace {

std::mutex imgui_mutex;
bool initialized = false;
std::atomic<bool> menu_open{false};
// The menu key (bbport.ini menu_key; Insert when empty, unknown or refused: input/menu_key.h).
struct MenuKeyNow {
    bool fresh = false;
    std::uint32_t saved_serial = 0;
    std::uint64_t binds_serial = 0;
    BbMenuKey::Resolved resolved;
    std::string shown;
};
MenuKeyNow menu_key_now;

const MenuKeyNow& CurrentMenuKey() {
    const std::uint32_t saved = BbSettings::MenuKeySerial();
    const std::uint64_t binds = host_bindings_serial();
    MenuKeyNow& now = menu_key_now;
    if (now.fresh && now.saved_serial == saved && now.binds_serial == binds) return now;
    now.fresh = true;
    now.saved_serial = saved;
    now.binds_serial = binds;
    now.resolved = BbMenuKey::Resolve(BbSettings::MenuKeyName(), 0);
    now.shown = BbMenuKey::NameOf(now.resolved.scancode);
    if (now.shown.empty()) now.shown = BbMenuKey::kDefaultName;
    return now;
}

/// A text that names Insert, with the key the player picked instead.
std::string WithMenuKey(const char* text) {
    std::string out = text;
    const MenuKeyNow& key = CurrentMenuKey();
    if (key.resolved.scancode == BbMenuKey::kInsert) return out;
    const std::string_view insert = BbMenuKey::kDefaultName;
    if (const std::size_t at = out.find(insert); at != std::string::npos) out.replace(at, insert.size(), key.shown);
    return out;
}

// The map view (ToggleMap): the map over the game, apart from the settings menu. Opened and closed
// only through SetMapOpen: an opened one recentres in its first frame (map_opened).
std::atomic<bool> map_open{false}, map_opened{false};
void SetMapOpen(bool open) {
    if (open && !map_open) map_opened = true;
    map_open = open;
}
bool l3_down = false, r3_down = false;
bool dirty = false;
float base_scale = 1.0f;

std::mutex prompt_mutex;
std::atomic<bool> prompt_active{false};
std::string prompt_title, prompt_text;
std::vector<std::string> prompt_choices;
int prompt_selected = -1;
std::vector<std::string> prompt_tabs;
int prompt_tab = 0;

std::chrono::steady_clock::time_point last_present{};
float frame_ms_avg = 0.0f;

float PixelDensity(SDL_WindowID id);

void SetOpen(bool value) {
    if (value) {
        SetMapOpen(false);  // the menu replaces the map view
    }
    if (menu_open.exchange(value) == value) {
        return;
    }
    if (value) {
        if (SDL_Window* window = SDL_GetMouseFocus()) {
            float x = 0.0f, y = 0.0f;
            SDL_GetMouseState(&x, &y);
            const float density = PixelDensity(SDL_GetWindowID(window));
            ImGui::GetIO().AddMousePosEvent(x * density, y * density);
        }
    }
    if (!value && dirty) {
        dirty = false;
        BbSettings::Save();
    }
}

ImGuiKey KeyFromSdl(SDL_Keycode key) {
    if (key >= SDLK_A && key <= SDLK_Z) {
        return ImGuiKey(ImGuiKey_A + int(key - SDLK_A));
    }
    switch (key) {
    case SDLK_TAB: return ImGuiKey_Tab;
    case SDLK_LEFT: return ImGuiKey_LeftArrow;
    case SDLK_RIGHT: return ImGuiKey_RightArrow;
    case SDLK_UP: return ImGuiKey_UpArrow;
    case SDLK_DOWN: return ImGuiKey_DownArrow;
    case SDLK_PAGEUP: return ImGuiKey_PageUp;
    case SDLK_PAGEDOWN: return ImGuiKey_PageDown;
    case SDLK_HOME: return ImGuiKey_Home;
    case SDLK_END: return ImGuiKey_End;
    case SDLK_DELETE: return ImGuiKey_Delete;
    case SDLK_BACKSPACE: return ImGuiKey_Backspace;
    case SDLK_SPACE: return ImGuiKey_Space;
    case SDLK_RETURN: return ImGuiKey_Enter;
    case SDLK_KP_ENTER: return ImGuiKey_KeypadEnter;
    case SDLK_ESCAPE: return ImGuiKey_Escape;
    case SDLK_MINUS: return ImGuiKey_Minus;
    case SDLK_EQUALS: return ImGuiKey_Equal;
    case SDLK_PLUS: return ImGuiKey_Equal;  // the + key of German and other layouts
    case SDLK_KP_MINUS: return ImGuiKey_KeypadSubtract;
    case SDLK_KP_PLUS: return ImGuiKey_KeypadAdd;
    case SDLK_LCTRL: return ImGuiKey_LeftCtrl;
    case SDLK_RCTRL: return ImGuiKey_RightCtrl;
    case SDLK_LSHIFT: return ImGuiKey_LeftShift;
    case SDLK_RSHIFT: return ImGuiKey_RightShift;
    case SDLK_LALT: return ImGuiKey_LeftAlt;
    case SDLK_RALT: return ImGuiKey_RightAlt;
    default: return ImGuiKey_None;
    }
}

ImGuiKey KeyFromGamepad(u8 button) {
    switch (button) {
    case SDL_GAMEPAD_BUTTON_SOUTH: return ImGuiKey_GamepadFaceDown;
    case SDL_GAMEPAD_BUTTON_EAST: return ImGuiKey_GamepadFaceRight;
    case SDL_GAMEPAD_BUTTON_WEST: return ImGuiKey_GamepadFaceLeft;
    case SDL_GAMEPAD_BUTTON_NORTH: return ImGuiKey_GamepadFaceUp;
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return ImGuiKey_GamepadDpadUp;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return ImGuiKey_GamepadDpadDown;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return ImGuiKey_GamepadDpadLeft;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return ImGuiKey_GamepadDpadRight;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return ImGuiKey_GamepadL1;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return ImGuiKey_GamepadR1;
    case SDL_GAMEPAD_BUTTON_START: return ImGuiKey_GamepadStart;
    case SDL_GAMEPAD_BUTTON_BACK: return ImGuiKey_GamepadBack;
    default: return ImGuiKey_None;
    }
}

float PixelDensity(SDL_WindowID id) {
    SDL_Window* window = SDL_GetWindowFromID(id);
    const float density = window ? SDL_GetWindowPixelDensity(window) : 1.0f;
    return density > 0.0f ? density : 1.0f;
}

template <typename T>
void Store(std::atomic<T>& target, T value, bool changed) {
    if (changed) {
        target = value;
        dirty = true;
    }
}

void Checkbox(const char* label, std::atomic<bool>& value) {
    bool v = value;
    const bool changed = ImGui::Checkbox(label, &v);
    Store(value, v, changed);
}

bool Slider(const char* label, std::atomic<float>& value, float lo, float hi,
            const char* format = "%.2f", ImGuiSliderFlags flags = ImGuiSliderFlags_None) {
    float v = value;
    const bool changed = ImGui::SliderFloat(label, &v, lo, hi, format, flags);
    Store(value, v, changed);
    return changed;
}

int custom_vials = 20, custom_bullets = 20;

void Cheat(const char* label, std::atomic<int>& value, BbEngine::Cheats::Which which, int& custom) {
    ImGui::PushID(label);
    const char* modes[] = {BbSettings::MenuText("Off", "Выкл."),
                           BbSettings::MenuText("Infinite", "Бесконечно"),
                           BbSettings::MenuText("Custom", "Своё количество")};
    const int current = value;
    int mode = current == BbSettings::CheatOff ? 0 : current == BbSettings::CheatInfinite ? 1 : 2;
    if (current > 0) {
        custom = current;
    }
    if (ImGui::Combo(label, &mode, modes, 3)) {
        Store(value, mode == 0 ? BbSettings::CheatOff : mode == 1 ? BbSettings::CheatInfinite : custom, true);
    }
    if (mode == 2) {
        int amount = std::clamp(custom, 1, BbSettings::CheatMaxAmount);
        const bool changed = ImGui::SliderInt(BbSettings::MenuText("Amount", "Количество"), &amount, 1,
                                              BbSettings::CheatMaxAmount, "%d", ImGuiSliderFlags_AlwaysClamp);
        if (changed) {
            custom = std::clamp(amount, 1, BbSettings::CheatMaxAmount);
            Store(value, custom, true);
        }
    }
    if (const char* why = BbEngine::Cheats::Unavailable(which)) {
        ImGui::TextDisabled("%s: %s", BbSettings::MenuText("Unavailable", "Недоступно"), BbSettings::MenuText(why));
    }
    ImGui::PopID();
}

ImVec2 last_hint{-1.0f, -1.0f};

void Hint(const char* text) {
    const ImVec2 setting_at = ImGui::GetItemRectMin();
    const bool setting = (setting_at.x != last_hint.x || setting_at.y != last_hint.y) &&
                         ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip);
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    last_hint = ImGui::GetItemRectMin();
    if (ImGui::BeginItemTooltip() || (setting && ImGui::BeginTooltip())) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

void CheatUnavailable(BbEngine::Cheats::Which which) {
    if (const char* why = BbEngine::Cheats::Unavailable(which)) {
        ImGui::TextDisabled("%s: %s", BbSettings::MenuText("Unavailable", "Недоступно"), BbSettings::MenuText(why));
    }
}

void CheatToggle(const char* label, std::atomic<bool>& value, BbEngine::Cheats::Which which, const char* hint) {
    ImGui::PushID(label);
    Checkbox(label, value);
    Hint(hint);
    CheatUnavailable(which);
    ImGui::PopID();
}

template <std::size_t N>
void CheatLevels(const char* label, std::atomic<int>& value, const int (&levels)[N], const char* const (&names)[N],
                 BbEngine::Cheats::Which which, const char* hint) {
    ImGui::PushID(label);
    const int current = value;
    int index = 0;
    for (std::size_t i = 0; i < N; ++i) {
        if (levels[i] == current) {
            index = int(i);
        }
    }
    if (ImGui::Combo(label, &index, names, int(N))) {
        Store(value, levels[index], true);
    }
    Hint(hint);
    CheatUnavailable(which);
    ImGui::PopID();
}

void CheatStats() {
    const bool off = BbEngine::Cheats::Unavailable(BbEngine::Cheats::Echoes) != nullptr;
    ImGui::BeginDisabled(off);
    ImGui::TextUnformatted(BbSettings::MenuText("Blood Echoes", "Отголоски крови"));
    for (int amount : {1000, 10000, 100000}) {
        char label[32];
        std::snprintf(label, sizeof(label), "+%d,%03d", amount / 1000, 0);
        ImGui::SameLine();
        if (ImGui::Button(label)) {
            BbEngine::Cheats::AddEchoes(amount);
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(BbSettings::MenuText("+1 Insight", "+1 озарение"))) {
        BbEngine::Cheats::AddInsight(1);
    }
    ImGui::EndDisabled();
    Hint(BbSettings::MenuText(
        "Added to the character in the world, up to the game's limits (999,999,999 Blood Echoes, 99 Insight). "
        "They are saved with your character: turning cheats off does not take them back.",
        "Добавляются персонажу в игре, до пределов игры (999 999 999 отголосков, 99 озарения). Они "
        "сохраняются вместе с персонажем: выключение читов их не отнимает."));
    CheatUnavailable(BbEngine::Cheats::Echoes);
}

char search_text[96] = "";
std::string search_query;
const char* tab_title = "";
const char* section_title = nullptr;
bool section_matches = false;
int shown_items = 0;

void AppendFolded(std::string& out, char32_t c) {
    if ((c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7) ||
        (c >= 0x391 && c <= 0x3AB && c != 0x3A2) || (c >= 0x410 && c <= 0x42F)) {
        c += 32;
    } else if (c >= 0x400 && c <= 0x40F) {
        c += 80;
    } else if (c == 0x130 || c == 0x131) {
        c = 'i';
    } else if ((c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177)) {
        c |= 1;
    } else if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) {
        c += c & 1;
    } else if (c == 0x178) {
        c = 0xFF;
    }
    if (c < 0x80) {
        out += char(c);
    } else if (c < 0x800) {
        out += char(0xC0 | (c >> 6));
        out += char(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        out += char(0xE0 | (c >> 12));
        out += char(0x80 | ((c >> 6) & 0x3F));
        out += char(0x80 | (c & 0x3F));
    } else {
        out += char(0xF0 | (c >> 18));
        out += char(0x80 | ((c >> 12) & 0x3F));
        out += char(0x80 | ((c >> 6) & 0x3F));
        out += char(0x80 | (c & 0x3F));
    }
}

std::string Fold(const char* text) {
    std::string out;
    const auto* p = reinterpret_cast<const unsigned char*>(text);
    while (*p && !(p[0] == '#' && p[1] == '#')) {
        char32_t c = *p++;
        int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        c &= extra == 3 ? 0x07 : extra == 2 ? 0x0F : extra == 1 ? 0x1F : 0x7F;
        for (; extra > 0 && (*p & 0xC0) == 0x80; --extra) {
            c = (c << 6) | (*p++ & 0x3F);
        }
        AppendFolded(out, c);
    }
    const auto first = out.find_first_not_of(' ');
    const auto last = out.find_last_not_of(' ');
    return first == std::string::npos ? std::string{} : out.substr(first, last - first + 1);
}

bool Holds(const char* text) {
    return text && Fold(text).find(search_query) != std::string::npos;
}

bool Matches(const char* english, const char* russian) {
    if (Holds(english) || (russian && Holds(russian))) {
        return true;
    }
    for (int l = 0; l < BbSettings::MenuLanguageCount; ++l) {
        const char* text = BbSettings::MenuTranslation(BbSettings::MenuLanguage(l), english);
        if (text != english && Holds(text)) {
            return true;
        }
    }
    return false;
}

bool Searching() {
    return !search_query.empty();
}

void Section(const char* english, const char* russian = nullptr) {
    section_title = russian ? BbSettings::MenuText(english, russian) : BbSettings::MenuText(english);
    section_matches = Searching() && Matches(english, russian);
}

bool WholeSection() {
    return !Searching() || section_matches;
}

bool Shown(const char* english, const char* russian = nullptr) {
    if (!WholeSection() && !Matches(english, russian)) {
        return false;
    }
    if (section_title) {
        if (Searching()) {
            const std::string title = std::string(tab_title) + "  >  " + section_title;
            ImGui::SeparatorText(title.c_str());
        } else {
            ImGui::SeparatorText(section_title);
        }
        section_title = nullptr;
    }
    ++shown_items;
    return true;
}

const char* Item(const char* english, const char* russian = nullptr) {
    if (!Shown(english, russian)) {
        return nullptr;
    }
    return russian ? BbSettings::MenuText(english, russian) : BbSettings::MenuText(english);
}

// RenoDX's reset button, after a setting's label: a small disc with a circular arrow, drawn (this
// menu has no icon font). Dimmed and inert while the value is the default. True when clicked.
bool ResetIcon(bool at_default) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const float size = ImGui::GetTextLineHeight();
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(ImVec2(pos.x, pos.y + style.FramePadding.y)); // on the label's line
    const bool pressed = ImGui::InvisibleButton("##reset", ImVec2(size, size));
    const bool hovered = ImGui::IsItemHovered() && !at_default;
    if (hovered) {
        ImGui::SetTooltip("%s", BbSettings::MenuText("Reset", "Сбросить"));
    }
    constexpr float pi = 3.14159265f;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float r = size * 0.5f;
    const ImVec2 c(pos.x + r, pos.y + style.FramePadding.y + r);
    draw->AddCircleFilled(c, r, ImGui::GetColorU32(ImGuiCol_Text,
                                                   at_default ? 0.3f : hovered ? 1.0f : 0.65f));
    // The arrow: an arc open on the right, its head at the top end pointing into the gap.
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const float ra = r * 0.52f, a0 = pi * 0.3f, a1 = pi * 1.72f;
    draw->PathArcTo(c, ra, a0, a1, 16);
    draw->PathStroke(ink, 0, r * 0.2f);
    const ImVec2 radial(std::cos(a1), std::sin(a1));
    const ImVec2 tangent(-radial.y, radial.x); // clockwise on screen
    const ImVec2 p(c.x + radial.x * ra, c.y + radial.y * ra);
    const float head = r * 0.36f;
    draw->AddTriangleFilled(ImVec2(p.x + tangent.x * head, p.y + tangent.y * head),
                            ImVec2(p.x + radial.x * head, p.y + radial.y * head),
                            ImVec2(p.x - radial.x * head, p.y - radial.y * head), ink);
    return pressed && !at_default;
}

// A slider with RenoDX's reset button after it, then its hint.
void SliderReset(const char* label, std::atomic<float>& value, float lo, float hi, float reset,
                 const char* format, const char* hint) {
    ImGui::PushID(label);
    float v = value;
    const bool changed = ImGui::SliderFloat(label, &v, lo, hi, format);
    Store(value, v, changed);
    ImGui::SameLine();
    if (ResetIcon(std::abs(value.load() - reset) < 1e-4f)) {
        Store(value, reset, true);
    }
    ImGui::PopID();
    if (hint) {
        Hint(hint);
    }
}

// A combo over `names` (`count` of them); `current` and the result are indices into it. With
// `reset` (an index), RenoDX's reset button after it.
int ComboIndex(const char* label, int current, const char* const* names, int count,
               int reset = -1) {
    int chosen = current;
    ImGui::PushID(label);
    if (ImGui::BeginCombo(label, names[std::clamp(current, 0, count - 1)])) {
        for (int i = 0; i < count; ++i) {
            if (ImGui::Selectable(names[i], i == current)) {
                chosen = i;
            }
        }
        ImGui::EndCombo();
    }
    if (reset >= 0) {
        ImGui::SameLine();
        if (ResetIcon(current == reset)) {
            chosen = reset;
        }
    }
    ImGui::PopID();
    return chosen;
}

// A choice shown as a slider with the choice's name, as RenoDX's Preset and Settings Mode; with
// `reset` (an index), the reset button back to it. True when it changed `value`.
bool NamedSlider(const char* label, int& value, const char* const* names, int count,
                 int reset = -1) {
    int v = std::clamp(value, 0, count - 1);
    ImGui::PushID(label);
    bool changed = ImGui::SliderInt(label, &v, 0, count - 1, names[v], ImGuiSliderFlags_AlwaysClamp);
    if (reset >= 0) {
        ImGui::SameLine();
        if (ResetIcon(value == reset)) {
            v = reset;
            changed = true;
        }
    }
    ImGui::PopID();
    changed = changed && v != value;
    value = v;
    return changed;
}

// HDR mode PsychoV30 (bbport's 16-bit chain), laid out as a RenoDX mod's: Preset (Off and three
// of the player's), Settings Mode, then Tone Mapping, Color Grading and Effects, the test tools in
// Advanced only. Its grading replaces Picture's brightness, contrast, saturation and bloom.
void PsychoSection(BbSettings::Values& s) {
    if (!s.startup_psychov30) {
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "%s",
                           BbSettings::MenuText("Native+ starts with the next game start.",
                                                "Native+ включится при следующем запуске игры."));
    } else if (s.hdr_native16_live) {
        ImGui::TextColored(ImVec4(0.45f, 0.9f, 0.45f, 1.0f), "%s",
                           BbSettings::MenuText("Native+: active", "Native+: активен"));
    } else {
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "%s",
                           BbSettings::MenuText("Native+: not active here (shown in SDR)",
                                                "Native+: здесь не активен (показ в SDR)"));
    }

    static const char* presets[] = {"Off", "Preset #1", "Preset #2", "Preset #3"};
    static_assert(std::size(presets) == BbSettings::HdrPresetCount);
    int preset = std::clamp(s.hdr_preset.load(), 0, BbSettings::HdrPresetCount - 1);
    // "##hdr": the upscaler's Preset has the same label (same ImGui ID otherwise).
    if (NamedSlider("Preset##hdr", preset, presets, BbSettings::HdrPresetCount)) {
        BbSettings::SelectHdrPreset(preset);
        dirty = true;
    }
    Hint(BbSettings::MenuText(
        "Off: the game's own look in HDR10. Preset #1 to #3: your own settings, each saved on its "
        "own; the settings below change the one selected.",
        "Off: собственная картинка игры в HDR10. Preset #1-#3: ваши настройки, каждая сохраняется "
        "отдельно; настройки ниже меняют выбранную."));
    static const char* modes[] = {"Simple", "Intermediate", "Advanced"};
    int level = std::clamp(s.hdr_settings_mode.load(), 0, 2);
    if (NamedSlider("Settings Mode", level, modes, 3, 0)) {
        Store(s.hdr_settings_mode, level, true);
    }

    ImGui::BeginDisabled(preset == 0);
    ImGui::SeparatorText("Tone Mapping");
    static const char* tonemappers[] = {"Vanilla+", "PsychoV"};
    // A slider, as Preset and Settings Mode: Vanilla+ (the default, its reset) or PsychoV.
    int tone = s.hdr_tonemapper == BbSettings::HdrToneMapperPsychoV ? 1 : 0;
    if (NamedSlider("Tone Mapper", tone, tonemappers, 2, 0)) {
        Store(s.hdr_tonemapper,
              tone == 1 ? BbSettings::HdrToneMapperPsychoV : BbSettings::HdrToneMapperVanillaPlus,
              true);
    }
    Hint(BbSettings::MenuText(
        "Vanilla+ (by souperman9, from his RenoDX Bloodborne mod): the game's own image up to mid "
        "grey, the lights continued above it and rolled off to your display's peak per color "
        "channel. PsychoV: RenoDX's PsychoV-30 on the game's scene with Vanilla+'s bloom (deeper "
        "blacks, softer highlights that keep the most detail near the peak); its Vanilla+ "
        "Highlights and Hue Correction take it towards Vanilla+'s brightness and hues. Live.",
        "Vanilla+ (автор souperman9, из его мода RenoDX для Bloodborne): картинка игры до среднего "
        "серого, свет выше продолжен и плавно доведён до пика дисплея по каждому каналу. PsychoV: "
        "PsychoV-30 из RenoDX на сцене игры со свечением Vanilla+ (глубже чёрный, мягче блики, "
        "больше деталей у пика); его Vanilla+ Highlights и Hue Correction приближают его к "
        "яркости и оттенкам Vanilla+. Сразу."));
    if (tone == 1) {
        SliderReset("Vanilla+ Highlights", s.hdr_vplus_highlights, 0.0f, 100.0f, 0.0f, "%.0f %%",
                    BbSettings::MenuText(
                        "PsychoV's highlights from its own curve (0: the most detail near the "
                        "peak) to Vanilla+'s (100: Vanilla+'s brightness, the moon and lamps "
                        "brighter, less detail at the very top), still compressed to your "
                        "display's peak by PsychoV-30. Shadows and colors do not change.",
                        "Блики PsychoV от его собственной кривой (0: больше всего деталей у пика) "
                        "до кривой Vanilla+ (100: яркость Vanilla+, луна и лампы ярче, меньше "
                        "деталей на самом верху), всё так же сжатые до пика дисплея PsychoV-30. "
                        "Тени и цвета не меняются."));
    }
    const float display_peak = BbSettings::DisplayPeak();
    char peak_hint[200];
    if (display_peak > 0.0f) {
        std::snprintf(peak_hint, sizeof(peak_hint), "%s %.0f nits.",
                      BbSettings::MenuText("The brightest your display can show. Windows reports",
                                           "Максимальная яркость дисплея. Windows сообщает"),
                      display_peak);
    } else {
        std::snprintf(peak_hint, sizeof(peak_hint), "%s",
                      BbSettings::MenuText(
                          "The brightest your display can show (Windows does not report it: 1000 "
                          "by default).",
                          "Максимальная яркость дисплея (Windows её не сообщает: 1000 по "
                          "умолчанию)."));
    }
    {
        // The peak in use (the display's while hdr_peak_auto and it reports one); moving the
        // slider sets it by hand, the reset button goes back to the display's.
        ImGui::PushID("Peak Brightness");
        float v = BbSettings::HdrPeakNits(s);
        if (ImGui::SliderFloat("Peak Brightness", &v, 400.0f, 4000.0f, "%.0f nits")) {
            Store(s.hdr_peak, v, true);
            Store(s.hdr_peak_auto, false, true);
        }
        ImGui::SameLine();
        if (ResetIcon(s.hdr_peak_auto.load())) {
            Store(s.hdr_peak, BbSettings::DefaultPeakNits(), true);
            Store(s.hdr_peak_auto, true, true);
        }
        ImGui::PopID();
        Hint(peak_hint);
    }
    SliderReset("Game Brightness", s.hdr_paper_white, 80.0f, 500.0f, BbSettings::DefaultGameNits(),
                "%.0f nits",
                BbSettings::MenuText(
                    "Brightness of the game's white: 203 nits by default (the HDR reference white).",
                    "Яркость белого в игре: 203 нит по умолчанию (опорный белый HDR)."));
    SliderReset("UI Brightness", s.hdr_ui_nits, BbSettings::HdrUiNitsMin, BbSettings::HdrUiNitsMax,
                BbSettings::HdrUiNitsDefault, "%.0f nits",
                BbSettings::MenuText("Brightness of the HUD and menus' white, whatever Game Brightness: "
                                     "203 nits by default (RenoDX's UI Brightness).",
                                     "Яркость белого интерфейса и меню, независимо от яркости игры: "
                                     "203 нит по умолчанию (UI Brightness RenoDX)."));

    ImGui::SeparatorText("Color Grading");
    // PsychoV: PsychoV-30's own parameters; Vanilla+: RenoDX's user grading.
    SliderReset("Exposure", s.hdr_exposure, 0.0f, 2.0f, 1.0f, "%.2f", nullptr);
    SliderReset("Highlights", s.hdr_grade_highlights, 0.0f, 100.0f, 50.0f, "%.0f", nullptr);
    SliderReset("Shadows", s.hdr_shadows, 0.0f, 100.0f, 50.0f, "%.0f", nullptr);
    SliderReset("Contrast", s.hdr_contrast, 0.0f, 100.0f, 50.0f, "%.0f", nullptr);
    SliderReset("Saturation", s.hdr_saturation, 0.0f, 100.0f, 50.0f, "%.0f", nullptr);
    // PsychoV: how far its hues go to Vanilla+'s (RenoDX's hue correction).
    if (s.hdr_tonemapper == BbSettings::HdrToneMapperPsychoV) {
        SliderReset("Hue Correction", s.hdr_hue_correction, 0.0f, 100.0f, 0.0f, "%.0f %%",
                    BbSettings::MenuText(
                        "How far the colors take Vanilla+'s hues (RenoDX's hue correction): 0 "
                        "keeps PsychoV-30's own (bright fires more yellow), 100 Vanilla+'s (fires "
                        "more orange). Brightness and saturation do not change.",
                        "Насколько цвета берут оттенки Vanilla+ (коррекция оттенка RenoDX): 0 "
                        "оставляет собственные оттенки PsychoV-30 (яркий огонь желтее), 100 "
                        "оттенки Vanilla+ (огонь оранжевее). Яркость и насыщенность не "
                        "меняются."));
    }
    if (level >= 1) {
        SliderReset("Color Grade Strength", s.hdr_scene_grading, 0.0f, 100.0f, 100.0f, "%.0f %%",
                    BbSettings::MenuText(
                        "The game's own color grading: 100 is the game's look, 0 the image before "
                        "it.",
                        "Собственная цветокоррекция игры: 100 как в игре, 0 картинка до неё."));
        SliderReset("Black Floor", s.hdr_black_floor, 0.0f, 2.0f, 0.0f, "%.2f nits",
                    BbSettings::MenuText(
                        "Takes the game's darkest greys down to true black (OLED). 0 keeps the "
                        "game's own blacks; keep the game's Brightness option at 5.",
                        "Опускает самые тёмные серые тона игры до чистого чёрного (OLED). 0 "
                        "оставляет чёрный как в игре; держите яркость в настройках игры на 5."));
    }

    ImGui::SeparatorText("Effects");
    SliderReset("Bloom", s.hdr_bloom, 0.0f, 100.0f, 50.0f, "%.0f",
                BbSettings::MenuText("The glow around lights: 50 is the game's, 0 removes it.",
                                     "Свечение вокруг источников света: 50 как в игре, 0 убирает."));
    if (ImGui::Button("Reset all")) {
        BbSettings::ResetHdr();
        dirty = true;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", BbSettings::MenuText(
                                  "The settings of the preset selected, back to the defaults.",
                                  "Настройки выбранного пресета по умолчанию."));
    ImGui::EndDisabled();

    if (level >= 2) {
        ImGui::SeparatorText("Debug");
        static const char* compares[] = {"HDR", "SDR (the game's image)"};
        s.hdr16_compare = ComboIndex("Compare", s.hdr16_compare, compares, 2, 0);
        Hint(BbSettings::MenuText(
            "F9 switches it with the menu closed. SDR draws the game's own picture (its own tone "
            "curve, at Game Brightness). Not saved.",
            "F9 переключает при закрытом меню. SDR рисует собственную картинку игры (её кривая, "
            "при яркости игры). Не сохраняется."));
        static const char* probes[] = {"Off", "1. Composite: HDR part", "2. Final image above white",
                                       "3. Color grading input above white", "4. Color grading area",
                                       "5. Copy above white",
                                       "6. Final pass: colors outside BT.709",
                                       "7. Final pass: HUD"};
        s.hdr_native16_probe = ComboIndex("Test probe", s.hdr_native16_probe, probes, 8, 0);
        Hint(BbSettings::MenuText(
            "6: magenta where a color outside BT.709 (PsychoV's BT.2020) reaches the final pass, "
            "a BT.709 channel below 0 kept to the end. 7: red over what the final pass takes as the "
            "HUD (shown at UI Brightness). Not saved.",
            "6: пурпурный там, где цвет вне BT.709 (BT.2020 у PsychoV) доходит до финального "
            "прохода с отрицательным каналом BT.709. 7: красный там, где финальный проход видит "
            "интерфейс (HUD). Не сохраняется."));
        if (ImGui::Button("Log the HDR chain (one frame)")) {
            s.hdr_chain_trace = true;
        }
        Hint("BB_GPU_LOG=info: the HDR trace lines in the log.");
    }
    ImGui::SeparatorText("About");
    ImGui::TextDisabled("Native+ HDR by LRF17 (github.com/LRF17/LanternEngine-NativePlusHDR).");
    ImGui::TextDisabled("PsychoV-30, hue correction and this menu's layout from RenoDX");
    ImGui::TextDisabled("(github.com/clshortfuse/renodx, Carlos Lopez and contributors, MIT).");
    ImGui::TextDisabled("Tone mapper Vanilla+ by souperman9 (from his RenoDX Bloodborne mod).");
}

// HDR output (lantern.ini hdr*): on/off on restart; paper white, peak and boost live.
void HdrSection() {
    auto& s = BbSettings::Get();
    Section("HDR output", "Вывод HDR");
    // bbport: live through a swapchain recreate (after Lantern a4b92fcc6, HdrLive); a restart with
    // DLSS-G's swapchain or Native+'s 16-bit chain (hdr_live_rules.h).
    const bool hdr_restart =
        BbHdrLive::NeedsRestart(s.hdr, s.startup_hdr, s.hdr_live_blocked.load(), s.startup_psychov30);
    if (const char* label = Item("HDR output", "Вывод HDR")) {
        Checkbox(label, s.hdr);
        Hint(BbSettings::MenuText(
            "Shows the game's SDR picture on an HDR display without washed-out colors, with optional "
            "highlight expansion. Windows HDR must be on (Settings > Display > Use HDR). Turning it "
            "on or off applies at once; with DLSS frame generation loaded, or while Native+ runs, it "
            "applies after restarting the game.",
            "Показывает SDR-картинку игры на HDR-дисплее без блёклых цветов, с необязательным "
            "расширением светлых участков. В Windows должен быть включён HDR (Параметры > Дисплей > "
            "Использовать HDR). Включение и выключение применяются сразу; с загруженной генерацией "
            "кадров DLSS или пока работает Native+ — после перезапуска игры."));
    }
    const int output = s.hdr_output.load();
    if (output == BbSettings::HdrOutputOff) {
        if (s.hdr && !hdr_restart && WholeSection() && Shown("HDR output", "Вывод HDR")) {
            ImGui::PushTextWrapPos();
            ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.3f, 1.0f), "%s",
                               BbSettings::MenuText(
                                   "Not active: the display offers no HDR format (is Windows HDR on?)",
                                   "Не активен: дисплей не предлагает HDR-формат (включён ли HDR "
                                   "в Windows?)"));
            ImGui::PopTextWrapPos();
        }
        return;
    }
    if (WholeSection() && Shown("HDR output", "Вывод HDR")) {
        ImGui::TextDisabled("%s", output == BbSettings::HdrOutputScRgb
                                      ? BbSettings::MenuText("Active: scRGB (FP16)", "Активен: scRGB (FP16)")
                                      : BbSettings::MenuText("Active: HDR10 (PQ, BT.2020)",
                                                             "Активен: HDR10 (PQ, BT.2020)"));
    }
    int mode = std::clamp(s.hdr_mode.load(), 0, BbSettings::HdrModeCount - 1);
    if (const char* label = Item("HDR mode", "Режим HDR")) {
        // bbport: hdr_mode, live (docs/hdr.md); Native+ (hdr_mode=psychov30) on restart.
        const char* modes[BbSettings::HdrModeCount] = {
            BbSettings::MenuText("Native (from the game's HDR scene)", "Нативный (из HDR-сцены игры)"),
            BbSettings::MenuText("Expand (from the SDR picture)", "Расширение (из SDR-картинки)"),
            "Native+ (restart required)",
        };
        const bool mode_changed = ImGui::Combo(label, &mode, modes, BbSettings::HdrModeCount);
        Store(s.hdr_mode, mode, mode_changed);
        Hint(BbSettings::MenuText(
            "Native+: the light of the game's scene kept to the screen, tone mapped to your display's "
            "peak by Vanilla+ or PsychoV, with the "
            "RenoDX-style settings below; entering or leaving it applies after restarting the game. "
            "Native: the brightness of lamps, fire, the moon and other highlights comes from the "
            "game's own HDR scene, before its tonemap clipped it to SDR white. Midtones, colours and "
            "the UI stay as in the SDR picture. Menus, loading screens and movies (no scene) use "
            "Expand. Expand: the SDR picture's brightest parts are stretched towards the peak.",
            "Native+: свет сцены игры сохраняется до экрана, тонмаппинг под пик дисплея Vanilla+ "
            "или PsychoV, с "
            "настройками в стиле RenoDX ниже; включение и выключение применяются после перезапуска. "
            "Нативный: яркость ламп, огня, луны и других светлых мест берётся из собственной "
            "HDR-сцены игры, до того как тонмаппинг обрезал её до белого SDR. Средние тона, цвета и "
            "интерфейс остаются как в SDR-картинке. В меню, на загрузках и в видеороликах (без сцены) "
            "работает «Расширение». Расширение: самые яркие места SDR-картинки растягиваются к пику."));
    }
    if (mode == BbSettings::HdrModePsychoV30) {
        if (WholeSection()) {
            PsychoSection(s);
        }
        return;
    }
    if (s.startup_psychov30 && WholeSection() && Shown("HDR output", "Вывод HDR")) {
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "%s",
                           BbSettings::MenuText("Native+ stays on until the game restarts.",
                                                "Native+ работает до перезапуска игры."));
    }
    if (const char* label = Item("Paper white (nits)", "Белый SDR (нит)")) {
        Slider(label, s.hdr_paper_white, BbSettings::HdrPaperWhiteMin, BbSettings::HdrPaperWhiteMax, "%.0f",
               ImGuiSliderFlags_AlwaysClamp);
    }
    const float display_peak = s.hdr_display_peak.load();
    const bool from_display = s.hdr_peak_auto.load() && display_peak >= BbSettings::HdrPeakMin;
    if (const char* label = Item("Peak brightness from the display", "Пиковая яркость от дисплея")) {
        Checkbox(label, s.hdr_peak_auto);
        if (from_display) {
            char reported[96];
            std::snprintf(reported, sizeof(reported), "%s: %.0f",
                          BbSettings::MenuText("The display reports (nits)", "Дисплей сообщает (нит)"),
                          display_peak);
            ImGui::TextDisabled("%s", reported);
        } else if (s.hdr_peak_auto.load()) {
            ImGui::TextDisabled("%s", BbSettings::MenuText("The display reports no peak: the value below is used",
                                                           "Дисплей не сообщает пик: используется значение ниже"));
        }
    }
    if (const char* label = Item("Peak brightness (nits)", "Пиковая яркость (нит)")) {
        ImGui::BeginDisabled(from_display);
        Slider(label, s.hdr_peak, BbSettings::HdrPeakMin, BbSettings::HdrPeakMax, "%.0f",
               ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic);
        ImGui::EndDisabled();
    }
    if (const char* label = Item("Highlight boost", "Усиление светлых участков")) {
        Slider(label, s.hdr_boost, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        Hint(BbSettings::MenuText(
            "Paper white: how bright the game's white (and this menu) is; about 200 suits a dim room. "
            "Peak: your display's peak brightness. From the display: the value Windows reports for it "
            "(the Windows HDR Calibration app's once it has run); turn it off to set it yourself. "
            "Highlight boost: 0 shows the SDR picture as it is; higher values let the brightest parts "
            "(lamps, fire, the moon) rise towards the peak. In Native mode it is how much of the "
            "scene's own highlight range is shown: 0.25 about half, 1 all of it (up to the peak). "
            "Changes apply live. Ctrl+click a slider to type an exact value.",
            "Белый SDR: яркость белого в игре (и этого меню); около 200 подходит для неяркой комнаты. "
            "Пиковая яркость: максимум вашего дисплея. «От дисплея» — значение, которое сообщает Windows "
            "(после приложения «Калибровка HDR» — его значение); выключите, чтобы задать вручную. "
            "Усиление светлых участков: 0 — SDR-картинка как есть; больше — "
            "самые яркие места (лампы, огонь, луна) поднимаются к пику. В нативном режиме — какая "
            "доля собственного диапазона светлых мест сцены показывается: 0.25 — около половины, "
            "1 — весь (до пика). Меняются сразу. Ctrl+клик по ползунку — ввести точное значение."));
    }
    if (mode == BbSettings::HdrModeNative) {
        if (const char* label = Item("UI brightness (nits)", "Яркость интерфейса (нит)")) {
            Slider(label, s.hdr_ui_nits, BbSettings::HdrUiNitsMin, BbSettings::HdrUiNitsMax, "%.0f",
                   ImGuiSliderFlags_AlwaysClamp);
        }
        if (const char* label = Item("UI colour", "Цвета интерфейса")) {
            Slider(label, s.hdr_ui_color, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            Hint(BbSettings::MenuText(
                "Native mode only: the game's HUD, menus, subtitles and loading screens. UI brightness: their "
                "white, in nits. UI colour: 0 shows their exact sRGB colours, 1 the wider colours a "
                "wide-gamut monitor shows SDR with (the usual look; exact sRGB can look washed out next to "
                "it). Live.",
                "Только в нативном режиме: интерфейс игры, меню, субтитры и экраны загрузки. Яркость "
                "интерфейса: его белый, в нитах. Цвета интерфейса: 0 — точные цвета sRGB, "
                "1 — более насыщенные, как на мониторе с широким охватом в SDR (привычный вид; точный sRGB "
                "рядом с ним может казаться блёклым). Меняются сразу."));
        }
    }
    if (const char* label = Item("Compare: SDR | HDR", "Сравнение: SDR | HDR")) {
        Checkbox(label, s.hdr_compare);
        Hint(BbSettings::MenuText(
            "The left half of the screen as an SDR display shows the game (at paper white), the right "
            "half in HDR, to judge the settings above. Not saved.",
            "Левая половина экрана — как игру показывает SDR-дисплей (при белом SDR), правая — в HDR, "
            "чтобы оценить настройки выше. Не сохраняется."));
    }
}

void PictureSection() {
    auto& s = BbSettings::Get();
    Section("Picture", "Изображение");
    const bool live = BbEngine::Graphics::Enabled();
    if (!live && WholeSection() && Shown("Picture", "Изображение")) {
        ImGui::TextDisabled("%s", BbSettings::MenuText("Unavailable: the game's code differs from version 1.09.",
                                                       "Недоступно: код игры отличается от версии 1.09."));
    }
    ImGui::BeginDisabled(!live);
    if (const char* label = Item("Picture tuning", "Настройка изображения")) {
        Checkbox(label, s.graphics_controls);
        Hint(BbSettings::MenuText(
            "Changes apply live, Picture tuning too, to the game's own colour, fog and lighting of each area "
            "(the HUD and menus keep theirs). Moving one turns Picture tuning on; off: the game's own picture. 1.00 and Hue 0 are the game's. Fog 0 clears the haze over distant streets. The "
            "same settings are in the game's System menu (PC Graphics, PC Effects, PC Colour) and the "
            "launcher. Ctrl+click a slider to type any value, beyond its ends too (brightness, saturation and fog "
            "up to 5, contrast 0.5-1.5, hue -180-180, bloom up to 10, shadow distance 0.25-8).",
            "Меняются сразу, как и сама настройка: собственные цвет, туман и освещение каждой области "
            "(интерфейс и меню не меняются). Выкл. — картинка игры. 1.00 и оттенок 0 — как в игре. Туман 0 убирает дымку над дальними улицами. Те же "
            "настройки есть в системном меню игры (PC Graphics, PC Effects, PC Colour) и в лаунчере. "
            "Ctrl+клик по ползунку — ввести любое значение, в том числе за его краями (яркость, "
            "насыщенность и туман до 5, контраст 0.5-1.5, оттенок -180-180, bloom до 10, дальность теней "
            "0.25-8)."));
    }
    const bool vignette = s.graphics_vignette;
    // Native+: brightness, contrast, saturation and bloom are the HDR section's (engine/graphics.cpp
    // leaves the game's own ones as drawn), not shown twice.
    const bool hdr_grading = s.startup_psychov30;
    bool moved = false;
    const auto slider = [&](const char* english, const char* russian, std::atomic<float>& value, float lo,
                            float hi, const char* format = "%.2f") {
        if (const char* label = Item(english, russian)) {
            moved |= Slider(label, value, lo, hi, format);
        }
    };
    if (!hdr_grading) {
        slider("Brightness", "Яркость", s.graphics_brightness, 0.0f, 3.0f);
        slider("Contrast", "Контраст", s.graphics_contrast, 0.8f, 1.2f, "%.3f");
        slider("Saturation", "Насыщенность", s.graphics_saturation, 0.0f, 3.0f);
    }
    slider("Hue", "Оттенок", s.graphics_hue, -180.0f, 180.0f, "%.0f");
    slider("Fog", "Туман", s.graphics_fog, 0.0f, 3.0f);
    if (!hdr_grading) {
        slider("Bloom", nullptr, s.graphics_bloom, 0.0f, 3.0f);
    }
    if (const char* label = Item("Vignette", "Виньетка")) {
        Checkbox(label, s.graphics_vignette);
        moved |= vignette != s.graphics_vignette;
    }
    slider("Ambient occlusion strength", "Сила затенения (AO)", s.graphics_ao_strength, 0.0f, 3.0f);
    slider("Shadow distance", "Дальность теней", s.graphics_shadow_scale, 0.5f, 4.0f);
    slider("Indirect lighting strength", "Сила непрямого освещения (GI)", s.graphics_gi_strength, 0.0f, 12.0f);
    slider("Reflection strength", "Сила отражений", s.graphics_ssr_intensity, 0.0f, 3.0f);
    slider("Volumetric sunlight strength", "Сила объёмного света", s.graphics_volumetric_intensity, 0.0f, 3.0f);
    slider("Lamp fog strength", "Сила тумана ламп", s.graphics_point_fog_intensity, 0.0f, 3.0f);
    if (const char* label = Item("Lamp fog falloff", "Спад тумана ламп")) {
        const char* modes[] = {BbSettings::MenuText("Classic", "Классический"),
                               BbSettings::MenuText("Inverse-square", "Обратный квадрат")};
        int mode = std::clamp(s.graphics_point_fog_falloff.load(), 0, 1);
        if (ImGui::Combo(label, &mode, modes, 2)) {
            Store(s.graphics_point_fog_falloff, mode, true);
        }
        Hint(BbSettings::MenuText(
            "Classic is the original lamp fog. Inverse-square gives a bright, tight glow at each flame that falls off fast, and costs more GPU time than classic. Needs Fog around lamps.",
            "Классический — исходный туман ламп. Обратный квадрат даёт яркое плотное свечение у каждого огня, быстро спадающее, и нагружает GPU сильнее классического. Нужен туман вокруг ламп."));
    }
    ImGui::BeginDisabled(s.graphics_point_fog_falloff.load() != BbSettings::PointFogFalloffInverseSquare);
    slider("Lamp fog glow size", "Размер свечения тумана ламп", s.graphics_point_fog_glow_size,
           BbSettings::PointFogGlowSizeMin, BbSettings::PointFogGlowSizeMax, "%.3f");
    ImGui::EndDisabled();
    if (moved && !s.graphics_controls) {
        Store(s.graphics_controls, true, true);
    }
    if (const char* label = Item("Game's own picture", "Как в игре")) {
        if (ImGui::Button(label)) {
            Store(s.graphics_brightness, 1.0f, true);
            Store(s.graphics_contrast, 1.0f, true);
            Store(s.graphics_saturation, 1.0f, true);
            Store(s.graphics_hue, 0.0f, true);
            Store(s.graphics_fog, 1.0f, true);
            Store(s.graphics_bloom, 1.0f, true);
            Store(s.graphics_vignette, true, true);
            Store(s.graphics_ao_strength, 1.0f, true);
            Store(s.graphics_shadow_scale, 1.0f, true);
            Store(s.graphics_gi_strength, 6.0f, true);
            Store(s.graphics_ssr_intensity, 1.0f, true);
            Store(s.graphics_volumetric_intensity, 0.2f, true);
            Store(s.graphics_point_fog_intensity, 0.2f, true);
            Store(s.graphics_point_fog_glow_size, BbSettings::PointFogGlowSizeDefault, true);
        }
    }
    ImGui::EndDisabled();
    if (hdr_grading && WholeSection() && Shown("Picture", "Изображение")) {
        ImGui::PushTextWrapPos();
        ImGui::TextDisabled("%s", BbSettings::MenuText(
            "Native+: brightness, contrast, saturation and bloom are set in the HDR section "
            "(Exposure, Contrast, Saturation, Bloom); the game's own ones stay as drawn here "
            "and in the game's PC Colour menu.",
            "Native+: яркость, контраст, насыщенность и bloom задаются в разделе HDR "
            "(Exposure, Contrast, Saturation, Bloom); собственные значения игры здесь и в меню PC "
            "Colour не меняются."));
        ImGui::PopTextWrapPos();
    }
}

void AoQualityItem() {
    auto& s = BbSettings::Get();
    const char* label = Item("Ambient occlusion quality", "Качество затенения (AO)");
    if (!label) {
        return;
    }
    const char* levels[] = {
        BbSettings::MenuText("Regular GTAO", "Обычный GTAO"),
        BbSettings::MenuText("High (full-res bitmask GTAO, denoised, experimental)",
                             "Высокое (битмаск GTAO в полном разрешении, с шумоподавлением, "
                             "экспериментальное)")};
    int quality = std::clamp(s.graphics_ao_quality.load(), 0, 1);
    if (ImGui::Combo(label, &quality, levels, 2)) {
        Store(s.graphics_ao_quality, quality, true);
    }
    Hint(BbSettings::MenuText(
        "Regular GTAO is unchanged and selected by default. High traces three visibility-bitmask "
        "GTAO directions at the full internal render resolution (it follows DLSS/FSR scaling) and "
        "applies a depth/normal-aware denoiser for sharper, more stable contact shadows. Higher GPU "
        "cost; GTAO must also be on. Both modes are computed fresh each frame from a fixed sampling "
        "pattern, so they stay stable in motion with no ghosting or trailing. Applied when the game "
        "restarts.",
        "Обычный GTAO не меняется и выбран по умолчанию. Высокое трассирует три направления "
        "битмаск GTAO в полном внутреннем разрешении рендера (следует масштабированию DLSS/FSR) "
        "и применяет фильтр шумоподавления с учётом глубины и нормалей для более чётких и "
        "стабильных контактных теней. Повышает нагрузку на GPU; GTAO должен быть включён. "
        "Оба режима рассчитываются заново каждый кадр по фиксированному шаблону выборки, "
        "поэтому остаются стабильными в движении без шлейфов и ореолов. "
        "Применяется после перезапуска игры."));
    if (s.graphics_ao_quality != s.startup_ao_quality) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", BbSettings::MenuText("Applied when the game restarts.",
                                                       "Применяется после перезапуска игры."));
    }
}

// graphics_smooth_normals (BBFSS 2bcc33d): off by default, after a restart (the shader modules are
// picked at start); used by GTAO and indirect lighting.
void SmoothNormalsItem() {
    auto& s = BbSettings::Get();
    const char* label = Item("Smooth normals for AO and indirect light",
                             "Сглаженные нормали для AO и непрямого света");
    if (!label) {
        return;
    }
    bool on = s.graphics_smooth_normals.load() != 0;
    const bool changed = ImGui::Checkbox(label, &on);
    Store(s.graphics_smooth_normals, on ? 1 : 0, changed);
    ImGui::SameLine();
    ImGui::TextDisabled("%s", BbSettings::MenuText("(after a restart)", "(после перезапуска)"));
    Hint(BbSettings::MenuText(
        "Off by default. GTAO and Indirect lighting (GI) use a normal averaged over a few pixels "
        "of the same surface instead of the per-pixel normal map. Less crawling occlusion and "
        "blotchy bounced light on bumpy stone; fine bump detail in those two effects is softer.",
        "По умолчанию выключено. GTAO и непрямое освещение (GI) используют нормаль, усреднённую по "
        "нескольким пикселям той же поверхности, вместо попиксельной карты нормалей. Меньше "
        "мерцания затенения и пятен отражённого света на неровном камне; мелкий рельеф в этих двух "
        "эффектах мягче."));
    if (s.graphics_smooth_normals != s.startup_smooth_normals) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", BbSettings::MenuText("Applied when the game restarts.",
                                                       "Применяется после перезапуска игры."));
    }
}

void EffectsSection() {
    auto& s = BbSettings::Get();
    Section("Game effects (restart required)", "Эффекты игры (после перезапуска)");
    if (const char* label = Item("Model detail", "Детализация моделей")) {
        // No Lowest (2: floors missing). Highest (-2) is an opt-in: far objects can pop in.
        const char* lods[] = {BbSettings::MenuText("Highest (-2)", "Максимальная (-2)"),
                              BbSettings::MenuText("Game default", "Как в игре"),
                              BbSettings::MenuText("Lower (1)", "Ниже (1)")};
        static constexpr int lod_values[] = {-2, 0, 1};
        int lod_index = 1;
        for (int i = 0; i < 3; ++i) {
            if (lod_values[i] == s.model_lod) lod_index = i;
        }
        if (ImGui::BeginCombo(label, lods[lod_index])) {
            for (int i = 0; i < 3; ++i) {
                if (ImGui::Selectable(lods[i], i == lod_index)) {
                    Store(s.model_lod, lod_values[i], true);
                }
            }
            ImGui::EndCombo();
        }
        if (s.model_lod == -2) {
            Hint(BbSettings::MenuText(
                "Highest: objects can pop in or vanish past about 10-15 m (the patch reaches one of the "
                "game's three model draw paths).",
                "Максимум: объекты дальше 10-15 м могут появляться или исчезать (патч действует только "
                "на один из трёх путей отрисовки моделей игры)."));
        }
    }
    if (const char* label = Item("Texture quality", "Качество текстур")) {
        // visy c55cd33d (Mrsuss60 8841db5b, deadinside28/bloodborne_pc): engine/texture_quality_rules.h.
        const char* names[] = {BbSettings::MenuText("Auto", "Авто"), BbSettings::MenuText("Full", "Полное"),
                               BbSettings::MenuText("Half", "Половина"),
                               BbSettings::MenuText("Quarter", "Четверть")};
        const int current = std::clamp(s.texture_quality.load(), 0, TextureQuality::Count - 1);
        if (ImGui::BeginCombo(label, names[current])) {
            for (int i = 0; i < TextureQuality::Count; ++i) {
                if (ImGui::Selectable(names[i], i == current)) {
                    Store(s.texture_quality, i, true);
                }
            }
            ImGui::EndCombo();
        }
        Hint(BbSettings::MenuText(
            "Big compressed textures are loaded without their largest mip levels: less video memory, "
            "softer surfaces up close. Auto: half on cards with 4 GB or less.",
            "Большие сжатые текстуры загружаются без самых крупных мип-уровней: меньше видеопамяти, "
            "вблизи поверхности мягче. Авто: половина на картах до 4 ГБ."));
    }
    // Lantern 4889a8a8b (engine/graphics.cpp): the game's own shadow map sizes, after a restart.
    const auto shadow_pick = [](const char* english, const char* russian, std::atomic<int>& value,
                                const char* high, const char* highest) {
        const char* label = Item(english, russian);
        if (!label) return;
        const char* names[] = {BbSettings::MenuText("Game default", "Как в игре"), high, highest};
        const int current = std::clamp(value.load(), 0, 2);
        if (ImGui::BeginCombo(label, names[current])) {
            for (int i = 0; i < 3; ++i) {
                if (ImGui::Selectable(names[i], i == current)) Store(value, i, true);
            }
            ImGui::EndCombo();
        }
        Hint(BbSettings::MenuText("Higher needs more video memory.", "Выше требует больше видеопамяти."));
    };
    shadow_pick("Sun shadow resolution", "Разрешение теней солнца", s.graphics_shadow_resolution,
                BbSettings::MenuText("High (4096)", "Высокое (4096)"),
                BbSettings::MenuText("Highest (8192)", "Максимальное (8192)"));
    shadow_pick("Lamp shadow resolution", "Разрешение теней ламп", s.graphics_local_shadow_resolution,
                BbSettings::MenuText("High (x2)", "Высокое (x2)"),
                BbSettings::MenuText("Highest (x4)", "Максимальное (x4)"));
    if (const char* label = Item("Motion blur quality", "Качество размытия")) {
        const char* names[] = {BbSettings::MenuText("Game default", "Как в игре"),
                               BbSettings::MenuText("High", "Высокое")};
        const int current = std::clamp(s.graphics_motion_blur_quality.load(), 0, 1);
        if (ImGui::BeginCombo(label, names[current])) {
            for (int i = 0; i < 2; ++i) {
                if (ImGui::Selectable(names[i], i == current)) Store(s.graphics_motion_blur_quality, i, true);
            }
            ImGui::EndCombo();
        }
        Hint(BbSettings::MenuText("Smoother motion blur, more samples along the motion. Motion blur must be on.",
                                  "Более плавное размытие, больше выборок вдоль движения. Размытие должно быть включено."));
    }
    bool lighting_title = false;
    // The rows in the order of the game's PC Lighting, PC Shadows and PC Light and Fog pages
    // (engine/option_lighting.h): point light shadows with the other shadows, before indirect lighting.
    const auto in_order = [](int slot) {
        using namespace BbSettings;
        return slot == EffectGi ? EffectPointShadows : slot > EffectGi && slot <= EffectPointShadows ? slot - 1 : slot;
    };
    for (int slot = 0; slot < BbSettings::EffectCount; ++slot) {
        const int e = in_order(slot);
        const auto& effect = BbSettings::Effects[e];
        if (!BbSettings::EffectAvailable(e)) {
            continue;
        }
        if (e >= BbSettings::EffectFirstLighting && !lighting_title) {
            // The optional lighting rows are not game patches: their own heading, and each row says
            // whether it switches at once.
            lighting_title = true;
            Section("Lighting (optional)", "Освещение (дополнительно)");
            if (WholeSection() && Shown("Lighting (optional)", "Освещение (дополнительно)")) {
                ImGui::PushTextWrapPos();
                ImGui::TextDisabled("%s", BbSettings::MenuText(
                    "Except GTAO and Deeper parallax surfaces, these run only with an upscaler on or in a party.",
                    "Кроме GTAO и глубоких параллакс-поверхностей, работают только с включённым апскейлером или в группе."));
                ImGui::PopTextWrapPos();
            }
        }
        const char* label = Item(effect.label, effect.label_ru);
        if (!label) {
            if (e == BbSettings::EffectGtao) {
                AoQualityItem(); // matches a search on its own
                SmoothNormalsItem();
            }
            continue;
        }
        Checkbox(label, s.effects[e]);
        if (e >= BbSettings::EffectFirstLighting) {
            ImGui::SameLine();
            // Ray traced lighting: turning it on needs a restart (device extensions), turning it
            // off applies at once (upstream v0.9.43).
            if (e == BbSettings::EffectRayTracing && s.ray_tracing_unavailable) {
                ImGui::TextDisabled("%s", BbSettings::MenuText("— not supported by this GPU",
                                                               "— не поддерживается видеокартой"));
                ImGui::SameLine();
            }
            ImGui::TextDisabled("%s", BbSettings::EffectIsLive(e) &&
                                          (e != BbSettings::EffectRayTracing || s.startup_effects[e])
                                          ? BbSettings::MenuText("(applies at once)", "(сразу)")
                                          : BbSettings::MenuText("(after a restart)", "(после перезапуска)"));
        }
        if (e == BbSettings::EffectGtao) {
            if (s.effects[e] && !s.effects[3]) {
                ImGui::TextDisabled("%s", BbSettings::MenuText("Needs Ambient occlusion (SSAO) on",
                                                               "Нужно включённое затенение SSAO"));
            }
            AoQualityItem();
            SmoothNormalsItem();
        }
        if (std::strcmp(effect.key, "effect_dynamic_shadows") == 0) {
            Hint(BbSettings::MenuText(
                "Effects are enabled and disabled by game patches at startup (patches/Bloodborne.xml). "
                "Motion blur and shadows from dynamic lights place a significant load on the GPU.",
                "Эффекты включаются и выключаются патчами игры при запуске (patches/Bloodborne.xml). "
                "Размытие в движении и тени от динамических источников заметно нагружают GPU."));
        } else if (std::strcmp(effect.key, "effect_modern_ssr") == 0) {
            Hint(BbSettings::MenuText(
                "Sharper, steadier screen-space reflections: the game's reflection pass traced again, kept over "
                "frames and at full size; Reflection strength (Picture) sets how strong. Applies after a restart.",
                "Более чёткие и стабильные экранные отражения: проход отражений игры заново, с накоплением по "
                "кадрам и в полном размере; силу задаёт «Сила отражений» (Изображение). Применяется после "
                "перезапуска."));
            if (s.effects[e] && !s.effects[BbSettings::EffectSsr]) {
                ImGui::TextDisabled("%s", BbSettings::MenuText("Needs Screen-space reflections on",
                                                               "Нужны включённые экранные отражения"));
            }
        } else if (std::strcmp(effect.key, "effect_pom_cavity") == 0) {
            Hint(BbSettings::MenuText(
                "Deeper, shaded cavities on some of the game's parallax-mapped surfaces. Applies after a restart.",
                "Более глубокие затенённые углубления на некоторых поверхностях игры с параллаксом. "
                "Применяется после перезапуска."));
        } else if (std::strcmp(effect.key, "debug_menu") == 0) {
            Hint(BbSettings::MenuText(
                "Free camera: hold Cross and press L3 (keyboard: Space + Z). "
                "Debug menu: left touchpad / Tab. Requires DbgFont14h.ccm and DbgFont14h.tpf "
                "in dvdroot_ps4/adhoc/font from Nexus mod #253. Right touchpad: Backspace.",
                "Свободная камера: удерживайте Cross и нажимайте L3 (клавиатура: Space + Z). "
                "Debug menu: левый touchpad / Tab. Нужны DbgFont14h.ccm и DbgFont14h.tpf "
                "в dvdroot_ps4/adhoc/font из мода Nexus #253. Правый touchpad: Backspace."));
        } else if (std::strcmp(effect.key, "effect_contact_shadows") == 0) {
            Hint(BbSettings::MenuText(
                "Adds fine shadows where things meet the ground and each other, on top of the sun's shadows. "
                "Changes apply at once; blending between the sun shadow's distance bands needs it on when "
                "the game starts.",
                "Добавляет тонкие тени там, где предметы касаются земли и друг друга, поверх теней солнца. "
                "Меняется сразу; плавный переход между зонами теней солнца нужен включённым при запуске игры."));
        } else if (std::strcmp(effect.key, "effect_pcss") == 0) {
            Hint(BbSettings::MenuText(
                "Sun shadows soften with the distance from what casts them: sharp where an object touches "
                "the ground, blurrier further away. Changes apply at once; blending between the sun "
                "shadow's distance bands needs it on when the game starts.",
                "Тени солнца смягчаются с расстоянием от предмета: чёткие у касания земли, размытее дальше. "
                "Меняется сразу; плавный переход между зонами теней солнца нужен включённым при запуске игры."));
        }
    }
}

void UpscalerSection() {
    auto& s = BbSettings::Get();
    Section("Temporal upscaler", "Временной апскейлер");
    if (const char* label = Item("Upscaler", "Апскейлер")) {
        const char* upscalers[] = {
            BbSettings::MenuText("Off", "Выкл"), "FSR 3.1", "FSR 4 (INT8)", "FSR 4.1.1 (INT8)",
            BbSettings::MenuText("TAA (native anti-aliasing)", "TAA (нативное сглаживание)"), "DLSS (NVIDIA)",
            "FSR (AMD FSR SDK)"};
        static const char* later[] = {"XeSS"};
        const int upscaler = s.upscaler;
        if (ImGui::BeginCombo(label, upscalers[upscaler])) {
            for (int i = 0; i < BbSettings::UpscalerCount; ++i) {
                const bool supported = i == BbSettings::UpscalerFsr4     ? s.fsr4_supported.load()
                                       : i == BbSettings::UpscalerFsr411 ? s.fsr411_supported.load()
                                       : i == BbSettings::UpscalerDlss   ? s.dlss_supported.load()
                                       : i == BbSettings::UpscalerFsr    ? s.fsr_sdk_supported.load()
                                                                         : true;
                ImGui::BeginDisabled(!supported);
                if (ImGui::Selectable(upscalers[i], i == upscaler)) {
                    Store(s.upscaler, i, true);
                }
                ImGui::EndDisabled();
                if (!supported) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("%s", BbSettings::MenuText("— not supported by this GPU",
                                                                   "— не поддерживается видеокартой"));
                }
            }
            for (const char* name : later) {
                ImGui::BeginDisabled();
                ImGui::Selectable(name, false);
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::TextDisabled("%s", BbSettings::MenuText("— in development", "— в работе"));
            }
            ImGui::EndCombo();
        }
        if (s.upscaler == BbSettings::UpscalerFsr) {
            Hint(BbSettings::MenuText(
                "AMD's own FSR from the FSR SDK 2.4: FSR 4.1.2 on Radeon RX 6000 and newer and on "
                "Ryzen APUs that AMD supports (FP8 on RX 9000, INT8 on RX 6000/7000, a lighter INT8 "
                "model on some APUs), FSR 3.1.6 on other GPUs. The SDK picks the model by itself.",
                "Собственный FSR от AMD из FSR SDK 2.4: FSR 4.1.2 на Radeon RX 6000 и новее и на "
                "поддерживаемых AMD процессорах Ryzen (FP8 на RX 9000, INT8 на RX 6000/7000, облегчённая "
                "модель INT8 на некоторых APU), FSR 3.1.6 на остальных видеокартах. Модель SDK выбирает сам."));
        } else if (s.upscaler == BbSettings::UpscalerFsr411) {
            Hint(BbSettings::MenuText(
                "FSR 4.1.1 in INT8 mode: the model from AMD's 4.1.1 DLL, reproduced in Vulkan "
                "(output matches the DLL). One model for Native through Performance and another "
                "for Ultra Performance. Assets: tools/fsr4cap/build_assets.sh (requires the DLL "
                "and Proton).",
                "FSR 4.1.1 в режиме INT8: модель из DLL AMD 4.1.1, воспроизведённая в Vulkan "
                "(результат совпадает с DLL). Одна модель для Native..Performance и отдельная "
                "для Ultra Performance. Ассеты: tools/fsr4cap/build_assets.sh (нужны DLL и "
                "Proton)."));
        } else if (s.upscaler == BbSettings::UpscalerFsr4) {
            Hint(BbSettings::MenuText(
                "FSR 4 in INT8 mode (v07 model from AMD FidelityFX SDK sources). Higher quality "
                "than FSR 3.1, but the pass is more demanding. Changing the preset rebuilds the "
                "model (a brief pause). Assets: tools/fetch_fsr4_assets.sh.",
                "FSR 4 в режиме INT8 (модель v07 из исходников AMD FidelityFX SDK). Качество выше, "
                "чем у FSR 3.1, но проход тяжелее. Смена пресета пересобирает модель (короткая "
                "пауза). Ассеты: tools/fetch_fsr4_assets.sh."));
        }
        if (const char* problem = s.fsr4_problem.load()) {
            ImGui::PushTextWrapPos();
            ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.3f, 1.0f), BbSettings::MenuText("Upscaler unavailable: %s"),
                               BbSettings::MenuText(problem));
            if (!BbSettings::IsFsr4(s.upscaler))
                ImGui::TextUnformatted(
                    BbSettings::MenuText("The mode selected above is active. You can select it again to retry."));
            ImGui::PopTextWrapPos();
        }
    }
    if (BbSettings::IsFsr4(s.upscaler)) {
        if (const char* label = Item("FSR 4: auto exposure", "FSR 4: авто-экспозиция")) {
            Checkbox(label, s.fsr4_auto_exposure);
        }
        if (const char* label = Item("FSR 4: invert jitter sign", "FSR 4: обратный знак jitter")) {
            Checkbox(label, s.fsr4_invert_jitter);
            Hint(BbSettings::MenuText(
                "For diagnosing ghosting: the FSR 4 network normalizes color by exposure and uses "
                "it to decide when to discard previous frames. Changes apply immediately, without a "
                "restart.",
                "Проверка при гостинге: сеть FSR 4 нормирует цвет по экспозиции и по ней решает, "
                "когда отбросить прошлые кадры. Меняются сразу, без перезапуска."));
        }
    }
    // One FSR entry: the engine takes AMD's SDK for it where that gives FSR 4 frame generation. The SDK on any
    // GPU (frame_gen = fsr in bbport.ini) is listed only while it is the setting.
    const char* frame_gens[] = {BbSettings::MenuText("Off", "Выкл"), "FSR", "DLSS (NVIDIA)",
                                BbSettings::MenuText("FSR, AMD's SDK (set in bbport.ini)",
                                                     "FSR, SDK от AMD (задано в bbport.ini)")};
    static_assert(std::size(frame_gens) == BbSettings::FrameGenCount);
    const int frame_gen = std::clamp(s.frame_gen.load(), 0, BbSettings::FrameGenCount - 1);
    const bool dlss_loaded = s.streamline_loaded.load();
    const bool dlss_fg = s.dlss_fg_supported.load();
    const bool fsr_running = s.fsr_fg_running.load();
    if (const char* label = Item("Frame generation", "Генерация кадров")) {
        if (ImGui::BeginCombo(label, frame_gens[frame_gen])) {
            for (int i = 0; i < BbSettings::FrameGenCount; ++i) {
                if (i == BbSettings::FrameGenFsr && i != frame_gen) {
                    continue;
                }
                const bool unavailable = i == BbSettings::FrameGenDlss && dlss_loaded && !dlss_fg;
                ImGui::BeginDisabled(unavailable);
                if (ImGui::Selectable(frame_gens[i], i == frame_gen)) {
                    Store(s.frame_gen, i, true);
                }
                ImGui::EndDisabled();
                if (unavailable) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("%s", BbSettings::MenuText("— not supported by this GPU",
                                                                   "— не поддерживается видеокартой"));
                } else if (i != frame_gen &&
                           BbSettings::FrameGenNeedsRestart(i, s.startup_frame_gen, fsr_running)) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("%s", BbSettings::MenuText("— applies after a restart",
                                                                   "— после перезапуска игры"));
                }
            }
            ImGui::EndCombo();
        }
        if (fsr_running && frame_gen != s.startup_frame_gen) {
            ImGui::PushTextWrapPos();
            ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "%s",
                               BbSettings::MenuText("AMD FSR Frame Generation stays on until the game restarts; "
                                                    "this choice applies at the next start.",
                                                    "AMD FSR Frame Generation работает до перезапуска игры; "
                                                    "этот выбор применится при следующем запуске."));
            ImGui::PopTextWrapPos();
        }
        if (frame_gen == BbSettings::FrameGenDlss) {
            Hint(BbSettings::MenuText(
                "NVIDIA DLSS Frame Generation: generated frames from the game's depth, motion vectors "
                "and the frame without its UI, paced by the driver, with NVIDIA Reflex. RTX 40 (one "
                "frame) or RTX 50 (up to five); Hardware-accelerated GPU scheduling on. Loads when the "
                "game starts with it selected. Off in menus, movies and with HDR output.",
                "NVIDIA DLSS Frame Generation: кадры из глубины, векторов движения и кадра без "
                "интерфейса игры, подачу ведёт драйвер, с NVIDIA Reflex. RTX 40 (один кадр) или RTX 50 "
                "(до пяти); должно быть включено аппаратное планирование GPU. Загружается, если игра "
                "запущена с этим выбором. Не работает в меню, роликах и с HDR."));
        } else if (frame_gen == BbSettings::FrameGenFsr) {
            Hint(BbSettings::MenuText(
                "AMD FSR Frame Generation from the AMD FSR SDK: AMD's swapchain shows a generated frame "
                "between the game's own and paces them. FSR 4 (ML) frame generation on RX 9000 with "
                "Windows 11, FSR 3.1 frame generation on other GPUs. Loaded when the game starts: chosen "
                "here, it applies after a restart. Off in menus, movies, loading screens and with HDR output.",
                "AMD FSR Frame Generation из AMD FSR SDK: цепочка показа AMD выводит сгенерированный кадр "
                "между кадрами игры и сама задаёт темп. FSR 4 (ML) на RX 9000 с Windows 11, FSR 3.1 на "
                "других видеокартах. Загружается при запуске игры: выбранная здесь, применится после "
                "перезапуска. Не работает в меню, роликах, на загрузках и с HDR."));
            ImGui::PushTextWrapPos();
            if (!fsr_running && s.startup_frame_gen != BbSettings::FrameGenFsr) {
                ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "%s",
                                   BbSettings::MenuText("Applies after restarting the game; until then the built-in "
                                                        "FSR 3.1 frame generation runs.",
                                                        "Применится после перезапуска игры; до этого работает "
                                                        "встроенная генерация кадров FSR 3.1."));
            } else if (!fsr_running) {
                const char* problem = s.fsr_fg_problem.load();
                ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.3f, 1.0f),
                                   BbSettings::MenuText("AMD FSR Frame Generation unavailable, built-in FSR 3.1 instead: %s",
                                                        "AMD FSR Frame Generation недоступна, вместо неё встроенная FSR 3.1: %s"),
                                   problem ? BbSettings::MenuText(problem)
                                           : BbSettings::MenuText("restart the game to load it",
                                                                  "перезапустите игру, чтобы загрузить её"));
            } else if (const char* version = s.fsr_fg_version.load()) {
                ImGui::TextDisabled("%s", version);
            }
            ImGui::PopTextWrapPos();
        } else {
            Hint(BbSettings::MenuText(
                "Shows an extra frame between the game's own (2x smoother motion). Adds a little input "
                "lag. Needs an upscaler; off in menus, movies and with HDR output.",
                "Показывает дополнительный кадр между кадрами игры (движение в 2 раза плавнее). Немного "
                "увеличивает задержку ввода. Нужен апскейлер; не работает в меню, роликах и с HDR."));
            if (frame_gen == BbSettings::FrameGenFsr3) {
                Hint(BbSettings::MenuText(
                    "FSR 3.1 frame generation on any GPU. A Radeon RX 9000 on Windows 11 gets AMD's FSR 4 "
                    "frame generation instead when the game starts with FSR selected.",
                    "Генерация кадров FSR 3.1 на любой видеокарте. На Radeon RX 9000 с Windows 11 вместо неё "
                    "работает генерация кадров FSR 4 от AMD, если игра запущена с выбранным FSR."));
                if (const char* version = fsr_running ? s.fsr_fg_version.load() : nullptr) {
                    ImGui::TextDisabled("%s", version);
                }
            }
        }
        if (frame_gen == BbSettings::FrameGenDlss) {
            ImGui::PushTextWrapPos();
            if (!dlss_loaded) {
                ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "%s",
                                   BbSettings::MenuText("Restart the game to load DLSS Frame Generation.",
                                                        "Перезапустите игру, чтобы загрузить DLSS Frame Generation."));
            }
            if (const char* problem = s.dlss_fg_problem.load()) {
                ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.3f, 1.0f),
                                   BbSettings::MenuText("DLSS Frame Generation unavailable: %s",
                                                        "DLSS Frame Generation недоступна: %s"),
                                   BbSettings::MenuText(problem));
            }
            ImGui::PopTextWrapPos();
        }
    }
    if (frame_gen == BbSettings::FrameGenDlss || Searching()) {
        if (const char* label = Item("DLSS: generated frames", "DLSS: сгенерированных кадров")) {
            const int max_frames = dlss_fg ? std::max(1, s.dlss_fg_max_frames.load()) : BbSettings::FrameGenFramesMax;
            int frames = std::clamp(s.frame_gen_frames.load(), 1, max_frames);
            char shown[16];
            std::snprintf(shown, sizeof(shown), "%d (%dx)", frames, frames + 1);
            if (ImGui::SliderInt(label, &frames, 1, max_frames, shown, ImGuiSliderFlags_AlwaysClamp)) {
                Store(s.frame_gen_frames, frames, true);
            }
            Hint(BbSettings::MenuText(
                "Generated frames per frame the game renders: 1 doubles the frames shown, 3 is 4x. More "
                "than one needs an RTX 50 GPU (DLSS multi frame generation). Live.",
                "Сгенерированных кадров на каждый кадр игры: 1 удваивает число кадров, 3 — это 4x. "
                "Больше одного — только RTX 50 (DLSS Multi Frame Generation). Меняется сразу."));
        }
        const bool dynamic_ok = s.dlss_fg_dynamic_supported.load();
        if (const char* label = Item("DLSS: dynamic multi frame generation",
                                     "DLSS: динамическая генерация кадров")) {
            ImGui::BeginDisabled(!dynamic_ok && !Searching());
            Checkbox(label, s.frame_gen_dynamic);
            ImGui::EndDisabled();
            Hint(dynamic_ok
                     ? BbSettings::MenuText(
                           "The driver picks 2x, 3x or 4x moment by moment to reach the target (up to "
                           "the generated frames above): fewer generated frames when the game is fast, "
                           "less lag and fewer artifacts. Live.",
                           "Драйвер сам выбирает 2x, 3x или 4x, чтобы достичь цели (не больше числа "
                           "кадров выше): меньше сгенерированных кадров, когда игра быстрая, меньше "
                           "задержка и артефактов. Меняется сразу.")
                     : BbSettings::MenuText("Needs an RTX 50 GPU, a recent driver and DLSS Frame Generation loaded.",
                                            "Нужна RTX 50, свежий драйвер и загруженная DLSS Frame Generation."));
        }
        if (const char* label = Item("DLSS: dynamic target FPS", "DLSS: целевой FPS")) {
            ImGui::BeginDisabled(!s.frame_gen_dynamic.load());
            int target = s.frame_gen_target_fps.load();
            char shown[32];
            if (target == 0) {
                std::snprintf(shown, sizeof(shown), "%s", BbSettings::MenuText("Refresh rate", "Частота экрана"));
            } else {
                std::snprintf(shown, sizeof(shown), "%d FPS", target);
            }
            if (ImGui::SliderInt(label, &target, 0, 360, shown, ImGuiSliderFlags_AlwaysClamp)) {
                Store(s.frame_gen_target_fps, target, true);
            }
            ImGui::EndDisabled();
        }
    }
    if (const char* label = Item("Frame generation: game at a share of the refresh rate",
                                 "Генерация кадров: игра на доле частоты экрана")) {
        ImGui::BeginDisabled(frame_gen == BbSettings::FrameGenOff);
        Checkbox(label, s.frame_gen_cap);
        ImGui::EndDisabled();
        Hint(BbSettings::MenuText(
            "Every generated frame reaches the screen evenly: the game at the refresh rate divided by "
            "the frames shown per game frame (60 + 60 at 120 Hz with one generated frame). Off: the "
            "game runs faster, but the screen skips some generated frames.",
            "Каждый сгенерированный кадр равномерно попадает на экран: игра на частоте экрана, "
            "делённой на число показанных кадров (60 + 60 при 120 Гц с одним сгенерированным). Выкл: "
            "игра быстрее, но часть сгенерированных кадров экран пропускает."));
    }
    if (dlss_loaded || Searching()) {
        if (const char* label = Item("NVIDIA Reflex")) {
            const char* modes[] = {BbSettings::MenuText("Off", "Выкл"), BbSettings::MenuText("On", "Вкл"),
                                   BbSettings::MenuText("On + Boost", "Вкл + Boost")};
            static_assert(std::size(modes) == BbSettings::ReflexCount);
            int mode = std::clamp(s.reflex.load(), 0, BbSettings::ReflexCount - 1);
            if (ImGui::Combo(label, &mode, modes, BbSettings::ReflexCount)) {
                Store(s.reflex, mode, true);
            }
            Hint(BbSettings::MenuText(
                "Lower input lag: the GPU's queue is kept short. On (at least) whenever DLSS Frame "
                "Generation runs; Boost also keeps the GPU clocks up. Only with DLSS Frame Generation "
                "loaded.",
                "Меньше задержка ввода: очередь GPU остаётся короткой. Включается всегда, когда "
                "работает DLSS Frame Generation; Boost ещё держит частоты GPU. Только когда DLSS Frame "
                "Generation загружена."));
        }
    }
    const bool upscaler_on = s.upscaler != BbSettings::UpscalerOff;
    const bool taa = s.upscaler == BbSettings::UpscalerTaa;
    ImGui::BeginDisabled(!upscaler_on);
    if (const char* label = Item("Preset", "Пресет")) {
        ImGui::BeginDisabled(taa);
        const int preset = taa ? BbSettings::NativeAA : s.preset.load();
        char preset_label[64];
        std::snprintf(preset_label, sizeof(preset_label), "%s (x%.1f)",
                      BbSettings::MenuText(BbSettings::PresetName(preset)), BbSettings::PresetScale(preset));
        if (ImGui::BeginCombo(label, preset_label)) {
            for (int i = 0; i < BbSettings::PresetCount; ++i) {
                char choice[64];
                const float scale = BbSettings::PresetScale(i);
                const int output = s.output_res;
                std::snprintf(
                    choice, sizeof(choice),
                    BbSettings::MenuText("%s (x%.1f, render %dx%d)", "%s (x%.1f, рендер %dx%d)"),
                    BbSettings::MenuText(BbSettings::PresetName(i)), scale,
                    int(std::lround(BbSettings::OutputWidth(output) / scale / 4) * 4),
                    int(std::lround(BbSettings::OutputHeight(output) / scale / 4) * 4));
                if (ImGui::Selectable(choice, i == preset)) {
                    Store(s.preset, i, true);
                }
            }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        if (taa) {
            ImGui::TextWrapped("%s", BbSettings::MenuText(
                                         "TAA anti-aliases the scene at the output resolution, without an FSR "
                                         "model or upscaling. The saved preset returns when an upscaler is selected."));
        }
        if (!taa && s.preset == BbSettings::PresetCustom) {
            if (const char* scale_label = Item("Render scale (Custom)", "Масштаб рендера (Custom)")) {
                Slider(scale_label, s.render_scale, BbSettings::RenderScaleMin, BbSettings::RenderScaleMax, "x%.2f");
                Hint(BbSettings::MenuText(
                    "Output / render size for the Custom preset: 1.00 renders at the output (DLAA, Native "
                    "AA), 1.30 is between Native and Quality, 3.00 is Ultra Performance. FSR 4 and DLSS run "
                    "the model of the nearest preset. Ctrl+click to type a value.",
                    "Отношение вывода к рендеру для пресета Custom: 1.00 — рендер в разрешении вывода "
                    "(DLAA, Native AA), 1.30 — между Native и Quality, 3.00 — Ultra Performance. FSR 4 и "
                    "DLSS берут модель ближайшего пресета. Ctrl+клик — ввести значение."));
            }
        }
        ImGui::Text(BbSettings::MenuText("Active scene render: %d x %d"), s.active_render_width.load(),
                    s.active_render_height.load());
        if (BbSettings::FixedRenderSession()) {
            ImGui::Text(BbSettings::MenuText("Preset at startup: %s"),
                        BbSettings::MenuText(BbSettings::PresetName(s.startup_preset)));
            if (const char* automatic = std::getenv("BB_AUTO_RENDER_RES");
                automatic && automatic[0] == '1') {
                Hint(BbSettings::MenuText(
                    "With an output other than 1080p the whole game renders at the preset resolution "
                    "(patched at startup): fastest on the Steam Deck and weaker GPUs. Preset or output "
                    "changes apply after a restart. \"Live resolution changes\" below allows changing "
                    "without a restart (post-processing then stays at 1080p, slower)."));
            } else {
                Hint(BbSettings::MenuText(
                    "BB_RENDER_RES fixes the scene size at startup. Remove this explicit variable "
                    "to change resolution and presets without restarting the game."));
            }
        } else {
            Hint(BbSettings::MenuText(
                "Native AA: the upscaler works as anti-aliasing. The other presets lower the scene "
                "render resolution relative to the output. The UI is drawn at the output resolution. "
                "The preset applies from the next frame without restarting the game."));
        }
    }
    if (const char* label = Item("Sharpening (RCAS)")) {
        Checkbox(label, s.sharpen);
    }
    if (const char* label = Item("Sharpness")) {
        ImGui::BeginDisabled(!s.sharpen);
        Slider(label, s.sharpness, 0.0f, 2.0f);
        ImGui::EndDisabled();
        Hint(BbSettings::MenuText(
            "Up to 1: the upscaler's own sharpening (RCAS). Above 1 another RCAS pass is added. "
            "DLSS has no sharpening of its own: an RCAS pass does all of it. "
            "Ctrl+click the slider to type an exact value."));
    }
    if (const char* label = Item("Texture mip bias", "Mip bias текстур")) {
        Slider(label, s.mip_bias, BbSettings::MipBiasMin, BbSettings::MipBiasMax, "%+.2f");
        Hint(BbSettings::MenuText(
            "Added to the texture detail the upscaler already asks for (the render-to-output ratio, "
            "and DLSS's extra level): below 0 sharper textures (more shimmer), above 0 softer. 0: "
            "the upscaler's own. Live.",
            "Добавляется к детализации текстур, которую уже задаёт апскейлер (соотношение рендера и "
            "вывода и лишний уровень DLSS): меньше 0 — чётче (больше мерцания), больше 0 — мягче. 0 — "
            "как у апскейлера. Меняется сразу."));
    }
    if (const char* label = Item("Sub-pixel jitter")) {
        Checkbox(label, s.jitter);
        Hint(BbSettings::MenuText(
            "Each frame the scene shifts by a fraction of a pixel, and the upscaler gathers more "
            "detail from several frames. Without it you only get history-based anti-aliasing."));
    }
    ImGui::EndDisabled();
}

void DlssSection() {
    auto& s = BbSettings::Get();
    if (s.upscaler != BbSettings::UpscalerDlss && !Searching()) {
        return;
    }
    Section("DLSS");
    if (const char* label = Item("DLSS model", "Модель DLSS")) {
        static constexpr int presets[] = {BbSettings::DlssPresetAuto, 11, 10, 13, 12, BbSettings::DlssPresetDefault};
        const char* names[] = {
            BbSettings::MenuText("Auto: NVIDIA's choice for the quality mode and GPU",
                                 "Авто: выбор NVIDIA по режиму качества и GPU"),
            BbSettings::MenuText("K: transformer (default)", "K: трансформер (по умолчанию)"),
            BbSettings::MenuText("J: transformer", "J: трансформер"),
            BbSettings::MenuText("M: transformer, 2nd generation", "M: трансформер 2-го поколения"),
            BbSettings::MenuText("L: transformer, 2nd generation (Ultra Performance)",
                                 "L: трансформер 2-го поколения (Ultra Performance)"),
            BbSettings::MenuText("The DLL's default", "По умолчанию DLL"),
        };
        static_assert(std::size(presets) == std::size(names));
        const int current = s.dlss_preset;
        int index = -1;
        for (int i = 0; i < int(std::size(presets)); ++i) {
            if (presets[i] == current) index = i;
        }
        char other[48];
        std::snprintf(other, sizeof(other), "%s %c", BbSettings::MenuText("Preset", "Пресет"),
                      char('A' + std::clamp(current, 1, BbSettings::DlssPresetMax) - 1));
        if (ImGui::BeginCombo(label, index >= 0 ? names[index] : other)) {
            for (int i = 0; i < int(std::size(presets)); ++i) {
                if (ImGui::Selectable(names[i], i == index)) {
                    Store(s.dlss_preset, presets[i], true);
                }
            }
            ImGui::EndCombo();
        }
        Hint(BbSettings::MenuText(
            "Which NVIDIA model DLSS runs; it changes at once (a brief pause). K keeps thin and moving "
            "objects steadier. Auto follows NVIDIA: K for DLAA, Quality and Balanced, M for Performance, L for "
            "Ultra Performance, and K for all on RTX 20 and 30 cards, where M is much slower. M and L "
            "need a DLSS 4.5 nvngx_dlss.dll (310.5 or newer). A preset the DLL refuses runs its default. "
            "The launcher's Graphics page has the same setting.",
            "Какую модель NVIDIA запускает DLSS; меняется сразу (короткая пауза). K устойчивее на тонких "
            "и движущихся объектах. Авто следует NVIDIA: K для DLAA, Quality и Balanced, M для Performance, L для "
            "Ultra Performance, а на RTX 20 и 30 везде K: M там намного медленнее. Для M и L нужен "
            "nvngx_dlss.dll из DLSS 4.5 (310.5 или новее). Пресет, который DLL не принимает, заменяется "
            "её пресетом по умолчанию. Та же настройка есть на странице «Графика» лаунчера."));
        const int applied = s.dlss_applied_preset;
        if (applied > 0) {
            ImGui::TextDisabled(BbSettings::MenuText("Running: preset %c", "Работает: пресет %c"),
                                char('A' + applied - 1));
        } else if (applied == 0) {
            ImGui::TextDisabled("%s", BbSettings::MenuText("Running: the DLL's default preset",
                                                           "Работает: пресет DLL по умолчанию"));
        }
        if (applied == 0 && current != BbSettings::DlssPresetDefault) {
            ImGui::PushTextWrapPos();
            ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.3f, 1.0f),
                               BbSettings::MenuText("This DLSS version refuses preset %c: its default runs",
                                                    "Эта версия DLSS не принимает пресет %c: работает её пресет"),
                               char('A' + std::clamp(current, 1, BbSettings::DlssPresetMax) - 1));
            ImGui::PopTextWrapPos();
        }
    }
    if (const char* label = Item("DLSS: auto exposure", "DLSS: авто-экспозиция")) {
        Checkbox(label, s.dlss_auto_exposure);
        Hint(BbSettings::MenuText(
            "DLSS works out the frame's exposure itself, for the game's tonemapped frame too (the HDR "
            "scene at 1080p always has it). Can steady dark scenes that ghost. Live (a brief pause).",
            "DLSS сам определяет экспозицию кадра, и для готового кадра игры (HDR-сцена при 1080p — "
            "всегда). Может успокоить тёмные сцены с гостингом. Меняется сразу (короткая пауза)."));
    }
    if (const char* label = Item("DLSS: sharper textures (mip bias -1)", "DLSS: чётче текстуры (mip bias -1)")) {
        Checkbox(label, s.dlss_mip_bias);
        Hint(BbSettings::MenuText(
            "Textures one mip level sharper than the render resolution alone gives, as NVIDIA's DLSS "
            "guide asks. Off: only the render-to-output ratio. Live.",
            "Текстуры на один mip-уровень чётче, чем даёт само разрешение рендера, как советует "
            "руководство NVIDIA по DLSS. Выкл.: только соотношение рендера и вывода. Меняется сразу."));
    }
}

void Fsr3Section() {
    auto& s = BbSettings::Get();
    if (s.upscaler != BbSettings::UpscalerFsr3 && !Searching()) {
        return;
    }
    Section("FSR 3.1 tuning", "Настройка FSR 3.1");
    struct Tuning {
        const char* en;
        const char* ru;
        float velocity, reactiveness, shading, accumulation, disocclusion;
    };
    static constexpr Tuning presets[] = {
        {"Default (AMD's)", "По умолчанию (AMD)", 1.0f, 1.0f, 1.0f, 0.333f, -0.333f},
        {"Steady bright pixels", "Стабильные яркие пиксели", 0.5f, 1.0f, 1.0f, 0.333f, -0.333f},
        {"Less ghosting", "Меньше шлейфов", 1.0f, 1.5f, 1.5f, 0.25f, -0.333f},
        {"Less flicker", "Меньше мерцания", 1.0f, 1.0f, 1.0f, 0.4f, -0.1f},
    };
    if (const char* label = Item("Preset", "Пресет")) {
        int index = -1;
        for (int i = 0; i < int(std::size(presets)); ++i) {
            const auto& p = presets[i];
            const auto near = [](float a, float b) { return std::abs(a - b) < 0.0005f; };
            if (near(s.fsr3_velocity_factor, p.velocity) && near(s.fsr3_reactiveness_scale, p.reactiveness) &&
                near(s.fsr3_shading_change_scale, p.shading) && near(s.fsr3_accumulation, p.accumulation) &&
                near(s.fsr3_min_disocclusion, p.disocclusion)) {
                index = i;
            }
        }
        if (ImGui::BeginCombo(label, index >= 0 ? BbSettings::MenuText(presets[index].en, presets[index].ru)
                                                : BbSettings::MenuText("Custom", "Своё"))) {
            for (int i = 0; i < int(std::size(presets)); ++i) {
                if (ImGui::Selectable(BbSettings::MenuText(presets[i].en, presets[i].ru), i == index)) {
                    Store(s.fsr3_velocity_factor, presets[i].velocity, true);
                    Store(s.fsr3_reactiveness_scale, presets[i].reactiveness, true);
                    Store(s.fsr3_shading_change_scale, presets[i].shading, true);
                    Store(s.fsr3_accumulation, presets[i].accumulation, true);
                    Store(s.fsr3_min_disocclusion, presets[i].disocclusion, true);
                }
            }
            ImGui::EndCombo();
        }
        Hint(BbSettings::MenuText(
            "FSR 3.1's own tuning, as OptiScaler sets it. Steady bright pixels: lamps and sparks shimmer "
            "less in motion. Less ghosting: fewer trails behind moving things, thin details flicker a "
            "little more. Less flicker: thin swaying things (grass, hair) flicker less, a little more "
            "ghosting.",
            "Собственная настройка FSR 3.1, как в OptiScaler. Стабильные яркие пиксели: фонари и искры "
            "меньше мерцают в движении. Меньше шлейфов: меньше следов за движущимся, тонкие детали "
            "мерцают чуть больше. Меньше мерцания: тонкое (трава, волосы) мерцает меньше, шлейфов "
            "чуть больше."));
    }
    if (const char* label = Item("Velocity factor", "Учёт скорости")) {
        Slider(label, s.fsr3_velocity_factor, 0.0f, 1.0f, "%.2f");
    }
    if (const char* label = Item("Reactiveness", "Реактивность")) {
        Slider(label, s.fsr3_reactiveness_scale, 0.0f, 4.0f, "%.2f");
    }
    if (const char* label = Item("Shading change", "Изменение освещения")) {
        Slider(label, s.fsr3_shading_change_scale, 0.0f, 4.0f, "%.2f");
    }
    if (const char* label = Item("Accumulation per frame", "Накопление за кадр")) {
        Slider(label, s.fsr3_accumulation, 0.0f, 1.0f, "%.3f");
    }
    if (const char* label = Item("Disocclusion accumulation", "Накопление при раскрытии")) {
        Slider(label, s.fsr3_min_disocclusion, -1.0f, 1.0f, "%.3f");
    }
}

void MaskSection() {
    auto& s = BbSettings::Get();
    const bool upscaler_on = s.upscaler != BbSettings::UpscalerOff;
    const bool taa = s.upscaler == BbSettings::UpscalerTaa;
    ImGui::BeginDisabled(!upscaler_on);
    Section("Reactive mask");
    if (const char* label = Item("Keep small particles", "Сохранять мелкие частицы")) {
        bool keep = s.ParticleMaskOn();
        const bool changed = ImGui::Checkbox(label, &keep);
        Store(s.particle_mask, keep ? 1 : 0, changed);
        Hint(BbSettings::MenuText(
            "Snow, ash and sparks the upscaler averages away are put back from the current frame.",
            "Снег, пепел и искры, которые апскейлер усредняет, возвращаются из текущего кадра."));
    }
    ImGui::BeginDisabled(taa && !s.ParticleMaskOn()); // "Show mask" shows the particles' too
    if (const char* label = Item("Enable mask")) {
        Checkbox(label, s.reactive);
        Hint(BbSettings::MenuText(
            "Marks transparent effects (particles, haze) so the upscaler relies less on past "
            "frames. Fewer trails behind effects, but shimmer returns underneath them."));
        const char* use = s.upscaler == BbSettings::UpscalerFsr3
                              ? BbSettings::MenuText("FSR 3.1 uses it as its reactive mask.",
                                                     "FSR 3.1 берёт её как свою реактивную маску.")
                          : s.upscaler == BbSettings::UpscalerDlss
                              ? BbSettings::MenuText("DLSS uses it to trust the current frame more (its bias mask).",
                                                     "DLSS по ней больше доверяет текущему кадру (маска смещения).")
                          : BbSettings::IsFsr4(s.upscaler)
                              ? BbSettings::MenuText("FSR 4 has no mask input: the marked pixels are blended with "
                                                     "this frame after it.",
                                                     "У FSR 4 нет входа для маски: отмеченные пиксели смешиваются "
                                                     "с текущим кадром после него.")
                              : BbSettings::MenuText("TAA does not use it.", "TAA её не использует.");
        ImGui::PushTextWrapPos();
        ImGui::TextDisabled("%s", use);
        ImGui::PopTextWrapPos();
    }
    ImGui::BeginDisabled(!s.reactive && !s.ParticleMaskOn());
    if (const char* label = Item("Scale")) {
        Slider(label, s.reactive_scale, 0.0f, 4.0f);
    }
    if (const char* label = Item("Threshold")) {
        Slider(label, s.reactive_threshold, 0.0f, 1.0f);
    }
    if (const char* label = Item("Maximum")) {
        Slider(label, s.reactive_max, 0.0f, 1.0f);
    }
    if (const char* label = Item("Show mask (debug)")) {
        bool show_mask = s.debug_view == BbSettings::DebugReactive;
        if (ImGui::Checkbox(label, &show_mask)) {
            s.debug_view = show_mask ? BbSettings::DebugReactive : BbSettings::DebugNone;
        }
        Hint(BbSettings::MenuText(
            "Red: how far each pixel stops relying on past frames (Maximum = full red); the rest of "
            "the picture is darkened. Scale makes changes count more, Threshold drops faint ones "
            "(thin mist). Not saved.",
            "Красный: насколько пиксель перестаёт полагаться на прошлые кадры (Maximum — полностью "
            "красный); остальная картинка затемнена. Scale усиливает изменения, Threshold отбрасывает "
            "слабые (лёгкий туман). Не сохраняется."));
    }
    ImGui::EndDisabled();
    ImGui::EndDisabled();

    Section("Motion vectors", "Векторы движения");
    if (const char* label = Item("Character motion vectors", "Векторы движения персонажей")) {
        Checkbox(label, s.object_motion);
        Hint(BbSettings::MenuText(
            "Accurate vectors for animated objects: clothing and weapons break up less "
            "during movement. The static scene does not get an additional pass. "
            "Changes apply after restarting the game.",
            "Точные векторы для анимированных объектов: одежда и оружие меньше рассыпаются "
            "при движении. Статичная сцена не получает дополнительный проход. "
            "Изменение применяется после перезапуска игры."));
    }
    if (const char* label = Item("Show motion vectors (debug)", "Показать векторы движения (отладка)")) {
        bool show_motion = s.debug_view == BbSettings::DebugMotion;
        if (ImGui::Checkbox(label, &show_motion)) {
            s.debug_view = show_motion ? BbSettings::DebugMotion : BbSettings::DebugNone;
        }
        Hint(BbSettings::MenuText(
            "Red/green: horizontal/vertical motion (8 pixels = full brightness). "
            "Blue: the pixel received an accurate object vector, not just camera motion. "
            "The upscaler treats a moving object with no blue or red/green as "
            "stationary, causing trails.",
            "Красный/зелёный: движение по горизонтали/вертикали (8 пикселей = полная яркость). "
            "Синий: пиксель получил точный вектор объекта, а не только движение камеры. "
            "Движущийся предмет без синего и без красного/зелёного апскейлер считает "
            "неподвижным, отсюда шлейф."));
    }
    ImGui::EndDisabled();
}

void OptiScalerSection() {
    auto& s = BbSettings::Get();
    const auto& opti = Vulkan::OptiScaler::Detect();
    Section("OptiScaler");
    if (WholeSection() && Shown("OptiScaler")) {
        ImGui::PushTextWrapPos();
        if (!opti.loaded) {
            ImGui::TextDisabled("%s", BbSettings::MenuText(
                                          "Not loaded. OptiScaler is a DLL put next to the engine (often as winmm.dll "
                                          "or dxgi.dll) with its OptiScaler.ini; it takes over DLSS. The switches below "
                                          "apply when it is there.",
                                          "Не загружен. OptiScaler — это DLL рядом с движком (обычно winmm.dll или "
                                          "dxgi.dll) с файлом OptiScaler.ini; он перехватывает DLSS. Переключатели ниже "
                                          "действуют, когда он есть."));
        } else {
            ImGui::Text(BbSettings::MenuText("Loaded: %s as %s", "Загружен: %s как %s"),
                        opti.version.empty() ? "OptiScaler" : ("v" + opti.version).c_str(), opti.module.c_str());
            ImGui::Text("%s",
                        Vulkan::OptiScaler::Compat()
                            ? BbSettings::MenuText("Compatibility mode in this run: on", "Режим совместимости сейчас: вкл.")
                            : BbSettings::MenuText("Compatibility mode in this run: off", "Режим совместимости сейчас: выкл."));
            if (!opti.frame_generation.empty()) {
                ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f),
                                   BbSettings::MenuText(
                                       "Its own frame generation is on (%s). If the GPU is lost, set Frame "
                                       "Generation to none in OptiScaler's menu and use Frame generation above.",
                                       "Включена его собственная генерация кадров (%s). Если GPU теряется, "
                                       "выберите none для Frame Generation в меню OptiScaler и используйте "
                                       "генерацию кадров выше."),
                                   opti.frame_generation.c_str());
            }
        }
        ImGui::PopTextWrapPos();
    }
    if (const char* label = Item("Compatibility mode (restart required)", "Режим совместимости (после перезапуска)")) {
        Checkbox(label, s.optiscaler_compat);
        Hint(BbSettings::MenuText(
            "Keeps the engine on the paths OptiScaler's hooks handle: DLSS calls wait for the GPU queue, "
            "the Vulkan device is created where OptiScaler can prepare it, and one thread sends the GPU "
            "work while its frame generation is on (a little FPS). Off: the engine runs as without "
            "OptiScaler. OptiScaler's own settings (its upscaler, its frame generation) are in its own "
            "overlay and OptiScaler.ini. Applies after restarting the game.",
            "Держит движок на путях, которые выдерживают хуки OptiScaler: вызовы DLSS ждут очередь GPU, "
            "устройство Vulkan создаётся там, где OptiScaler может его подготовить, а работу GPU "
            "отправляет один поток, пока включена его генерация кадров (немного FPS). Выкл.: движок "
            "работает как без OptiScaler. Собственные настройки OptiScaler (его апскейлер, его генерация "
            "кадров) — в его оверлее и OptiScaler.ini. Применяется после перезапуска игры."));
        if (const char* env = std::getenv("BB_OPTISCALER_COMPAT"); env && env[0] == '0') {
            ImGui::TextDisabled("%s", BbSettings::MenuText(
                                          "Off for this run: the launcher's Engine > OptiScaler compatibility is off.",
                                          "Выключен в этом запуске: в лаунчере выключено Engine > OptiScaler "
                                          "compatibility."));
        }
    }
    ImGui::BeginDisabled(!s.optiscaler_compat);
    ImGui::Indent();
    if (const char* label = Item("DLSS calls wait for the GPU queue", "Вызовы DLSS ждут очередь GPU")) {
        Checkbox(label, s.optiscaler_ngx_lock);
    }
    if (const char* label = Item("Vulkan device on a thread of its own", "Устройство Vulkan в отдельном потоке")) {
        Checkbox(label, s.optiscaler_clean_thread);
    }
    if (const char* label = Item("One GPU submit thread", "Один поток отправки GPU")) {
        const char* modes[] = {BbSettings::MenuText("With its frame generation only", "Только с его генерацией кадров"),
                               BbSettings::MenuText("Always", "Всегда"), BbSettings::MenuText("Off", "Выкл.")};
        const int current = s.optiscaler_sync_submit;
        int index = current == BbSettings::OptiSubmitOn ? 1 : current == BbSettings::OptiSubmitOff ? 2 : 0;
        if (ImGui::Combo(label, &index, modes, 3)) {
            Store(s.optiscaler_sync_submit,
                  index == 1 ? int(BbSettings::OptiSubmitOn)
                             : index == 2 ? int(BbSettings::OptiSubmitOff) : int(BbSettings::OptiSubmitAuto),
                  true);
        }
        Hint(BbSettings::MenuText(
            "The parts of the compatibility mode, each applied after a restart. Turn one off only to "
            "find which one a crash with OptiScaler comes from, and post your log either way.",
            "Части режима совместимости, каждая применяется после перезапуска. Выключайте их по одной, "
            "только чтобы найти, из-за какой падает игра с OptiScaler, и в любом случае пришлите лог."));
    }
    ImGui::Unindent();
    ImGui::EndDisabled();
}

void OutputSection() {
    auto& s = BbSettings::Get();
    Section("Output resolution", "Разрешение вывода");
    if (const char* label = Item("Output resolution", "Разрешение вывода")) {
        const char* outputs[] = {"1280 x 720", "1600 x 900", "1920 x 1080", "2560 x 1440", "3840 x 2160",
            "2560 x 1080", "3440 x 1440", "3840 x 1600", "3840 x 1080", "5120 x 1440", "5120 x 2160",
            "7680 x 2160", BbSettings::MenuText("Display (auto)"), "Custom"};
        static_assert(std::size(outputs) == BbSettings::OutputCount);
        static char custom[48];
        std::snprintf(custom, sizeof custom, "Custom (%d x %d)", s.custom_output_w, s.custom_output_h);
        outputs[BbSettings::OutputCustom] = custom;
        const int output = s.output_res;
        if (ImGui::BeginCombo(label, outputs[output])) {
            for (int i = 0; i < BbSettings::OutputCount; ++i) {
                if (ImGui::Selectable(outputs[i], i == output)) {
                    Store(s.output_res, i, true);
                }
            }
            ImGui::EndCombo();
        }
        if (BbSettings::FixedRenderSession()) {
            Hint(BbSettings::MenuText(
                "Size of the final frame and UI. The preset sets the scene size relative to "
                "the output: 4K Performance = 1920x1080. Applies after restarting the game.",
                "Размер готового кадра и интерфейса. Пресет задаёт размер сцены относительно "
                "вывода: 4K Performance = 1920x1080. Применяется после перезапуска игры."));
        } else {
            Hint(BbSettings::MenuText(
                "The final frame and UI size changes at the next frame boundary. "
                "The preset sets the scene size relative to the output: 4K Performance = 1920x1080. "
                "Changing the size resets FSR history and may cause a brief pause.",
                "Размер готового кадра и интерфейса меняется на границе следующего кадра. "
                "Пресет задаёт размер сцены относительно вывода: 4K Performance = 1920x1080. "
                "Смена размера сбрасывает историю FSR и может вызвать короткую паузу."));
        }
    }
    if (const char* label = Item("Live resolution changes", "Смена разрешения на лету")) {
        const char* live_modes[] = {BbSettings::MenuText("Auto (based on GPU)", "Авто (по видеокарте)"),
                                    BbSettings::MenuText("Off (faster)", "Выключена (быстрее)"),
                                    BbSettings::MenuText("On", "Включена")};
        const int live = s.live_resolution + 1;
        if (ImGui::BeginCombo(label, live_modes[live])) {
            for (int i = 0; i < 3; ++i) {
                if (ImGui::Selectable(live_modes[i], i == live)) {
                    Store(s.live_resolution, i - 1, true);
                }
            }
            ImGui::EndCombo();
        }
        Hint(BbSettings::MenuText(
            "On: output resolution and preset change without restarting, but game post-processing "
            "stays at 1080p, which is noticeably slower on Steam Deck and older GPUs. "
            "Off: everything renders at the preset resolution, and changes require a restart. Auto "
            "enables this on powerful discrete GPUs. Applies after restarting the game.",
            "Включена: разрешение вывода и пресет меняются без перезапуска, но постобработка игры "
            "остаётся в 1080p — на Steam Deck и старых видеокартах это заметно медленнее. "
            "Выключена: всё рисуется в разрешении пресета, смена — через перезапуск. Авто включает "
            "её на мощных дискретных видеокартах. Применяется после перезапуска игры."));
    }
}

void CameraSection() {
    auto& s = BbSettings::Get();
    Section("PC Camera");
    if (WholeSection() && Shown("PC Camera")) {
        ImGui::TextDisabled("%s", BbSettings::MenuText("Enable PC Camera in the launcher before starting; changes here are live."));
    }
    if (const char* label = Item("Camera FOV scale")) {
        Slider(label, s.camera_fov_scale, 1.0f, 1.5f);
    }
    if (const char* label = Item("Camera distance scale")) {
        Slider(label, s.camera_distance_scale, 0.5f, 1.5f);
    }
    if (const char* label = Item("Camera height scale")) {
        Slider(label, s.camera_height_scale, 0.5f, 1.5f);
    }
}

void CheatsSection() {
    auto& s = BbSettings::Get();
    Section("Cheats", "Читы");
    if (const char* label = Item("Blood Vials", "Флаконы крови")) {
        Cheat(label, s.cheat_vials, BbEngine::Cheats::Vials, custom_vials);
    }
    if (const char* label = Item("Quicksilver Bullets", "Ртутные пули")) {
        Cheat(label, s.cheat_bullets, BbEngine::Cheats::Bullets, custom_bullets);
        Hint(BbSettings::MenuText(
            "Changes apply live. Infinite: kept full at the normal carry limit, even from none. Custom: the count is "
            "refilled to the amount and never lowered. Off restores the game's item data and keeps the "
            "counts you have. While a cheat is on, the counts it gives are saved with your character. "
            "Do not play online with cheats on.",
            "Применяются сразу. Бесконечно: запас всегда полный, даже если предметов не было. Своё "
            "количество: запас пополняется до него и никогда не уменьшается. Выкл. возвращает данные "
            "предметов игры, а имеющееся количество остаётся. Пока чит включён, полученные предметы "
            "сохраняются вместе с персонажем. Не играйте по сети с включёнными читами."));
    }
    if (const char* label = Item("Infinite stamina", "Бесконечная выносливость")) {
        CheatToggle(label, s.cheat_stamina, BbEngine::Cheats::Stamina,
                    BbSettings::MenuText("Your stamina stays full (enemies are not affected). Off: nothing to restore.",
                                         "Ваша выносливость всегда полная (на врагов не действует). Выкл.: "
                                         "восстанавливать нечего."));
    }
    if (const char* label = Item("Free stamina out of combat", "Свободная выносливость вне боя")) {
        CheatToggle(label, s.cheat_stamina_idle, BbEngine::Cheats::Stamina,
                    BbSettings::MenuText("Stamina costs nothing, except for 8 seconds after you press R1, R2, L1 or L2 or lose "
                                         "health. Off: nothing to restore.",
                                         "Выносливость не тратится, кроме 8 секунд после нажатия R1, R2, L1 или L2 "
                                         "или потери здоровья. Выкл.: "
                                         "восстанавливать нечего."));
    }
    if (const char* label = Item("Stealth", "Скрытность")) {
        CheatToggle(label, s.cheat_stealth, BbEngine::Cheats::Stealth,
                    BbSettings::MenuText("Enemies neither see nor hear you: the game's debug flags Player Hide and "
                                         "Player Silence. Off puts the flags back as they were.",
                                         "Враги вас не видят и не слышат: отладочные флаги игры Player Hide и Player "
                                         "Silence. Выкл. возвращает флаги как были."));
    }
    if (const char* label = Item("Firearm range", "Дальность огнестрела")) {
        static const char* const ranges[] = {"Off", "150%", "200%", "300%"};
        const char* const names[] = {BbSettings::MenuText(ranges[0], "Выкл."), ranges[1], ranges[2], ranges[3]};
        CheatLevels(label, s.cheat_gun_range, BbSettings::CheatGunRanges, names, BbEngine::Cheats::GunRange,
                    BbSettings::MenuText(
                        "Bullets of the pistols, rifles, blunderbusses, cannons, Gatling Gun and the trick "
                        "weapons' guns fly farther. Not Rosmarinus, the Flamesprayer, arcane or hunter tools. "
                        "Off restores the game's bullet data.",
                        "Пули пистолетов, ружей, мушкетонов, пушек, пулемёта и огнестрела трансформируемого "
                        "оружия летят дальше. Не Розмарин, огнемёт, тайные и охотничьи инструменты. Выкл. "
                        "возвращает данные пуль игры."));
    }
    if (const char* label = Item("Keep Blood Echoes on death", "Не терять отголоски при смерти")) {
        CheatToggle(label, s.cheat_keep_echoes, BbEngine::Cheats::KeepEchoes,
                    BbSettings::MenuText("Dying keeps your Blood Echoes; the bloodstain holds none. Off restores the "
                                         "game's code. Echoes you kept stay in your save.",
                                         "При смерти отголоски остаются у вас, в пятне крови их нет. Выкл. "
                                         "возвращает код игры. Сохранённые отголоски остаются в сохранении."));
    }
    if (const char* label = Item("Blood Echo multiplier", "Множитель отголосков")) {
        static const char* const multipliers[] = {"x1", "x2", "x5", "x10"};
        const char* const names[] = {BbSettings::MenuText("x1 (off)", "x1 (выкл.)"), multipliers[1], multipliers[2],
                                     multipliers[3]};
        CheatLevels(label, s.cheat_echo_multiplier, BbSettings::CheatEchoMultipliers, names,
                    BbEngine::Cheats::EchoMultiplier,
                    BbSettings::MenuText(
                        "Blood Echoes from enemies and bosses times this. An enemy already loaded may give the "
                        "normal amount until the area loads again. x1 restores the game's data; echoes gained "
                        "stay in your save.",
                        "Отголоски за врагов и боссов умножаются. Уже загруженный враг может дать обычное "
                        "количество, пока область не загрузится заново. x1 возвращает данные игры; полученные "
                        "отголоски остаются в сохранении."));
    }
    if (const char* label = Item("No weapon wear", "Оружие не изнашивается")) {
        CheatToggle(label, s.cheat_no_durability, BbEngine::Cheats::NoDurability,
                    BbSettings::MenuText("Equipped weapons are kept at full durability. Off stops it; durability is "
                                         "saved as it is.",
                                         "Экипированное оружие всегда с полной прочностью. Выкл. прекращает это; "
                                         "прочность сохраняется как есть."));
    }
    if (const char* label = Item("Infinite consumables", "Бесконечные расходники")) {
        CheatToggle(label, s.cheat_consumables, BbEngine::Cheats::Consumables,
                    BbSettings::MenuText(
                        "Molotovs, knives, pebbles, oil urns, antidotes, sedatives, elixirs, papers, Numbing Mist, "
                        "Shining Coins and similar tools are not used up. Not Blood Vials or Quicksilver Bullets "
                        "(above), key items, materials, or Insight and Blood Echo items. Off restores the item data.",
                        "Коктейли Молотова, ножи, камешки, масло, антидоты, успокоительное, эликсиры, бумага, "
                        "онемляющий туман, блестящие монеты и подобные инструменты не расходуются. Не флаконы крови и "
                        "ртутные пули (выше), не ключевые предметы, материалы, предметы озарения и отголосков. Выкл. "
                        "возвращает данные предметов."));
    }
    if (Shown("Blood Echoes", "Отголоски крови")) {
        CheatStats();
    }
}

// The map's extras (map/map_page.cpp reads them live); only with the map on.
void MapSection() {
    if (!BbMapPage::Available()) {
        return;
    }
    auto& s = BbSettings::Get();
    Section("Map", "Карта");
    if (const char* label = Item("Pickups on the map", "Предметы на карте")) {
        Checkbox(label, s.map_pickups);
        Hint(BbSettings::MenuText(
            "Items still lying in the world, as coloured dots: red Blood Vials, purple Insight items, "
            "blue weapons and attire, gold Coldblood. Collected ones disappear. Enemy drops and hidden "
            "items are not shown.",
            "Предметы, которые ещё лежат в мире, цветными точками: красные флаконы крови, фиолетовые "
            "предметы озарения, синие оружие и одежда, золотые отголоски крови. Подобранные исчезают. "
            "Добыча с врагов и скрытые предметы не показываются."));
    }
    if (s.map_pickups || Searching()) {
        const struct {
            const char *en, *ru;
            std::atomic<bool>* value;
        } kinds[] = {
            {"Blood Vials", "Флаконы крови", &s.map_pickups_healing},
            {"Insight items", "Предметы озарения", &s.map_pickups_insight},
            {"Weapons and attire", "Оружие и одежда", &s.map_pickups_equipment},
            {"Coldblood", "Отголоски крови", &s.map_pickups_coldblood},
        };
        for (const auto& [en, ru, value] : kinds) {
            if (const char* label = Item(en, ru)) {
                ImGui::Indent();
                Checkbox(label, *value);
                ImGui::Unindent();
            }
        }
    }
    if (const char* label = Item("Boss reveal", "Открытие после босса")) {
        Checkbox(label, s.map_boss_reveal);
        Hint(BbSettings::MenuText(
            "An area's map stays hidden until its boss is dead (lamps you have lit always show).",
            "Карта области скрыта, пока её босс жив (зажжённые фонари видны всегда)."));
    }
    if (const char* label = Item("Map travel", "Перемещение по карте")) {
        Checkbox(label, s.map_travel);
        Hint(BbSettings::MenuText(
            "Select a lit lamp on the map and press again to travel there (not in boss fights, Chalice Dungeons or cutscenes).",
            "Выберите зажжённый фонарь на карте и нажмите ещё раз, чтобы переместиться (не в бою с боссом, подземельях Чаши и роликах)."));
    }
    if (const char* label = Item("NPC conversation sites", "Места разговоров с NPC")) {
        const char* modes[] = {BbSettings::MenuText("All", "Все"),
                               BbSettings::MenuText("New dialogue only", "Только новые разговоры"),
                               BbSettings::MenuText("None", "Нет")};
        int mode = std::clamp(s.map_npcs.load(), 0, 2);
        if (ImGui::Combo(label, &mode, modes, 3)) {
            Store(s.map_npcs, mode, true);
        }
        Hint(BbSettings::MenuText(
            "New dialogue only covers a few early conversations so far (Gilbert, Eileen's first ones); the "
            "others are hidden in that mode.",
            "«Только новые» пока знает лишь несколько ранних разговоров (Гилберт, первые разговоры Эйлин); "
            "остальные в этом режиме скрыты."));
    }
}

void MouseSection();

void FpsSection() {
    auto& s = BbSettings::Get();
    // Live FPS (visy 0.7.8, Mrsuss60's clock; engine/live_clock.cpp): on/off after a restart, the target at once.
    Section("Live FPS", "Живой FPS");
    if (const char* label = Item("Live FPS clock (after a restart)", "Живой FPS (после перезапуска)")) {
        Checkbox(label, s.live_fps);
        Hint(BbSettings::MenuText(
            "The game steps by each frame's measured time with the \"60 FPS++ (Deltatime)\" patch instead of the "
            "native frame rate: cloth, animation and moving platforms follow the real frame time. On by default; the "
            "game's own 30 FPS never uses it.",
            "Игра шагает по измеренному времени кадра с патчем «60 FPS++ (Deltatime)» вместо родной частоты. "
            "Ткань, анимация и платформы следуют реальному времени кадра. Вкл. по умолчанию; при 30 FPS не "
            "используется."));
    }
    if (const char* label = Item("Smooth menus and titles (after a restart)", "Плавные меню и титры (после перезапуска)")) {
        Checkbox(label, s.smooth_menus);
        Hint(BbSettings::MenuText(
            "The game's menus, area titles and boss banners move at your frame rate instead of 30 steps a second. "
            "Their motion shows up to 1/30 s later. Off by default; does nothing at 30 FPS.",
            "Меню, названия областей и надписи о победе движутся с вашей частотой кадров, а не 30 шагами в секунду. "
            "Их движение видно до 1/30 с позже. Выкл. по умолчанию; при 30 FPS ничего не меняет."));
    }
    if (BbEngine::LiveClock::Active() || Searching()) {
        if (const char* label = Item("Target frame rate", "Целевой FPS")) {
            static constexpr int targets[] = {30, 60, 90, 120, 144, 0}; // 0: uncapped (the clock's 240 ceiling)
            const char* names[] = {"30", "60", "90", "120", "144",
                                   BbSettings::MenuText("Uncapped (240)", "Без лимита (240)")};
            int index = 1;
            for (int i = 0; i < int(std::size(targets)); ++i)
                if (targets[i] == s.target_fps.load()) index = i;
            if (ImGui::Combo(label, &index, names, int(std::size(names)))) Store(s.target_fps, targets[index], true);
            Hint(BbSettings::MenuText("At once. The display's refresh still limits it (60 and 90 FPS starts pace the "
                                      "game at that refresh).",
                                      "Сразу. Частота экрана всё равно ограничивает (старт на 60 и 90 FPS идёт с этой "
                                      "частотой)."));
        }
    }
    Section("FPS counter", "Счётчик FPS");
    if (const char* label = Item("FPS counter in corner", "Счётчик FPS в углу")) {
        Checkbox(label, s.show_fps);
    }
    if (const char* label = Item("Note while shaders build", "Надпись при сборке шейдеров")) {
        Checkbox(label, s.show_compile_note);
        Hint(BbSettings::MenuText(
            "Shows \"Building shaders\" in a corner while the game builds shaders for a place it "
            "shows for the first time. A stutter with this note is shader building and is gone on "
            "the next visit; one without it is loading.",
            "Показывает «Сборка шейдеров» в углу, пока игра собирает шейдеры для места, которое "
            "показывает впервые. Рывок с этой надписью — сборка шейдеров, при следующем посещении "
            "его не будет; без неё — загрузка."));
    }
    if (!s.show_fps && !Searching()) {
        MouseSection();
        return;
    }
    ImGui::Indent();
    ImGui::PushID("fps_counter");
    if (const char* label = Item("Frame rate", "Частота кадров")) {
        Checkbox(label, s.show_fps_rate);
    }
    if (const char* label = Item("Frame time", "Время кадра")) {
        Checkbox(label, s.show_fps_frame_time);
    }
    if (const char* label = Item("Upscaler", "Апскейлер")) {
        Checkbox(label, s.show_fps_upscaler);
    }
    if (const char* label = Item("CPU usage", "Загрузка ЦП")) {
        Checkbox(label, s.show_fps_cpu);
    }
    if (const char* label = Item("GPU usage", "Загрузка ГП")) {
        Checkbox(label, s.show_fps_gpu);
    }
    if (const char* label = Item("Video memory", "Видеопамять")) {
        Checkbox(label, s.show_fps_vram);
        Hint(BbSettings::MenuText(
            "A line under the counter, read once a second: VRAM is the video memory the driver counts for "
            "the game, the part in brackets the texture cache that is freed when memory runs short, and "
            "Shared the system memory the graphics card uses, as Task Manager's dedicated and shared columns.",
            "Строка под счётчиком, раз в секунду: VRAM — видеопамять, которую драйвер считает за игрой, в "
            "скобках — часть кэша текстур, освобождаемая при нехватке памяти, Shared — системная память, "
            "которую использует видеокарта, как выделенная и общая память в диспетчере задач."));
    }
    if (const char* label = Item("Clock", "Часы")) {
        Checkbox(label, s.show_fps_clock);
    }
    if (const char* label = Item("Position", "Положение")) {
        const char* positions[] = {BbSettings::MenuText("Top right", "Сверху справа"),
                                   BbSettings::MenuText("Top left", "Сверху слева"),
                                   BbSettings::MenuText("Bottom right", "Снизу справа"),
                                   BbSettings::MenuText("Bottom left", "Снизу слева"),
                                   BbSettings::MenuText("Top centre", "Сверху по центру")};
        static_assert(std::size(positions) == BbSettings::FpsPositionCount);
        int position = std::clamp(s.fps_position.load(), 0, BbSettings::FpsPositionCount - 1);
        if (ImGui::Combo(label, &position, positions, BbSettings::FpsPositionCount)) {
            Store(s.fps_position, position, true);
        }
    }
    if (const char* label = Item("Size", "Размер")) {
        float scale = s.fps_scale;
        if (ImGui::SliderFloat(label, &scale, 0.75f, 2.0f, "%.2fx")) {
            Store(s.fps_scale, scale, true);
        }
    }
    const auto edit_colour = [](const char* label, std::atomic<unsigned>& rgb) {
        const unsigned v = rgb;
        float c[3] = {float((v >> 16) & 0xFF) / 255.0f, float((v >> 8) & 0xFF) / 255.0f,
                      float(v & 0xFF) / 255.0f};
        if (ImGui::ColorEdit3(label, c, ImGuiColorEditFlags_NoInputs)) {
            const auto byte = [](float f) { return unsigned(std::lround(std::clamp(f, 0.0f, 1.0f) * 255.0f)); };
            Store(rgb, (byte(c[0]) << 16) | (byte(c[1]) << 8) | byte(c[2]), true);
        }
    };
    if (const char* label = Item("Text colour", "Цвет текста")) {
        edit_colour(label, s.fps_text_color);
    }
    if (const char* label = Item("Text opacity", "Непрозрачность текста")) {
        float text_opacity = s.fps_text_opacity;
        if (ImGui::SliderFloat(label, &text_opacity, 0.1f, 1.0f, "%.2f")) {
            Store(s.fps_text_opacity, text_opacity, true);
        }
    }
    if (const char* label = Item("Background colour", "Цвет фона")) {
        edit_colour(label, s.fps_bg_color);
    }
    if (const char* label = Item("Background opacity", "Непрозрачность фона")) {
        float opacity = s.fps_bg_opacity;
        if (ImGui::SliderFloat(label, &opacity, 0.0f, 1.0f, "%.2f")) {
            Store(s.fps_bg_opacity, opacity, true);
        }
    }
    if (const char* label = Item("Border", "Рамка")) {
        Checkbox(label, s.fps_border);
    }
    ImGui::PopID();
    ImGui::Unindent();
    MouseSection();
}

void MouseSection() {
    auto& s = BbSettings::Get();
    Section("Mouse", "Мышь");
    if (const char* label = Item("Hide mouse cursor", "Скрывать курсор мыши")) {
        Checkbox(label, s.hide_cursor);
        Hint(BbSettings::MenuText("Hidden 2 seconds after the mouse stops moving; moving it brings it back.",
                                  "Скрывается через 2 секунды после остановки мыши; движение возвращает его."));
    }
}

enum Tab : int { TabUpscaling, TabDisplay, TabPicture, TabGameplay, TabInterface, TabCount };

const char* TabTitle(int tab) {
    switch (tab) {
    case TabUpscaling: return BbSettings::MenuText("Upscaling", "Апскейлинг");
    case TabDisplay: return BbSettings::MenuText("Display", "Экран");
    case TabPicture: return BbSettings::MenuText("Picture", "Изображение");
    case TabGameplay: return BbSettings::MenuText("Gameplay", "Игра");
    default: return BbSettings::MenuText("Interface", "Интерфейс");
    }
}

void DrawTab(int tab) {
    tab_title = TabTitle(tab);
    ImGui::PushID(tab);
    switch (tab) {
    case TabUpscaling:
        UpscalerSection();
        DlssSection();
        Fsr3Section();
        MaskSection();
        OptiScalerSection();
        break;
    case TabDisplay:
        OutputSection();
        HdrSection();
        break;
    case TabPicture:
        PictureSection();
        EffectsSection();
        break;
    case TabGameplay:
        CameraSection();
        CheatsSection();
        break;
    default:
        FpsSection();
        MapSection();
        break;
    }
    section_title = nullptr;
    ImGui::PopID();
}

int current_tab = TabUpscaling;
int pending_tab = -1;

void Menu() {
    auto& s = BbSettings::Get();
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImVec2 pos(viewport->WorkPos.x + 40.0f * base_scale, viewport->WorkPos.y + 40.0f * base_scale);
    if (s.menu_x >= 0.0f && s.menu_y >= 0.0f) {
        const float margin = 80.0f * base_scale;
        pos.x = viewport->WorkPos.x +
                std::clamp(s.menu_x * viewport->WorkSize.x, 0.0f, std::max(viewport->WorkSize.x - margin, 0.0f));
        pos.y = viewport->WorkPos.y +
                std::clamp(s.menu_y * viewport->WorkSize.y, 0.0f, std::max(viewport->WorkSize.y - margin, 0.0f));
    }
    static int last_frame = -2;
    static float window_top = 0.0f;
    const float min_height = 240.0f * base_scale;
    const float bottom = viewport->WorkPos.y + viewport->WorkSize.y - 8.0f * base_scale;
    pos.y = std::min(pos.y, std::max(viewport->WorkPos.y, bottom - min_height));
    const bool appearing = ImGui::GetFrameCount() != last_frame + 1;
    const float top = appearing ? pos.y : window_top;
    const float max_height = std::max(min_height, bottom - top);
    ImGui::SetNextWindowSizeConstraints(ImVec2(360.0f * base_scale, min_height), ImVec2(FLT_MAX, max_height));
    ImGui::SetNextWindowPos(pos, ImGuiCond_Appearing);
    ImGui::SetNextWindowSize(ImVec2(640.0f * base_scale, std::min(max_height, 820.0f * base_scale)),
                             ImGuiCond_Appearing);
    bool keep_open = true;
    const char* title = BbSettings::MenuText("Bloodborne - Graphics  (Insert / L3+R3)###bbport_settings",
                                             "Bloodborne — настройки  (Insert / L3+R3)###bbport_settings");
    std::string keyed_title;
    if (CurrentMenuKey().resolved.scancode != BbMenuKey::kInsert) {
        keyed_title = WithMenuKey(title);
        title = keyed_title.c_str();
    }
    if (!ImGui::Begin(
            title,
            &keep_open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        ImGui::End();
        return;
    }
    last_frame = ImGui::GetFrameCount();
    window_top = ImGui::GetWindowPos().y;
    if (!ImGui::IsWindowAppearing() && viewport->WorkSize.x > 0.0f && viewport->WorkSize.y > 0.0f) {
        const ImVec2 at = ImGui::GetWindowPos();
        const float fx = (at.x - viewport->WorkPos.x) / viewport->WorkSize.x;
        const float fy = (at.y - viewport->WorkPos.y) / viewport->WorkSize.y;
        if (std::abs(at.x - pos.x) >= 1.0f || std::abs(at.y - pos.y) >= 1.0f) {
            s.menu_x = fx;
            s.menu_y = fy;
            dirty = true;
        }
    }

    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_F, ImGuiInputFlags_RouteGlobal)) {
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##search", BbSettings::MenuText("Search settings (Ctrl+F)", "Поиск настроек (Ctrl+F)"),
                             search_text, sizeof(search_text), ImGuiInputTextFlags_EscapeClearsAll);
    search_query = Fold(search_text);

    // The menu's language follows the launcher's (bbport.ini menu_language, set by the launcher): no picker here.
    ImGui::Text(BbSettings::MenuText("%.0f FPS  (%.1f ms)", "%.0f FPS  (%.1f мс)"),
                frame_ms_avg > 0.0f ? 1000.0f / frame_ms_avg : 0.0f, frame_ms_avg);

    if (!Searching()) {
        const bool previous = ImGui::IsKeyPressed(ImGuiKey_GamepadL2, false) ||
                              ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_PageUp, ImGuiInputFlags_RouteGlobal);
        const bool next = ImGui::IsKeyPressed(ImGuiKey_GamepadR2, false) ||
                          ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_PageDown, ImGuiInputFlags_RouteGlobal);
        if (previous != next) {
            pending_tab = (current_tab + (next ? 1 : TabCount - 1)) % TabCount;
        }
    }
    static float footer_height = 0.0f;
    const ImVec2 page(0.0f, -std::max(footer_height, ImGui::GetFrameHeightWithSpacing() * 2.0f));
    shown_items = 0;
    if (!Searching()) {
        if (ImGui::BeginTabBar("##tabs")) {
            for (int tab = 0; tab < TabCount; ++tab) {
                const std::string label = std::string(TabTitle(tab)) + "###tab" + std::to_string(tab);
                const ImGuiTabItemFlags flags = tab == pending_tab ? ImGuiTabItemFlags_SetSelected : 0;
                if (ImGui::BeginTabItem(label.c_str(), nullptr, flags)) {
                    current_tab = tab;
                    if (ImGui::BeginChild("##page", page, ImGuiChildFlags_NavFlattened)) {
                        DrawTab(tab);
                    }
                    ImGui::EndChild();
                    ImGui::EndTabItem();
                }
            }
            // The map (step 4b): only with baked maps (BB_MAP_DIR); not in L2 / R2 cycling or search.
            if (BbMapPage::Available() &&
                ImGui::BeginTabItem((std::string(BbSettings::MenuText("Map", "Карта")) + "###tabmap").c_str())) {
                if (ImGui::BeginChild("##map", page)) {
                    BbMapPage::Draw(base_scale);
                }
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        pending_tab = -1;
    } else {
        if (ImGui::BeginChild("##results", page, ImGuiChildFlags_NavFlattened)) {
            for (int tab = 0; tab < TabCount; ++tab) {
                DrawTab(tab);
            }
            if (shown_items == 0) {
                ImGui::TextDisabled(BbSettings::MenuText("Nothing matches \"%s\"", "Ничего не найдено по «%s»"),
                                    search_text);
            }
        }
        ImGui::EndChild();
    }

    const float footer_top = ImGui::GetCursorPosY();
    bool restart =
        s.object_motion != s.startup_object_motion || s.model_lod != s.startup_model_lod ||
        s.texture_quality != s.startup_texture_quality ||
        s.graphics_shadow_resolution != s.startup_shadow_resolution ||
        s.graphics_local_shadow_resolution != s.startup_local_shadow_resolution ||
        s.graphics_motion_blur_quality != s.startup_motion_blur_quality ||
        (s.graphics_ao_quality != s.startup_ao_quality &&
         (s.effects[BbSettings::EffectGtao] || s.startup_effects[BbSettings::EffectGtao])) ||
        (s.graphics_smooth_normals != s.startup_smooth_normals &&
         (s.effects[BbSettings::EffectGtao] || s.startup_effects[BbSettings::EffectGtao] ||
          s.effects[BbSettings::EffectGi] || s.startup_effects[BbSettings::EffectGi])) ||
        s.live_resolution != s.startup_live_resolution ||
        BbHdrLive::NeedsRestart(s.hdr, s.startup_hdr, s.hdr_live_blocked.load(), s.startup_psychov30) ||
        ((s.hdr_mode == BbSettings::HdrModePsychoV30) != s.startup_psychov30) ||
        BbSettings::ResolutionNeedsRestart();
    for (int e = 0; e < BbSettings::EffectCount; ++e) {
        restart |= BbSettings::EffectChangeNeedsRestart(e, s.effects[e], s.startup_effects[e]);
    }
    restart |= Vulkan::OptiScaler::Detect().loaded &&
               (s.optiscaler_compat != s.startup_optiscaler.compat ||
                s.optiscaler_ngx_lock != s.startup_optiscaler.ngx_lock ||
                s.optiscaler_clean_thread != s.startup_optiscaler.clean_thread ||
                s.optiscaler_sync_submit != s.startup_optiscaler.sync_submit);
    if (restart) {
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "%s",
                           BbSettings::MenuText("Changes apply after restarting the game",
                                                "Изменения применятся после перезапуска игры"));
        ImGui::SameLine();
        if (ImGui::Button(
                BbSettings::MenuText("Apply and restart game", "Применить и перезапустить игру"))) {
            BbSettings::Save();
            runtime_restart();
        }
    }
    if (ImGui::Button(BbSettings::MenuText("Close", "Закрыть"))) {
        keep_open = false;
    }
    static bool quit_armed = false;
    ImGui::SameLine();
    const std::string quit_label =
        std::string(quit_armed ? BbSettings::MenuText("Press again to quit", "Нажмите ещё раз")
                               : BbSettings::MenuText("Quit game", "Выйти из игры")) + "###quit";
    if (ImGui::Button(quit_label.c_str())) {
        if (quit_armed) {
            SDL_Event quit{};
            quit.type = SDL_EVENT_QUIT;
            SDL_PushEvent(&quit);
        }
        quit_armed = !quit_armed;
    }
    if (quit_armed && !ImGui::IsItemHovered() && !ImGui::IsItemFocused()) {
        quit_armed = false;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", BbSettings::MenuText("Settings are saved to bbport.ini",
                                             "Настройки сохраняются в bbport.ini"));
    ImGui::PushTextWrapPos();
    ImGui::TextDisabled("%s", BbSettings::MenuText(
                                  "Tabs: L2 / R2 or Ctrl+PgUp / Ctrl+PgDn. Search: Ctrl+F, Esc clears it. "
                                  "A setting's (?) also shows while it is selected.",
                                  "Вкладки: L2 / R2 или Ctrl+PgUp / Ctrl+PgDn. Поиск: Ctrl+F, Esc очищает. "
                                  "Подсказка (?) видна и когда настройка выбрана."));
    ImGui::PopTextWrapPos();
    footer_height = ImGui::GetCursorPosY() - footer_top + ImGui::GetStyle().ItemSpacing.y;
    ImGui::End();
    if (!keep_open) {
        SetOpen(false);
    }
}

ImVec2 fps_box_min{}, fps_box_max{};

std::mutex compile_note_mutex;
bool compile_note_primed = false;
u64 compile_note_seen_ns = 0, compile_note_burst_ns = 0;
u32 compile_note_seen = 0, compile_note_burst = 0;
std::chrono::steady_clock::time_point compile_note_last{};

bool CompileNoteActive() {
    if (!BbSettings::Get().show_compile_note) {
        return false;
    }
    const u64 ns = Vulkan::g_bb_compile_ns_total.load(std::memory_order_relaxed);
    const u32 count = Vulkan::g_bb_compiles_total.load(std::memory_order_relaxed);
    const auto now = std::chrono::steady_clock::now();
    std::scoped_lock lock{compile_note_mutex};
    if (!compile_note_primed) {
        compile_note_primed = true;
        compile_note_seen_ns = ns;
        compile_note_seen = count;
        return false;
    }
    if (ns != compile_note_seen_ns) {
        if (now - compile_note_last > std::chrono::seconds(2)) {
            compile_note_burst_ns = 0;
            compile_note_burst = 0;
        }
        compile_note_burst_ns += ns - compile_note_seen_ns;
        compile_note_burst += count - compile_note_seen;
        compile_note_seen_ns = ns;
        compile_note_seen = count;
        compile_note_last = now;
    }
    return compile_note_burst_ns >= 30'000'000ull &&
           now - compile_note_last < std::chrono::milliseconds(1500);
}

// The map's note (map/map_page.h NoteText): the maps still being made, or ready. Top centre, where
// the game's HUD has nothing.
void MapNote(const char* text) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
                                   viewport->WorkPos.y + 12.0f * base_scale),
                            ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.7f);
    ImGui::Begin("##map_note", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
    ImGui::TextUnformatted(text);
    ImGui::End();
}

// A damaged game copy (runtime_file.c note_damaged, clinic NW-9c4f91d): the game keeps reopening an empty or
// cut-short file behind a loading screen that never ends, so while that screen is up the note names the file and
// what to do. Upper middle, above the loading screen's own text. A file known to hold its load for ever (the game cannot
// safely go on without it) is named wherever the game stands: it may be the world around the player that waits.
const char* DamagedFileShown() {
    const char* damaged = runtime_file_damaged();
    return damaged && (runtime_file_damaged_certain() || BbEngine::Loading::ScreenUp()) ? damaged : nullptr;
}

// A damaged picture file the game goes on without: one short line per file and session, top centre like the map's note, never
// over a loading screen or a cutscene (one it was cut off by shows it again in full). The first four; the log has them all.
const char* SkippedFileText() {
    constexpr unsigned kMostShown = 4;
    constexpr auto kShownFor = std::chrono::seconds(8);
    static unsigned next = 0;
    static std::string text;
    static std::chrono::steady_clock::time_point until{};
    const char* name = next < kMostShown ? runtime_file_skipped(next) : nullptr;
    if (text.empty() && !name) return nullptr;
    const auto now = std::chrono::steady_clock::now();
    if (BbEngine::Loading::ScreenUp() || coop::CutscenePlaying() || BbMapPage::NoteText()) {
        until = now + kShownFor;
        return nullptr;
    }
    if (!text.empty() && now < until) return text.c_str();
    text.clear();
    if (!name) return nullptr;
    ++next;
    text = BbSettings::MenuText("A game file is damaged: %s. Repair or copy the game again.",
                                "Файл игры повреждён: %s. Исправьте или скопируйте игру заново.");
    if (const auto at = text.find("%s"); at != std::string::npos) text.replace(at, 2, name);
    until = now + kShownFor;
    std::printf("Overlay: the damaged file note is up (%s)\n", name);
    return text.c_str();
}

void DamagedFileNote(const char* guest) {
    const char* shown = std::strncmp(guest, "/app0/", 6) ? guest : guest + 6;
    static bool logged = false;
    if (!logged) {
        logged = true;
        std::printf("Overlay: the incomplete game copy note is up (%s)\n", shown);
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
                                   viewport->WorkPos.y + viewport->WorkSize.y * 0.18f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.85f);
    ImGui::Begin("##damaged_file", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 34.0f);
    ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.35f, 1.0f), "%s",
                       BbSettings::MenuText("The game copy is incomplete", "Копия игры неполная"));
    ImGui::Separator();
    ImGui::TextUnformatted(BbSettings::MenuText(
        "This game file is empty or cut short, so the area that needs it can never finish loading:",
        "Этот файл игры пуст или обрезан, поэтому область, которой он нужен, никогда не загрузится:"));
    ImGui::TextUnformatted(shown);
    ImGui::TextUnformatted(BbSettings::MenuText(
        "Quit the game and copy the game folder again from your dump (base game plus the 1.09 update).",
        "Выйдите из игры и скопируйте папку игры заново из дампа (игра и обновление 1.09)."));
    ImGui::PopTextWrapPos();
    ImGui::End();
}

void CompileNote() {
    u32 burst;
    {
        std::scoped_lock lock{compile_note_mutex};
        burst = compile_note_burst;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float pad = 12.0f * base_scale;
    const bool beside_counter = fps_box_max.x > fps_box_min.x;
    const bool bottom = beside_counter && fps_box_min.y > viewport->WorkPos.y + viewport->WorkSize.y * 0.5f;
    const float x = beside_counter ? fps_box_max.x : viewport->WorkPos.x + viewport->WorkSize.x - pad;
    const float y = !beside_counter ? viewport->WorkPos.y + pad
                    : bottom        ? fps_box_min.y - pad * 0.5f
                                    : fps_box_max.y + pad * 0.5f;
    ImGui::SetNextWindowPos(ImVec2(x, y), ImGuiCond_Always, ImVec2(1.0f, bottom ? 1.0f : 0.0f));
    ImGui::SetNextWindowBgAlpha(0.55f);
    ImGui::Begin("##compile_note", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoFocusOnAppearing);
    ImGui::Text("%s (%u)", BbSettings::MenuText("Building shaders", "Сборка шейдеров"), burst);
    ImGui::End();
}

void FpsCounter() {
    const auto& s = BbSettings::Get();
    char text[160 + BbEngine::ClockLine::kTextSize + BbEngine::VramLine::kTextSize + 8];
    int n = 0;
    // DLSS's and AMD's swapchains show their generated frames themselves, past this overlay, which then is
    // drawn once a game frame: the rate on screen is the one they report (frame_gen_shown_fps; 0 with the
    // built-in FSR 3.1 frame generation, whose every shown frame comes through Render).
    const float drawn = frame_ms_avg > 0.0f ? 1000.0f / frame_ms_avg : 0.0f;
    const float reported = s.frame_gen_active ? s.frame_gen_shown_fps.load() : 0.0f;
    const float fps = reported > 0.0f ? reported : drawn;
    if (s.show_fps_rate) {
        n += std::snprintf(text + n, sizeof(text) - n, "%.0f FPS", fps);
        if (s.frame_gen_active) {
            const float game = s.frame_gen_game_fps.load();
            n += std::snprintf(text + n, sizeof(text) - n, " (game %.0f, frame gen %.0fx", game,
                               game > 0.0f ? fps / game : 2.0f);
            // Built-in FSR 3.1 (Lantern a4b92fcc6): the share of generated frames that were shown.
            const float reached = s.frame_gen_reached_pct.load();
            if (BbSettings::BuiltInFsr3FrameGen(s) && reached >= 0.0f) {
                n += std::snprintf(text + n, sizeof(text) - n, ", %.0f%% generated shown", reached);
            }
            n += std::snprintf(text + n, sizeof(text) - n, ")");
        }
    }
    if (s.show_fps_frame_time) {
        n += std::snprintf(text + n, sizeof(text) - n, "%s%.1f ms", n ? "  " : "", fps > 0.0f ? 1000.0f / fps : 0.0f);
    }
    if (s.show_fps_upscaler) {
        n += std::snprintf(text + n, sizeof(text) - n, "%s%s", n ? "  " : "",
                           BbSettings::UpscalerName(s.upscaler));
    }
    if (s.show_fps_cpu || s.show_fps_gpu) {
        const BbUsage::Sample use = BbUsage::Get(s.show_fps_cpu, s.show_fps_gpu);
        if (s.show_fps_cpu && use.cpu >= 0.0f) {
            n += std::snprintf(text + n, sizeof(text) - n, "%sCPU %.0f%%", n ? "  " : "", use.cpu);
        }
        if (s.show_fps_gpu && use.gpu >= 0.0f) {
            n += std::snprintf(text + n, sizeof(text) - n, "%sGPU %.0f%%", n ? "  " : "", use.gpu);
        }
    }
    static char clock_line[BbEngine::ClockLine::kTextSize] = "";
    static BbEngine::VramLine::Clock clock_reading;
    if (s.show_fps_clock) {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now().time_since_epoch()).count();
        if (BbEngine::VramLine::Due(clock_reading, std::int64_t(ms))) {
            BbEngine::ClockLine::FormatNow(clock_line, sizeof(clock_line), std::time(nullptr));
        }
        if (clock_line[0] && n < int(sizeof(text))) {
            n += std::snprintf(text + n, sizeof(text) - n, "%s%s", n ? "  " : "", clock_line);
        }
    } else {
        clock_reading = {};
        clock_line[0] = '\0';
    }
    static char vram_line[BbEngine::VramLine::kTextSize] = "";
    static BbEngine::VramLine::Clock vram_clock;
    if (s.show_fps_vram) {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now().time_since_epoch()).count();
        if (BbEngine::VramLine::Due(vram_clock, std::int64_t(ms))) {
            u64 vram = 0, cache = 0, shared = 0;
            vram_line[0] = '\0';
            if (Vulkan::VideoMemoryGlance(vram, cache, shared)) {
                BbEngine::VramLine::Format(vram_line, sizeof(vram_line), vram, cache, shared);
            }
        }
        if (vram_line[0] && n < int(sizeof(text))) {
            n += std::snprintf(text + n, sizeof(text) - n, "%s%s", n ? "\n" : "", vram_line);
        }
    } else {
        vram_clock = {};
        vram_line[0] = '\0';
    }
    if (n == 0) {
        return;
    }
    static char shown[sizeof(text)] = "";
    static auto shown_at = std::chrono::steady_clock::time_point{};
    const auto now = std::chrono::steady_clock::now();
    if (shown[0] == '\0' || now - shown_at >= std::chrono::milliseconds(500)) {
        std::memcpy(shown, text, sizeof(text));
        shown_at = now;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float pad = 12.0f * base_scale;
    const int position = std::clamp(s.fps_position.load(), 0, BbSettings::FpsPositionCount - 1);
    const bool right = position == BbSettings::FpsTopRight || position == BbSettings::FpsBottomRight;
    const bool bottom = position == BbSettings::FpsBottomRight || position == BbSettings::FpsBottomLeft;
    const bool centre = position == BbSettings::FpsTopCentre;
    const float x = centre  ? viewport->WorkPos.x + viewport->WorkSize.x * 0.5f
                    : right ? viewport->WorkPos.x + viewport->WorkSize.x - pad
                            : viewport->WorkPos.x + pad;
    const float y = bottom ? viewport->WorkPos.y + viewport->WorkSize.y - pad : viewport->WorkPos.y + pad;
    const float pivot = centre ? 0.5f : right ? 1.0f : 0.0f;
    // The box fits its text: it grows at once and shrinks after two seconds of shorter text (fps_box.h).
    static ImFont* text_font = nullptr;
    static float text_size = 0.0f;
    static float text_scale = 1.0f;
    static BbEngine::FpsBox::Fit fit;
    const float scale = std::clamp(s.fps_scale.load(), 0.75f, 2.0f);
    if (text_font && text_size > 0.0f) {
        const float size = text_size * scale / text_scale;
        const float text_width = text_font->CalcTextSizeA(size, FLT_MAX, 0.0f, shown).x;
        const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
        const float width = BbEngine::FpsBox::Width(fit, size_t(size * 64.0f), std::strlen(shown), text_width,
                                                    ImGui::GetStyle().WindowPadding.x, std::int64_t(now_ms));
        ImGui::SetNextWindowPos(ImVec2(BbEngine::FpsBox::Left(x, width, pivot), y), ImGuiCond_Always,
                                ImVec2(0.0f, bottom ? 1.0f : 0.0f));
        ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.0f), ImVec2(width, FLT_MAX));
    } else {
        ImGui::SetNextWindowPos(ImVec2(x, y), ImGuiCond_Always, ImVec2(pivot, bottom ? 1.0f : 0.0f));
    }
    const auto colour = [](unsigned rgb, float alpha) {
        return ImVec4(float((rgb >> 16) & 0xFF) / 255.0f, float((rgb >> 8) & 0xFF) / 255.0f,
                      float(rgb & 0xFF) / 255.0f, alpha);
    };
    ImGui::PushStyleColor(ImGuiCol_WindowBg, colour(s.fps_bg_color, s.fps_bg_opacity));
    ImGui::PushStyleColor(ImGuiCol_Text, colour(s.fps_text_color, std::clamp(s.fps_text_opacity.load(), 0.1f, 1.0f)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, s.fps_border ? 1.0f : 0.0f);
    ImGui::Begin("##fps", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoFocusOnAppearing);
    ImGui::SetWindowFontScale(scale);
    text_font = ImGui::GetFont();
    text_size = ImGui::GetFontSize();
    text_scale = scale;
    ImGui::TextUnformatted(shown);
    fps_box_min = ImGui::GetWindowPos();
    fps_box_max = ImVec2(fps_box_min.x + ImGui::GetWindowWidth(), fps_box_min.y + ImGui::GetWindowHeight());
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
}

void TextPrompt() {
    std::string title, text;
    std::vector<std::string> choices;
    int selected = -1;
    std::vector<std::string> tabs;
    int tab = 0;
    {
        std::scoped_lock lock{prompt_mutex};
        tabs = prompt_tabs;
        tab = prompt_tab;
        title = prompt_title;
        text = prompt_text;
        choices = prompt_choices;
        selected = prompt_selected;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
                                   viewport->WorkPos.y + viewport->WorkSize.y * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowBgAlpha(0.9f);
    ImGui::Begin("##textprompt", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoFocusOnAppearing);
    ImGui::TextUnformatted(title.c_str());
    ImGui::Separator();
    if (!tabs.empty()) {  // the community list's categories (L1 / R1, Left / Right)
        ImGui::TextDisabled("<");
        for (std::size_t i = 0; i < tabs.size(); ++i) {
            ImGui::SameLine();
            const bool on = int(i) == tab;
            ImGui::TextColored(on ? ImVec4(1.0f, 0.88f, 0.45f, 1.0f) : ImVec4(0.6f, 0.6f, 0.6f, 1.0f), on ? "[%s]" : " %s ", tabs[i].c_str());
        }
        ImGui::SameLine();
        ImGui::TextDisabled(">");
        ImGui::Separator();
    }
    if (!choices.empty()) {
        // The party's Chalice glyphs to pick from (docs/party/chalice.md 11): Up / Down, Enter; typing a code still works.
        // A long list (the community glyphs) shows a window of rows around the pick, with the position.
        constexpr std::size_t kRows = 14;
        std::size_t from = 0, to = choices.size();
        if (choices.size() > kRows) {
            const std::size_t at = selected < 0 ? 0 : std::size_t(selected);
            from = at > kRows / 2 ? at - kRows / 2 : 0;
            if (from + kRows > choices.size()) from = choices.size() - kRows;
            to = from + kRows;
            ImGui::TextDisabled("%zu / %zu   (PageUp / PageDown%s jump ten)", at + 1, choices.size(), tabs.empty() ? " or L1 / R1" : "");
        }
        for (std::size_t i = from; i < to; ++i) {
            const bool on = int(i) == selected;
            ImGui::TextColored(on ? ImVec4(1.0f, 0.88f, 0.45f, 1.0f) : ImVec4(0.78f, 0.78f, 0.78f, 1.0f), "%s %s",
                               on ? ">" : " ", choices[i].c_str());
        }
        ImGui::Separator();
    }
    ImGui::Text("%s_", text.c_str());
    ImGui::Separator();
    if (!choices.empty()) {
        ImGui::TextUnformatted(tabs.empty() ? "Keyboard: Up / Down pick, or type a code, Enter = OK, Esc = cancel"
                                            : "Keyboard: Up / Down pick, Left / Right category, or type a code, Enter = OK, Esc = cancel");
        ImGui::TextUnformatted(tabs.empty() ? "Controller: D-pad pick, Cross (A) = OK, Circle (B) = cancel"
                                            : "Controller: D-pad Up / Down pick, L1 / R1 category, Cross (A) = OK, Circle (B) = cancel");
    } else {
        ImGui::TextUnformatted(BbSettings::MenuText("Keyboard: type, Backspace = delete, Enter = OK, Esc = cancel"));
    }
    ImGui::End();
}

}

void SetTextChoices(const std::vector<std::string>& lines, int selected, const std::vector<std::string>& tabs, int tab) {
    std::scoped_lock lock{prompt_mutex};
    prompt_tabs = tabs;
    prompt_tab = tab;
    prompt_choices = lines;
    prompt_selected = selected;
}

void SetTextPrompt(bool active, const std::string& prompt, const std::string& text) {
    {
        std::scoped_lock lock{prompt_mutex};
        prompt_title = prompt;
        prompt_text = text;
    }
    prompt_active = active;
}

enum class OverlayKeys { Both, Insert, Off };
static OverlayKeys MenuKeys() {
    static const OverlayKeys keys = [] {
        const char* env = std::getenv("BB_OVERLAY_KEYS");
        const std::string value = env ? env : "";
        return value == "off" ? OverlayKeys::Off : value == "insert" ? OverlayKeys::Insert : OverlayKeys::Both;
    }();
    return keys;
}

void Init(const Vulkan::Instance& instance, vk::Format format, u32 image_count) {
    std::scoped_lock lock{imgui_mutex};
    if (initialized) {
        return;
    }
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigDebugHighlightIdConflicts = false;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    io.BackendPlatformName = "lantern";

    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 6.0f;
    style.FrameRounding = 4.0f;
    style.GrabRounding = 4.0f;
    style.Colors[ImGuiCol_WindowBg].w = 0.92f;

    ImFontConfig font_config;
    font_config.FontDataOwnedByAtlas = false;
    io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(bb_font_ttf),
                                   int(bb_font_ttf_end - bb_font_ttf), 18.0f, &font_config);
    ImFontConfig cjk_config;
    cjk_config.FontDataOwnedByAtlas = false;
    cjk_config.MergeMode = true;
    io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(bb_font_cjk),
                                   int(bb_font_cjk_end - bb_font_cjk), 18.0f, &cjk_config);

    const vk::Instance vk_instance = instance.GetInstance();
    ImGui_ImplVulkan_LoadFunctions(
        instance.ApiVersion(),
        [](const char* name, void* user) {
            return VULKAN_HPP_DEFAULT_DISPATCHER.vkGetInstanceProcAddr(
                *static_cast<const vk::Instance*>(user), name);
        },
        const_cast<vk::Instance*>(&vk_instance));

    const VkFormat color_format = static_cast<VkFormat>(format);
    ImGui_ImplVulkan_InitInfo info{};
    info.ApiVersion = instance.ApiVersion();
    info.Instance = vk_instance;
    info.PhysicalDevice = instance.GetPhysicalDevice();
    info.Device = instance.GetDevice();
    info.QueueFamily = instance.GetGraphicsQueueFamilyIndex();
    info.Queue = instance.GetGraphicsQueue();
    info.DescriptorPoolSize = 16;
    info.MinImageCount = std::max(image_count, 2u);
    info.ImageCount = std::max(image_count, 2u);
    info.UseDynamicRendering = true;
    info.PipelineInfoMain.PipelineRenderingCreateInfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR,
        .colorAttachmentCount = 1,
        .pColorAttachmentFormats = &color_format,
    };
    if (!ImGui_ImplVulkan_Init(&info)) {
        std::printf("Overlay: ImGui Vulkan backend init failed\n");
        ImGui::DestroyContext();
        return;
    }
    initialized = true;
    BbMapPage::Init(info.Device, info.PhysicalDevice, color_format);  // off without BB_MAP_DIR
    const std::string key = CurrentMenuKey().shown;
    std::printf("Overlay: menu ready (%s)\n",
                MenuKeys() == OverlayKeys::Both     ? (key + " or L3+R3").c_str()
                : MenuKeys() == OverlayKeys::Insert ? (key + "; L3+R3 off").c_str()
                                                    : "shortcuts off");
}

void UpdateTextInput(SDL_Window* window) {
    bool want = false;
    {
        std::scoped_lock lock{imgui_mutex};
        want = initialized && menu_open && ImGui::GetIO().WantTextInput;
    }
    if (want != SDL_TextInputActive(window)) {
        if (want) {
            SDL_StartTextInput(window);
        } else {
            SDL_StopTextInput(window);
        }
    }
}

bool HandleEvent(const SDL_Event& event) {
    std::scoped_lock lock{imgui_mutex};
    if (!initialized) {
        return false;
    }
    ImGuiIO& io = ImGui::GetIO();
    const bool is_open = menu_open;
    // The map view: its key or button, or Esc / Circle, closes it; the game gets nothing meanwhile.
    const bool map_shown = map_open && !is_open;
    switch (event.type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP: {
        const bool down = event.type == SDL_EVENT_KEY_DOWN;
        if (down && !event.key.repeat && !is_open && !prompt_active &&
            (BbMapPage::OpensWithKey(int(event.key.scancode)) || (map_shown && event.key.key == SDLK_ESCAPE))) {
            SetMapOpen(!map_shown);
            return true;
        }
        // T (party_chat_key): the party chat box (party_chat.h). Not taken from the game: a key.* binding still works.
        if (!is_open && down && !event.key.repeat && event.key.key == SDL_Keycode(coop::chat::ChatKey()) &&
            coop::chat::Enabled()) {
            coop::chat::RequestOpen(false, "chat key");
            return false;
        }
        if (down && !event.key.repeat && event.key.key == SDLK_F9 && BbSettings::Get().startup_psychov30) {
            auto& compare = BbSettings::Get().hdr16_compare;
            compare = (compare.load() + 1) % BbSettings::Values::HdrCompareCount;
            return true;
        }
        const bool menu_key_down =
            BbMenuKey::TogglesMenu(CurrentMenuKey().resolved.scancode, int(event.key.scancode),
                                   event.key.key == SDLK_INSERT, is_open, io.WantTextInput);
        if (down && !event.key.repeat &&
            ((menu_key_down && (is_open || MenuKeys() != OverlayKeys::Off)) ||
             (is_open && event.key.key == SDLK_ESCAPE && !io.WantTextInput))) {
            SetOpen(menu_key_down ? !is_open : false);
            return true;
        }
        if (!is_open && !map_shown) {
            return false;
        }
        io.AddKeyEvent(ImGuiMod_Ctrl, (event.key.mod & SDL_KMOD_CTRL) != 0);
        io.AddKeyEvent(ImGuiMod_Shift, (event.key.mod & SDL_KMOD_SHIFT) != 0);
        io.AddKeyEvent(ImGuiMod_Alt, (event.key.mod & SDL_KMOD_ALT) != 0);
        if (const ImGuiKey key = KeyFromSdl(event.key.key); key != ImGuiKey_None) {
            io.AddKeyEvent(key, down);
        }
        return true;
    }
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP: {
        const bool down = event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
        const u8 button = event.gbutton.button;
        if (button == SDL_GAMEPAD_BUTTON_LEFT_STICK) {
            l3_down = down;
        } else if (button == SDL_GAMEPAD_BUTTON_RIGHT_STICK) {
            r3_down = down;
        }
        if (down && l3_down && r3_down && (is_open || MenuKeys() == OverlayKeys::Both)) {
            SetOpen(!is_open);
            return true;
        }
        if (map_shown) {
            // Opening is the pad reader's (a hold of a shared button, runtime_pad.c); any press
            // of the map button closes, as do Circle / B and Options / Start.
            if (down && (BbMapPage::OpensWithPad(button) || button == SDL_GAMEPAD_BUTTON_EAST ||
                         button == SDL_GAMEPAD_BUTTON_START)) {
                SetMapOpen(false);
            } else if (const ImGuiKey key = KeyFromGamepad(button); key != ImGuiKey_None) {
                io.AddKeyEvent(key, down);  // its pan, zoom, lamps, floors, recentre, shading
            }
            return true;
        }
        if (!is_open) {
            return false;
        }
        if (const ImGuiKey key = KeyFromGamepad(button); key != ImGuiKey_None) {
            io.AddKeyEvent(key, down);
        }
        return true;
    }
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
        // The triggers switch the tabs (L2 / R2), pressed past half way; in the map view they zoom.
        if (!is_open && !map_shown) {
            return false;
        }
        const u8 axis = event.gaxis.axis;
        if (axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) {
            const float value = std::clamp(float(event.gaxis.value) / 32767.0f, 0.0f, 1.0f);
            io.AddKeyAnalogEvent(axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ? ImGuiKey_GamepadL2 : ImGuiKey_GamepadR2,
                                 value > 0.5f, value);
        } else if (map_shown) {
            // The sticks: each direction its own analog key (the map reads them with a dead zone).
            const float value = std::clamp(float(event.gaxis.value) / 32767.0f, -1.0f, 1.0f);
            ImGuiKey negative = ImGuiKey_None, positive = ImGuiKey_None;
            switch (axis) {
            case SDL_GAMEPAD_AXIS_LEFTX: negative = ImGuiKey_GamepadLStickLeft; positive = ImGuiKey_GamepadLStickRight; break;
            case SDL_GAMEPAD_AXIS_LEFTY: negative = ImGuiKey_GamepadLStickUp; positive = ImGuiKey_GamepadLStickDown; break;
            case SDL_GAMEPAD_AXIS_RIGHTX: negative = ImGuiKey_GamepadRStickLeft; positive = ImGuiKey_GamepadRStickRight; break;
            case SDL_GAMEPAD_AXIS_RIGHTY: negative = ImGuiKey_GamepadRStickUp; positive = ImGuiKey_GamepadRStickDown; break;
            default: break;
            }
            if (negative != ImGuiKey_None) {
                io.AddKeyAnalogEvent(negative, value < -0.18f, std::max(0.0f, -value));
                io.AddKeyAnalogEvent(positive, value > 0.18f, std::max(0.0f, value));
            }
        }
        return true;
    }
    case SDL_EVENT_TEXT_INPUT: {
        if (!is_open) {
            return false;
        }
        io.AddInputCharactersUTF8(event.text.text);
        return true;
    }
    case SDL_EVENT_MOUSE_MOTION: {
        if (!is_open && !map_shown) {
            return false;
        }
        const float density = PixelDensity(event.motion.windowID);
        io.AddMousePosEvent(event.motion.x * density, event.motion.y * density);
        return true;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: {
        if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && !is_open && !prompt_active &&
            BbMapPage::OpensWithMouse(event.button.button)) {
            SetMapOpen(!map_shown);
            return true;
        }
        if (!is_open && !map_shown) {
            return false;
        }
        const int button = event.button.button == SDL_BUTTON_LEFT    ? 0
                           : event.button.button == SDL_BUTTON_RIGHT  ? 1
                           : event.button.button == SDL_BUTTON_MIDDLE ? 2
                                                                      : -1;
        if (button >= 0) {
            io.AddMouseButtonEvent(button, event.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
        }
        return true;
    }
    case SDL_EVENT_MOUSE_WHEEL:
        if (!is_open && !map_shown) {
            return false;
        }
        io.AddMouseWheelEvent(event.wheel.x, event.wheel.y);
        return true;
    default:
        return false;
    }
}

bool Visible() {
    // Present thread, every frame (the presenter asks before drawing anything): maps made while
    // the game runs turn the map on, no restart.
    BbMapPage::Poll();
    return initialized && (menu_open || map_open || prompt_active || BbSettings::Get().show_fps || CompileNoteActive() ||
                           BbMapPage::NoteText() || DamagedFileShown() || SkippedFileText() ||
                           SeamlessOverlay::Visible());
}

bool MenuOpen() {
    return menu_open;
}

bool CapturesInput() {
    // The text dialog too: keys typed into it (Backspace is the touchpad) stay out of the game.
    return menu_open || map_open || prompt_active;
}

void ToggleMap() {
    if (!BbMapPage::Available() || menu_open || prompt_active) {
        return;
    }
    SetMapOpen(!map_open);
}

void Render(vk::CommandBuffer cmdbuf, vk::ImageView view, vk::Extent2D extent) {
    const auto now = std::chrono::steady_clock::now();
    const float ms = std::chrono::duration<float, std::milli>(now - last_present).count();
    last_present = now;
    if (ms > 0.0f && ms < 1000.0f) {
        frame_ms_avg = frame_ms_avg == 0.0f ? ms : frame_ms_avg * 0.95f + ms * 0.05f;
    }
    if (!Visible()) {
        return;
    }
    std::scoped_lock lock{imgui_mutex};
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(float(extent.width), float(extent.height));
    io.DeltaTime = ms > 0.0f && ms < 1000.0f ? ms / 1000.0f : 1.0f / 60.0f;
    const float scale = std::max(float(extent.height) / 1080.0f, 0.75f);
    if (std::abs(scale - base_scale) > 0.01f) {
        ImGuiStyle& style = ImGui::GetStyle();
        style.ScaleAllSizes(scale / base_scale);
        style.FontScaleMain = scale;
        base_scale = scale;
    }

    ImGui_ImplVulkan_NewFrame();
    ImGui::NewFrame();
    if (menu_open) {
        Menu();
    }
    fps_box_min = fps_box_max = ImVec2{};
    if (BbSettings::Get().show_fps && !menu_open) {
        FpsCounter();
    }
    if (!menu_open && CompileNoteActive()) {
        CompileNote();
    }
    if (map_open && !menu_open) {
        if (map_opened.exchange(false)) BbMapPage::Opened();  // recentred each time it opens
        if (!BbMapPage::DrawView()) SetMapOpen(false);  // its Back was clicked
    }
    if (const char* note = BbMapPage::NoteText(); note && !menu_open && !map_open) {
        MapNote(note);
    }
    if (const char* skipped = SkippedFileText(); skipped && !menu_open && !map_open) {
        MapNote(skipped);
    }
    if (prompt_active && !menu_open) {
        TextPrompt();
    }
    if (const char* damaged = DamagedFileShown(); damaged && !menu_open) {
        DamagedFileNote(damaged);
    }
    if (!menu_open && !prompt_active) SeamlessOverlay::Draw(base_scale);
    ImGui::Render();

    const vk::RenderingAttachmentInfo attachment{
        .imageView = view,
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .loadOp = vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
    };
    cmdbuf.beginRendering(vk::RenderingInfo{
        .renderArea = {{0, 0}, extent},
        .layerCount = 1,
        .colorAttachmentCount = 1,
        .pColorAttachments = &attachment,
    });
    {
        std::scoped_lock submit_lock{Vulkan::Scheduler::submit_mutex};
        ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmdbuf);
    }
    cmdbuf.endRendering();
}

}
