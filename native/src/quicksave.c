/* Quick save (on by default; [debug] quick_save=0 turns it off): F6 saves from anywhere in normal
 * play, the same way talking to Data does, and the save loads from the game's own Load Data screen,
 * on the quick saves' page (savepages.c).
 *
 * The save menu (state machine FUN_004A8760) ends in three calls:
 *   FUN_0042AE02  gather: area, Mega Man's position / facing / HP, items,
 *                 automap... into the save block 0x75164C (0x1F00 bytes);
 *                 reads the selected slot 0x55CD04 for a header field
 *   FUN_0042B162  seal: checksums over the block
 *   FUN_0042C3C8  write "DASH_xy.MCD" (x = slot / 5, y = slot % 5), a plain
 *                 fopen / fwrite of the block
 * We make the first two calls and write the file ourselves. */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>

#include "controls.h"
#include "guest.h"
#include "kbm.h"
#include "log.h"
#include "menu.h"
#include "quicksave.h"
#include "recomp.h"
#include "savepages.h"
#include "toast.h"

#define G_FN_SAVE_GATHER GA(0x42AE02u)
#define G_FN_SAVE_SEAL   GA(0x42B162u)
#define G_SAVE_BLOCK     0x75164Cu
#define G_SAVE_SLOT      0x55CD04u   /* byte: slot picked in the save menu, 0..9 */

#define QUICK_KEY  VK_F6
#define STABLE_FRAMES 30             /* this long in normal play first (~1 s) */

static int g_on;
static int g_stable, g_key_was;

/* both take no arguments; Watcom code keeps every register but EAX, the
 * pushes are only belt and braces for the ones MSVC expects kept */
static void call_watcom0(uintptr_t fn)
{
    if (recomp_in_shim()) {   /* the recompiled game: its own functions, no machine code */
        static const uint32_t none[4] = { 0, 0, 0, 0 };
        recomp_call_watcall((uint32_t)fn, none, 0, NULL);
        return;
    }
#ifndef MML_RUNNER   /* the game's machine code (the runner has none: it always runs recompiled) */
    __asm {
        push ebx
        push esi
        push edi
        call dword ptr [fn]
        pop edi
        pop esi
        pop ebx
    }
#endif
}

const void *quicksave_gather(void)
{
    volatile uint8_t *slot = (volatile uint8_t *)GUEST(G_SAVE_SLOT);
    uint8_t old_slot = *slot;

    *slot = 0;
    call_watcom0(G_FN_SAVE_GATHER);
    call_watcom0(G_FN_SAVE_SEAL);
    *slot = old_slot;
    return (const void *)GUEST(G_SAVE_BLOCK);
}

static void quick_save(void)
{
    int got = savepages_add_quick(quicksave_gather(), SAVE_BLOCK_SIZE);
    if (got == QUICK_FAILED) {
        log_printf("quicksave: could not write the save");
        toast_post(TOAST_ICON_WARN, TOAST_BAD, "SAVE FAILED", NULL, "Couldn't write the save file (see mml.log)");
        return;
    }
    log_printf("quicksave: saved%s", got == QUICK_REPLACED ? " over the oldest" : "");
    if (!savepages_hints())
        toast_post(TOAST_ICON_SAVE, TOAST_GOOD, "QUICK SAVED", NULL, NULL);
    else if (got == QUICK_ADDED)
        toast_post(TOAST_ICON_SAVE, TOAST_GOOD, "QUICK SAVED", NULL, "Load it from the Quick Saves tab");
    else   /* all ten are taken: said as the last one fills, before anything goes */
        toast_post(TOAST_ICON_WARN, TOAST_BAD, "QUICK SAVED", NULL,
                   got == QUICK_FILLED ? "Quick saves are full. The next one replaces the oldest"
                                       : "Quick saves are full. The oldest one was replaced");
}

void quicksave_install(void)
{
    g_on = 1;
    log_printf("quicksave: F6 or Back + RB saves to the quick saves' page");
}

void quicksave_frame(void)
{
    int key;
    if (!g_on)
        return;
    g_stable = controls_in_gameplay() ? g_stable + 1 : 0;
    key = kbm_key(QUICK_KEY) != 0;
    if ((key && !g_key_was) | menu_take_quicksave()) {   /* F6, or Back + RB on the pad */
        if (g_stable >= STABLE_FRAMES)
            quick_save();
        else
            toast_post(TOAST_ICON_WARN, TOAST_BAD, "CAN'T SAVE NOW", NULL,
                       "Only while you're in control of Mega Man");
    }
    g_key_was = key;
}
