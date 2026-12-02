/* Native controller input through SDL3.
 *
 * The game polls its pad once per frame in pad_poll (0x4F8E15): it starts
 * from 0xFFF9 (all PS1 buttons released, active low), clears bits for the
 * DirectInput joystick (left stick -> D-pad at half deflection, then 9
 * button bindings), then for the keyboard bindings.
 *
 * With SDL3.dll present we take over the joystick half:
 *   - the poll's "is there a joystick device" check reads our gate instead
 *     of the device pointer, so the DirectInput joystick (Xidi) is skipped;
 *   - at poll entry we read the SDL gamepad into an XInput-shaped pad, run
 *     the modern-controls filter on it (same as the old XInput wrapper did)
 *     and convert it to PS1 bits with the game's own joystick bindings;
 *   - right before the keyboard half those bits are cleared into the pad.
 * The keyboard half is untouched. Without SDL3.dll (or if SDL fails to
 * start) the gate mirrors the device pointer and the Xidi path runs as
 * before.
 *
 * SDL is loaded and started lazily on the game thread at the first poll
 * (never from DllMain). We never pump the window message queue: devices are
 * detected on SDL's joystick thread and SDL_UpdateGamepads refreshes state. */
#include <windows.h>
#include <stdint.h>
#include <string.h>

#include "controls.h"
#include "game.h"
#include "guest.h"
#include "hook.h"
#include "input.h"
#include "menu.h"
#include "log.h"
#include "touch.h"

typedef unsigned char sdl_bool;   /* C99 bool, returned in AL */
typedef uint32_t sdl_joystick_id;
typedef struct SDL_Gamepad SDL_Gamepad;

enum {
    SDL_INIT_GAMEPAD_ = 0x2000,
    PAD_SOUTH = 0, PAD_EAST, PAD_WEST, PAD_NORTH, PAD_BACK, PAD_GUIDE, PAD_START,
    PAD_LSTICK, PAD_RSTICK, PAD_LSHOULDER, PAD_RSHOULDER,
    PAD_DUP, PAD_DDOWN, PAD_DLEFT, PAD_DRIGHT,
    AX_LX = 0, AX_LY, AX_RX, AX_RY, AX_LT, AX_RT
};

static struct {
    sdl_bool (__cdecl *SetHint)(const char *, const char *);
    sdl_bool (__cdecl *Init)(uint32_t);
    const char *(__cdecl *GetError)(void);
    sdl_joystick_id *(__cdecl *GetGamepads)(int *);
    void (__cdecl *free_)(void *);
    SDL_Gamepad *(__cdecl *OpenGamepad)(sdl_joystick_id);
    void (__cdecl *CloseGamepad)(SDL_Gamepad *);
    sdl_bool (__cdecl *GamepadConnected)(SDL_Gamepad *);
    void (__cdecl *UpdateGamepads)(void);
    sdl_bool (__cdecl *GetGamepadButton)(SDL_Gamepad *, int);
    int16_t (__cdecl *GetGamepadAxis)(SDL_Gamepad *, int);
    const char *(__cdecl *GetGamepadName)(SDL_Gamepad *);
    int (__cdecl *GetGamepadType)(SDL_Gamepad *);
    void (__cdecl *SetGamepadEventsEnabled)(sdl_bool);
    void (__cdecl *SetJoystickEventsEnabled)(sdl_bool);
    void (__cdecl *FlushEvents)(uint32_t, uint32_t);
} sdl;

#define TRIGGER_BUTTON  30      /* XINPUT_GAMEPAD_TRIGGER_THRESHOLD */
#define STICK_HALF      16384   /* the game's +-500 of +-1000 */
#define RESCAN_POLLS    250   /* SDL-thread reads (2 ms): look for a new controller every ~0.5 s */

static HMODULE g_sdl_dll;
static int g_active;            /* SDL path selected (gate patched) */
static int g_early;             /* started before the game (the start menu): readable, nothing patched */
static int g_cs_ready;
static int g_started, g_failed;
static volatile LONG g_ready;    /* SDL_Init finished: other threads may read */
static SDL_Gamepad *g_pad;
static volatile int g_pad_type = -1;   /* SDL_GamepadType of the controller now or last connected */
static pad_t g_raw;
static int g_connected;
static int g_rescan;
static uint16_t g_bits;         /* PS1 buttons to press this poll */
/* stands in for the joystick device pointer; the patched check reads it: in guest memory */
static volatile uint32_t *g_gate;
static CRITICAL_SECTION g_cs;   /* the SDL thread's snapshot vs its readers */
static pad_t g_snap;            /* latest controller state, written by the SDL thread */
static int g_snap_connected;
static HANDLE g_ready_event;

static int load_sdl(void)
{
#ifndef _WIN32
    /* the app's own, already loaded (Linux: by its versioned name, the one in lib/) */
    g_sdl_dll = LoadLibraryA("libSDL3.so");
    if (!g_sdl_dll)
        g_sdl_dll = LoadLibraryA("libSDL3.so.0");
    if (!g_sdl_dll) {
        log_printf("input: libSDL3.so not found");
        return 0;
    }
#else
    char path[MAX_PATH], *slash;
    GetModuleFileNameA(NULL, path, sizeof path);
    slash = strrchr(path, '\\');
    if (!slash)
        return 0;
#ifdef _WIN64
    strcpy_s(slash + 1, sizeof path - (slash + 1 - path), "x64\\SDL3.dll");   /* the 64-bit build's */
#else
    strcpy_s(slash + 1, sizeof path - (slash + 1 - path), "SDL3.dll");
#endif
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
        return 0;
    g_sdl_dll = LoadLibraryA(path);
    if (!g_sdl_dll) {
        log_printf("input: SDL3.dll failed to load (error %lu)", GetLastError());
        return 0;
    }
#endif
#define GET(field, name) \
    if (!(*(FARPROC *)&sdl.field = GetProcAddress(g_sdl_dll, name))) { \
        log_printf("input: SDL3.dll is missing %s", name); \
        return 0; \
    }
    GET(SetHint, "SDL_SetHint")
    GET(Init, "SDL_Init")
    GET(GetError, "SDL_GetError")
    GET(GetGamepads, "SDL_GetGamepads")
    GET(free_, "SDL_free")
    GET(OpenGamepad, "SDL_OpenGamepad")
    GET(CloseGamepad, "SDL_CloseGamepad")
    GET(GamepadConnected, "SDL_GamepadConnected")
    GET(UpdateGamepads, "SDL_UpdateGamepads")
    GET(GetGamepadButton, "SDL_GetGamepadButton")
    GET(GetGamepadAxis, "SDL_GetGamepadAxis")
    GET(GetGamepadName, "SDL_GetGamepadName")
    GET(GetGamepadType, "SDL_GetGamepadType")
    GET(SetGamepadEventsEnabled, "SDL_SetGamepadEventsEnabled")
    GET(SetJoystickEventsEnabled, "SDL_SetJoystickEventsEnabled")
    GET(FlushEvents, "SDL_FlushEvents")
#undef GET
    return 1;
}

static void fall_back(const char *why)
{
    g_failed = 1;
    g_active = 0;
    log_printf("input: %s, falling back to the DirectInput joystick (Xidi)", why);
}

static void sdl_read(pad_t *out, int *connected);

/* SDL lives on this thread: init, device tracking, polling. Its helper windows
 * (device notifications, HID discovery) belong to this thread and their
 * messages are drained here. On the game's thread SDL's PeekMessage on those
 * windows also took the game's WM_QUIT, so the game never closed (Alt+F4). */
static DWORD WINAPI sdl_thread(LPVOID unused)
{
    HANDLE timer = CreateWaitableTimerExW(NULL, NULL, 0x00000002 /* HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    (void)unused;
    if (!timer)
        timer = CreateWaitableTimerW(NULL, FALSE, NULL);
    sdl.SetHint("SDL_JOYSTICK_THREAD", "1");
    /* the game pauses itself when unfocused; don't let SDL second-guess focus */
    sdl.SetHint("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1");
    if (!sdl.Init(SDL_INIT_GAMEPAD_)) {
        log_printf("input: SDL_Init failed: %s", sdl.GetError());
        fall_back("SDL could not start");
        SetEvent(g_ready_event);
        return 0;
    }
    /* nobody drains SDL's event queue; keep it from filling up */
    sdl.SetGamepadEventsEnabled(0);
    sdl.SetJoystickEventsEnabled(0);
    InterlockedExchange(&g_ready, 1);
    log_printf("input: SDL3 started on its own thread");
    SetEvent(g_ready_event);
    for (;;) {
        pad_t p;
        int c;
        LARGE_INTEGER due;
        sdl_read(&p, &c);
        EnterCriticalSection(&g_cs);
        g_snap = p;
        g_snap_connected = c;
        LeaveCriticalSection(&g_cs);
        due.QuadPart = -20000;   /* 2 ms: ~500 controller reads a second */
        if (timer && SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE))
            WaitForSingleObject(timer, 10);
        else
            Sleep(1);
    }
}

static void start_sdl(void)
{
    if (g_started)
        return;
    g_started = 1;
    g_ready_event = CreateEventA(NULL, TRUE, FALSE, NULL);
    if (!g_ready_event || !CreateThread(NULL, 0, sdl_thread, NULL, 0, NULL)) {
        fall_back("no SDL thread");
        return;
    }
    if (WaitForSingleObject(g_ready_event, 3000) != WAIT_OBJECT_0 && !g_ready)
        fall_back("SDL took too long to start");
}

static const char *type_name(int t)
{
    static const char *names[] = { "unknown", "standard", "Xbox 360", "Xbox One", "PS3", "PS4", "PS5",
                                   "Switch Pro", "Joy-Con L", "Joy-Con R", "Joy-Con pair", "GameCube", "Steam" };
    return t >= 0 && t < (int)(sizeof names / sizeof names[0]) ? names[t] : "?";
}

static void track_gamepad(void)
{
    if (g_pad && !sdl.GamepadConnected(g_pad)) {
        log_printf("input: controller disconnected");
        sdl.CloseGamepad(g_pad);
        g_pad = NULL;
        g_rescan = 0;
    }
    if (!g_pad && g_rescan-- <= 0) {
        int n = 0;
        sdl_joystick_id *ids = sdl.GetGamepads(&n);
        g_rescan = RESCAN_POLLS;
        sdl.FlushEvents(0, 0xFFFF);
        if (ids) {
            if (n > 0) {
                g_pad = sdl.OpenGamepad(ids[0]);
                if (g_pad) {
                    g_pad_type = sdl.GetGamepadType(g_pad);
                    log_printf("input: controller \"%s\" (%s)", sdl.GetGamepadName(g_pad), type_name(g_pad_type));
                }
                else
                    log_printf("input: SDL_OpenGamepad failed: %s", sdl.GetError());
            }
            sdl.free_(ids);
        }
    }
}

static SHORT flip(int16_t v) { return (SHORT)(v == -32768 ? 32767 : -v); }
static BYTE trig(int16_t v) { return (BYTE)(v <= 0 ? 0 : v >= 32767 ? 255 : (v * 255) / 32767); }

/* SDL thread: one controller read */
static void sdl_read(pad_t *out, int *connected)
{
    static const struct { int sdl; WORD x; } map[] = {
        { PAD_SOUTH, BTN_A }, { PAD_EAST, BTN_B }, { PAD_WEST, BTN_X }, { PAD_NORTH, BTN_Y },
        { PAD_BACK, BTN_BACK }, { PAD_START, BTN_START }, { PAD_LSTICK, BTN_L3 }, { PAD_RSTICK, BTN_R3 },
        { PAD_LSHOULDER, BTN_LB }, { PAD_RSHOULDER, BTN_RB },
        { PAD_DUP, BTN_DPAD_UP }, { PAD_DDOWN, BTN_DPAD_DOWN }, { PAD_DLEFT, BTN_DPAD_LEFT },
        { PAD_DRIGHT, BTN_DPAD_RIGHT },
    };
    size_t i;
    memset(out, 0, sizeof *out);
    *connected = 0;
    sdl.UpdateGamepads();
    track_gamepad();
    if (!g_pad) {
        touch_merge(out, connected);   /* (the touch controls, Android) */
        return;
    }
    for (i = 0; i < sizeof map / sizeof map[0]; i++)
        if (sdl.GetGamepadButton(g_pad, map[i].sdl))
            out->wButtons |= map[i].x;
    out->sThumbLX = sdl.GetGamepadAxis(g_pad, AX_LX);
    out->sThumbLY = flip(sdl.GetGamepadAxis(g_pad, AX_LY));   /* SDL: down is +, XInput: up is + */
    out->sThumbRX = sdl.GetGamepadAxis(g_pad, AX_RX);
    out->sThumbRY = flip(sdl.GetGamepadAxis(g_pad, AX_RY));
    out->bLeftTrigger = trig(sdl.GetGamepadAxis(g_pad, AX_LT));
    out->bRightTrigger = trig(sdl.GetGamepadAxis(g_pad, AX_RT));
    *connected = 1;
    touch_merge(out, connected);
}

/* game thread: the latest controller state the SDL thread published */
static void read_gamepad(void)
{
    EnterCriticalSection(&g_cs);
    g_raw = g_snap;
    g_connected = g_snap_connected;
    LeaveCriticalSection(&g_cs);
}

/* What the game's joystick half would have produced from this pad (as Xidi
 * presented it: buttons A B X Y LB RB LT RT Back Start L3 R3, left stick as
 * the X/Y axes). Returns the PS1 bits to clear. */
static uint16_t ps1_bits(const pad_t *p)
{
    static const WORD dinput_button[12] = { BTN_A, BTN_B, BTN_X, BTN_Y, BTN_LB, BTN_RB, 0, 0,
                                            BTN_BACK, BTN_START, BTN_L3, BTN_R3 };
    const uint8_t *bind = (const uint8_t *)GUEST(G_JOY_BINDINGS);
    const uint16_t *mask = (const uint16_t *)GUEST(G_PAD_MASKS);
    uint16_t out = 0;
    int k;
    if (p->sThumbLX > STICK_HALF) out |= mask[3];
    if (p->sThumbLX < -STICK_HALF) out |= mask[2];
    if (p->sThumbLY > STICK_HALF) out |= mask[0];
    if (p->sThumbLY < -STICK_HALF) out |= mask[1];
    for (k = 0; k < G_JOY_BINDING_COUNT; k++) {
        int d = bind[k * 2], g = bind[k * 2 + 1], down;
        if (g >= 16)
            continue;
        if (d == 6)
            down = p->bLeftTrigger > TRIGGER_BUTTON;
        else if (d == 7)
            down = p->bRightTrigger > TRIGGER_BUTTON;
        else
            down = d < 12 && (p->wButtons & dinput_button[d]);
        if (down)
            out |= mask[g];
    }
    return out;
}

/* pad_poll entry */
static void on_poll_entry(regs_t *r)
{
    pad_t p;
    int conn;
    (void)r;
    controls_poll_idle();
    if (!g_active) {
        *g_gate = GVAR(uint32_t, G_JOY_DEVICE);
        return;
    }
    if (!g_started)
        start_sdl();
    if (g_failed) {
        *g_gate = GVAR(uint32_t, G_JOY_DEVICE);
        g_bits = 0;
        return;
    }
    *g_gate = 0;
    read_gamepad();
    p = g_raw;
    conn = controls_debug_overlay(&p, g_connected);
    menu_filter_buttons(&p.wButtons);
    if (menu_blocks_input()) {   /* the in-game menu has the controls */
        memset(&p, 0, sizeof p);
        memset(&g_raw, 0, sizeof g_raw);
    }
    if (!conn && controls_kbm_active()) {   /* no controller: keyboard/mouse still drive the modern layout */
        memset(&p, 0, sizeof p);
        conn = 1;
    }
    g_bits = conn ? (controls_filter(&p), controls_remap_bits(ps1_bits(&p))) : 0;
}

/* pad_poll, right before the keyboard half */
static uint8_t g_kb_saved;
static int g_kb_muted;

static void on_poll_keyboard(regs_t *r)
{
    (void)r;
    /* orbit gameplay with keyboard+mouse: the game's own keyboard bindings stand
     * down (remapped keys can't double up); its binding loop stops at the first
     * empty slot, so blank slot 0 for this poll and put it back right after */
    if (controls_mute_game_keys() || menu_blocks_input()) {
        g_kb_saved = GVAR(uint8_t, G_KB_BINDINGS);
        if (g_kb_saved) {
            GVAR(uint8_t, G_KB_BINDINGS) = 0;
            g_kb_muted = 1;
        }
    }
    if (g_active && g_bits) {
        uint16_t *pad = (uint16_t *)GUEST(GVAR(uint32_t, G_PAD_BUF_PTR) + 2);
        *pad &= (uint16_t)~g_bits;
    }
}

/* The game doesn't poll the pad while the intro plays, so SDL is started here
 * already (our intro player uses it for sound and skipping). */
static void on_intro(regs_t *r)
{
    (void)r;
    if (g_active && !g_started)
        start_sdl();
}

int input_sdl_any_button(void)
{
    int down = 0;
    if (!input_sdl_active())
        return -1;
    EnterCriticalSection(&g_cs);
    if (g_snap_connected)
        down = g_snap.wButtons || g_snap.bLeftTrigger > 40 || g_snap.bRightTrigger > 40;
    LeaveCriticalSection(&g_cs);
    return down;
}

void *input_sdl_proc(const char *name)
{
    return g_sdl_dll ? (void *)GetProcAddress(g_sdl_dll, name) : NULL;
}

/* right after pad_poll returns (FUN_004A694A) */
static void on_poll_done(regs_t *r)
{
    (void)r;
    /* Start + Select held together is the game's soft reset (0x4A0310: held & 9 == 9, straight
       back to the title). The keyboard's defaults put them on Enter and Shift, so Shift + Enter
       threw players out of the game (issue #23); a pad's Back + Start did the same. Select is let
       go when Start is down: the game menu has its own way back to the start menu. */
    {
        uint16_t *pad = (uint16_t *)GUEST(GVAR(uint32_t, G_PAD_BUF_PTR) + 2);   /* active low */
        if ((*pad & 0x0009) == 0)
            *pad |= 0x0001;
    }
    if (g_kb_muted) {
        GVAR(uint8_t, G_KB_BINDINGS) = g_kb_saved;
        g_kb_muted = 0;
    }
}

int input_pad_type(void)
{
    return g_pad_type;
}

int input_sdl_active(void)
{
    return (g_active || g_early) && g_ready;
}

/* the controller before the game is loaded (the start menu): SDL on its thread, read with
   input_sdl_snapshot; input_install patches the game later as usual */
int input_sdl_start_early(void)
{
    if (!load_sdl())
        return 0;
    if (!g_cs_ready) {
        InitializeCriticalSection(&g_cs);
        g_cs_ready = 1;
    }
    g_early = 1;
    start_sdl();
    return input_sdl_active();
}

int input_sdl_snapshot(pad_t *out)
{
    int c;
    if (!input_sdl_active()) {
        memset(out, 0, sizeof *out);
        return 0;
    }
    EnterCriticalSection(&g_cs);
    *out = g_snap;
    c = g_snap_connected;
    LeaveCriticalSection(&g_cs);
    return c;
}

int input_sdl_pad(pad_t *out)
{
    *out = g_raw;
    return g_connected;
}

/* The Japanese program follows the Japanese convention where the US one was changed: Circle
   confirms and Cross goes back in menus (US: Cross and Triangle), and the player's action test
   reads Circle where the US one reads Cross. [controls] jp_buttons=us (the default) gives these
   instructions the US buttons back (each differs only in its button bits; a row is the US
   address, the Japanese instruction, the US one); japanese leaves them. */
static const struct { uint32_t at; uint8_t n; const char *jp, *us; } g_jp_buttons[] = {
    { 0x437924u, 9, "\x66\xF7\x05\xDE\x08\x57\x00\x08\x20", "\x66\xF7\x05\xDE\x08\x57\x00\x08\x40" },   /* confirm: Cross or Start */
    { 0x437CF2u, 9, "\x66\xF7\x05\xDE\x08\x57\x00\x08\x20", "\x66\xF7\x05\xDE\x08\x57\x00\x08\x40" },
    { 0x437D9Du, 7, "\xF6\x05\xDF\x08\x57\x00\x40", "\xF6\x05\xDF\x08\x57\x00\x10" },   /* back: Triangle */
    { 0x49FEF5u, 7, "\xF6\x05\xDF\x08\x57\x00\x40", "\xF6\x05\xDF\x08\x57\x00\x10" },
    { 0x4A174Au, 7, "\xF6\x81\xBB\x00\x00\x00\x20", "\xF6\x81\xBB\x00\x00\x00\x40" },   /* player: Cross (+0xBB) */
    { 0x4A19A0u, 3, "\xF6\xC7\x20", "\xF6\xC7\x40" },
    { 0x4A21ECu, 7, "\xF6\x81\xBB\x00\x00\x00\x20", "\xF6\x81\xBB\x00\x00\x00\x40" },
    { 0x4A222Eu, 7, "\x80\xA1\xBB\x00\x00\x00\xDF", "\x80\xA1\xBB\x00\x00\x00\xBF" },
    { 0x4A26D4u, 3, "\xF6\xC6\x20", "\xF6\xC6\x40" },
    { 0x4A372Du, 2, "\xA8\x20", "\xA8\x40" },
    { 0x4A3C40u, 7, "\xF6\x86\xBB\x00\x00\x00\x20", "\xF6\x86\xBB\x00\x00\x00\x40" },
    { 0x4A3E38u, 3, "\xF6\xC3\x20", "\xF6\xC3\x40" },
    { 0x4A40F0u, 7, "\xF6\x86\xBB\x00\x00\x00\x20", "\xF6\x86\xBB\x00\x00\x00\x40" },
    { 0x4A4347u, 7, "\xF6\x81\xBB\x00\x00\x00\x20", "\xF6\x81\xBB\x00\x00\x00\x40" },
    { 0x4A4684u, 2, "\xA8\x20", "\xA8\x40" },
    { 0x4A47DFu, 3, "\xF6\xC7\x20", "\xF6\xC7\x40" },
    { 0x4A4B61u, 2, "\xA8\x20", "\xA8\x40" },
    { 0x4A50A0u, 2, "\xA8\x20", "\xA8\x40" },
    { 0x4A61DBu, 7, "\xF6\x80\xBB\x00\x00\x00\x20", "\xF6\x80\xBB\x00\x00\x00\x40" },
    { 0x4E3A6Du, 5, "\x66\xF7\xC7\x08\x40", "\x66\xF7\xC7\x08\x10" },   /* back: Triangle or Start */
    { 0x4E3F27u, 4, "\x66\xA9\x08\x40", "\x66\xA9\x08\x10" },
    { 0x4E4D9Du, 5, "\x66\xF7\xC2\x09\x40", "\x66\xF7\xC2\x09\x10" },
    { 0x4E4DBEu, 5, "\x66\xF7\xC2\x28\x28", "\x66\xF7\xC2\x28\x48" },   /* Cross, Start or R1 */
    { 0x4E5D8Du, 7, "\xF6\x05\xDF\x08\x57\x00\x40", "\xF6\x05\xDF\x08\x57\x00\x10" },
    { 0x4E5DA6u, 9, "\x66\xF7\x05\xDE\x08\x57\x00\x08\x20", "\x66\xF7\x05\xDE\x08\x57\x00\x08\x40" },
    { 0x4E5F34u, 7, "\xF6\x05\xDF\x08\x57\x00\x40", "\xF6\x05\xDF\x08\x57\x00\x10" },
    { 0x4E5F5Du, 9, "\x66\xF7\x05\xDE\x08\x57\x00\x08\x20", "\x66\xF7\x05\xDE\x08\x57\x00\x08\x40" },
    { 0x4E6113u, 7, "\xF6\x05\xDF\x08\x57\x00\x40", "\xF6\x05\xDF\x08\x57\x00\x10" },
    { 0x4E613Fu, 9, "\x66\xF7\x05\xDE\x08\x57\x00\x08\x20", "\x66\xF7\x05\xDE\x08\x57\x00\x08\x40" },
};

void input_jp_buttons(int us_layout)
{
    size_t i, n = sizeof g_jp_buttons / sizeof g_jp_buttons[0];
    if (addr_game != GAME_JP)
        return;
    if (!us_layout) {
        log_printf("input: Japanese program, buttons as the Japanese version has them");
        return;
    }
    for (i = 0; i < n; i++)   /* all or none */
        if (!mem_expect(GA(g_jp_buttons[i].at), g_jp_buttons[i].jp, g_jp_buttons[i].n)) {
            log_printf("input: Japanese button test at %06X unexpected, buttons left as they are",
                       (unsigned)GA(g_jp_buttons[i].at));
            return;
        }
    for (i = 0; i < n; i++)
        mem_write(GA(g_jp_buttons[i].at), g_jp_buttons[i].us, g_jp_buttons[i].n);
    log_printf("input: Japanese program, buttons as in the US version (%u tests: Cross confirms, "
               "Triangle goes back)", (unsigned)n);
}

void input_jp_buttons_check(void)
{
    size_t i, n = sizeof g_jp_buttons / sizeof g_jp_buttons[0], us = 0, jp = 0;
    if (addr_game != GAME_JP)
        return;
    for (i = 0; i < n; i++) {
        us += mem_expect(GA(g_jp_buttons[i].at), g_jp_buttons[i].us, g_jp_buttons[i].n) != 0;
        jp += mem_expect(GA(g_jp_buttons[i].at), g_jp_buttons[i].jp, g_jp_buttons[i].n) != 0;
    }
    log_printf("input: the Japanese button tests now: %u as the US version, %u as the Japanese one, %u neither",
               (unsigned)us, (unsigned)jp, (unsigned)(n - us - jp));
}

int input_install(void)
{
    static const uint8_t entry_bytes[] = { 0x53, 0x51, 0x52, 0x83, 0xEC, 0x50 };
    static const uint8_t kb_bytes[] = { 0x83, 0x3D, 0x3C, 0x1F, 0x55, 0x00, 0x00 };
    static const uint8_t gate_cmp[] = { 0x83, 0x3D, 0x40, 0x1F, 0x55, 0x00, 0x00 };
    static const uint8_t intro_call[] = { 0xE8, 0xB0, 0x29, 0x05, 0x00 };
    static const uint8_t after_poll[] = { 0xB8, 0xB4, 0x08, 0x57, 0x00 };   /* mov eax,0x5708B4 */
    uint32_t gate_addr;

    if (!load_sdl()) {
        log_printf("input: no SDL3.dll, controller goes through the DirectInput joystick (Xidi)");
        return 0;
    }
    gate_addr = guest_alloc(4);
    g_gate = (volatile uint32_t *)GUEST(gate_addr);
    if (!mem_expect(G_SITE_JOY_GATE, gate_cmp, sizeof gate_cmp) ||
        !hook_mid(G_FN_PAD_POLL, sizeof entry_bytes, entry_bytes, on_poll_entry) ||
        !hook_mid(G_SITE_PAD_POLL_KB, sizeof kb_bytes, kb_bytes, on_poll_keyboard)) {
        log_printf("input: pad poll hooks failed, SDL unused");
        return 0;
    }
    *g_gate = GVAR(uint32_t, G_JOY_DEVICE);
    if (!mem_write(G_SITE_JOY_GATE + 2, &gate_addr, 4)) {
        log_printf("input: gate patch failed, SDL unused");
        return 0;
    }
    if (!g_cs_ready) {
        InitializeCriticalSection(&g_cs);
        g_cs_ready = 1;
    }
    if (!hook_mid(G_SITE_AFTER_POLL, sizeof after_poll, after_poll, on_poll_done))
        log_printf("input: no post-poll hook, the game's keyboard keys stay live with KB+M");
    g_active = 1;
    /* absent when the intro is bypassed (the call is patched out) */
    if (mem_expect(G_SITE_INTRO_CALL, intro_call, sizeof intro_call))
        hook_mid(G_SITE_INTRO_CALL, sizeof intro_call, intro_call, on_intro);
    log_printf("input: SDL3 controller input (starts with the first pad poll)");
    return 1;
}
