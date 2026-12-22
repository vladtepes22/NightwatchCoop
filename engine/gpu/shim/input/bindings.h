// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

struct PadState;

enum BindAction : int {

    kBindMoveF, kBindMoveB, kBindMoveL, kBindMoveR, kBindWalk, kBindRoll, kBindLockOn,

    kBindAttack, kBindStrong, kBindStrongMod, kBindTransform, kBindFirearm, kBindBloodVial, kBindUseItem,

    kBindInteract, kBindSwitchItem, kBindSwitchRight, kBindSwitchLeft, kBindDpadUp, kBindGestures, kBindEffects,

    kBindLookU, kBindLookD, kBindLookL, kBindLookR, kBindMenu, kBindConfirm, kBindBack,
    // Other
    kBindL3, kBindPing, kBindGather,
    // Dodge, Backstep and Sprint on keys of their own (Lantern 0.9.41; pad_actions_rules.h); unbound by default
    kBindDodge, kBindBackstep, kBindSprint,
    // Nightwatch: the shoulder buttons in menus only (a tab back and on, a list's page), as Confirm / Back
    // (host_binding_menu_only)
    kBindMenuL1, kBindMenuR1, kBindMenuL2, kBindMenuR2,
    // Nightwatch: a quick item slot and a personal effect each on a key of its own (item_keys.cpp); unbound by default
    kBindQuickItem1, kBindQuickItem6 = kBindQuickItem1 + 5, kBindPersonal1, kBindPersonal6 = kBindPersonal1 + 5,
    kBindDebugMenu,
    kBindCount,
};
constexpr int kBindPages = 8, kBindPerPage = 7;
static_assert((kBindPages - 1) * kBindPerPage < kBindCount && kBindCount <= kBindPages * kBindPerPage,
              "the pages hold every action and none is empty");

struct BindingInfo {
    const char* key;
    const char* label;
    const char* help;
    std::uint32_t button;

    const char* default_key;
    int default_mouse;
};
const BindingInfo& host_binding_info(int action);
/// Nightwatch: an action of the menus only (Confirm, Back, Menu L1 / R1 / L2 / R2): it presses nothing outside a
/// menu, and its key may be a world action's key too. In a menu the key is the menu action's alone.
bool host_binding_menu_only(int action);

void host_bindings_load_defaults();

bool host_bindings_parse(const char* name, const char* value);

std::string host_binding_ini_value(int action);

/// True when a game action (not the debug menu) is bound to this scancode, alone or in a combination.
bool host_bindings_use_key(int scancode);

std::uint64_t host_bindings_serial();

int host_binding_key(int action);
int host_binding_mouse(int action);

void host_binding_describe(int action, char* out, std::size_t size);

void host_binding_clear(int action);

void host_bindings_keys_held(const bool* keys, int count, bool held[kBindCount]);
void host_bindings_mouse_held(std::uint32_t inputs, bool held[kBindCount]);

void host_bindings_apply(const bool held[kBindCount], bool strong, PadState& pad);
/// Dodge / Backstep / Sprint (keys from host_bindings_apply, buttons from host_bindings_pad_actions) made from Circle
/// on this read (pad_actions_rules.h). True: the game's sprint wait should be 0 (sprint at once).
bool host_bindings_dodge(std::uint64_t now_ms, bool menu, PadState& pad);
/// The controller's pad.dodge / pad.backstep / pad.sprint buttons held (PadActions::kDodge | kBackstep | kSprint).
void host_bindings_pad_actions(std::uint8_t actions);

void host_bind_capture_begin(int action);
int host_bind_capturing();

bool host_bind_capture_key(int scancode, unsigned sdl_mods = 0);
bool host_bind_capture_key_up(int scancode);
bool host_bind_capture_mouse(int input);

int host_bind_capture_take_done();
bool host_bind_capture_blocking();

void host_bind_capture_note_held(bool any_down);

void host_bind_note_clear_key();
bool host_bind_take_clear_key();
