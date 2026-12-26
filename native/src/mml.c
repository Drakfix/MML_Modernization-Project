/* mml.dll: native runtime for the Mega Man Legends Modernization Project.
 *
 * Loaded by MEGAMAN.EXE through an extra import-table entry (see
 * tools/patch_add_import.py), so DllMain runs after the exe is mapped and its
 * imports are bound, but before its entry point. Everything here patches the
 * game in place and runs on the game's own thread (the only extra thread is
 * the short-lived gamepad intro-skip poller).
 *
 * Features ported off the Frida runtime so far:
 *   - anamorphic widescreen projection
 *   - GetTickCount rebase + frame-limiter float drift fix (audio sync)
 *   - intro bypass / gamepad intro skip
 *   - modern controls + orbit indicator (controls.c, toast.c)
 */
#include <windows.h>
#include <intrin.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "actorcull.h"
#include "ambience.h"
#include "apicensus.h"
#include "anim_blend.h"
#include "animals.h"
#include "shotfx.h"
#include "cheats.h"
#include "controls.h"
#include "crosshair.h"
#include "difficulty.h"
#include "loadgame.h"
#include "input.h"
#include "hints.h"
#include "intro_video.h"
#include "homing.h"
#include "lockon.h"
#include "datafix.h"
#include "ddshim.h"
#include "display.h"
#include "game.h"
#include "guest.h"
#include "hook.h"
#include "log.h"
#include "mml.h"
#include "packets.h"
#include "toast.h"
#include "fps_counter.h"
#include "terrain.h"
#include "fog.h"
#include "lod.h"
#include "autosave.h"
#include "quicksave.h"
#include "savepages.h"
#include "recomp.h"
#include "clipfix.h"
#include "interp.h"
#include "sampler.h"
#include "texreplace.h"
#include "menu.h"
#include "gte_capture.h"
#include "frame_rec.h"
#include "bglayer.h"
#include "capture.h"
#include "watch.h"
#include "voice.h"
#include "names.h"
#include "subtitles.h"
#include "gamefiles.h"
#include "widecull.h"
#include "volume.h"
#include "music_keep.h"
#include "music_loops.h"
#include "ps1music.h"
#include "soundpack.h"


static char g_game_dir[MAX_PATH];   /* the playing version's folder: its program, data and saves */
static char g_home[MAX_PATH];       /* what both versions share: mml.ini, Modernization, the log */
static char g_ini[MAX_PATH];

/* The Japanese version the Windows start menu imported sits in a folder of its own in the app's
   folder (gamefiles.h), and shares the app folder's settings and mods: home is that parent when it
   holds mml.ini. Anywhere else (the US version, a folder Setup patched in place) it is the game's
   own folder. (Android and Linux do this in the compatibility layer: compat_set_edition_dir.) */
static void find_home(void)
{
    char parent[MAX_PATH], ini[MAX_PATH], *slash;
    strcpy_s(g_home, sizeof g_home, g_game_dir);
    strcpy_s(parent, sizeof parent, g_game_dir);
    slash = strrchr(parent, '\\');
    if (!slash || _stricmp(slash + 1, GAMEFILES_JP_DIR) != 0)
        return;
    *slash = 0;
    _snprintf_s(ini, sizeof ini, _TRUNCATE, "%s\\mml.ini", parent);
    if (GetFileAttributesA(ini) != INVALID_FILE_ATTRIBUTES)
        strcpy_s(g_home, sizeof g_home, parent);
}

/* ---- config ---- */

static float ini_float(const char *sec, const char *key, float def)
{
    char buf[64];
    GetPrivateProfileStringA(sec, key, "", buf, sizeof buf, g_ini);
    return buf[0] ? (float)atof(buf) : def;
}

static void ini_string(const char *sec, const char *key, const char *def, char *out, DWORD n)
{
    GetPrivateProfileStringA(sec, key, def, out, n, g_ini);
}

/* ---- anamorphic widescreen ----
 * The game renders a fixed 4:3 frame that DDrawCompat stretches to the display.
 * Five projection instructions read the X scale from gte_h_float; we point them
 * at g_shadow_h_x = H * ratio so the 3D is pre-squeezed and the stretch cancels
 * out into a wider field of view. H itself is pulled in by g_closer so the
 * vertical framing matches the original. Recomputed whenever the game sets H. */

static float g_closer = 0.859375f;
static float g_ratio = 1.0f;
static int g_widescreen_on;
static int g_native_wide;   /* true 16:9 surface instead of the anamorphic squeeze */

float mml_hud_ratio(void)
{
    return (g_widescreen_on && !g_native_wide) ? g_ratio : 1.0f;
}
static volatile float *g_shadow_h_x;   /* the patched X sites read it: in guest memory */
static int g_h_set_logs;

float mml_h_x(void)
{
    return g_widescreen_on ? *g_shadow_h_x : GVAR(float, G_GTE_H_FLOAT);
}

static float g_base_h;   /* H as the scene set it (after g_closer), before any zoom */
static float g_zoom = 1.0f;

static void on_h_set(regs_t *r)
{
    volatile float *h = &GVAR(float, G_GTE_H_FLOAT);
    float adj = *h * g_closer;
    (void)r;
    g_base_h = adj;
    g_zoom = 1.0f;   /* a new scene: no zoom carried into it (the zoom's owner applies it again) */
    *h = adj;
    *g_shadow_h_x = adj * g_ratio;
    widecull_set_h(adj);
    if (g_h_set_logs < 8) {
        g_h_set_logs++;
        log_printf("widescreen: game set H %.3f -> H %.3f, shadow X %.3f",
                   adj / g_closer, adj, (double)*g_shadow_h_x);
    }
}

/* The near distance is H * 0.03125 (our exe patch), and the model clipper
 * places its cut points at x * 32 (0x50A598), which is H / near only while
 * that holds. The game computes near from the H it loaded BEFORE on_h_set
 * pulls H in (and the default path stores a fixed 31.25 = 1000 / 32), so
 * with H moved the cut points landed ~16% off from where their depth and
 * texture coordinates belong, and walls next to the camera swam. Redo near
 * from the adjusted H right after each write. */
#define G_GTE_NEAR    0x77EBC0u   /* float: near distance */
#define G_NEAR_FACTOR GA(0x50A518u)   /* float 0.03125 */
#define G_SITE_NEAR_AFTER_SET     GA(0x4EF0EDu)   /* fild dword [0x77EBC4], right after fstp near */
#define G_SITE_NEAR_AFTER_DEFAULT GA(0x4EF0A1u)   /* mov ebx,0x3333, right after mov near,31.25 */

static void on_near_written(regs_t *r)
{
    (void)r;
    GVAR(float, G_GTE_NEAR) = GVAR(float, G_GTE_H_FLOAT) * GVAR(float, G_NEAR_FACTOR);
}

/* Zoom (1 = none): a narrower view by a longer projection distance. H, the widescreen X copy
 * and the near distance (H-relative, see above) move together from the scene's own H. Game
 * thread. Without our H hooks (4:3) the H in place when the zoom starts is the base. */
float mml_zoom_get(void)
{
    return g_zoom;
}

void mml_zoom(float z)
{
    float h;
    if (z < 1.0f)
        z = 1.0f;
    if (!g_widescreen_on && g_zoom == 1.0f)
        g_base_h = GVAR(float, G_GTE_H_FLOAT);
    if (g_base_h <= 0.0f || (z == g_zoom && z == 1.0f))
        return;
    g_zoom = z;
    h = g_base_h * z;
    GVAR(float, G_GTE_H_FLOAT) = h;
    if (g_widescreen_on)
        *g_shadow_h_x = h * g_ratio;
    GVAR(float, G_GTE_NEAR) = h * GVAR(float, G_NEAR_FACTOR);
}

/* Roll's Special Weapons menus (Change / Enhance Weapon): the pods and the weapon preview are 3D
 * pieces the game places against its 2D frames with the room's own H (384). Our closer_factor pulls
 * H in for the wider picture, which moved the pods and the model toward the screen centre (lower, for
 * the ones above it) so they no longer fit their frames (issue #52). While the menu is up the view
 * is zoomed back to the game's H. The menu's state is the byte at 0x55FD16 (2 = Change Weapon,
 * 3 = Enhance), 0 outside it. g_roll_menu is also read by ddshim.c, which hides the pole. */
volatile int g_roll_menu;
static int g_menu_zoomed;

static void roll_menu_frame(void)
{
    uint8_t kind = GVAR(uint8_t, 0x55FD16u);
    int on = kind == 2 || kind == 3;
    g_roll_menu = on;
    if (on && !g_menu_zoomed && g_widescreen_on && g_closer > 0.0f && g_closer < 1.0f) {
        mml_zoom(1.0f / g_closer);
        g_menu_zoomed = 1;
    } else if (!on && g_menu_zoomed) {
        mml_zoom(1.0f);
        g_menu_zoomed = 0;
    }
}

static void install_widescreen(void)
{
    static const uintptr_t x_sites[] = { 0x4EEEED, 0x4EEF21, 0x4EEF8D, 0x4F0685, 0x4F07EE };
    /* mov dword [gte_near], imm32: the immediate is 250.0 in vanilla and 31.25
     * after our near-plane exe patch, so only the opcode+address are checked. */
    static const uint8_t h_default_prefix[] = { 0xC7, 0x05, 0xC0, 0xEB, 0x77, 0x00 };
    static const uint8_t h_set_bytes[] = { 0xD8, 0x0D, 0x18, 0xA5, 0x50, 0x00 };
    uint8_t h_default_bytes[10];
    const uint32_t vanilla = G_GTE_H_FLOAT;
    uint32_t shadow;
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    size_t i;

    if (sw <= 0 || sh <= 0) {
        log_printf("widescreen: no screen size, skipped");
        return;
    }
    shadow = guest_alloc(4);
    g_shadow_h_x = (volatile float *)GUEST(shadow);
    /* native mode draws onto a real wide surface, so X isn't squeezed */
    g_ratio = g_native_wide ? 1.0f : (640.0f / 480.0f) / ((float)sw / (float)sh);

    /* All five sites must look right before we touch any of them. */
    for (i = 0; i < sizeof x_sites / sizeof x_sites[0]; i++) {
        if (!mem_expect(GA(x_sites[i]) + 2, &vanilla, 4)) {
            log_printf("widescreen: site %08X unexpected, skipped", (unsigned)GA(x_sites[i]));
            return;
        }
    }
    if (!mem_expect(G_SITE_H_DEFAULT, h_default_prefix, sizeof h_default_prefix)) {
        log_printf("widescreen: H default site unexpected, skipped");
        return;
    }
    memcpy(h_default_bytes, GUEST(G_SITE_H_DEFAULT), sizeof h_default_bytes);
    if (!hook_mid(G_SITE_H_DEFAULT, sizeof h_default_bytes, h_default_bytes, on_h_set) ||
        !hook_mid(G_SITE_H_SET, sizeof h_set_bytes, h_set_bytes, on_h_set)) {
        log_printf("widescreen: H setter hooks failed");
        return;
    }
    {
        static const uint8_t after_set[6] = { 0xDB, 0x05, 0xC4, 0xEB, 0x77, 0x00 };
        static const uint8_t after_default[5] = { 0xBB, 0x33, 0x33, 0x00, 0x00 };
        if (!hook_mid(G_SITE_NEAR_AFTER_SET, sizeof after_set, after_set, on_near_written) ||
            !hook_mid(G_SITE_NEAR_AFTER_DEFAULT, sizeof after_default, after_default, on_near_written))
            log_printf("widescreen: near-distance hooks failed, close model edges will be off");
    }
    for (i = 0; i < sizeof x_sites / sizeof x_sites[0]; i++)
        mem_write(GA(x_sites[i]) + 2, &shadow, 4);
    g_widescreen_on = 1;
    log_printf("widescreen: ON, %s (screen %dx%d, ratio %.4f, closer %.6f)",
               g_native_wide ? "native surface" : "anamorphic", sw, sh, g_ratio, g_closer);
}

/* ---- timing ----
 * The frame limiter accumulates +16.667 ms per frame into a float32 compared
 * against GetTickCount. At high system uptime the float's precision rounds the
 * step, so the game runs a few percent fast and cutscene audio drifts.
 * (1) GetTickCount returns ms since launch, keeping magnitudes small.
 * (2) Once per frame the threshold is rewritten from a float64 mirror, so it
 *     never drifts even past 2^23 ms of session time. */

static DWORD(WINAPI *g_real_gettickcount)(void);
static DWORD g_tick_base;

/* The game paces its frames with GetTickCount, which only advances every
 * ~15.6 ms, so its 33.3 ms frames really came out as 31 or 47 ms. A 1 ms
 * clock from the performance counter makes them even (and lets the 60 fps
 * interpolation space its frames evenly). Starting near 0 also keeps the
 * game's float frame-limiter threshold precise. */
static LARGE_INTEGER g_qpc_base, g_qpc_freq;

#define G_SPIN_RET GA(0x4A7132u)   /* game_frame: do { t = GetTickCount(); } while (t < threshold); */
#define G_DRAW_RET GA(0x4A7095u)   /* game_frame: t = GetTickCount(); if (t < threshold) draw */
/* game_frame skips drawing whenever a logic step ends past the next deadline, with no limit: a
   game that stays behind (a slow machine, a heavy scene) never draws again and the image freezes
   while the game carries on. At most this many draws are skipped in a row; past that, the
   deadline moves to now, so the game draws and drops the time it lost: an overloaded game slows
   down instead, and doesn't race to catch up once the load is gone. [debug] max_skipped_draws. */
static int g_max_skipped = -1;
/* one timer per thread: the game thread's frame limiter and the render thread's present slots
   both sleep here, and a shared timer let one thread take the other's wake-up (the game thread
   then waited forever) */
#ifdef _MSC_VER
static __declspec(thread) HANDLE g_wait_timer;
#else
static __thread HANDLE g_wait_timer;
#endif

/* Sleep for ms with sub-millisecond precision (no busy waiting). */
void mml_sleep_ms(double ms)
{
    LARGE_INTEGER due;
    if (ms <= 0.0)
        return;
    if (!g_wait_timer)
        g_wait_timer = CreateWaitableTimerExW(NULL, NULL, 0x00000002 /* HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    if (!g_wait_timer) {
        Sleep((DWORD)ms);
        return;
    }
    due.QuadPart = -(LONGLONG)(ms * 10000.0);   /* relative, 100 ns units */
    if (SetWaitableTimer(g_wait_timer, &due, 0, NULL, NULL, FALSE))
        WaitForSingleObject(g_wait_timer, INFINITE);
}

static unsigned g_frames;
static int g_interp_on, g_bglayer_on, g_player_log;

/* [debug] perf_log=1: how long the game thread works per iteration of its frame loop (the
   iteration minus the frame limiter's sleep), averaged over 300 iterations, and how many
   draws it skipped meanwhile. The yardstick for the recompiled code's speed. */
static int g_perf_log = -1;
static double g_perf_slept, g_perf_busy, g_perf_max;
static unsigned g_perf_n, g_perf_skips;
/* the two halves of an iteration: drawing (from the draw check to the first wait) and the logic
   step (from the last wait to the next draw check) */
static double g_perf_draw, g_perf_logic, g_perf_first_wait, g_perf_last_wait;
/* with interpolation, a frame drawn early waits for its present slot (frame_rec.c): idle time
   inside the drawing half, counted apart so the busy time stays the work done */
static double g_perf_present_wait;

static void perf_iteration(double now_ms)
{
    static double last;
    double busy;
    if (g_perf_log < 0)
        g_perf_log = (int)GetPrivateProfileIntA("debug", "perf_log", 0, g_ini);
    if (!g_perf_log)
        return;
    if (last > 0.0) {
        double waited = rec_take_wait_ms();
        if (g_perf_first_wait > last)
            g_perf_draw += g_perf_first_wait - last - waited;
        if (g_perf_last_wait > last)
            g_perf_logic += now_ms - g_perf_last_wait;
        g_perf_present_wait += waited;
        busy = now_ms - last - g_perf_slept - waited;
        if (busy > 45.0)   /* a single long iteration: a visible stutter */
            log_printf("perf: long iteration %.1f ms (drawing %.1f, logic %.1f)", busy,
                       g_perf_first_wait > last ? g_perf_first_wait - last - waited : 0.0,
                       g_perf_last_wait > last ? now_ms - g_perf_last_wait : 0.0);
        g_perf_busy += busy;
        if (busy > g_perf_max)
            g_perf_max = busy;
        if (++g_perf_n == 300) {
            log_printf("perf: game thread busy %.2f ms per iteration (max %.2f; drawing %.2f, logic %.2f), "
                       "%.2f waiting for present slots, %u draws skipped (300 iterations)", g_perf_busy / g_perf_n,
                       g_perf_max, g_perf_draw / g_perf_n, g_perf_logic / g_perf_n, g_perf_present_wait / g_perf_n,
                       g_perf_skips);
            g_perf_busy = g_perf_max = g_perf_draw = g_perf_logic = g_perf_present_wait = 0.0;
            g_perf_n = g_perf_skips = 0;
        }
    }
    last = now_ms;
    g_perf_slept = 0.0;
    g_perf_first_wait = 0.0;
}

/* game_frame is a fixed-step loop: draw the scene the last logic step built (the walk) and flip
   G_FRAME_PARITY, wait for the deadline (GetTickCount at G_SPIN_RET), advance it, run one logic
   step (which clears its parity's draw lists and builds the next scene into them). It skips the
   drawing two ways. On purpose ([0x77E738] set) it still flips the parity. When it is behind
   schedule (the deadline passed already) it jumps past the flip as well, and the next step builds
   into the same buffer set again: code that keeps the previous step's data in the other set then
   reads data from two or more steps back (whole models drawn in stale places). So this does that
   flip for it. Skipping either way also skips the walk's reset of the deferred list
   (G_DEFERRED_COUNT): the step's shadows and translucent planes stayed queued, pointing into packet
   memory the following steps reuse, and the next draw showed them too (detached shadows, stray
   planes). So that is reset here as well.
   Called on every wait; the first one of an iteration sees a new deadline. */
static void frame_drop_check(void)
{
    static uint32_t last_deadline;
    static unsigned walks_seen;
    static uint8_t last_parity;
    uint32_t d = GVAR(uint32_t, G_FRAME_LIMITER_TH);
    volatile uint8_t *parity = &GVAR(uint8_t, G_FRAME_PARITY);
    if (d == last_deadline)
        return;
    last_deadline = d;
    {   /* [debug] slow_logic_ms: the same as slow_ms, but in every logic step instead of every draw */
        static int slow = -1;
        if (slow < 0)
            slow = (int)GetPrivateProfileIntA("debug", "slow_logic_ms", 0, g_ini);
        if (slow > 0 && GVAR(uint8_t, G_GAME_STATE) == 5) {
            LARGE_INTEGER a, b, f;
            QueryPerformanceFrequency(&f);
            QueryPerformanceCounter(&a);
            do
                QueryPerformanceCounter(&b);
            while ((b.QuadPart - a.QuadPart) * 1000 < (LONGLONG)slow * f.QuadPart);
        }
    }
    if (*parity == last_parity)   /* the late skip: no flip since the last step */
        *parity ^= 1;
    last_parity = *parity;
    if (g_frames == walks_seen) {   /* either skip: that step's scene was never drawn */
        g_perf_skips++;
        GVAR(uint32_t, G_DEFERRED_COUNT) = 0;
        if (g_bglayer_on)
            bglayer_frame_dropped();
        if (g_interp_on)
            interp_frame_dropped();
        clipfix_frame_dropped();
    }
    walks_seen = g_frames;
}

/* ---- fast transitions ([general] transition_speed) ----
 * Going through a door or up a ladder runs the game's loader job (coroutine slot 1, the transition
 * object at 0x6E23CC set to 2): a wipe or a fade to black, the next room's setup, then a wait for a
 * fixed number of frames (the ladder's: 60 frames, 0x6E23D0 counting down) before the room fades
 * in. On the PlayStation that time hid the disc; here the room is ready long before. While the
 * loader runs, the game's clock runs transition_speed times faster: GetTickCount is all the game
 * paces itself with (the frame limiter, and the fades, which scale their steps by the time
 * passed), so the whole transition plays faster as it is, wipe and fade included. Only every n-th
 * of those frames is drawn (the others take the frame loop's own late skip), so drawing and
 * presenting don't hold the speed back. Gameplay never runs fast: the loader is done before the
 * player has control again, and the fade-in after it runs at normal speed. */
#define G_TRANSITION_OBJ   0x6E23CCu       /* u8: the transition job's handler, 2 = the loader */
#define G_CO_SLOT1_ACTIVE  GA(0x551404u)   /* u16: coroutine slot 1 (the transition job) in use */
static int g_trans_speed = 1;
static double g_vclock;      /* ms the game's clock is ahead of the real one */
static double g_trans_start; /* (real ms) when the current fast transition began, 0 = none */

void mml_set_transition_speed(int speed)
{
    g_trans_speed = speed < 1 ? 1 : speed > 16 ? 16 : speed;
}

static int transition_fast(void)
{
    return g_trans_speed > 1 && GVAR(uint8_t, G_TRANSITION_OBJ) == 2 && GVAR(uint16_t, G_CO_SLOT1_ACTIVE) != 0;
}

/* Fades to black don't clear the screen: each step draws a dimming layer over the last picture
 * and presents it with Blt (ddshim). Skipping those steps' drawing lost their dimming (at 4x the
 * screen got only half way dark before the cut to black), so while the last present was a Blt,
 * every step draws, and only every n-th of them is presented. */
static int g_last_blt;

int mml_transition_blt_present(void)
{
    static unsigned n;
    g_last_blt = 1;
    if (!transition_fast()) {
        n = 0;
        return 1;
    }
    return ++n % (unsigned)g_trans_speed == 0;
}

void mml_transition_flip_present(void)
{
    g_last_blt = 0;
}

static DWORD WINAPI rebased_gettickcount(void)
{
    LARGE_INTEGER now;
    double ms, real;
    if (!g_qpc_freq.QuadPart)
        return g_real_gettickcount() - g_tick_base;
    QueryPerformanceCounter(&now);
    real = (double)(now.QuadPart - g_qpc_base.QuadPart) * 1000.0 / (double)g_qpc_freq.QuadPart;
    ms = real + g_vclock;
    if (recomp_return_address((uintptr_t)_ReturnAddress()) == G_DRAW_RET) {
        static int skipped;
        static unsigned fast_n;
        perf_iteration(ms);
        double deadline = GVAR(float, G_FRAME_LIMITER_TH);
        if (transition_fast()) {
            if (g_trans_start == 0.0)
                g_trans_start = real;
            if (!g_last_blt && ++fast_n % (unsigned)g_trans_speed != 0) {
                /* past the deadline: the frame loop's late skip, no drawing this step */
                skipped = 0;
                return (DWORD)ceil(deadline);
            }
        } else {
            fast_n = 0;
            if (g_trans_start != 0.0) {
                log_printf("transition: %.0f ms at %dx speed", real - g_trans_start, g_trans_speed);
                g_trans_start = 0.0;
            }
        }
        if (g_max_skipped < 0)
            g_max_skipped = (int)GetPrivateProfileIntA("debug", "max_skipped_draws", 2, g_ini);
        if (ms < deadline)
            skipped = 0;
        else if (skipped < g_max_skipped)
            skipped++;
        else {
            skipped = 0;
            GVAR(float, G_FRAME_LIMITER_TH) = (float)(ms + 1.0);
        }
    }
    /* the game waits for its next frame by spinning on this call: sleep instead */
    if (recomp_return_address((uintptr_t)_ReturnAddress()) == G_SPIN_RET) {
        double left;
        if (g_perf_first_wait == 0.0)
            g_perf_first_wait = ms;
        frame_drop_check();
        left = GVAR(float, G_FRAME_LIMITER_TH) - ms;
        if (left > 0.0 && left < 200.0 && transition_fast()) {
            /* fast transition: the clock jumps ahead, only a 1/speed share of the wait is real */
            double skip = left * (g_trans_speed - 1) / g_trans_speed;
            g_vclock += skip;
            ms += skip;
            left -= skip;
        }
        if (left > 1.5 && left < 200.0) {
            double before = ms;
            mml_sleep_ms(left - 1.0);
            QueryPerformanceCounter(&now);
            ms = (double)(now.QuadPart - g_qpc_base.QuadPart) * 1000.0 / (double)g_qpc_freq.QuadPart;
            g_perf_slept += ms - before;
        }
        g_perf_last_wait = ms;
    }
    return (DWORD)ms;
}

static double g_limiter_acc;
static int g_limiter_init;

extern int g_interp_census, g_interp_tint, g_smooth_bg, g_blend_census;

static void limiter_frame(void);

/* [debug] van_log=1: the support car / van object of the Cardon Forest gate event (issue #29), logged
 * whenever one of the fields its driving AI runs on changes. Object type 0x11 in the pool at
 * 0x57098C (0x20 objects of 0x11C): +8 state, +9 phase, +A step, +0xFC waypoint, +0x44 speed,
 * +0xEC / +0xF0 distance to the waypoint now / a frame ago, +0x14 position (s16 x y z). */
static void van_log(void)
{
    static int on = -1;
    static uint32_t prev[0x20][12];
    int i;
    if (on < 0)
        on = GetPrivateProfileIntA("debug", "van_log", 0, g_ini);
    if (!on)
        return;
    for (i = 0; i < 0x20; i++) {
        uint32_t b = 0x57098Cu + 0x11Cu * (uint32_t)i;
        uint32_t v[12];
        if (!(GVAR(uint32_t, 0x77E73Cu) & (0x80000000u >> i)) || GVAR(uint8_t, b + 2) != 0x11)
            continue;
        v[0] = GVAR(uint8_t, b + 3);
        v[1] = GVAR(uint8_t, b + 8);
        v[2] = GVAR(uint8_t, b + 9);
        v[3] = GVAR(uint8_t, b + 0xA);
        v[4] = GVAR(uint8_t, b + 0xFC);
        v[5] = GVAR(uint8_t, b + 0xFD);
        v[6] = (uint16_t)GVAR(int16_t, b + 0x44);
        v[7] = (uint32_t)GVAR(int32_t, b + 0xEC);
        v[8] = (uint32_t)GVAR(int32_t, b + 0xF0);
        v[9] = (uint16_t)GVAR(int16_t, b + 0x14);
        v[10] = (uint16_t)GVAR(int16_t, b + 0x18);
        v[11] = (uint16_t)GVAR(int16_t, b + 0x56);
        if (memcmp(v, prev[i], sizeof v)) {
            memcpy(prev[i], v, sizeof v);
            log_printf("van[%d] f%u mode %u st %u ph %u step %u wp %u wait %u speed %d dist %d prev %d pos %d,%d head %d",
                       i, (unsigned)g_frames, v[0], v[1], v[2], v[3], v[4], v[5], (int)(int16_t)v[6],
                       (int)v[7], (int)v[8], (int)(int16_t)v[9], (int)(int16_t)v[10], (int)(int16_t)v[11]);
        }
    }
}

/* The Cardon Forest gate (issue #29): the support car backs up for a run-up, waits 60 frames, then
 * drives at the gate. Its driving (FUN_004D01C0, object type 0x11 in the pool at 0x57098C) counts a
 * waypoint as passed when the distance to it grew since the last frame (+0xF0 < +0xEC). Starting
 * from a stand still its first steps are only a couple of units, and the game's position rounding
 * (FUN_004DD57B, which rounds a negative fraction the wrong way) can make the whole-number
 * position, and so the distance, grow by one at that first step. Then the car "passes" waypoint 12
 * at speed 15, skips the run-up (wp 13 is the ram, which lasts while its speed lasts) and the event
 * ends without the gate breaking. Whether it happens depends on where the car stops, so it came
 * and went; a quick save keeps it. Here: when a car just moved on to waypoint 13 slower than a
 * real run-up could be, it goes back to driving at waypoint 12 (the sound the pass played is the
 * only trace). A genuine pass is at speed 1000, nowhere near the limit. */
#define VAN_MIN_RAM_SPEED 100
static void van_fix(void)
{
    int i;
    for (i = 0; i < 0x20; i++) {
        uint32_t b = 0x57098Cu + 0x11Cu * (uint32_t)i;
        int sp;
        if (!(GVAR(uint32_t, 0x77E73Cu) & (0x80000000u >> i)) || GVAR(uint8_t, b + 2) != 0x11)
            continue;
        sp = GVAR(int16_t, b + 0x44);
        if (GVAR(uint8_t, b + 0xFC) == 13 && GVAR(uint8_t, b + 8) == 1 && GVAR(uint8_t, b + 9) == 3 &&
            sp > 0 && sp < VAN_MIN_RAM_SPEED) {
            static int logged;
            GVAR(uint8_t, b + 0xFC) = 12;
            GVAR(uint8_t, b + 9) = 1;
            GVAR(int16_t, b + 0x4C) = 0xF;
            GVAR(int32_t, b + 0xEC) = GVAR(int32_t, b + 0xF0);
            if (logged++ < 8)
                log_printf("van: passed waypoint 12 at speed %d (a rounding step): back to its run-up", sp);
        }
    }
}

/* once per frame, right before the display list is walked */
static void on_frame(regs_t *r)
{
    (void)r;
    van_log();
    van_fix();
    {   /* [debug] sampler=1: where the game thread spends its time */
        static int started;
        if (!started) {
            started = 1;
            if (GetPrivateProfileIntA("debug", "sampler", 0, g_ini))
                sampler_start();
        }
    }
    if (++g_frames == 300) {
        RECT rc = { 0 };
        HWND w = GetForegroundWindow();
        if (w)
            GetClientRect(w, &rc);
        log_printf("frame hook alive: 300 frames, limiter threshold %.1f ms, gfx path flags %08X, fg client %ldx%ld",
                   GVAR(float, G_FRAME_LIMITER_TH), GVAR(unsigned, 0x88787Cu), rc.right, rc.bottom);
        input_jp_buttons_check();
        {
            static const char *shims[] = { "apphelp.dll", "AcLayers.dll", "AcGenral.dll", "AcXtrnal.dll",
                                           "AcSpecfc.dll", "ddraw.dll", "dxgi.dll", "d3d9.dll" };
            char line[256] = "";
            size_t k;
            for (k = 0; k < sizeof shims / sizeof shims[0]; k++)
                if (GetModuleHandleA(shims[k])) {
                    strcat_s(line, sizeof line, shims[k]);
                    strcat_s(line, sizeof line, " ");
                }
            log_printf("loaded: %s", line);
        }
    }
    {   /* [debug] slow_ms: keep the game thread busy this long every drawn frame, to see how the
           game behaves when it falls behind (it then skips drawing; see frame_drop_check) */
        static int slow = -1;
        if (slow < 0)
            slow = (int)GetPrivateProfileIntA("debug", "slow_ms", 0, g_ini);
        if (slow > 0 && GVAR(uint8_t, G_GAME_STATE) == 5) {   /* in gameplay (menus would drop presses) */
            LARGE_INTEGER a, b, f;
            QueryPerformanceFrequency(&f);
            QueryPerformanceCounter(&a);
            do
                QueryPerformanceCounter(&b);
            while ((b.QuadPart - a.QuadPart) * 1000 < (LONGLONG)slow * f.QuadPart);
        }
    }
    roll_menu_frame();
    if (g_interp_on)
        gte_capture_frame_end();
    if (g_bglayer_on)
        bglayer_frame_end();
    watch_frame();
#ifndef MML_RUNNER
    recomp_census_tick();   /* (the census lists what reaches machine code: none in the runner) */
#endif
    if (g_player_log) {
        /* dev: log every player state change (player struct 0x5F8364) */
        static uint32_t last = 0xFFFFFFFF;
        const uint8_t *pl = (const uint8_t *)GUEST(G_PLAYER);
        uint32_t now = pl[9] | pl[10] << 8 | (uint32_t)pl[0xAC] << 16 | (uint32_t)pl[0x174] << 24;
        if (now != last) {
            log_printf("player: f%u state %d sub %d var %d anim %02X facing %03X pos %d,%d held %04X press %04X",
                       g_frames, pl[9], pl[10], pl[11], pl[0xAC], (*(const uint32_t *)(pl + 0x54) >> 16) & 0xfff,
                       *(const int32_t *)(pl + 0x1C) >> 16, *(const int32_t *)(pl + 0x24) >> 16,
                       *(const uint16_t *)(pl + 0x11C), *(const uint16_t *)(pl + 0x11E));
            last = now;
        }
    }
    limiter_frame();
    apicensus_frame();
    ddshim_frame();
    display_frame();
    widecull_frame();
    quicksave_frame();
    autosave_frame();
    menu_frame();
    savepages_frame();
    loadgame_frame();
    hints_frame();
    clipfix_frame();
    toast_frame();
    lockon_frame();
    soundpack_frame();   /* (a conversation waits for a longer voice line) */
    terrain_frame();
    fog_frame();
}

static void limiter_frame(void)
{
    volatile float *th = &GVAR(float, G_FRAME_LIMITER_TH);
    double expected, game = *th;
    if (!g_limiter_init) {
        g_limiter_acc = game;
        g_limiter_init = 1;
        return;
    }
    expected = g_limiter_acc + GVAR(uint8_t, G_FRAME_STEP) * GVAR(double, G_FRAME_MS);
    /* the game reset the threshold (level load, frame skip): follow it */
    g_limiter_acc = fabs(game - expected) > 8.0 ? game : expected;
    *th = (float)g_limiter_acc;
}

static void install_timing(void)
{
    static const uint8_t walker_call[] = { 0xE8, 0x96, 0x05, 0x05, 0x00 };   /* call 0x4F7680 */
    uint32_t slot = GVAR(uint32_t, G_IAT_GETTICKCOUNT);
#ifdef _WIN32
    void *real = (void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetTickCount");
#else
    void *real = (void *)GetTickCount;   /* (compat_posix.c) */
#endif
    void *mine = (void *)rebased_gettickcount;

#ifdef MML_RUNNER
    slot = (uint32_t)(uintptr_t)real;   /* nothing bound the import: ours goes in */
#endif
    if (slot != (uint32_t)(uintptr_t)real) {
        log_printf("timing: GetTickCount import slot holds %08X (expected %p), skipped", slot, real);
    } else {
        g_real_gettickcount = (DWORD(WINAPI *)(void))real;
        g_tick_base = g_real_gettickcount();
        QueryPerformanceFrequency(&g_qpc_freq);
        QueryPerformanceCounter(&g_qpc_base);
        uint32_t at = recomp_routine_address(mine);
        mem_write(G_IAT_GETTICKCOUNT, &at, sizeof at);
        recomp_register_stdcall(mine, 0);   /* the frame wait spins on it: no bridge */
        log_printf("timing: GetTickCount rebased");
    }
    if (hook_mid(G_SITE_WALKER_CALL, sizeof walker_call, walker_call, on_frame))
        log_printf("timing: frame-limiter drift fix ON");
    mml_set_transition_speed((int)GetPrivateProfileIntA("general", "transition_speed", 1, g_ini));
    if (g_trans_speed > 1)
        log_printf("timing: room transitions at %dx speed", g_trans_speed);
}

/* ---- intro ---- */

/* returns 1 if the intro still plays (so the gamepad skip is wanted) */
static int install_intro(void)
{
    static const uint8_t call_intro[] = { 0xE8, 0xB0, 0x29, 0x05, 0x00 };
    static const uint8_t nops[] = { 0x90, 0x90, 0x90, 0x90, 0x90 };
    char mode[16];

    ini_string("general", "intro", "play", mode, sizeof mode);
    if (_stricmp(mode, "skip") != 0)
        return 1;
    if (mem_expect(G_SITE_INTRO_CALL, call_intro, sizeof call_intro) &&
        mem_write(G_SITE_INTRO_CALL, nops, sizeof nops))
        log_printf("intro: bypassed");
    else {
        log_printf("intro: unexpected bytes, left vanilla");
        return 1;
    }
    return 0;
}

/* ---- 1997 developer keys ----
 * The main window procedure (0x4A6A5E) still reacts to F8 (toggle its own
 * windowed mode and re-run the DirectDraw setup), F7 (cycle a display setting,
 * same re-init) and F11 (GDI debug text drawn straight onto the DirectDraw back
 * buffer). None of that fits our renderer or the menus' display options, so
 * their compares are pointed at VK 0xFF (never sent). F9 (the port's own pause,
 * any key resumes) and the F10/Alt menu swallowing stay as they are. */
static void disable_dev_keys(void)
{
    static const struct { uintptr_t at; uint8_t vk; const char *name; } keys[] = {
        { 0x4A6C17u, 0x77, "F8" }, { 0x4A6CF8u, 0x76, "F7" }, { 0x4A6D35u, 0x7A, "F11" },
    };
    size_t i;
    for (i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        uint8_t cmp[3] = { 0x83, 0xFE, keys[i].vk }, off = 0xFF;   /* cmp esi, imm8 */
        if (mem_expect(GA(keys[i].at), cmp, 3) && mem_write(GA(keys[i].at) + 2, &off, 1))
            log_printf("devkeys: %s disabled", keys[i].name);
        else
            log_printf("devkeys: %s compare not found, left alone", keys[i].name);
    }
}

/* ---- entry ---- */

/* the renderer's options from mml.ini (the game's device, or the start menu's before it) */
void mml_gfx_options(const char *ini, const char *game_dir, gfx_options *o)
{
    memset(o, 0, sizeof *o);
    o->windowed = GetPrivateProfileIntA("video", "windowed", 0, ini);
    o->exclusive = GetPrivateProfileIntA("video", "exclusive", 0, ini);
    o->render_scale = GetPrivateProfileIntA("video", "render_scale", 0, ini);
    o->output_lines = GetPrivateProfileIntA("video", "output_lines", 0, ini);
    o->perf_log = GetPrivateProfileIntA("debug", "perf_log", 0, ini);
    o->render_thread = GetPrivateProfileIntA("video", "render_thread", 1, ini);
    GetPrivateProfileStringA("video", "backend", "d3d11", o->backend, sizeof o->backend, ini);   /* gfx_backend.h */
    {
        /* [video] shader=preset.slangp (relative to the game folder, or a full path):
         * RetroArch shaders on the final picture. They're made for the console's own
         * resolution, so the game renders at its own size unless render_scale says
         * otherwise ([video] shader_scale, default 1). */
        char sh[MAX_PATH];
        GetPrivateProfileStringA("video", "shader", "", sh, sizeof sh, ini);
        if (sh[0]) {
            if (sh[0] == '/' || sh[1] == ':' || (sh[0] == '\\' && sh[1] == '\\'))
                strcpy_s(o->shader, sizeof o->shader, sh);
            else
                _snprintf_s(o->shader, sizeof o->shader, _TRUNCATE, "%s\\%s", game_dir, sh);
            if (!o->render_scale && !o->output_lines)   /* (downscaled: the preset's input is small already) */
                o->render_scale = GetPrivateProfileIntA("video", "shader_scale", 1, ini);
        }
        strcpy_s(o->game_dir, sizeof o->game_dir, game_dir);
    }
    o->nearest_upscale = GetPrivateProfileIntA("video", "nearest_upscale", 0, ini);
    o->msaa = GetPrivateProfileIntA("video", "msaa", 1, ini);
    o->anisotropy = GetPrivateProfileIntA("video", "nearest_textures", 0, ini)
                    ? -1 : GetPrivateProfileIntA("video", "anisotropy", 16, ini);
    o->vsync = GetPrivateProfileIntA("video", "vsync", 0, ini);
    o->no_fog = GetPrivateProfileIntA("video", "no_fog", 0, ini);
    o->fog_from_w = GetPrivateProfileIntA("video", "fog_from_w", 0, ini);
    {
        char gpu[16];
        GetPrivateProfileStringA("video", "gpu", "performance", gpu, sizeof gpu, ini);
        o->gpu_display = _stricmp(gpu, "display") == 0;
        o->show_depth = GetPrivateProfileIntA("debug", "show_depth", 0, ini);
    }
}

/* [video] aspect: fill (as wide as the screen), 16:9 or 4:3. Until 0.9.1 there was no fixed 16:9: "16:9"
   meant as wide as the screen, so an ini from then moves to fill once (marker aspect_fill). Only an ini
   that has the key: a missing one gets the default (fill). */
void mml_ini_migrate(const char *ini)
{
    char a[16];
    if (GetPrivateProfileIntA("video", "aspect_fill", 0, ini))
        return;
    GetPrivateProfileStringA("video", "aspect", "", a, sizeof a, ini);
    if (!a[0])
        return;
    if (strcmp(a, "16:9") == 0) {
        WritePrivateProfileStringA("video", "aspect", "fill", ini);
        log_printf("settings: aspect 16:9 (as wide as the screen until 0.9.1) is \"fill\" now");
    }
    WritePrivateProfileStringA("video", "aspect_fill", "1", ini);
}

void mml_init(void)
{
    char aspect[16], controls[16], mode[16];
    char *slash;
    int intro_plays;

#if defined(MML_RUNNER) && defined(_WIN32)
    /* (the Windows runner is the app's program: the version's folder is the current one, runner.c) */
    GetCurrentDirectoryA(sizeof g_game_dir, g_game_dir);
    (void)slash;
#else
    GetModuleFileNameA(NULL, g_game_dir, sizeof g_game_dir);
    slash = strrchr(g_game_dir, '\\');
    if (slash)
        *slash = 0;
#endif
    find_home();
    strcpy_s(g_ini, sizeof g_ini, g_home);
    strcat_s(g_ini, sizeof g_ini, "\\mml.ini");
#ifndef MML_RUNNER
    log_open(g_home);
    log_printf("mml.dll %s loaded into %s", MML_NATIVE_BUILD, g_game_dir);
#endif
    addr_detect();   /* US or Japanese program: every GA() after this translates for it */

    mml_ini_migrate(g_ini);
    ini_string("video", "aspect", "fill", aspect, sizeof aspect);
    g_closer = ini_float("video", "closer_factor", g_closer);

    install_timing();
    disable_dev_keys();
    ini_string("video", "mode", "anamorphic", mode, sizeof mode);
    if (strcmp(aspect, "4:3") != 0) {
        int width = GetPrivateProfileIntA("video", "native_width", 0, g_ini);
        if (width <= 0 && strcmp(aspect, "16:9") == 0)
            width = 854;   /* a 16:9 picture whatever the screen: bars where it's wider or narrower */
        if (_stricmp(mode, "native") == 0)
            g_native_wide = display_install(GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), width,
                                            GetPrivateProfileIntA("video", "hud_edges", 1, g_ini),
                                            ini_float("video", "hud_scale", 1.0f));
        if (g_native_wide)
            widecull_install(display_native_width());
        display_set_minimap_pos(GetPrivateProfileIntA("video", "minimap_x", 6, g_ini),
                                GetPrivateProfileIntA("video", "minimap_y", 12, g_ini));
        display_set_top_gauge_y(GetPrivateProfileIntA("video", "top_gauge_y", 4, g_ini));
        install_widescreen();
    }
    else
        log_printf("widescreen: 4:3 selected, vanilla projection");
    if (!g_native_wide)
        display_install_tracking();   /* the 60/120 fps in-between frames need the draws' buckets */
    intro_plays = install_intro();
    ini_string("controls", "mode", "modern", controls, sizeof controls);
    controls_install(_stricmp(controls, "vanilla") != 0, intro_plays);
    lockon_install();
    cheats_load(g_ini);   /* the cheat menu's cheats (cheats.c) */
    {
        char c[16];
        ini_string("controls", "reticle_color", "", c, sizeof c);
        if (strlen(c) == 6 && strspn(c, "0123456789abcdefABCDEF") == 6)
            lockon_set_color((unsigned)strtoul(c, NULL, 16));
    }
    controls_load_buttons(g_ini);
    controls_load_keys(g_ini);
    controls_mouse(GetPrivateProfileIntA("controls", "mouse_keyboard", 1, g_ini),
                   GetPrivateProfileIntA("controls", "mouse_speed", 100, g_ini),
                   GetPrivateProfileIntA("controls", "mouse_invert_y", 0, g_ini));
    controls_camera(GetPrivateProfileIntA("controls", "camera_speed_x", 100, g_ini),
                    GetPrivateProfileIntA("controls", "camera_speed_y", 100, g_ini),
                    GetPrivateProfileIntA("controls", "invert_x", 0, g_ini),
                    GetPrivateProfileIntA("controls", "invert_y", 0, g_ini),
                    GetPrivateProfileIntA("controls", "deadzone", 24, g_ini),
                    GetPrivateProfileIntA("controls", "orbit_start", 0, g_ini));
    controls_tune(GetPrivateProfileIntA("controls", "roll_speed", 0, g_ini),
                  GetPrivateProfileIntA("controls", "roll_anim", -1, g_ini),
                  GetPrivateProfileIntA("controls", "walk_tilt", -1, g_ini),
                  GetPrivateProfileIntA("controls", "walk_min", -1, g_ini),
                  GetPrivateProfileIntA("controls", "run_min", -1, g_ini));
    controls_skates(GetPrivateProfileIntA("controls", "skates_speed", 130, g_ini),
                    GetPrivateProfileIntA("controls", "skates_min", -1, g_ini),
                    GetPrivateProfileIntA("controls", "skates_toggle", 0, g_ini));
    {
        char a[16], xh[16];
        ini_string("controls", "aim", "character", a, sizeof a);
        ini_string("controls", "crosshair", "1", xh, sizeof xh);
        controls_aim(_stricmp(a, "camera") == 0, _stricmp(xh, "always") == 0 ? 2 : atoi(xh) != 0);
    }
    {
        char c[16], s[16];
        ini_string("controls", "lockon_camera", "classic", c, sizeof c);
        ini_string("controls", "shoulder", "right", s, sizeof s);
        controls_lockon_camera(_stricmp(c, "shoulder") == 0, _stricmp(s, "left") == 0);
    }
    controls_aim_sensitivity(GetPrivateProfileIntA("controls", "aim_sensitivity", 60, g_ini));
    controls_walk_shoot(GetPrivateProfileIntA("controls", "walk_shoot", 1, g_ini));
    {
        char ab[16];
        ini_string("controls", "aim_button", "lockon", ab, sizeof ab);
        controls_aim_button(_stricmp(ab, "free") == 0);
    }
    controls_aim_assist(GetPrivateProfileIntA("controls", "aim_assist", 0, g_ini));
    homing_load(g_ini);
    controls_camera_shoulder(GetPrivateProfileIntA("controls", "camera_shoulder", 0, g_ini));
    controls_camera_fade(GetPrivateProfileIntA("controls", "camera_fade", 1, g_ini));
    controls_style_notice(!GetPrivateProfileIntA("controls", "combat_style_seen", 0, g_ini));
    if (anim_blend_install())
        anim_blend_set(GetPrivateProfileIntA("video", "anim_blend", 1, g_ini));
    shotfx_install(GetPrivateProfileIntA("video", "shot_fx", 1, g_ini));
    {
        char bp[16];
        ini_string("controls", "backpedal", "walk", bp, sizeof bp);
        controls_backpedal_style(_stricmp(bp, "jog") == 0);
    }
    if (GetPrivateProfileIntA("debug", "remote_pad", 0, g_ini))
        controls_debug_pad();
    if (GetPrivateProfileIntA("debug", "lock_test", 0, g_ini))
        controls_debug_lock_test();
    {
        char in[16];
        ini_string("controls", "input", "sdl", in, sizeof in);
        if (_stricmp(in, "legacy") != 0)
            input_install();
        else
            log_printf("input: legacy controller path selected (DirectInput joystick via Xidi)");
        ini_string("controls", "jp_buttons", "us", in, sizeof in);
        input_jp_buttons(_stricmp(in, "japanese") != 0);
    }
    ambience_install(g_ini);   /* room ambience loops ([general] ambience_loop) */
    volume_install(g_ini);     /* music, effect and voice volumes ([general] music_volume, ...) */
    music_keep_install(g_ini); /* music carries on between areas; [debug] bgm_log */
    music_loops_install(g_ini, g_game_dir);   /* loop points ([general] music_loops) */
    {   /* sound packs */
        char v[16];
        ini_string("general", "voices", "english", v, sizeof v);
        soundpack_install(g_home, g_game_dir, GetPrivateProfileIntA("sounds", "replace", 1, g_ini),
                          GetPrivateProfileIntA("sounds", "dump", 0, g_ini),
                          addr_game == GAME_US && _stricmp(v, "japanese") == 0);
    }
    ps1music_install(g_ini, g_home);          /* [general] music=playstation: the songs made from the player's disc */
    {   /* the Japanese names in the US text: the dialogue as it loads, the labels, the subtitles below */
        char nm[16];
        ini_string("general", "names", "us", nm, sizeof nm);
        names_install(_stricmp(nm, "japanese") == 0);
    }
    animals_install(GetPrivateProfileIntA("general", "animal_reactions", 0, g_ini));   /* as in the JP release */
    {   /* the magazine's original art, from the player's Japanese version */
        char mg[16], jp[MAX_PATH];
        ini_string("general", "magazine", "us", mg, sizeof mg);
        _snprintf_s(jp, sizeof jp, _TRUNCATE, "%s\\%s", g_game_dir, GAMEFILES_JP_DIR);
        datafix_magazine(addr_game == GAME_US && _stricmp(mg, "japanese") == 0 ? jp : NULL);
    }
    if (addr_game == GAME_US) {   /* (both are keyed by the US voice banks) */
        char v[16];
        int subs;
        ini_string("general", "voices", "english", v, sizeof v);
        /* the cutscenes' subtitles, with either voices (Setup downloads them), then the voices */
        subs = subtitles_install(g_home, GetPrivateProfileIntA("general", "subtitles", 1, g_ini));
        voice_install(g_game_dir, _stricmp(v, "japanese") == 0, subs,   /* SPJ banks (tools/voice) */
                      GetPrivateProfileIntA("debug", "voice_log", 0, g_ini));
    }
    {
        char w[128];
        ini_string("debug", "watch", "", w, sizeof w);
        if (w[0])
            watch_configure(w);
    }
    g_player_log = GetPrivateProfileIntA("debug", "player_log", 0, g_ini);
    if (GetPrivateProfileIntA("debug", "census", 0, g_ini))
        census_enable();
    if (GetPrivateProfileIntA("debug", "hud_probe", 0, g_ini))
        packets_probe_enable();
    {
        char f[16];
        ini_string("video", "fog", "original", f, sizeof f);
        fog_install(_stricmp(f, "off") == 0 || GetPrivateProfileIntA("video", "no_fog", 0, g_ini) ? FOG_OFF
                    : _stricmp(f, "light") == 0 ? FOG_LIGHT : FOG_ORIGINAL,
                    ini_float("video", "fog_distance", 2.0f));
    }
    {
        char l[16];
        ini_string("video", "lod", "full", l, sizeof l);
        if (_stricmp(l, "original") != 0) {
            lod_install(GetPrivateProfileIntA("debug", "keep_small_tris", 1, g_ini));
            if (!GetPrivateProfileIntA("debug", "near_subdiv", 0, g_ini))
                lod_no_subdiv();
        }
    }
    {   /* [debug] capture_on_hit=N (needs no capture=1): a capture of N frames each time an enemy is hit */
        int on_hit = GetPrivateProfileIntA("debug", "capture_on_hit", 0, g_ini);
        capture_install(g_game_dir, GetPrivateProfileIntA("debug", "capture", 0, g_ini) || on_hit > 0);
        lockon_hit_capture(on_hit);
    }
    texreplace_init(g_home, GetPrivateProfileIntA("textures", "replace", 1, g_ini),
                    GetPrivateProfileIntA("textures", "dump", 0, g_ini));
    /* (the facing fix there is always on; [debug] clip_uv=0 only drops the exact coordinates) */
    clipfix_install(GetPrivateProfileIntA("debug", "clip_uv", 1, g_ini));
    /* [debug] close_actors=0 restores the patched game's cull of actors whose origin is very close
     * to the camera (the PS1 draws them; actorcull.c) */
    if (GetPrivateProfileIntA("debug", "close_actors", 1, g_ini))
        actorcull_install();
    /* [general] all_difficulties=1: Easy, Normal and Hard on the title menu without a cleared save
     * (difficulty.c; installed either way, the menus turn it on and off) */
    difficulty_install(g_ini);
    /* "Load game" in the menu Start then Select opens (loadgame.c) */
    loadgame_install();
    savepages_install(g_game_dir);   /* LB / RB on the save lists: more pages */
    savepages_load(g_ini);           /* [general] save_hints */
    autosave_install(g_ini);         /* [general] autosave: saved on the way through a door */
    if (GetPrivateProfileIntA("debug", "quick_save", 1, g_ini)) {   /* on by default; =0 turns it off */
        quicksave_install();
    }
    if (GetPrivateProfileIntA("video", "terrain_clip", 1, g_ini))
        terrain_clip_install(ini_float("debug", "clip_near_scale", 1.0f));
    /* [debug] far_terrain=0 keeps the 0.8.4 terrain range (terrain.c; needs terrain_clip's hooks);
     * [video] draw_distance=fog ends it just past the distance fog (the menu's Draw distance) */
    terrain_range_install(GetPrivateProfileIntA("debug", "far_terrain", 1, g_ini));
    terrain_draw_distance_load(g_ini);
    if (GetPrivateProfileIntA("debug", "clip_census", 0, g_ini))
        terrain_census_enable();
    if (GetPrivateProfileIntA("debug", "api_census", 0, g_ini))
        apicensus_install();
    {
        /* [video] renderer=mml (default): our own Direct3D 11 renderer; ddrawcompat = leave DirectDraw to the wrapper */
        char r[16];
        ini_string("video", "renderer", "mml", r, sizeof r);
        if (_stricmp(r, "mml") == 0) {
            gfx_options o;
            mml_gfx_options(g_ini, g_home, &o);
            g_fog_debug = GetPrivateProfileIntA("debug", "fog_debug", 0, g_ini);
            g_drop_clamped = GetPrivateProfileIntA("video", "drop_clamped", 1, g_ini);
            g_ground_depth_test = GetPrivateProfileIntA("debug", "ground_depth_test", 1, g_ini);
            {
                char pr[32];
                ini_string("debug", "probe", "", pr, sizeof pr);
                if (pr[0])
                    sscanf_s(pr, "%f,%f", &g_probe_x, &g_probe_y);
            }
            /* Per-monitor DPI aware: otherwise on a scaled display (4K at 200%) Windows
             * hands us a 1080p window and the desktop compositor stretches every frame
             * up to the real resolution, which is blurry and costs a lot of GPU. */
            {
                typedef BOOL(WINAPI *set_ctx_t)(HANDLE);
                set_ctx_t set_ctx = (set_ctx_t)GetProcAddress(GetModuleHandleA("user32.dll"),
                                                              "SetProcessDpiAwarenessContext");
                typedef UINT(WINAPI *get_dpi_t)(void);
                get_dpi_t get_dpi = (get_dpi_t)GetProcAddress(GetModuleHandleA("user32.dll"), "GetDpiForSystem");
                BOOL ok = set_ctx ? set_ctx((HANDLE)-4 /* PER_MONITOR_AWARE_V2 */) : FALSE;
                DWORD err = GetLastError();
                log_printf("video: per-monitor DPI aware %s (error %lu); screen %dx%d, system DPI %u", ok ? "ON" : "failed",
                           err, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), get_dpi ? get_dpi() : 0);
            }
            g_blend_census = GetPrivateProfileIntA("debug", "blend_census", 0, g_ini);
            if (ddshim_install(&o)) {
                intro_video_install(g_home);   /* our intro player, if Modernization\intro.mpg exists */
                crosshair_install();               /* camera aim's crosshair, under everything else */
                toast_use_ui();                    /* notices in our UI's style, under the menu */
                fps_counter_install(GetPrivateProfileIntA("video", "show_fps", 0, g_ini));   /* [video] show_fps */
                hints_install(g_ini);              /* shortcut card on the title screen */
                savepages_draw_install();          /* the page bar on the save lists, under the menu */
                loadgame_draw_install();           /* the Start menu's Load / Reset mark */
                autosave_draw_install();           /* the mark an autosave leaves */
                menu_install(g_ini, g_home);   /* in-game options (F1 / Back + Start) */
            }
            /* [video] smooth_sky=1: background layers scroll sub-pixel smooth */
            if (GetPrivateProfileIntA("video", "smooth_sky", 1, g_ini) && bglayer_install()) {
                extern int g_bglayer_log;
                g_bglayer_on = g_smooth_bg = 1;
                g_bglayer_log = GetPrivateProfileIntA("debug", "bglayer_log", 0, g_ini);
            }
            /* [video] interp=1: 60 fps by drawing an in-between frame per game tick; 2: 120 fps */
            {
                int want = GetPrivateProfileIntA("video", "interp", 1, g_ini);
                g_interp_census = GetPrivateProfileIntA("debug", "interp_census", 0, g_ini);
                g_interp_tint = GetPrivateProfileIntA("debug", "interp_tint", 0, g_ini);
                /* capture always, so the in-game menu can switch 60 fps on */
                if (gte_capture_install(g_interp_census)) {
                    g_interp_on = 1;
                    rec_enable(want);
                    rec_debug(GetPrivateProfileIntA("debug", "interp_mid_only", 0, g_ini),
                              GetPrivateProfileIntA("debug", "interp_timing", 0, g_ini));
                    log_printf("interp: %s", want >= 2 ? "120 fps interpolation ON" : want ? "60 fps interpolation ON"
                                                                  : "30 fps (60 available in game)");
                    clipfix_report(1);
                }
            }
        }
    }
    recomp_install(g_ini);   /* [debug] recomp: recompiled game code (diff / replace), after every other patch */
    log_printf("init done");
}

#ifndef MML_RUNNER
/* Referenced by the exe's import entry so the loader pulls us in. */
__declspec(dllexport) void mml_entry(void) {}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        mml_init();
    }
    return TRUE;
}
#endif
