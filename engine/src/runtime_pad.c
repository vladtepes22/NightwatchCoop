#define _GNU_SOURCE
#include "runtime.h"
#include "gpu/bbgpu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <SDL3/SDL.h>
#include "../gpu/shim/input/input.h"
#include "pad_hold.h"
#include "../gpu/shim/input/overlay_hold.h"
#include <sys/stat.h>

#define ERR_INVALID_ARG ((int32_t)0x80920001)
#define ERR_INVALID_HANDLE ((int32_t)0x80920003)
#define ERR_ALREADY_OPENED ((int32_t)0x80920004)
#define ERR_NOT_INITIALIZED ((int32_t)0x80920005)
#define PAD_HANDLE 1

enum {
    BTN_L3=0x2, BTN_R3=0x4, BTN_OPTIONS=0x8, BTN_UP=0x10, BTN_RIGHT=0x20, BTN_DOWN=0x40, BTN_LEFT=0x80,
    BTN_L2=0x100, BTN_R2=0x200, BTN_L1=0x400, BTN_R1=0x800, BTN_TRIANGLE=0x1000, BTN_CIRCLE=0x2000,
    BTN_CROSS=0x4000, BTN_SQUARE=0x8000, BTN_TOUCHPAD=0x100000,
};
typedef struct { uint16_t x, y; uint8_t id, reserve[3]; } PadTouch;
typedef struct {
    uint32_t buttons;
    uint8_t left_x, left_y, right_x, right_y;
    uint8_t l2, r2, analog_padding[2];
    float orientation[4], acceleration[3], angular_velocity[3];
    uint8_t touch_count, touch_reserve[3];
    uint32_t touch_held_time;
    PadTouch touches[2];
    uint8_t connected, pad0[3];
    uint64_t timestamp;
    uint8_t extension[16];
    uint8_t connected_count, reserve[2], unique_length, unique[12];
} PadData;
typedef struct {
    float pixel_density; uint16_t resolution_x, resolution_y;
    uint8_t dead_zone_left, dead_zone_right, connection_type, connected_count;
    uint8_t connected, pad[3];
    int32_t device_class;
    uint8_t reserve[8];
} ControllerInfo;
_Static_assert(sizeof(PadData)==120,"OrbisPadData layout");
_Static_assert(sizeof(PadTouch)==8,"OrbisPadTouch layout");
_Static_assert(__builtin_offsetof(PadData,touches)==60,"OrbisPadData touch offset");
_Static_assert(__builtin_offsetof(PadData,timestamp)==80,"OrbisPadData timestamp offset");
_Static_assert(sizeof(ControllerInfo)==28,"OrbisPadControllerInformation layout");

static HostMutex lock=HOST_MUTEX_INIT;
static int initialized, opened, sdl_ready;
static SDL_Gamepad *gamepad;
static size_t reads;
static uint8_t connected_count;
static int gamepad_type;

static uint64_t now_us(void) { return host_monotonic_ns()/1000u; }
static uint8_t axis(int16_t v) { int x=(v+32768)>>8; return (uint8_t)(x<0 ? 0 : x>255 ? 255 : x); }
static uint8_t trigger(int16_t v) { int x=v>>7; return (uint8_t)(x<0 ? 0 : x>255 ? 255 : x); }
static uint16_t touch_axis(float v, int max) {
    return (uint16_t)(v<=0.0f ? 0 : v>=1.0f ? max : (int)(v*max+0.5f));
}
static void touch_click(PadData *d, int right) {
    d->buttons|=BTN_TOUCHPAD;
    d->touch_count=1;
    d->touches[0]=(PadTouch){.x=right ? 1440 : 480,.y=471,.id=0};
}

static const char *preferred_gamepad(void) {
    static const char *want; static int read;
    if (!read) { want=getenv("BB_GAMEPAD"); if (want && !*want) want=NULL; read=1; }
    return want;
}
static int is_preferred(SDL_JoystickID id, const char *want) {
    char guid[33];
    SDL_GUIDToString(SDL_GetGamepadGUIDForID(id),guid,sizeof guid);
    const char *name=SDL_GetGamepadNameForID(id);
    return !SDL_strcasecmp(guid,want) || (name && SDL_strcasestr(name,want));
}
#define MAX_OTHER_PADS 4
static SDL_Gamepad *other_pads[MAX_OTHER_PADS];
static SDL_JoystickID other_pad_ids[MAX_OTHER_PADS];
static int pad_active(SDL_Gamepad *p) {
    for (int b=0;b<SDL_GAMEPAD_BUTTON_COUNT;++b) if (SDL_GetGamepadButton(p,(SDL_GamepadButton)b)) return 1;
    for (int a=0;a<SDL_GAMEPAD_AXIS_COUNT;++a) {
        const int v=SDL_GetGamepadAxis(p,(SDL_GamepadAxis)a);
        if (v>20000 || v<-20000) return 1;
    }
    return 0;
}
static void follow_active_pad(void) {
    static uint64_t last;
    const uint64_t now=now_us();
    if (now-last<200000) return;
    last=now;
    for (int s=0;s<MAX_OTHER_PADS;++s)
        if (other_pads[s] && !SDL_GamepadConnected(other_pads[s])) { SDL_CloseGamepad(other_pads[s]); other_pads[s]=NULL; }
    if (gamepad && pad_active(gamepad)) return;
    int count=0;
    SDL_JoystickID *ids=SDL_GetGamepads(&count);
    if (!ids) return;
    for (int i=0;count>1 && i<count;++i) {
        if (gamepad && SDL_GetGamepadID(gamepad)==ids[i]) continue;
        int slot=-1, free_slot=-1;
        for (int s=0;s<MAX_OTHER_PADS;++s) {
            if (other_pads[s] && other_pad_ids[s]==ids[i]) slot=s;
            else if (!other_pads[s] && free_slot<0) free_slot=s;
        }
        if (slot<0 && free_slot>=0 && (other_pads[free_slot]=SDL_OpenGamepad(ids[i]))) {
            other_pad_ids[free_slot]=ids[i];
            slot=free_slot;
        }
        if (slot>=0 && pad_active(other_pads[slot])) {
            SDL_Gamepad *previous=gamepad;
            gamepad=other_pads[slot];
            other_pads[slot]=previous;
            other_pad_ids[slot]=previous ? SDL_GetGamepadID(previous) : 0;
            printf("Runtime: gamepad in use: %s\n",SDL_GetGamepadName(gamepad));
            break;
        }
    }
    SDL_free(ids);
}

static SDL_Gamepad *current_gamepad(void) {
    static int on_preferred; static uint64_t last_scan;
    if (!sdl_ready) sdl_ready = SDL_WasInit(SDL_INIT_GAMEPAD) ? 1 : SDL_InitSubSystem(SDL_INIT_GAMEPAD) ? 1 : -1;
    if (sdl_ready<0) return NULL;
    if (gamepad && !SDL_GamepadConnected(gamepad)) {
        printf("Runtime: gamepad disconnected: %s\n",SDL_GetGamepadName(gamepad));
        SDL_CloseGamepad(gamepad); gamepad=NULL;
    }
    const char *want=preferred_gamepad();
    const uint64_t now=now_us();
    if (!gamepad || (want && !on_preferred && now-last_scan>1000000)) {
        last_scan=now;
        int count=0, pick=-1;
        SDL_JoystickID *ids=SDL_GetGamepads(&count);
        for (int i=0; want && ids && i<count && pick<0; ++i) if (is_preferred(ids[i],want)) pick=i;
        if (pick<0 && !gamepad && ids && count>0) {
            const char *selected=getenv("BB_GAMEPAD_INDEX");
            pick=selected && *selected ? atoi(selected) : 0;
            if (pick<0 || pick>=count) pick=0;
        }
        if (pick>=0 && (!gamepad || SDL_GetGamepadID(gamepad)!=ids[pick])) {
            if (gamepad) SDL_CloseGamepad(gamepad);
            gamepad=SDL_OpenGamepad(ids[pick]);
            on_preferred=want && gamepad && is_preferred(ids[pick],want);
            if (gamepad) {
                ++connected_count;
                printf("Runtime: gamepad connected: %s%s\n",SDL_GetGamepadName(gamepad),
                       !want ? "" : on_preferred ? " (the chosen one)" : " (the chosen one is not connected)");
            }
        }
        SDL_free(ids);
    }
    if (!want) follow_active_pad();
    static SDL_JoystickID typed;
    const SDL_JoystickID id=gamepad ? SDL_GetGamepadID(gamepad) : 0;
    if (id!=typed) {
        typed=id;
        __atomic_store_n(&gamepad_type,gamepad ? (int)SDL_GetGamepadType(gamepad) : (int)SDL_GAMEPAD_TYPE_UNKNOWN,
                         __ATOMIC_RELAXED);
    }
    return gamepad;
}
typedef struct { uint16_t size, version; uint32_t reserved; uint64_t max_system, system, max_in_use, in_use; } MallocManagedSize;
static void report_guest_heap(void) {
    static int enabled=-1; static uint64_t last;
    if (enabled<0) enabled=getenv("BB_FRAME_STATS")!=NULL;
    const uint64_t now=now_us();
    if (!enabled || now-last<5000000) return;
    last=now;
    const uint8_t *stub=(const uint8_t *)(0x800000000ull+0x56e0000+0x1f8c0);
    if (stub[0]!=0xff || stub[1]!=0x25) return;
    ABI int (*stats)(MallocManagedSize *)=(ABI int (*)(MallocManagedSize *))(uintptr_t)stub;
    MallocManagedSize m={.size=sizeof(m),.version=1};
    const int result=stats(&m);
    if (result!=0) { static int told; if (!told++) printf("Guest heap: malloc_stats returned %#x\n",(unsigned)result); return; }
    {
        printf("Guest heap: %.1f MB in use (most %.1f), %.1f MB from the system (most %.1f)\n",
               m.in_use/1048576.0,m.max_in_use/1048576.0,m.system/1048576.0,m.max_system/1048576.0);
    }
}
enum {
    IN_CROSS, IN_CIRCLE, IN_SQUARE, IN_TRIANGLE, IN_L1, IN_R1, IN_L2, IN_R2, IN_L3, IN_R3,
    IN_OPTIONS, IN_TOUCHPAD, IN_TOUCHPAD_RIGHT, IN_UP, IN_DOWN, IN_LEFT, IN_RIGHT, IN_PING, IN_GATHER,
    IN_MOVE_UP, IN_MOVE_DOWN, IN_MOVE_LEFT, IN_MOVE_RIGHT, IN_LOOK_UP, IN_LOOK_DOWN, IN_LOOK_LEFT,
    IN_LOOK_RIGHT, IN_MENU_CONFIRM, IN_MENU_BACK, IN_MAP, IN_DODGE, IN_BACKSTEP, IN_SPRINT,
    IN_QUICK_ITEM_1, IN_PERSONAL_EFFECT_6=IN_QUICK_ITEM_1+11, IN_COUNT
};
static const char *const input_names[IN_COUNT]={
    "cross","circle","square","triangle","l1","r1","l2","r2","l3","r3","options","touchpad",
    "touchpad_right","up","down","left","right","ping","gather","move_up","move_down","move_left","move_right",
    "look_up","look_down","look_left","look_right","menu_confirm","menu_back","map","dodge","backstep","sprint",
    "quick_item_1","quick_item_2","quick_item_3","quick_item_4","quick_item_5","quick_item_6",
    "personal_effect_1","personal_effect_2","personal_effect_3","personal_effect_4","personal_effect_5","personal_effect_6",
};
static const uint32_t input_buttons[IN_COUNT]={
    BTN_CROSS,BTN_CIRCLE,BTN_SQUARE,BTN_TRIANGLE,BTN_L1,BTN_R1,BTN_L2,BTN_R2,BTN_L3,BTN_R3,
    BTN_OPTIONS,BTN_TOUCHPAD,0,BTN_UP,BTN_DOWN,BTN_LEFT,BTN_RIGHT,
};
#define MAX_BIND 4
/* Buttons after SDL's: the triggers, and the touchpad's press on its left and right side (Nightwatch: the
 * touchpad's one button pressed where the finger is, touch_side; a controller with two trackpads, as a Steam
 * Controller, gives one button for both). */
enum { PAD_LEFT_TRIGGER=SDL_GAMEPAD_BUTTON_COUNT, PAD_RIGHT_TRIGGER, PAD_TOUCH_LEFT, PAD_TOUCH_RIGHT };
typedef struct { int key_count, pad_count; SDL_Scancode keys[MAX_BIND]; int pad[MAX_BIND]; } Binding;
static Binding bindings[IN_COUNT];
static int bindings_ready;
static int pad_swap_sticks, pad_invert_look_x, pad_invert_look_y, pad_deadzone;
/* Nightwatch: the Settings screen's Controller Buttons rows (input.h, runtime_pad_remap_*): the game buttons, in
 * the rows' order. remap_touched: a row's pad.<input>= line was in bbport.ini or a row changed (its lines saved). */
static const int remap_inputs[]={IN_CROSS,IN_CIRCLE,IN_SQUARE,IN_TRIANGLE,IN_L1,IN_R1,IN_L2,IN_R2,IN_L3,IN_R3,
    IN_OPTIONS,IN_TOUCHPAD,IN_TOUCHPAD_RIGHT,IN_UP,IN_DOWN,IN_LEFT,IN_RIGHT,IN_PING,IN_GATHER};
#define REMAP_ROWS ((int)(sizeof(remap_inputs)/sizeof(*remap_inputs)))
static int remap_touched;
static uint32_t remap_taken;  /* our own actions (from IN_DODGE) that lost their button to a row: their lines are saved too */
/* Lantern 0.9.43: the controller's Dodge / Backstep / Sprint buttons (pad.dodge= ..., none by default) held on this
 * read, bits 1 / 2 / 4 (BbPcPad.actions): the PC controls make each from Circle as their keys
 * (shim/input/pad_actions_rules.h); without them each is Circle. */
static uint8_t pad_actions;
/* Nightwatch: the controller's quick item and personal effect buttons (pad.quick_item_1= ..., none by default) held on
 * this read, bits 0 .. 11 (BbPcPad.items; shim/input/item_keys.cpp). They work with the PC controls off too. */
static uint16_t pad_items;
static int remap_row_of(int input) {
    for (int r=0;r<REMAP_ROWS;++r) if (remap_inputs[r]==input) return r;
    return -1;
}

/* A round dead zone on the whole stick; speed starts from zero at its edge. */
static void apply_deadzone(uint8_t *x, uint8_t *y) {
    const float zone=pad_deadzone*1.28f, dx=*x-128.0f, dy=*y-128.0f, length=SDL_sqrtf(dx*dx+dy*dy);
    if (length<=zone) { *x=*y=128; return; }
    const float scale=(length-zone)*128.0f/(128.0f-zone)/length;
    const float nx=128.0f+dx*scale, ny=128.0f+dy*scale;
    *x=(uint8_t)(nx<0.0f ? 0 : nx>255.0f ? 255 : (int)(nx+0.5f));
    *y=(uint8_t)(ny<0.0f ? 0 : ny>255.0f ? 255 : (int)(ny+0.5f));
}

/* The default controller buttons (a game button's defaults in order). Menus always take these (sample_host): a
 * remap is the game's actions only, so a slip there never moves the menus' buttons. */
static const struct { int input, button; } default_pads[]={
    {IN_CROSS,SDL_GAMEPAD_BUTTON_SOUTH}, {IN_CIRCLE,SDL_GAMEPAD_BUTTON_EAST},
    {IN_SQUARE,SDL_GAMEPAD_BUTTON_WEST}, {IN_TRIANGLE,SDL_GAMEPAD_BUTTON_NORTH},
    {IN_L1,SDL_GAMEPAD_BUTTON_LEFT_SHOULDER}, {IN_R1,SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER},
    {IN_L2,PAD_LEFT_TRIGGER}, {IN_R2,PAD_RIGHT_TRIGGER},
    {IN_L3,SDL_GAMEPAD_BUTTON_LEFT_STICK}, {IN_R3,SDL_GAMEPAD_BUTTON_RIGHT_STICK},
    {IN_OPTIONS,SDL_GAMEPAD_BUTTON_START},
    {IN_TOUCHPAD,PAD_TOUCH_LEFT}, {IN_TOUCHPAD_RIGHT,PAD_TOUCH_RIGHT},
    {IN_PING,SDL_GAMEPAD_BUTTON_BACK}, /* the Share button; Touchpad + R3 always works too */
    {IN_UP,SDL_GAMEPAD_BUTTON_DPAD_UP}, {IN_DOWN,SDL_GAMEPAD_BUTTON_DPAD_DOWN},
    {IN_LEFT,SDL_GAMEPAD_BUTTON_DPAD_LEFT}, {IN_RIGHT,SDL_GAMEPAD_BUTTON_DPAD_RIGHT},
    {IN_MAP,SDL_GAMEPAD_BUTTON_START},
};
static void bind_defaults(void) {
    static const struct { int input; SDL_Scancode key; } keys[]={
        {IN_CROSS,SDL_SCANCODE_SPACE}, {IN_CIRCLE,SDL_SCANCODE_LSHIFT}, {IN_SQUARE,SDL_SCANCODE_E},
        {IN_TRIANGLE,SDL_SCANCODE_Q}, {IN_L1,SDL_SCANCODE_1}, {IN_R1,SDL_SCANCODE_3},
        {IN_L2,SDL_SCANCODE_R}, {IN_R2,SDL_SCANCODE_F}, {IN_L3,SDL_SCANCODE_Z}, {IN_R3,SDL_SCANCODE_C},
        {IN_OPTIONS,SDL_SCANCODE_RETURN}, {IN_TOUCHPAD,SDL_SCANCODE_TAB},
        {IN_TOUCHPAD_RIGHT,SDL_SCANCODE_BACKSPACE},
        {IN_UP,SDL_SCANCODE_I}, {IN_DOWN,SDL_SCANCODE_K}, {IN_LEFT,SDL_SCANCODE_J}, {IN_RIGHT,SDL_SCANCODE_L},
        {IN_MOVE_UP,SDL_SCANCODE_W}, {IN_MOVE_DOWN,SDL_SCANCODE_S}, {IN_MOVE_LEFT,SDL_SCANCODE_A},
        {IN_MOVE_RIGHT,SDL_SCANCODE_D}, {IN_LOOK_UP,SDL_SCANCODE_UP}, {IN_LOOK_DOWN,SDL_SCANCODE_DOWN},
        {IN_LOOK_LEFT,SDL_SCANCODE_LEFT}, {IN_LOOK_RIGHT,SDL_SCANCODE_RIGHT},
    };
    memset(bindings,0,sizeof bindings);
    for (size_t i=0;i<sizeof(keys)/sizeof(*keys);++i) {
        Binding *b=&bindings[keys[i].input]; b->keys[b->key_count++]=keys[i].key;
    }
    for (size_t i=0;i<sizeof(default_pads)/sizeof(*default_pads);++i) {
        Binding *b=&bindings[default_pads[i].input]; b->pad[b->pad_count++]=default_pads[i].button;
    }
}

static int pad_button_from_name(const char *name) {
    if (!SDL_strcasecmp(name,"lefttrigger")) return PAD_LEFT_TRIGGER;
    if (!SDL_strcasecmp(name,"righttrigger")) return PAD_RIGHT_TRIGGER;
    if (!SDL_strcasecmp(name,"touchpadleft")) return PAD_TOUCH_LEFT;
    if (!SDL_strcasecmp(name,"touchpadright")) return PAD_TOUCH_RIGHT;
    const SDL_GamepadButton b=SDL_GetGamepadButtonFromString(name);
    return b==SDL_GAMEPAD_BUTTON_INVALID ? -1 : (int)b;
}
static void load_bindings(void) {
    bind_defaults();
    const char *path=getenv("BB_CONFIG");
    FILE *f=path ? fopen(path,"r") : NULL;
    if (!f) return;
    char line[512];
    while (fgets(line,sizeof line,f)) {
        const int keyboard=!strncmp(line,"key.",4), pad=!strncmp(line,"pad.",4);
        char *eq=strchr(line,'=');
        if (!strncmp(line,"pad_",4) && eq) {
            const int value=atoi(eq+1);
            if (!strncmp(line,"pad_swap_sticks=",16)) pad_swap_sticks=value!=0;
            else if (!strncmp(line,"pad_invert_look_x=",18)) pad_invert_look_x=value!=0;
            else if (!strncmp(line,"pad_invert_look_y=",18)) pad_invert_look_y=value!=0;
            else if (!strncmp(line,"pad_deadzone=",13)) pad_deadzone=value<0 ? 0 : value>50 ? 50 : value;
            continue;
        }
        if ((!keyboard && !pad) || !eq) continue;
        *eq=0;
        int input=-1;
        for (int i=0;i<IN_COUNT;++i) if (!strcmp(line+4,input_names[i])) input=i;
        if (input<0 || (pad && input>=IN_MOVE_UP && input<IN_MENU_CONFIRM) || (keyboard && input>=IN_MENU_CONFIRM)) {
            printf("Runtime: controls: unknown input %s\n",line); continue;
        }
        Binding *b=&bindings[input];
        if (keyboard) b->key_count=0; else b->pad_count=0;
        if (pad && remap_row_of(input)>=0) remap_touched=1;
        for (char *name=strtok(eq+1,",\r\n"); name; name=strtok(NULL,",\r\n")) {
            while (*name==' ') ++name;
            for (char *end=name+strlen(name); end>name && end[-1]==' ';) *--end=0;
            if (!*name) continue;
            if (keyboard) {
                const SDL_Scancode s=SDL_GetScancodeFromName(name);
                if (s==SDL_SCANCODE_UNKNOWN) printf("Runtime: controls: unknown key \"%s\" for %s\n",name,line+4);
                else if (b->key_count<MAX_BIND) b->keys[b->key_count++]=s;
            } else {
                const int button=pad_button_from_name(name);
                if (button<0) printf("Runtime: controls: unknown gamepad button \"%s\" for %s\n",name,line+4);
                else if (b->pad_count<MAX_BIND)
                    b->pad[b->pad_count++]=button!=SDL_GAMEPAD_BUTTON_TOUCHPAD ? button
                                          : input==IN_TOUCHPAD_RIGHT ? PAD_TOUCH_RIGHT : PAD_TOUCH_LEFT;
            }
        }
    }
    fclose(f);
}
static int key_down(const bool *k, int input) {
    for (int i=0;i<bindings[input].key_count;++i) if (k[bindings[input].keys[i]]) return 1;
    return 0;
}
static int menu_pad_button(int b) {
    for (int m=IN_MENU_CONFIRM;m<=IN_MENU_BACK;++m)
        for (int i=0;i<bindings[m].pad_count;++i) if (bindings[m].pad[i]==b) return 1;
    return 0;
}
/* The bound gamepad buttons' state; triggers as their analog value. in_menu: the menu buttons
 * (above) are left out. */
/* The game's buttons the map button also drives (Options for the default Start): its press is
 * theirs on a tap and the map's on a hold. None: the button is the map's alone, a press opens it. */
static uint32_t map_shared_buttons(void) {
    uint32_t shared=0;
    for (int i=IN_CROSS;i<=IN_RIGHT;++i)
        for (int a=0;a<bindings[i].pad_count;++a)
            for (int m=0;m<bindings[IN_MAP].pad_count;++m)
                if (bindings[i].pad[a]==bindings[IN_MAP].pad[m]) shared|=input_buttons[i];
    return shared;
}
#define MAP_HOLD_US 500000u
static PadHold map_hold;
static int map_hold_reset_due;

/* The touchpad's side this read (touch_side, set at the read's start): 0 left, 1 right, -1 no finger. */
static int touch_now=-1;
/* The touchpad's left or right side pressed. One touchpad: its button, on the finger's half (no finger seen: the
 * left, Gestures, as the PS4's press). Two trackpads (a Steam Controller): the touchpad button is the left pad's
 * click and MISC2 the right pad's (2026-11-19's log: the right pad's click never set the touchpad button, MISC2
 * came with its finger; unproven beyond that one controller). */
static int touch_pressed(SDL_Gamepad *g, int right) {
    if (SDL_GetNumGamepadTouchpads(g)>=2)
        return SDL_GetGamepadButton(g,right ? SDL_GAMEPAD_BUTTON_MISC2 : SDL_GAMEPAD_BUTTON_TOUCHPAD);
    return SDL_GetGamepadButton(g,SDL_GAMEPAD_BUTTON_TOUCHPAD) && (touch_now==1)==right;
}
static int button_value(SDL_Gamepad *g, int b) {
    if (b==PAD_LEFT_TRIGGER) return trigger(SDL_GetGamepadAxis(g,SDL_GAMEPAD_AXIS_LEFT_TRIGGER));
    if (b==PAD_RIGHT_TRIGGER) return trigger(SDL_GetGamepadAxis(g,SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
    if (b==PAD_TOUCH_LEFT || b==PAD_TOUCH_RIGHT) return touch_pressed(g,b==PAD_TOUCH_RIGHT) ? 255 : 0;
    return SDL_GetGamepadButton(g,(SDL_GamepadButton)b) ? 255 : 0;
}
static int pad_value(SDL_Gamepad *g, int input, int in_menu) {
    int value=0;
    for (int i=0;i<bindings[input].pad_count;++i) {
        const int b=bindings[input].pad[i];
        if (in_menu && menu_pad_button(b)) continue;
        const int v=button_value(g,b);
        if (v>value) value=v;
    }
    return value;
}

/* pad_value with the default buttons (default_pads): a menu's. */
static int default_value(SDL_Gamepad *g, int input, int in_menu) {
    int value=0;
    for (size_t i=0;i<sizeof(default_pads)/sizeof(*default_pads);++i) {
        if (default_pads[i].input!=input) continue;
        const int b=default_pads[i].button;
        if (in_menu && menu_pad_button(b)) continue;
        const int v=button_value(g,b);
        if (v>value) value=v;
    }
    return value;
}

/* Gestures (touchpad: the touchpad's left) and Personal Effects (touchpad_right: its right): which side a finger
 * is on (-1: none). One touchpad: its half. Two or more (a Steam Controller's trackpads): the first is the left, the
 * others the right; fingers on both: the side whose finger came last (the other thumb rests). */
static int touch_side(SDL_Gamepad *g) {
    static int had_left, had_right, newest=-1;
    const int pads=SDL_GetNumGamepadTouchpads(g);
    int left=0, right=0;
    for (int t=0;t<pads;++t)
        for (int f=0;f<SDL_GetNumGamepadTouchpadFingers(g,t);++f) {
            bool down=false;
            float x=0, y=0;
            if (SDL_GetGamepadTouchpadFinger(g,t,f,&down,&x,&y,NULL) && down) {
                if (pads>=2 ? t>0 : x>=0.5f) right=1;
                else left=1;
            }
        }
    if (left && !had_left) newest=0;
    if (right && !had_right) newest=1;
    had_left=left, had_right=right;
    return left && right ? newest : right ? 1 : left ? 0 : -1;
}
/* A touch input pressed: one of its buttons; in a menu the default one too (the menus' own), and its own still
 * (pressed again, it closes the gestures it opened). */
static int touch_down(SDL_Gamepad *g, int input, int menus) {
    for (int i=0;i<bindings[input].pad_count;++i)
        if (button_value(g,bindings[input].pad[i])>30) return 1;
    return menus && default_value(g,input,0)>30;
}

static uint8_t key_axis(uint8_t value, int negative, int positive) {
    return negative || positive ? (uint8_t)(128-(negative ? 128 : 0)+(positive ? 127 : 0)) : value;
}
static void apply_keyboard(PadData *d, const bool *k) {
    for (int i=IN_CROSS;i<=IN_RIGHT;++i)
        if (i!=IN_TOUCHPAD && i!=IN_TOUCHPAD_RIGHT && key_down(k,i)) d->buttons|=input_buttons[i];
    if (key_down(k,IN_TOUCHPAD)) touch_click(d,0);
    if (key_down(k,IN_TOUCHPAD_RIGHT)) touch_click(d,1);
    if (key_down(k,IN_L2)) d->l2=255;
    if (key_down(k,IN_R2)) d->r2=255;
    d->left_x=key_axis(d->left_x,key_down(k,IN_MOVE_LEFT),key_down(k,IN_MOVE_RIGHT));
    d->left_y=key_axis(d->left_y,key_down(k,IN_MOVE_UP),key_down(k,IN_MOVE_DOWN));
    d->right_x=key_axis(d->right_x,key_down(k,IN_LOOK_LEFT),key_down(k,IN_LOOK_RIGHT));
    d->right_y=key_axis(d->right_y,key_down(k,IN_LOOK_UP),key_down(k,IN_LOOK_DOWN));
}

/* Nightwatch: a Controller Buttons capture (runtime_pad_remap_capture), run on the pad's reads (under lock). It
 * takes the next button pressed after it began (one held then, the press that began it, only when pressed again);
 * Escape or REMAP_TIMEOUT_US keeps the row. remap_release: ended, until what was held then (and Escape) is let go. */
#define REMAP_TIMEOUT_US 8000000u
static int remap_target=-1, remap_release;
static uint64_t remap_since, remap_serial;
static const char *remap_button_name(int b) {
    switch (b) {
    case SDL_GAMEPAD_BUTTON_SOUTH: return "Cross";
    case SDL_GAMEPAD_BUTTON_EAST: return "Circle";
    case SDL_GAMEPAD_BUTTON_WEST: return "Square";
    case SDL_GAMEPAD_BUTTON_NORTH: return "Triangle";
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return "L1";
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return "R1";
    case PAD_LEFT_TRIGGER: return "L2";
    case PAD_RIGHT_TRIGGER: return "R2";
    case SDL_GAMEPAD_BUTTON_LEFT_STICK: return "L3";
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return "R3";
    case SDL_GAMEPAD_BUTTON_START: return "Options";
    case SDL_GAMEPAD_BUTTON_BACK: return "Share";
    case SDL_GAMEPAD_BUTTON_TOUCHPAD: return "Touchpad";
    case PAD_TOUCH_LEFT: return "Touchpad (left)";
    case PAD_TOUCH_RIGHT: return "Touchpad (right)";
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return "D-pad Up";
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return "D-pad Down";
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return "D-pad Left";
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return "D-pad Right";
    case SDL_GAMEPAD_BUTTON_MISC1: return "Mute";
    case SDL_GAMEPAD_BUTTON_LEFT_PADDLE1: return "Left Paddle 1";
    case SDL_GAMEPAD_BUTTON_LEFT_PADDLE2: return "Left Paddle 2";
    case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1: return "Right Paddle 1";
    case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2: return "Right Paddle 2";
    default: return "Extra Button";
    }
}
static const char *remap_ini_name(int b) {
    if (b==PAD_LEFT_TRIGGER) return "lefttrigger";
    if (b==PAD_RIGHT_TRIGGER) return "righttrigger";
    if (b==PAD_TOUCH_LEFT) return "touchpadleft";
    if (b==PAD_TOUCH_RIGHT) return "touchpadright";
    const char *name=SDL_GetGamepadStringForButton((SDL_GamepadButton)b);
    return name ? name : "";
}
/* The buttons a capture offers: not the PS / Guide button (the system's) and not the extra ones (MISC2 .. MISC6): a
 * Steam Input controller reports some of those as held all the time, or flickering (a DualSense Edge through
 * Steam: misc5 held, misc6 on and off), which kept a capture from ever starting and took misc6 as a button. */
static int remap_offered(int b) {
    return b!=SDL_GAMEPAD_BUTTON_GUIDE && (b<SDL_GAMEPAD_BUTTON_MISC2 || b>SDL_GAMEPAD_BUTTON_MISC6);
}
/* Every offered button held now (bit b: SDL_GamepadButton b; the triggers PAD_LEFT_TRIGGER, PAD_RIGHT_TRIGGER). */
static uint64_t remap_held(SDL_Gamepad *g) {
    uint64_t held=0;
    if (!g) return 0;
    for (int b=0;b<SDL_GAMEPAD_BUTTON_COUNT;++b)
        if (remap_offered(b) && SDL_GetGamepadButton(g,(SDL_GamepadButton)b)) held|=1ull<<b;
    if (trigger(SDL_GetGamepadAxis(g,SDL_GAMEPAD_AXIS_LEFT_TRIGGER))>30) held|=1ull<<PAD_LEFT_TRIGGER;
    if (trigger(SDL_GetGamepadAxis(g,SDL_GAMEPAD_AXIS_RIGHT_TRIGGER))>30) held|=1ull<<PAD_RIGHT_TRIGGER;
    held&=~(1ull<<SDL_GAMEPAD_BUTTON_TOUCHPAD);  /* the touchpad's press: its side */
    if (touch_pressed(g,0)) held|=1ull<<PAD_TOUCH_LEFT;
    if (touch_pressed(g,1)) held|=1ull<<PAD_TOUCH_RIGHT;
    return held;
}
/* remap_prev: what was held at the last read (a capture takes a button pressed since); remap_fresh: the capture's
 * first read is still to come (what is held then, the press that began it, is not taken until pressed again);
 * remap_release_mask: what was held when it ended, kept from the game until let go. */
static uint64_t remap_prev, remap_release_mask;
static int remap_fresh;
static void remap_end(const char *how, uint64_t held) {
    printf("Runtime: controller buttons: %s %s\n",input_names[remap_inputs[remap_target]],how);
    __atomic_store_n(&remap_target,-1,__ATOMIC_RELAXED);
    remap_release_mask=held;
    __atomic_store_n(&remap_release,1,__ATOMIC_RELAXED);
}
/* The row takes the button alone; a row that had it gets the row's old button in its place (a swap), so every
 * button pressed before still presses a game button. */
static void remap_assign(int row, int button) {
    Binding *t=&bindings[remap_inputs[row]];
    const int old=t->pad_count ? t->pad[0] : -1;
    for (int r=0;r<REMAP_ROWS;++r) {
        if (r==row) continue;
        Binding *o=&bindings[remap_inputs[r]];
        int has_old=0;
        for (int i=0;i<o->pad_count;++i) has_old|=o->pad[i]==old;
        for (int i=0;i<o->pad_count;++i) {
            if (o->pad[i]!=button) continue;
            if (old>=0 && old!=button && !has_old) {
                o->pad[i]=old;
                printf("Runtime: controller buttons: %s now on %s\n",input_names[remap_inputs[r]],remap_ini_name(old));
            } else {
                memmove(&o->pad[i],&o->pad[i+1],sizeof(int)*(size_t)(o->pad_count-i-1));
                --o->pad_count; --i;
            }
        }
    }
    /* Dodge, Backstep, Sprint and the item buttons have no row here: the button is the game's now, not theirs too. */
    for (int i=IN_DODGE;i<IN_COUNT;++i) {
        Binding *o=&bindings[i];
        for (int n=0;n<o->pad_count;++n) {
            if (o->pad[n]!=button) continue;
            memmove(&o->pad[n],&o->pad[n+1],sizeof(int)*(size_t)(o->pad_count-n-1));
            --o->pad_count; --n;
            remap_taken|=1u<<(i-IN_DODGE);
            printf("Runtime: controller buttons: %s no longer on %s\n",input_names[i],remap_ini_name(button));
        }
    }
    t->pad_count=1; t->pad[0]=button;
    remap_touched=1;
    __atomic_add_fetch(&remap_serial,1,__ATOMIC_RELAXED);
}
/* 1: the game gets no buttons this read (a capture, or what was held at its end still held). */
static int remap_step(SDL_Gamepad *g, const bool *k) {
    const int escape=k && k[SDL_SCANCODE_ESCAPE];
    const uint64_t held=remap_held(g);
    const uint64_t pressed=held&~remap_prev;
    remap_prev=held;
    if (__atomic_load_n(&remap_target,__ATOMIC_RELAXED)<0) {
        if (remap_release && !(held&remap_release_mask) && !escape) __atomic_store_n(&remap_release,0,__ATOMIC_RELAXED);
        return remap_release;
    }
    if (remap_fresh) { remap_fresh=0; return 1; }  /* the first read: what is held now began it */
    if (escape || now_us()-remap_since>REMAP_TIMEOUT_US) {
        remap_end(escape ? "kept (Escape)" : "kept (no button in 8 s)",held);
        return 1;
    }
    if (pressed) {
        int b=0;
        while (!(pressed>>b&1)) ++b;
        remap_assign(remap_target,b);
        printf("Runtime: controller buttons: %s now on %s\n",input_names[remap_inputs[remap_target]],remap_ini_name(b));
        remap_end("rebound",held);
    }
    return 1;
}

static void sample_host(PadData *d, int captured) {
    report_guest_heap();
    memset(d,0,sizeof(*d));
    d->left_x=d->left_y=d->right_x=d->right_y=128;
    d->orientation[3]=1.0f;
    d->connected=1; d->connected_count=connected_count ? connected_count : 1;
    d->timestamp=now_us();
    static int headless=-1;
    if (headless<0) { const char *value=getenv("BB_HEADLESS"); headless=value && value[0]=='1'; }
    if (headless) return;
    pad_actions=0;
    pad_items=0;
    SDL_Gamepad *g=current_gamepad();
    if (!bindings_ready) { load_bindings(); bindings_ready=1; }
    if (captured) { map_hold_reset_due=1; return; } /* settings menu or map open: neutral input */
    const bool *k=SDL_WasInit(SDL_INIT_VIDEO) ? SDL_GetKeyboardState(NULL) : NULL;
    touch_now=g ? touch_side(g) : -1;
    const int remap_hold=remap_step(g,k); /* a Controller Buttons capture: the game gets nothing */
    if (remap_hold) g=NULL;
    static int ping_pad_down;
    const int ping_pad = g && pad_value(g,IN_PING,0)>30;
    if (ping_pad && !ping_pad_down && bbgpu_ping_combo_enabled()) bbgpu_ping_request();
    ping_pad_down = ping_pad;
    static int gather_pad_down;
    const int gather_pad = g && pad_value(g,IN_GATHER,0)>30;
    if (gather_pad && !gather_pad_down && bbgpu_gather_combo_enabled()) bbgpu_gather_request("gather button");
    gather_pad_down = gather_pad;
    if (g) {
        int touch_right=0;
        uint32_t menu_confirm=0, menu_back=0;
        int in_menu=0, menu_down=0;
        static int menu_held;
        /* a menu (the game's, the front end, a list with a choice): the default buttons, not the remapped ones */
        const int menus=bbgpu_menu_buttons(&menu_confirm,&menu_back);
        if (bindings[IN_MENU_CONFIRM].pad_count || bindings[IN_MENU_BACK].pad_count) {
            in_menu=menus;
            menu_down=(pad_value(g,IN_MENU_CONFIRM,0)>30 ? 1 : 0)|(pad_value(g,IN_MENU_BACK,0)>30 ? 2 : 0);
            menu_held=in_menu ? menu_down : menu_held&menu_down;
        }
        for (int i=IN_CROSS;i<=IN_RIGHT;++i) {
            if (i==IN_TOUCHPAD || i==IN_TOUCHPAD_RIGHT) continue;  /* below */
            const int v=menus ? default_value(g,i,in_menu || menu_held) : pad_value(g,i,in_menu || menu_held);
            if (i==IN_L2) d->l2=(uint8_t)v;
            if (i==IN_R2) d->r2=(uint8_t)v;
            if (v>30) d->buttons|=input_buttons[i];
        }
        const int side=touch_now;
        const int gestures=touch_down(g,IN_TOUCHPAD,menus);
        touch_right=touch_down(g,IN_TOUCHPAD_RIGHT,menus);
        if (gestures) d->buttons|=BTN_TOUCHPAD;
        for (int i=IN_DODGE;i<=IN_SPRINT;++i)
            if (pad_value(g,i,in_menu || menu_held)>30) pad_actions|=(uint8_t)(1u<<(i-IN_DODGE));
        for (int i=IN_QUICK_ITEM_1;i<=IN_PERSONAL_EFFECT_6;++i)
            if (pad_value(g,i,in_menu || menu_held)>30) pad_items|=(uint16_t)(1u<<(i-IN_QUICK_ITEM_1));
        if (in_menu) {
            if (menu_down&1) d->buttons|=menu_confirm;
            if (menu_down&2) d->buttons|=menu_back;
        }
        /* In a menu a button with a default use has only that one: without this, A on Sprint confirms and goes back
         * (Circle). A paddle's Dodge stays Circle (back). */
        if (menus && (d->buttons || d->l2>30 || d->r2>30)) pad_actions=0;
        d->left_x=axis(SDL_GetGamepadAxis(g,SDL_GAMEPAD_AXIS_LEFTX)); d->left_y=axis(SDL_GetGamepadAxis(g,SDL_GAMEPAD_AXIS_LEFTY));
        d->right_x=axis(SDL_GetGamepadAxis(g,SDL_GAMEPAD_AXIS_RIGHTX)); d->right_y=axis(SDL_GetGamepadAxis(g,SDL_GAMEPAD_AXIS_RIGHTY));
        if (pad_deadzone) {
            apply_deadzone(&d->left_x,&d->left_y);
            apply_deadzone(&d->right_x,&d->right_y);
        }
        if (pad_swap_sticks) {
            uint8_t t=d->left_x; d->left_x=d->right_x; d->right_x=t;
            t=d->left_y; d->left_y=d->right_y; d->right_y=t;
        }
        if (pad_invert_look_x) d->right_x=(uint8_t)(255-d->right_x);
        if (pad_invert_look_y) d->right_y=(uint8_t)(255-d->right_y);
        if (SDL_GetNumGamepadTouchpads(g)>0) {
            const int fingers=SDL_GetNumGamepadTouchpadFingers(g,0);
            for (int finger=0;finger<fingers && d->touch_count<2;++finger) {
                bool down=false;
                float x=0, y=0;
                if (SDL_GetGamepadTouchpadFinger(g,0,finger,&down,&x,&y,NULL) && down) {
                    d->touches[d->touch_count++]=(PadTouch){.x=touch_axis(x,1919),
                        .y=touch_axis(y,942),.id=(uint8_t)finger};
                }
            }
        }
        /* The map button (pad.map): held, the map (bbgpu_map_toggle); a tap, the game's. Only with
         * the map on, else the button is the game's as ever. */
        const int map_down=bbgpu_map_available() && pad_value(g,IN_MAP,0)>30;
        if (map_hold_reset_due) { pad_hold_reset(&map_hold,map_down); map_hold_reset_due=0; }
        const uint32_t shared=map_shared_buttons();
        int game;
        if (pad_hold_step(&map_hold,map_down,now_us(),shared ? MAP_HOLD_US : 0,&game)) {
            puts("Runtime: map (map button held)");
            bbgpu_map_toggle();
        }
        if (game==PAD_GAME_HIDE) d->buttons&=~shared;
        else if (game==PAD_GAME_PRESS) d->buttons|=shared;
        // The touchpad pressed where its side's input has it: the game reads the fingers (their side, as ever). Else
        // Gestures is a click on the touchpad's left, Personal Effects on its right (a button, a second trackpad).
        const int real=d->touch_count && SDL_GetNumGamepadTouchpads(g)==1 &&
                       SDL_GetGamepadButton(g,SDL_GAMEPAD_BUTTON_TOUCHPAD) && (side==0 ? gestures : touch_right);
        if (real) d->buttons|=BTN_TOUCHPAD;
        else if (d->buttons & BTN_TOUCHPAD) touch_click(d,0);
        else if (touch_right) touch_click(d,1);
    }
    int nk=0; if(k) SDL_GetKeyboardState(&nk);
    BbPcPad pc={.buttons=d->buttons,.lx=d->left_x,.ly=d->left_y,.rx=d->right_x,.ry=d->right_y,
        .l2=d->l2,.r2=d->r2,.touch_count=d->touch_count,.actions=pad_actions,.items=pad_items};
    for(int i=0;i<d->touch_count && i<2;i++) {pc.touch[i].x=d->touches[i].x;pc.touch[i].y=d->touches[i].y;pc.touch[i].id=d->touches[i].id;}
    if (remap_hold) k=NULL, nk=0; /* the keys too (input.cpp holds them as well: runtime_pad_remap_blocking) */
    if(bbgpu_pc_input(&pc,k,nk,g!=NULL)) {
        d->buttons=pc.buttons;d->left_x=pc.lx;d->left_y=pc.ly;d->right_x=pc.rx;d->right_y=pc.ry;
        d->l2=pc.l2;d->r2=pc.r2;d->touch_count=pc.touch_count;
        for(int i=0;i<pc.touch_count && i<2;i++)d->touches[i]=(PadTouch){.x=pc.touch[i].x,.y=pc.touch[i].y,.id=pc.touch[i].id};
    } else {
      static int told;
      if (pad_actions && !told++) puts("Runtime: controls: pad.dodge, pad.backstep and pad.sprint press Circle with PC controls off");
      if (pad_actions) d->buttons|=BTN_CIRCLE;
      if (k) {
        apply_keyboard(d,k);
        /* Without the PC controls the keyboard has no bindable Ping: V pings. With them, the Ping
         * key the launcher shows (bind.ping, input.cpp) does, and V is free for other bindings. */
        static int ping_key_down;
        const int ping_key = k[SDL_SCANCODE_V];
        if (ping_key && !ping_key_down && bbgpu_ping_combo_enabled()) bbgpu_ping_request();
        ping_key_down = ping_key;
      }
      /* our screens (Settings) read the pad there and take their buttons from the game */
      pc.buttons=d->buttons;pc.lx=d->left_x;pc.ly=d->left_y;pc.rx=d->right_x;pc.ry=d->right_y;pc.l2=d->l2;pc.r2=d->r2;
      bbgpu_screen_input(&pc);
      d->buttons=pc.buttons;d->left_x=pc.lx;d->left_y=pc.ly;d->right_x=pc.rx;d->right_y=pc.ry;d->l2=pc.l2;d->r2=pc.r2;
    }
}

static struct { uint32_t buttons; int stick[4]; int touch_side; } injected={0,{-1,-1,-1,-1},-1};
static int replay_armed;
static uint64_t replay_start;
static void read_inject(void) {
    static const char *path; static int checked; static uint64_t last_check; static struct timespec mtime;
    if (!checked) { path=getenv("BB_PAD_FILE"); checked=1; }
    if (!path || !*path) return;
    uint64_t now=now_us();
    if (now-last_check<20000) return;
    last_check=now;
    struct stat st;
    if (stat(path,&st)!=0) return;
#ifdef _WIN32
    if (st.st_mtime==mtime.tv_sec && st.st_size==mtime.tv_nsec) return;
    mtime.tv_sec=st.st_mtime; mtime.tv_nsec=(long)st.st_size;
#else
    if (st.st_mtim.tv_sec==mtime.tv_sec && st.st_mtim.tv_nsec==mtime.tv_nsec) return;
    mtime=st.st_mtim;
#endif
    FILE *f=fopen(path,"r");
    if (!f) return;
    static const struct { const char *name; uint32_t ps; } names[]={
        {"cross",BTN_CROSS}, {"circle",BTN_CIRCLE}, {"square",BTN_SQUARE}, {"triangle",BTN_TRIANGLE},
        {"l1",BTN_L1}, {"r1",BTN_R1}, {"l2",BTN_L2}, {"r2",BTN_R2}, {"l3",BTN_L3}, {"r3",BTN_R3},
        {"options",BTN_OPTIONS}, {"touchpad",BTN_TOUCHPAD},
        {"up",BTN_UP}, {"down",BTN_DOWN}, {"left",BTN_LEFT}, {"right",BTN_RIGHT},
    };
    static const char *sticks[]={"lx=","ly=","rx=","ry="};
    injected.buttons=0;
    injected.touch_side=-1;
    for (int i=0;i<4;++i) injected.stick[i]=-1;
    char token[64];
    while (fscanf(f,"%63s",token)==1) {
        if (!strcmp(token,"replay") && replay_armed!=1) { replay_armed=1; replay_start=0; }
        if (!strcmp(token,"touchpad_left") || !strcmp(token,"touchpad_right")) {
            injected.buttons|=BTN_TOUCHPAD;
            injected.touch_side=!strcmp(token,"touchpad_right");
        }
        for (size_t i=0;i<sizeof(names)/sizeof(*names);++i) if (!strcmp(token,names[i].name)) injected.buttons|=names[i].ps;
        for (int i=0;i<4;++i) if (!strncmp(token,sticks[i],3)) { int v=atoi(token+3); injected.stick[i]=v<0 ? 0 : v>255 ? 255 : v; }
    }
    fclose(f);
    printf("Runtime: pad file: buttons 0x%x sticks %d %d %d %d\n",injected.buttons,
           injected.stick[0],injected.stick[1],injected.stick[2],injected.stick[3]);
}
typedef struct { uint32_t ms, buttons; uint8_t axes[4], l2, r2; } PadSample;
static FILE *record_file;
static uint64_t record_start;
static PadSample record_last;
static void record_sample(const PadData *d) {
    static const char *path; static int checked, f9_was_down;
    if (!checked) { path=getenv("BB_PAD_RECORD"); checked=1; }
    if (!path || !*path || !sdl_ready) return;
    const bool *k=SDL_GetKeyboardState(NULL);
    const int f9=k && k[SDL_SCANCODE_F9];
    if (f9 && !f9_was_down) {
        if (record_file) {
            fclose(record_file); record_file=NULL;
            printf("Runtime: pad recording stopped (%s)\n",path);
        } else if ((record_file=fopen(path,"w"))) {
            record_start=now_us();
            memset(&record_last,0xff,sizeof(record_last));
            printf("Runtime: pad recording started (%s, F9 stops)\n",path);
        }
    }
    f9_was_down=f9;
    if (!record_file) return;
    PadSample s={(uint32_t)((now_us()-record_start)/1000),d->buttons,
                 {d->left_x,d->left_y,d->right_x,d->right_y},d->l2,d->r2};
    if (s.buttons==record_last.buttons && !memcmp(s.axes,record_last.axes,4) &&
        s.l2==record_last.l2 && s.r2==record_last.r2) return;
    record_last=s;
    fprintf(record_file,"%u %u %u %u %u %u %u %u\n",s.ms,s.buttons,s.axes[0],s.axes[1],s.axes[2],
            s.axes[3],s.l2,s.r2);
    fflush(record_file);
}
static PadSample *replay; static size_t replay_count, replay_next;
static void replay_sample(PadData *d) {
    if (!replay_armed) return;
    if (!replay_start) {
        static int loaded;
        if (!loaded) {
            loaded=1;
            const char *path=getenv("BB_PAD_REPLAY");
            FILE *f=path ? fopen(path,"r") : NULL;
            PadSample s; unsigned v[8]; size_t cap=0;
            while (f && fscanf(f,"%u %u %u %u %u %u %u %u",&v[0],&v[1],&v[2],&v[3],&v[4],&v[5],&v[6],&v[7])==8) {
                s=(PadSample){v[0],v[1],{(uint8_t)v[2],(uint8_t)v[3],(uint8_t)v[4],(uint8_t)v[5]},(uint8_t)v[6],(uint8_t)v[7]};
                if (replay_count==cap && !(replay=realloc(replay,(cap=cap ? cap*2 : 1024)*sizeof(*replay)))) break;
                replay[replay_count++]=s;
            }
            if (f) fclose(f);
            printf("Runtime: pad replay of %zu samples from %s\n",replay_count,path ? path : "(unset)");
        }
        replay_start=now_us();
        replay_next=0;
    }
    const uint32_t ms=(uint32_t)((now_us()-replay_start)/1000);
    while (replay_next<replay_count && replay[replay_next].ms<=ms) ++replay_next;
    if (!replay_next) return;
    if (replay_next==replay_count && ms>replay[replay_count-1].ms+500) {
        if (replay_armed==1) { puts("Runtime: pad replay finished"); replay_armed=2; }
        return;
    }
    const PadSample *s=&replay[replay_next-1];
    d->buttons=s->buttons;
    d->left_x=s->axes[0]; d->left_y=s->axes[1]; d->right_x=s->axes[2]; d->right_y=s->axes[3];
    d->l2=s->l2; d->r2=s->r2;
}
static void touch_ids(PadData *d) {
    static uint8_t next_id=1, ids[2]; static int down[2]; static uint64_t since;
    for (int i=0;i<2;++i) {
        const int now=i<d->touch_count;
        if (now && !down[i]) { ids[i]=next_id; next_id=next_id==127 ? 1 : next_id+1; }
        down[i]=now;
        if (now) d->touches[i].id=ids[i];
    }
    if (!d->touch_count) since=0;
    else if (!since) since=d->timestamp;
    d->touch_held_time=d->touch_count ? (uint32_t)(d->timestamp-since) : 0;
}
/* The buttons held when the settings menu or the map closes (overlay_hold.h, from Lantern a4b92fcc6): only
 * those are kept from the game, each until let go of or for 500 ms; before, every button was zero until all
 * were let go of, so a sprint held through the menu blocked the attack and the rest. */
static OverlayHold overlay_hold;
static void overlay_hold_note(OverlayHoldChange change) {
    if (change==OVERLAY_HOLD_TAKEN) puts("Runtime: the overlay took the input, the game reads an idle pad until it closes");
    if (change==OVERLAY_HOLD_RELEASED)
        printf("Runtime: the overlay released the input; buttons held then (%#x) pass once let go of or after 500 ms\n",
               (unsigned)overlay_hold.latched);
}
static uint32_t director_buttons, last_sample_buttons, cross_presses;
static int director_axes[4]={-1,-1,-1,-1};
void runtime_pad_director_press(uint32_t buttons) { __atomic_store_n(&director_buttons,buttons,__ATOMIC_RELAXED); }
/* runtime_pad_director_mask (visy 8a21ce20, CL-4b4614): buttons held back from the player (the title's Cross while the
 * FROM sign-in runs: a Continue pressed meanwhile leaves the game offline). The director's own presses and the pad
 * file's pass. */
static volatile uint32_t director_mask;
void runtime_pad_director_mask(uint32_t buttons) { __atomic_store_n(&director_mask,buttons,__ATOMIC_RELAXED); }
void runtime_pad_director_sticks(int lx,int ly,int rx,int ry) {
    const int values[4]={lx,ly,rx,ry};
    for (int i=0;i<4;++i) __atomic_store_n(&director_axes[i],values[i],__ATOMIC_RELAXED);
}
uint32_t runtime_pad_last_buttons(void) { return __atomic_load_n(&last_sample_buttons,__ATOMIC_RELAXED); }
/* When Cross or Circle last went down in what the game was handed (monotonic us, 0 = never): a confirm box
 * tells a fresh press from one still held from the window before it (gpu/shim/bbport_hifps.cpp; visy 0.8.0,
 * droogie/bbhost 602a958's idea). */
static uint64_t confirm_down_us;
double runtime_pad_confirm_press_age(void) {
    const uint64_t at=__atomic_load_n(&confirm_down_us,__ATOMIC_RELAXED);
    return at ? (double)(now_us()-at)/1e6 : 1e9;
}
/* runtime_pad_last_left: the left stick of the last sample the game read, lx | ly << 8 (0..255, 128
 * neutral; the party's host-death lock log compares it with the chr's movement; visy 0.7.0). */
static uint32_t last_sample_left=0x8080u;
uint32_t runtime_pad_last_left(void) { return __atomic_load_n(&last_sample_left,__ATOMIC_RELAXED); }
uint32_t runtime_pad_cross_presses(void) { return __atomic_load_n(&cross_presses,__ATOMIC_RELAXED); }
static void ping_combo(PadData *d) {
    static int state, right, r3_prev, l3_prev, l1_prev; /* state 0 idle, 1 touchpad held back, 2 combo sent */
    static uint32_t combo_button; /* the combo's stick click (BTN_R3 / BTN_L3), held back too */
    static uint64_t click_until;
    const uint64_t now=now_us();
    const int tp=(d->buttons & BTN_TOUCHPAD)!=0, r3=(d->buttons & BTN_R3)!=0, l3=(d->buttons & BTN_L3)!=0;
    const int l1=(d->buttons & BTN_L1)!=0;
    const int r3_rise=r3 && !r3_prev, l3_rise=l3 && !l3_prev, l1_rise=l1 && !l1_prev;
    r3_prev=r3;
    l3_prev=l3;
    l1_prev=l1;
    switch (state) {
    case 0:
        if (!tp || !(bbgpu_ping_combo_enabled() || bbgpu_gather_combo_enabled() || bbgpu_chat_enabled())) {
            if (click_until) {
                if (now<click_until) touch_click(d,right);
                else click_until=0;
            }
            return;
        }
        state=1; click_until=0;
        right=d->touch_count>0 && d->touches[0].x>=960;
        /* the stick click pressed on the same sample (a director's tap) counts too */
        /* fall through */
    case 1:
        if (r3_rise && bbgpu_ping_combo_enabled()) {
            state=2; combo_button=BTN_R3;
            bbgpu_ping_request(); puts("Runtime: ping (touchpad + R3)");
            break;
        }
        if (l3_rise && bbgpu_gather_combo_enabled()) {
            state=2; combo_button=BTN_L3;
            bbgpu_gather_request("touchpad + L3"); puts("Runtime: gather (touchpad + L3)");
            break;
        }
        if (l1_rise && bbgpu_chat_enabled()) { /* party text chat (party_chat.h): the preset list */
            state=2; combo_button=BTN_L1;
            bbgpu_chat_request_pad("touchpad + L1"); puts("Runtime: party chat (touchpad + L1)");
            break;
        }
        if (!tp) { state=0; click_until=now+120000; touch_click(d,right); return; }
        break;
    default:
        if (!tp && !(d->buttons & combo_button)) { state=0; return; }
        break;
    }
    d->buttons&=~BTN_TOUCHPAD;
    if (state==2) d->buttons&=~combo_button;
    d->touch_count=0;

}

/* The state SDL holds is as old as the window thread's last event pump, so the game would read input up to
 * that much behind the device. At the game's read the gamepads are updated again, on this thread (SDL locks
 * the joystick list; the events this makes are drained by the window thread as before). bbport.ini pad_fresh,
 * BB_PAD_FRESH; default on. Two reads closer than 0.25 ms share an update. After visy's 8ee5500e (CL-7ae614). */
static void fresh_pad_update(void) {
    bbgpu_ll_pacing_gate(); /* ll_pacing: a later read means fresher input for the frame the game starts now */
    bbgpu_latency_pad_read(); /* BB_LATENCY_LOG: the age the state had, before the update */
    if (sdl_ready<=0 || !bbgpu_pad_fresh()) return;
    static uint64_t last_us;
    const uint64_t now=now_us();
    if (now-last_us<250) return;
    last_us=now;
    SDL_UpdateGamepads();
}

static void sample(PadData *d) {
    fresh_pad_update();
    const int captured=bbgpu_overlay_captures_input();
    sample_host(d,captured);
    if (captured) { overlay_hold_note(overlay_hold_step(&overlay_hold,1,d->timestamp,&d->buttons)); return; }
    record_sample(d);
    read_inject();
    replay_sample(d);
    d->buttons&=~(__atomic_load_n(&director_mask,__ATOMIC_RELAXED) & ~(injected.buttons|__atomic_load_n(&director_buttons,__ATOMIC_RELAXED)));
    d->buttons|=injected.buttons;
    d->buttons|=__atomic_load_n(&director_buttons,__ATOMIC_RELAXED);
    overlay_hold_note(overlay_hold_step(&overlay_hold,0,now_us(),&d->buttons));
    d->l2=overlay_hold_trigger(&overlay_hold,BTN_L2,d->l2);
    d->r2=overlay_hold_trigger(&overlay_hold,BTN_R2,d->r2);
    if (injected.touch_side>=0) touch_click(d,injected.touch_side);
    else if ((d->buttons & BTN_TOUCHPAD) && !d->touch_count) touch_click(d,0);
    if (injected.buttons & BTN_L2) d->l2=255;
    if (injected.buttons & BTN_R2) d->r2=255;
    uint8_t *axes[4]={&d->left_x,&d->left_y,&d->right_x,&d->right_y};
    for (int i=0;i<4;++i) if (injected.stick[i]>=0) *axes[i]=(uint8_t)injected.stick[i];
    for (int i=0;i<4;++i) {
        const int value=__atomic_load_n(&director_axes[i],__ATOMIC_RELAXED);
        if (value>=0) *axes[i]=(uint8_t)value;
    }
    d->buttons=bbgpu_item_keys_buttons(d->buttons);
    if ((d->buttons & BTN_CROSS) && !(last_sample_buttons & BTN_CROSS))
        __atomic_add_fetch(&cross_presses,1,__ATOMIC_RELAXED);
    if (d->buttons & ~last_sample_buttons & (BTN_CROSS|BTN_CIRCLE))
        __atomic_store_n(&confirm_down_us,now_us(),__ATOMIC_RELAXED);
    __atomic_store_n(&last_sample_buttons,d->buttons,__ATOMIC_RELAXED);
    __atomic_store_n(&last_sample_left,(uint32_t)d->left_x|(uint32_t)d->left_y<<8,__ATOMIC_RELAXED);
    ping_combo(d);
    touch_ids(d);
}

static ABI int32_t pad_init(void) { host_lock(&lock); initialized=1; host_unlock(&lock); return 0; }
static ABI int32_t pad_open(int32_t user, int32_t type, int32_t index, const void *param) {
    (void)param;
    if (!initialized) return ERR_NOT_INITIALIZED;
    if (user!=1) return ERR_INVALID_ARG;
    if (type!=0 && type!=2) return ERR_INVALID_ARG;
    if (index) return ERR_INVALID_ARG;
    host_lock(&lock);
    int already=opened; opened=1;
    host_unlock(&lock);
    if (already) return ERR_ALREADY_OPENED;
    puts("Runtime: pad opened for user 1 (SDL gamepad or keyboard)");
    return PAD_HANDLE;
}
static ABI int32_t pad_close(int32_t handle) {
    if (handle!=PAD_HANDLE || !opened) return ERR_INVALID_HANDLE;
    opened=0; return 0;
}
static ABI int32_t pad_read_state(int32_t handle, PadData *data) {
    if (handle!=PAD_HANDLE || !opened) return ERR_INVALID_HANDLE;
    if (!data) return ERR_INVALID_ARG;
    host_lock(&lock);
    sample(data); ++reads;
    host_unlock(&lock);
    return 0;
}
static ABI int32_t pad_read(int32_t handle, PadData *data, int32_t count) {
    if (handle!=PAD_HANDLE || !opened) return ERR_INVALID_HANDLE;
    if (!data || count<1 || count>64) return ERR_INVALID_ARG;
    pad_read_state(handle,data);
    return 1;
}
static ABI int32_t pad_info(int32_t handle, ControllerInfo *info) {
    if (handle!=PAD_HANDLE || !opened) return ERR_INVALID_HANDLE;
    if (!info) return ERR_INVALID_ARG;
    memset(info,0,sizeof(*info));
    info->pixel_density=44.86f; info->resolution_x=1920; info->resolution_y=943;
    info->dead_zone_left=info->dead_zone_right=2;
    info->connection_type=0; info->connected=1; info->device_class=0;
    host_lock(&lock);
    current_gamepad();
    info->connected_count=connected_count ? connected_count : 1;
    host_unlock(&lock);
    return 0;
}
static ABI int32_t pad_vibration(int32_t handle, const uint8_t *param) {
    if (handle!=PAD_HANDLE || !opened) return ERR_INVALID_HANDLE;
    if (!param) return ERR_INVALID_ARG;
    host_lock(&lock);
    SDL_Gamepad *g=current_gamepad();
    if (g) SDL_RumbleGamepad(g,(uint16_t)(param[0]*257),(uint16_t)(param[1]*257),1000);
    host_unlock(&lock);
    return 0;
}
static ABI int32_t pad_ok_handle(int32_t handle) { return handle==PAD_HANDLE && opened ? 0 : ERR_INVALID_HANDLE; }
static ABI int32_t pad_ok_handle_flag(int32_t handle, uint8_t flag) { (void)flag; return pad_ok_handle(handle); }

static const RuntimeExport exports[]={
    {"scePadInit",pad_init}, {"scePadOpen",pad_open}, {"scePadClose",pad_close},
    {"scePadReadState",pad_read_state}, {"scePadRead",pad_read},
    {"scePadGetControllerInformation",pad_info}, {"scePadSetVibration",pad_vibration},
    {"scePadResetOrientation",pad_ok_handle},
    {"scePadSetAngularVelocityDeadbandState",pad_ok_handle_flag}, {"scePadSetTiltCorrectionState",pad_ok_handle_flag},
    {"scePadSetMotionSensorState",pad_ok_handle_flag},
};
int runtime_pad_type(void) { return __atomic_load_n(&gamepad_type,__ATOMIC_RELAXED); }
int runtime_pad_button(uint32_t ps_button, int right_side) {
    int input=-1, found=-1;
    if (ps_button==BTN_TOUCHPAD) input=right_side ? IN_TOUCHPAD_RIGHT : IN_TOUCHPAD;
    else for (int i=IN_CROSS;i<=IN_RIGHT && input<0;++i) if (input_buttons[i]==ps_button) input=i;
    if (input<0) return -1;
    host_lock(&lock);
    if (!bindings_ready) { load_bindings(); bindings_ready=1; }
    const Binding *b=&bindings[input];
    for (int i=0;i<b->pad_count && found<0;++i) {
        const int p=b->pad[i];
        const int has=!gamepad ? 1
            : p==PAD_LEFT_TRIGGER ? SDL_GamepadHasAxis(gamepad,SDL_GAMEPAD_AXIS_LEFT_TRIGGER)
            : p==PAD_RIGHT_TRIGGER ? SDL_GamepadHasAxis(gamepad,SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)
            : p==PAD_TOUCH_LEFT || p==PAD_TOUCH_RIGHT ? SDL_GamepadHasButton(gamepad,SDL_GAMEPAD_BUTTON_TOUCHPAD)
            : SDL_GamepadHasButton(gamepad,(SDL_GamepadButton)p);
        if (has) found=p;
    }
    if (found<0 && b->pad_count) found=b->pad[0];
    host_unlock(&lock);
    return found;
}
int runtime_pad_default_button(uint32_t ps_button, int right_side) {
    int input=-1;
    if (ps_button==BTN_TOUCHPAD) input=IN_TOUCHPAD;  /* the touchpad's both sides: its button */
    else for (int i=IN_CROSS;i<=IN_RIGHT && input<0;++i) if (input_buttons[i]==ps_button) input=i;
    (void)right_side;
    for (size_t i=0;input>=0 && i<sizeof(default_pads)/sizeof(*default_pads);++i)
        if (default_pads[i].input==input) return default_pads[i].button;
    return -1;
}
int runtime_pad_remap_rows(void) { return REMAP_ROWS; }
int runtime_pad_remap_buttons(int row, int *out, int max) {
    if (row<0 || row>=REMAP_ROWS) return 0;
    host_lock(&lock);
    if (!bindings_ready) { load_bindings(); bindings_ready=1; }
    const Binding *b=&bindings[remap_inputs[row]];
    int n=0;
    for (int i=0;i<b->pad_count;++i) { if (out && n<max) out[n]=b->pad[i]; ++n; }
    host_unlock(&lock);
    return n;
}
void runtime_pad_remap_describe(int row, char *out, size_t size) {
    if (!out || !size) return;
    out[0]=0;
    if (row<0 || row>=REMAP_ROWS) return;
    host_lock(&lock);
    if (!bindings_ready) { load_bindings(); bindings_ready=1; }
    const Binding *b=&bindings[remap_inputs[row]];
    for (int i=0;i<b->pad_count;++i) {
        const size_t used=strlen(out);
        snprintf(out+used,size-used,"%s%s",i ? ", " : "",remap_button_name(b->pad[i]));
    }
    if (!b->pad_count) snprintf(out,size,"None");
    host_unlock(&lock);
}
void runtime_pad_remap_capture(int row) {
    host_lock(&lock);
    if (!bindings_ready) { load_bindings(); bindings_ready=1; }
    const int target=row>=0 && row<REMAP_ROWS ? row : -1;
    if (target<0 && remap_target>=0) remap_end("kept",remap_prev);
    else if (target>=0) {
        remap_fresh=1;
        remap_since=now_us();
        __atomic_store_n(&remap_target,target,__ATOMIC_RELAXED);
        printf("Runtime: controller buttons: rebinding %s (the next button pressed; Escape or 8 s keeps it)\n",
               input_names[remap_inputs[target]]);
    }
    host_unlock(&lock);
}
int runtime_pad_remap_capturing(void) { return __atomic_load_n(&remap_target,__ATOMIC_RELAXED); }
int runtime_pad_remap_blocking(void) {
    return __atomic_load_n(&remap_target,__ATOMIC_RELAXED)>=0 || __atomic_load_n(&remap_release,__ATOMIC_RELAXED);
}
void runtime_pad_remap_defaults(void) {
    host_lock(&lock);
    if (!bindings_ready) { load_bindings(); bindings_ready=1; }
    Binding kept[IN_COUNT];
    memcpy(kept,bindings,sizeof kept);
    bind_defaults();
    for (int i=0;i<IN_COUNT;++i) {
        if (remap_row_of(i)>=0) { /* the row's buttons back; its keys (key.<input>=) stay */
            bindings[i].key_count=kept[i].key_count;
            memcpy(bindings[i].keys,kept[i].keys,sizeof kept[i].keys);
        } else {
            bindings[i]=kept[i];
        }
    }
    remap_touched=1;
    __atomic_add_fetch(&remap_serial,1,__ATOMIC_RELAXED);
    host_unlock(&lock);
    puts("Runtime: controller buttons back to their defaults");
}
uint64_t runtime_pad_remap_serial(void) { return __atomic_load_n(&remap_serial,__ATOMIC_RELAXED); }
int runtime_pad_remap_ini(int row, char *key, size_t key_size, char *value, size_t value_size) {
    _Static_assert(IN_COUNT-IN_DODGE==RUNTIME_PAD_OWN_ACTIONS,"the lines after the rows are our own actions'");
    if (row<0 || row>=REMAP_ROWS+RUNTIME_PAD_OWN_ACTIONS || !key || !value || !key_size || !value_size) return 0;
    host_lock(&lock);
    const int input=row<REMAP_ROWS ? remap_inputs[row] : IN_DODGE+row-REMAP_ROWS;
    const int touched=bindings_ready && (row<REMAP_ROWS ? remap_touched : (int)(remap_taken>>(input-IN_DODGE)&1));
    if (touched) {
        const Binding *b=&bindings[input];
        snprintf(key,key_size,"pad.%s",input_names[input]);
        value[0]=0;
        for (int i=0;i<b->pad_count;++i) {
            const size_t used=strlen(value);
            snprintf(value+used,value_size-used,"%s%s",i ? "," : "",remap_ini_name(b->pad[i]));
        }
    }
    host_unlock(&lock);
    return touched;
}
uintptr_t runtime_pad_resolve(const char *name) { return RUNTIME_LOOKUP(exports,name); }
void runtime_pad_report(void) { printf("Runtime: pad reads=%zu, gamepad=%s\n",reads,gamepad ? SDL_GetGamepadName(gamepad) : "none"); }
