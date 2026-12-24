/* Autosave (GitHub issue #39): as Mega Man goes through a door, up a ladder or out of an area, the
 * game is saved as it stood before, into one slot of its own (savepages.c: the Auto Save tab).
 *
 * The player's check of what is in front of him (FUN_00431C8C) asks for a room change by setting a
 * door flag (0x7B0 / 0x7B1, for doors) or the request's state byte at 0x77EA5C (ladders, lifts, the
 * ways out of an area); scripts and triggers use the same byte. Nothing has moved yet in that frame,
 * so a change in either one while the player was in control is saved on the spot. Cutscenes change
 * rooms too, but without him in control, and are left alone.
 *
 * A way out that needs no button starts the moment he steps on it: saved there, loading would send
 * him straight through again. For those the save puts him where he was half a second before. */
#include <windows.h>
#include <stdint.h>
#include <string.h>

#include "autosave.h"
#include "controls.h"
#include "game.h"
#include "gfx_ui.h"
#include "guest.h"
#include "log.h"
#include "menu.h"
#include "quicksave.h"
#include "savepages.h"
#include "toast.h"
#include "ui_style.h"

#define G_REQ_STATE      0x77EA5Cu   /* the room change's state: 0 none, 2 ladders, 0xFF ways out */
#define G_REQ_KIND       0x77EA61u   /* 0xFF: a trigger on the floor */
#define G_DOOR_FLAGS     0x560DFAu   /* the flag bits 0x7B0 (0x80) and 0x7B1 (0x40) */
#define DOOR_BITS        0xC0u
#define G_POS_XY         0x5F8378u   /* the player's position as the save takes it: s16 x, y ... */
#define G_POS_Z          0x5F837Cu   /* ... and z */

#define STABLE_FRAMES 30             /* this long in the player's control first (~1 s) */
#define TRAIL         16             /* positions kept: the oldest is ~half a second back */
#define SHOWN_S       2.4            /* the mark's time on screen */

static int g_on;
static int g_stable;
static uint8_t g_last_state, g_last_flags;
static int32_t g_trail[TRAIL][2];
static unsigned g_at;
static volatile LONG g_saved_ms;     /* when the last autosave was made (GetTickCount, 0: none) */

static void save(int step_back)
{
    uint8_t flags = GVAR(uint8_t, G_DOOR_FLAGS);
    int32_t x = GVAR(int32_t, G_POS_XY), z = GVAR(int32_t, G_POS_Z);
    const void *block;
    LONG now;
    /* the save holds the flags: without the door just asked for */
    GVAR(uint8_t, G_DOOR_FLAGS) = (uint8_t)(flags & ~DOOR_BITS);
    if (step_back) {
        GVAR(int32_t, G_POS_XY) = g_trail[g_at % TRAIL][0];
        GVAR(int32_t, G_POS_Z) = g_trail[g_at % TRAIL][1];
    }
    block = quicksave_gather();
    GVAR(uint8_t, G_DOOR_FLAGS) = flags;
    GVAR(int32_t, G_POS_XY) = x;
    GVAR(int32_t, G_POS_Z) = z;
    if (!savepages_write_auto(block, SAVE_BLOCK_SIZE)) {
        log_printf("autosave: could not write the save");
        toast_post(TOAST_ICON_WARN, TOAST_BAD, "AUTOSAVE FAILED", NULL, "Couldn't write the save file (see mml.log)");
        return;
    }
    log_printf("autosave: saved%s", step_back ? " (before the way out)" : "");
    now = (LONG)GetTickCount();
    InterlockedExchange(&g_saved_ms, now ? now : 1);
}

void autosave_frame(void)
{
    uint8_t state = GVAR(uint8_t, G_REQ_STATE), flags = GVAR(uint8_t, G_DOOR_FLAGS) & DOOR_BITS;
    int asked = (flags & ~g_last_flags) != 0 || (state != 0 && g_last_state == 0);
    g_last_state = state;
    g_last_flags = flags;
    if (g_on && asked && g_stable >= STABLE_FRAMES && GVAR(uint8_t, G_GAME_STATE) == 5) {
        save(state == 0xFF || (state != 0 && GVAR(uint8_t, G_REQ_KIND) == 0xFF));
        g_stable = 0;
    }
    if (controls_in_gameplay()) {
        g_stable++;
        g_trail[g_at % TRAIL][0] = GVAR(int32_t, G_POS_XY);
        g_trail[g_at % TRAIL][1] = GVAR(int32_t, G_POS_Z);
        g_at++;
    } else {
        g_stable = 0;
    }
}

/* a small disk and a word in the top right corner, under the frame counter's place */
static void draw(void *user, int sw, int sh)
{
    LONG at = g_saved_ms;
    float u, ts = 0.55f, s, tw, lh, x, y, pulse;
    double age;
    (void)user;
    (void)sh;
    if (!at || menu_blocks_input())
        return;
    age = (double)(DWORD)(GetTickCount() - (DWORD)at) / 1000.0;
    if (age > SHOWN_S)
        return;
    ui_alpha = age < 0.25 ? (float)(age / 0.25) : age > SHOWN_S - 0.6 ? (float)((SHOWN_S - age) / 0.6) : 1;
    u = gfx_ui_line(1.0f);
    s = u * 0.62f;
    tw = gfx_ui_font_width(UI_FONT_BODY, "Autosaved", ts);
    lh = gfx_ui_font_line(UI_FONT_BODY, ts);
    x = sw - tw - u * 0.7f;
    y = u * 2.0f;
    pulse = age < 1.2 ? 1 + 0.12f * ui_ease_out(1 - (float)(age / 1.2)) : 1;
    toast_icon(TOAST_ICON_SAVE, x - s * 0.95f, y + lh * 0.52f, s * pulse, 0xFF10243F);
    ui_text_outlined(UI_FONT_BODY, x, y, "Autosaved", 0xFFFFFFFF, 0xFFD8E8F4, ts, u * 0.04f, 0xFF061226);
    ui_alpha = 1;
}

void autosave_draw_install(void)
{
    gfx_ui_add_draw(draw, NULL);
}

void autosave_load(const char *ini)
{
    g_on = GetPrivateProfileIntA("general", "autosave", 1, ini) != 0;
}

void autosave_install(const char *ini)
{
    autosave_load(ini);
    log_printf("autosave: %s", g_on ? "on" : "off");
}
