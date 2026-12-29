// SPDX-License-Identifier: GPL-3.0-or-later
#include "../gpu/shim/input/bindings.h"
#include "../gpu/shim/input/mouse_turn.h"
#include "../gpu/shim/input/pad.h"
#include <SDL3/SDL.h>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <thread>

void host_log(const char*, ...) {}
std::uint32_t menu_confirm_button() { return PadBits::kCross; }
std::uint32_t menu_back_button() { return PadBits::kCircle; }
bool g_in_menu = true; // Confirm / Back reach the pad only in a game menu
bool menu_pointer_in_menu() { return g_in_menu; }

namespace {
struct Keyboard {
    bool keys[SDL_SCANCODE_COUNT] = {};
    bool held[kBindCount] = {};
    Keyboard& Down(SDL_Scancode sc, bool down = true) {
        keys[sc] = down;
        host_bindings_keys_held(keys, SDL_SCANCODE_COUNT, held);
        return *this;
    }
};

PadState Pad(std::initializer_list<int> actions, bool strong = false) {
    bool held[kBindCount] = {};
    for (int a : actions) held[a] = true;
    PadState pad;
    host_bindings_apply(held, strong, pad);
    return pad;
}

std::string Described(int action) {
    char text[160];
    host_binding_describe(action, text, sizeof text);
    return text;
}

void Defaults() {
    host_bindings_load_defaults();
    assert(host_binding_key(kBindMoveF) == SDL_SCANCODE_W && host_binding_key(kBindWalk) == SDL_SCANCODE_LALT);
    assert(host_binding_key(kBindAttack) == 0 && host_binding_mouse(kBindAttack) == 1);
    assert(host_binding_ini_value(kBindAttack) == "Mouse1");
    assert(host_binding_ini_value(kBindTransform) == "C, Mouse2");
    assert(Described(kBindTransform) == "C  /  Middle Button");
    assert(Described(kBindDebugMenu) == "` (backtick)");
    assert(std::string(host_binding_info(kBindRoll).key) == "roll" && host_binding_info(kBindRoll).button == PadBits::kCircle);
}

void Movement() {
    host_bindings_load_defaults();
    PadState p = Pad({kBindMoveF});
    assert(p.lx == kStickRest && p.ly == kStickLow);
    p = Pad({kBindMoveF, kBindMoveR});
    assert(p.lx == kStickHigh && p.ly == kStickLow);
    { // a resting gamepad's drift on the other axis does not bend a key walk
        bool held[kBindCount] = {};
        held[kBindMoveF] = true;
        PadState drift;
        drift.lx = kStickRest + 9;
        host_bindings_apply(held, false, drift);
        assert(drift.lx == kStickRest && drift.ly == kStickLow);
        held[kBindMoveF] = false; // no movement key: the gamepad keeps its stick
        drift.lx = kStickRest + 40;
        host_bindings_apply(held, false, drift);
        assert(drift.lx == kStickRest + 40);
    }

    const PadState straight = Pad({kBindMoveF, kBindWalk}), diagonal = Pad({kBindMoveF, kBindMoveR, kBindWalk});
    const float reach = float(kStickRest - straight.ly);
    assert(reach > 60 && reach < 90);
    assert(std::abs(std::hypot(float(diagonal.lx) - kStickRest, float(diagonal.ly) - kStickRest) - reach) <= 1.5f);

    Keyboard k;
    k.Down(SDL_SCANCODE_W).Down(SDL_SCANCODE_S);
    assert(!k.held[kBindMoveF] && !k.held[kBindMoveB]);
    k.Down(SDL_SCANCODE_S, false);
    assert(k.held[kBindMoveF]);
}

void Buttons() {
    host_bindings_load_defaults();
    PadState p = Pad({kBindAttack}, true);
    assert(p.buttons == PadBits::kR2 && p.r2 == 255);
    p = Pad({kBindFirearm});
    assert(p.buttons == PadBits::kL2 && p.l2 == 255);
    p = Pad({kBindConfirm, kBindBack});
    assert(p.buttons == (PadBits::kCross | PadBits::kCircle));
    g_in_menu = false;
    for (auto [key, button] : {std::pair{SDL_SCANCODE_SPACE, PadBits::kCircle},
                               std::pair{SDL_SCANCODE_E, PadBits::kCross}}) {
        Keyboard keyboard;
        PadState state;
        host_bindings_apply(keyboard.Down(key).held, false, state);
        assert(state.buttons == button);
    }
    p = Pad({kBindConfirm, kBindBack});
    assert(p.buttons == 0);
    g_in_menu = true;
    p = Pad({kBindLookL, kBindLookD});
    assert(p.rx == kStickLow && p.ry == kStickHigh);

    p = Pad({kBindGestures, kBindEffects});
    assert(p.buttons == PadBits::kTouchPad && p.touch_count == 2);
    assert(p.touch[0].x < kTouchWidth / 2 && p.touch[1].x > kTouchWidth / 2 && p.touch[0].id == p.touch[1].id);
    p = Pad({kBindDebugMenu});
    assert(p.buttons == 0);
}

void IniValues() {
    host_bindings_load_defaults();
    assert(host_bindings_parse("attack", "E, Mouse2"));
    assert(host_binding_key(kBindAttack) == SDL_SCANCODE_E && host_binding_mouse(kBindAttack) == 2);
    assert(host_binding_ini_value(kBindAttack) == "E, Mouse2");
    assert(host_bindings_parse("use_item", "F, Shift+E, Ctrl+Mouse4"));
    assert(host_binding_ini_value(kBindUseItem) == "F, Shift+E, Ctrl+Mouse4");
    assert(Described(kBindUseItem) == "F  /  Shift+E  /  Ctrl+Button 4");
    assert(host_bindings_parse("lock_on", " \"control+alt+Q\" , WheelDown "));
    assert(host_binding_ini_value(kBindLockOn) == "Ctrl+Alt+Q, WheelDown");

    assert(host_bindings_parse("interact", "E, NoSuchKey, Mouse5"));
    assert(host_binding_ini_value(kBindInteract) == "E, Mouse5");
    assert(host_bindings_parse("blood_vial", "R, 1, 2, 3, 4, 5"));
    assert(host_binding_ini_value(kBindBloodVial) == "R, 1, 2, 3, 4");  // five at most
    assert(host_bindings_parse("gestures", "none") && host_binding_ini_value(kBindGestures) == "none");
    assert(Described(kBindGestures) == "Unbound");

    assert(host_bindings_parse("dpad_down", "Z") && host_binding_key(kBindSwitchItem) == SDL_SCANCODE_Z);
    assert(!host_bindings_parse("jump", "Space"));
}

void Modifiers() {
    host_bindings_load_defaults();
    assert(host_bindings_parse("use_item", "F, Shift+E, Ctrl+Mouse4"));
    assert(host_bindings_parse("interact", "E, Mouse5"));
    Keyboard k;
    k.Down(SDL_SCANCODE_E);
    assert(k.held[kBindInteract] && !k.held[kBindUseItem]);
    k.Down(SDL_SCANCODE_LSHIFT);
    assert(!k.held[kBindInteract] && k.held[kBindUseItem] && k.held[kBindStrongMod]);
    k.Down(SDL_SCANCODE_E, false).Down(SDL_SCANCODE_LSHIFT, false).Down(SDL_SCANCODE_RCTRL);
    bool mouse[kBindCount];
    host_bindings_mouse_held(1u << 3, mouse);
    assert(mouse[kBindUseItem]);
    k.Down(SDL_SCANCODE_RCTRL, false);
    host_bindings_mouse_held(1u << 3, mouse);
    assert(!mouse[kBindUseItem]);

    assert(host_bindings_parse("walk", "Mouse5"));
    host_bindings_mouse_held(1u << 4, mouse);
    k.Down(SDL_SCANCODE_W);
    assert(k.held[kBindWalk]);
    host_bindings_mouse_held(0, mouse);
    k.Down(SDL_SCANCODE_W);
    assert(!k.held[kBindWalk]);
}

void Rebinding() {
    host_bindings_load_defaults();
    const std::uint64_t serial = host_bindings_serial();

    host_bind_capture_begin(kBindAttack);
    assert(host_bind_capturing() == kBindAttack && host_bind_capture_blocking());
    assert(host_bind_capture_key(SDL_SCANCODE_F));
    assert(host_bind_capturing() < 0 && host_bind_capture_take_done() == kBindAttack && host_bind_capture_take_done() < 0);
    assert(host_binding_key(kBindAttack) == SDL_SCANCODE_F && host_binding_key(kBindUseItem) == 0);
    assert(host_binding_mouse(kBindAttack) == 1 && host_bindings_serial() != serial);

    assert(host_bind_capture_blocking());
    host_bind_capture_note_held(true);
    assert(host_bind_capture_blocking());
    host_bind_capture_note_held(false);
    assert(!host_bind_capture_blocking());

    host_bind_capture_begin(kBindAttack);
    host_bind_capture_key(SDL_SCANCODE_ESCAPE);
    assert(host_binding_ini_value(kBindAttack) == "F, Mouse1");
    host_bind_capture_note_held(false);
    host_bind_capture_begin(kBindAttack);
    host_bind_capture_key(SDL_SCANCODE_DELETE);
    assert(host_binding_ini_value(kBindAttack) == "none");
    host_bind_capture_note_held(false);
    assert(host_bindings_parse("attack", "F, Mouse1"));
    host_binding_clear(kBindAttack);
    assert(host_binding_ini_value(kBindAttack) == "none");

    host_bind_capture_begin(kBindLockOn);
    assert(host_bind_capture_key(SDL_SCANCODE_LSHIFT, SDL_KMOD_LSHIFT) && host_bind_capturing() == kBindLockOn);
    assert(!host_bind_capture_key_up(SDL_SCANCODE_Q));
    assert(host_bind_capture_key(SDL_SCANCODE_Q, SDL_KMOD_LSHIFT) && host_bind_capturing() < 0);
    assert(host_binding_ini_value(kBindLockOn) == "Shift+Q");
    host_bind_capture_note_held(false);
    host_bind_capture_begin(kBindLockOn);
    host_bind_capture_key(SDL_SCANCODE_RSHIFT, SDL_KMOD_RSHIFT);
    assert(host_bind_capture_key_up(SDL_SCANCODE_RSHIFT) && host_binding_ini_value(kBindLockOn) == "Right Shift");
    host_bind_capture_note_held(false);

    assert(!host_bind_capture_key(SDL_SCANCODE_K) && !host_bind_capture_mouse(1));

    host_bind_capture_begin(kBindInteract);
    assert(host_bind_capture_mouse(2) && host_bind_capturing() == kBindInteract);
    std::this_thread::sleep_for(std::chrono::milliseconds(320));
    assert(host_bind_capture_mouse(2) && host_bind_capturing() < 0);
    assert(host_binding_ini_value(kBindInteract) == "E, Mouse2" && host_binding_ini_value(kBindTransform) == "C");
    host_bind_capture_note_held(false);

    // The launcher sets up to five inputs of any kind: all are kept, in an order that reads back the same.
    const auto reads_back = [](int action, const char* value) {
        const std::string name = host_binding_info(action).key;
        assert(host_bindings_parse(name.c_str(), value) && host_binding_ini_value(action) == value);
        assert(host_bindings_parse(name.c_str(), host_binding_ini_value(action).c_str()));
        assert(host_binding_ini_value(action) == value);
    };
    reads_back(kBindInteract, "F1, F2, F3, F4, F5");
    assert(host_binding_key(kBindInteract) == SDL_SCANCODE_F1 && host_binding_mouse(kBindInteract) == 0);
    {
        bool keys[SDL_SCANCODE_COUNT]{}, held[kBindCount]{};
        keys[SDL_SCANCODE_F5] = true;
        host_bindings_keys_held(keys, SDL_SCANCODE_COUNT, held);
        assert(held[kBindInteract]);
    }
    reads_back(kBindInteract, "Mouse4, Mouse5, WheelUp, WheelDown, Mouse3");
    assert(host_binding_key(kBindInteract) == 0 && host_binding_mouse(kBindInteract) == 4);
    reads_back(kBindInteract, "F1, Mouse4, F2, F3, F4");
    // An in-game capture replaces the main key or mouse button; the launcher's other inputs stay.
    const auto capture_key = [](int action, SDL_Scancode key) {
        host_bind_capture_begin(action);
        assert(host_bind_capture_key(key));
        host_bind_capture_note_held(false);
    };
    const auto capture_mouse = [](int action, int input) {
        host_bind_capture_begin(action);
        std::this_thread::sleep_for(std::chrono::milliseconds(320));
        assert(host_bind_capture_mouse(input) && host_bind_capturing() < 0);
        host_bind_capture_note_held(false);
    };
    capture_key(kBindInteract, SDL_SCANCODE_F6);
    assert(host_binding_ini_value(kBindInteract) == "F6, Mouse4, F2, F3, F4");
    capture_mouse(kBindInteract, 5);
    assert(host_binding_ini_value(kBindInteract) == "F6, Mouse5, F2, F3, F4");
    // One of the extra keys again: it becomes the main one and the main one stays.
    capture_key(kBindInteract, SDL_SCANCODE_F3);
    assert(host_binding_ini_value(kBindInteract) == "F3, Mouse5, F2, F6, F4");
    // The mouse with a modifier: a free place, else the last extra input's; the main mouse button stays.
    SDL_SetModState(SDL_KMOD_LCTRL);
    capture_mouse(kBindInteract, 4);
    assert(host_binding_ini_value(kBindInteract) == "F3, Mouse5, F2, F6, Ctrl+Mouse4");
    assert(host_bindings_parse("interact", "F1, F2"));
    capture_mouse(kBindInteract, 4);
    capture_mouse(kBindInteract, 4);
    SDL_SetModState(SDL_KMOD_NONE);
    assert(host_binding_ini_value(kBindInteract) == "F1, F2, Ctrl+Mouse4");

    host_bind_note_clear_key();
    assert(host_bind_take_clear_key() && !host_bind_take_clear_key());
    host_bindings_load_defaults();
}

// Nightwatch: the shoulder buttons' menu-only actions. By default a keyboard has no key for R1 in a menu (Attack is
// the left click, the pointer's click there), so a tab row only went back.
void MenuKeys() {
    host_bindings_load_defaults();
    const auto pad_of = [](const Keyboard& k) {
        PadState p;
        host_bindings_apply(k.held, false, p);
        return p;
    };
    for (int a = 0; a < kBindCount; ++a) {
        const bool menu_only = a == kBindConfirm || a == kBindBack || (a >= kBindMenuL1 && a <= kBindMenuR2);
        assert(host_binding_menu_only(a) == menu_only);
        if (host_binding_info(a).button == PadBits::kR1) assert(host_binding_key(a) == 0); // no key is R1
    }
    assert(!host_binding_menu_only(-1) && !host_binding_menu_only(kBindCount));
    assert(host_binding_ini_value(kBindMenuR1) == "none" && Described(kBindMenuL2) == "Unbound");
    {
        Keyboard k;
        assert(pad_of(k.Down(SDL_SCANCODE_C)).buttons == PadBits::kL1); // Transform's key: a tab back, as ever
    }

    // Z / X the tabs, C / V the L2 / R2 pair, over the defaults' X Firearm (L2), C Transform (L1), V Strong (R2).
    assert(host_bindings_parse("menu_l1", "Z") && host_bindings_parse("menu_r1", "X"));
    assert(host_bindings_parse("menu_l2", "C") && host_bindings_parse("menu_r2", "V, Shift+X"));
    assert(host_binding_ini_value(kBindMenuR2) == "V, Shift+X" && host_binding_ini_value(kBindFirearm) == "X, Mouse3");
    {
        Keyboard k; // in a menu the key is the menu action's alone
        PadState p = pad_of(k.Down(SDL_SCANCODE_X));
        assert(k.held[kBindMenuR1] && !k.held[kBindFirearm] && p.buttons == PadBits::kR1 && p.l2 == 0);
        p = pad_of(k.Down(SDL_SCANCODE_LSHIFT)); // the longer combination wins, as between any two actions
        assert(k.held[kBindMenuR2] && !k.held[kBindMenuR1] && !k.held[kBindFirearm] && (p.buttons & PadBits::kR2));
        p = pad_of(k.Down(SDL_SCANCODE_LSHIFT, false).Down(SDL_SCANCODE_X, false).Down(SDL_SCANCODE_C));
        assert(p.buttons == PadBits::kL2 && p.l2 == 255);
        p = pad_of(k.Down(SDL_SCANCODE_C, false).Down(SDL_SCANCODE_Z).Down(SDL_SCANCODE_V));
        assert(p.buttons == (PadBits::kL1 | PadBits::kR2) && p.r2 == 255);
    }
    g_in_menu = false;
    {
        Keyboard k; // in the world the same keys are the world actions' and the menu actions press nothing
        PadState p = pad_of(k.Down(SDL_SCANCODE_X));
        assert(k.held[kBindFirearm] && !k.held[kBindMenuR1] && p.buttons == PadBits::kL2);
        p = pad_of(k.Down(SDL_SCANCODE_X, false).Down(SDL_SCANCODE_Z));
        assert(p.buttons == 0);
        p = pad_of(k.Down(SDL_SCANCODE_Z, false).Down(SDL_SCANCODE_C));
        assert(p.buttons == PadBits::kL1 && p.l2 == 0);
        assert(Pad({kBindMenuL1, kBindMenuR1, kBindMenuL2, kBindMenuR2}).buttons == 0);
    }
    g_in_menu = true;

    // A capture takes its key from the actions of its own kind only.
    host_bind_capture_begin(kBindMenuR1);
    assert(host_bind_capture_key(SDL_SCANCODE_F));
    assert(host_binding_key(kBindMenuR1) == SDL_SCANCODE_F && host_binding_key(kBindUseItem) == SDL_SCANCODE_F);
    host_bind_capture_note_held(false);
    host_bind_capture_begin(kBindMenuL1);
    assert(host_bind_capture_key(SDL_SCANCODE_F));
    assert(host_binding_key(kBindMenuL1) == SDL_SCANCODE_F && host_binding_key(kBindMenuR1) == 0);
    host_bind_capture_note_held(false);
    host_bind_capture_begin(kBindRoll);
    assert(host_bind_capture_key(SDL_SCANCODE_F));
    assert(host_binding_key(kBindRoll) == SDL_SCANCODE_F && host_binding_key(kBindUseItem) == 0);
    assert(host_binding_key(kBindMenuL1) == SDL_SCANCODE_F);
    host_bind_capture_note_held(false);
    host_bindings_load_defaults();
}

void MouseCameraTurn() {
    using MouseTurn::DegreesPerCount;
    assert(std::abs(DegreesPerCount(5) - 0.25f) < 1e-6f && std::abs(DegreesPerCount(0) - 0.1f) < 1e-6f);
    assert(std::abs(DegreesPerCount(-1) - 0.08f) < 1e-6f && std::abs(DegreesPerCount(20) - 0.7f) < 1e-6f);
    assert(DegreesPerCount(99) == DegreesPerCount(20) && DegreesPerCount(-99) == DegreesPerCount(-10));
    assert(DegreesPerCount(-10) > 0 && DegreesPerCount(-10) < DegreesPerCount(-9));

    const MouseTurn::Settings s{DegreesPerCount(5), false, false};
    const auto turned = [&](int updates) {
        float pitch = 0, yaw = 0;
        for (int i = 0; i < updates; ++i) MouseTurn::Turn(120.0f / updates, 60.0f / updates, s, pitch, yaw, -1, 1);
        return std::pair{pitch, yaw};
    };
    const auto a = turned(30), b = turned(60), c = turned(90);
    assert(std::abs(a.first - b.first) < 1e-5f && std::abs(a.second - c.second) < 1e-5f);
    assert(std::abs(a.second - 120 * 0.25f * 0.0174532924f) < 1e-5f && a.first > 0);
    float pitch = 0, yaw = 0;
    assert(!MouseTurn::Turn(0, 0, s, pitch, yaw, -1, 1) && pitch == 0 && yaw == 0);
    const MouseTurn::Settings inverted{DegreesPerCount(5), true, true};
    assert(MouseTurn::Turn(10, 10, inverted, pitch, yaw, -1, 1) && pitch < 0 && yaw < 0);

    MouseTurn::Turn(10000, 10000, s, pitch, yaw, -0.5f, 0.5f);
    assert(pitch == 0.5f && yaw >= -3.1416f && yaw <= 3.1416f);
    MouseTurn::Turn(0, -10000, s, pitch, yaw, -0.5f, 0.5f);
    assert(pitch == -0.5f);
}

// Dodge / Backstep / Sprint keys (bind.dodge, ...; none by default) and the controller's buttons for them
// (host_bindings_pad_actions): both reach the pad as Circle through host_bindings_dodge (pad_actions_rules.h).
void PadActionKeys() {
    host_bindings_load_defaults();
    g_in_menu = false;
    for (int a : {kBindDodge, kBindBackstep, kBindSprint})
        assert(host_binding_key(a) == 0 && host_binding_mouse(a) == 0 && host_binding_info(a).button == 0);
    assert(std::string(host_binding_info(kBindBackstep).key) == "backstep");
    assert(host_bindings_parse("dodge", "N") && host_binding_key(kBindDodge) == SDL_SCANCODE_N);
    assert(host_bindings_parse("sprint", "Mouse4") && host_binding_mouse(kBindSprint) == 4);
    Keyboard k;
    k.Down(SDL_SCANCODE_N);
    PadState p;
    host_bindings_apply(k.held, false, p);
    assert(p.buttons == 0);  // nothing at once: the tap is made below
    assert(!host_bindings_dodge(1000, false, p) && (p.buttons & PadBits::kCircle));
    PadState sprint;
    host_bindings_pad_actions(4);
    assert(host_bindings_dodge(1100, false, sprint) && (sprint.buttons & PadBits::kCircle));
    PadState menu;
    host_bindings_pad_actions(1);
    assert(!host_bindings_dodge(1200, true, menu) && menu.buttons == 0);
    k.Down(SDL_SCANCODE_N, false);
    host_bindings_load_defaults();
    g_in_menu = true;
}

// Quick item and personal effect keys (bind.quick_item_1 .., none by default): held as actions, never a pad press.
void ItemKeyBindings() {
    host_bindings_load_defaults();
    g_in_menu = false;
    for (int a = kBindQuickItem1; a <= kBindPersonal6; ++a)
        assert(host_binding_key(a) == 0 && host_binding_mouse(a) == 0 && host_binding_info(a).button == 0 &&
               !host_binding_menu_only(a));
    assert(kBindPersonal6 - kBindQuickItem1 == 11);
    for (int i = 0; i < 6; ++i) {
        assert(std::string(host_binding_info(kBindQuickItem1 + i).key) == "quick_item_" + std::to_string(i + 1));
        assert(std::string(host_binding_info(kBindPersonal1 + i).key) == "personal_effect_" + std::to_string(i + 1));
    }
    assert(host_bindings_parse("quick_item_3", "3") && host_bindings_parse("personal_effect_1", "Shift+3"));
    Keyboard k;
    k.Down(SDL_SCANCODE_3);
    assert(k.held[kBindQuickItem1 + 2] && !k.held[kBindPersonal1]);
    PadState p;
    host_bindings_apply(k.held, false, p);
    assert(p.buttons == 0);
    k.Down(SDL_SCANCODE_LSHIFT);
    assert(!k.held[kBindQuickItem1 + 2] && k.held[kBindPersonal1]);
    host_bindings_load_defaults();
    g_in_menu = true;
}
}

int main() {
#ifdef _WIN32
    _set_error_mode(_OUT_TO_STDERR); // a failed assert prints instead of opening a dialog
#endif
    Defaults();
    Movement();
    Buttons();
    IniValues();
    Modifiers();
    Rebinding();
    MenuKeys();
    MouseCameraTurn();
    PadActionKeys();
    ItemKeyBindings();
    std::puts("PC input: PASS (defaults, movement and walking, buttons and touchpad, bbport.ini values, modifiers, "
              "rebinding, the menus' shoulder keys, the mouse camera's turn, dodge/backstep/sprint keys and buttons, item keys)");
}
