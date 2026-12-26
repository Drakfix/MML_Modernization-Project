/* "Load game" in the menu Start then Select opens, between "Reset game" and "Resume game".
 *
 * The game's menu (FUN_004E3DF2, every frame; EAX/ECX = its object, +1 = the step):
 *   0  show the choice (message 0xEB of the table at 0x52FCBD; the help under it is message
 *      0xEC + the cursor)
 *   1  wait; 0 = show "OK to reset?" (message 0xEE), anything else closes
 *   2  wait; Yes = the game's reset, back to the title
 *   >3 nothing
 *
 * Here: messages 0xEB, 0xED and 0xEE are lent for as long as the choice is on screen (ours has
 * three lines and a help line each). The help line is looked up in that table again on every drawn
 * frame (opcode D2, box 2): given back under a choice still showing, box 2 gets another message
 * than the one it is reading, never reaches its end and reads on until the game crashes. So they
 * are given back before "Reset game" and "Load game" (both replace the choice at once), and after
 * "Resume game" only once its box is gone. "Load game" runs the game's
 * own memory card menu (FUN_004A86B8, as the title screen does, so the save pages are there too)
 * in a step of our own, over the paused game. Cancelled, the choice comes back and nothing has
 * changed. A file loaded, we take the menu's own path through "Reset game: Yes", and on the
 * title's first frame send it straight to the end of its Load Data step, which starts the loaded
 * save exactly as from the title screen.
 *
 * So the choice can be found, the Start menu (the items list) gets a small mark in the corner
 * naming what opens it: the controller's Back (menus use the stock buttons, whatever is mapped for play) and
 * the keyboard's Select key. [general] save_hints=0 leaves it out, like the save lists' line.
 *
 * Every hooked site is in tools/recomp/patch_sites.txt. */
#include <windows.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "addr.h"
#include "controls.h"
#include "gfx_ui.h"
#include "guest.h"
#include "hook.h"
#include "loadgame.h"
#include "log.h"
#include "menu.h"
#include "recomp.h"
#include "savepages.h"
#include "ui_style.h"

#define G_FN_PAUSE_CALL  GA(0x4E3DF7u)   /* FUN_004E3DF2: call draw_status_bar */
#define G_FN_PAUSE_STEP  GA(0x4E3DFCu)   /* ...its step switch, right after */
#define G_FN_NOTHING     GA(0x42BEB1u)   /* a game function that only returns: where the status bar call
                                            goes meanwhile */
#define G_FN_TITLE_FIRST GA(0x4379C1u)   /* the title's state 1: the first one after a reset */
#define G_FN_CARD_MENU   GA(0x4A86B8u)   /* EAX = 0 load: one frame of it; returns 1 when done */
#define G_FN_CARD_CLEAR  GA(0x4A86A4u)
#define G_FN_BOXES_CLEAR GA(0x4A0E35u)
#define G_FN_WIN_CLOSE   GA(0x4A0595u)   /* EAX = window: the status bar's frames are window 0 */
#define G_FN_WIN_OPEN    GA(0x4A05F5u)   /* EAX = window, EDX = kind */
#define BAR_WINDOW_KIND  0x20006u        /* (as the pause screen opens it) */

#define G_MESSAGES 0x52FCBDu   /* u32[]: the menu messages */
#define MSG_CHOICE 0xEBu       /* (0xEC, 0xED: the two help lines; 0xEE: "OK to reset?") */
#define MSG_HELP1  0xEDu
#define MSG_HELP2  0xEEu

#define G_DONE    0x55BD7Fu    /* u8: 0x40 = the choice was answered */
#define G_CHOICE  0x55BD7Cu    /* u8 */
#define G_PAD     0x5708DEu    /* u16: pressed this frame */
#define G_PAD_HELD 0x5708DAu   /* u16 */
#define G_LOADED  0x77E806u    /* u8: bit 0 = the card menu loaded a file */
#define G_BLOCK   0x75164Cu
#define BLOCK_BYTES 0x1F00u

#define G_PAUSE_PAGE 0x55DCD4u   /* u8: the pause screen's page; 1 = the Start menu's items list */
#define PAGE_RESET   7u          /* ...7 = this menu */
#define G_BOX0       0x55B99Cu   /* the first message box: +0 flags (bit 31: up), +0x48 its script */
#define G_LIST_TEXT  0x52FD85u   /* u32: the items list's script */

static uint32_t g_choice, g_help_load;   /* our messages, in the game's memory; 0 = not built */
static uint32_t g_orig[3];
static int g_lent;                       /* the table holds ours */
static int g_loading;                    /* the card menu is up, on our step */
static int g_pending;                    /* loaded: the title is to start it */
static uint8_t g_was_loaded;
static int32_t g_bar_call;               /* the status bar call's own distance */
static uint8_t g_block[BLOCK_BYTES];
static volatile int g_show;              /* the items list is up */
static char g_key[32];                   /* the keyboard's Select, as shown */

/* a game function in Watcom's register convention, its arguments in EAX and EDX */
static uint32_t call_game(uint32_t fn, uint32_t eax_, uint32_t edx_)
{
    if (recomp_in_shim()) {
        uint32_t regs[4] = { 0, 0, 0, 0 };
        regs[0] = eax_;
        regs[1] = edx_;
        return recomp_call_watcall(fn, regs, 0, NULL);
    }
#ifndef MML_RUNNER   /* the game's machine code (the runner has none) */
    {
        uint32_t result = 0;
        __asm {
            push ebx
            push esi
            push edi
            push edx
            mov edx, edx_
            mov eax, eax_
            call dword ptr [fn]
            mov result, eax
            pop edx
            pop edi
            pop esi
            pop ebx
        }
        return result;
    }
#else
    return 0;
#endif
}

/* The game's text: letters in two blocks, space, full stop. */
static size_t put_text(uint8_t *out, const char *s)
{
    size_t n = 0;
    for (; *s; s++)
        out[n++] = (uint8_t)(*s == ' ' ? 0x0A : *s == '.' ? 0x10
                             : *s >= 'a' ? 0x2F + (*s - 'a') : 0x15 + (*s - 'A'));
    return n;
}

/* the length of an item's text: up to its end (new line 0x82, or the help opcode 0xD2); the
   Japanese characters are two bytes, 0x70..0x7F first */
static size_t text_len(const uint8_t *s)
{
    size_t n = 0;
    while (n < 64 && s[n] != 0x82 && s[n] != 0xD2)
        n += s[n] >= 0x70 && s[n] < 0x80 ? 2 : 1;
    return n < 64 ? n : 0;
}

/* Our two messages, made from the game's own choice (so its two lines, in whatever language the
   program has, are kept). Returns 0 when the script isn't the one expected. */
static int build(void)
{
    /* "Game wo load suru" and "Save data wo load shimasu" in the Japanese program's characters */
    static const uint8_t jp_item[] = { 0x0A, 0x70, 0xC5, 0x70, 0x63, 0x70, 0xF1, 0x70, 0xB3, 0x70, 0xFE,
                                       0x70, 0x63, 0x70, 0xDB, 0x70, 0x7E, 0x70, 0xAF };
    static const uint8_t jp_help[] = { 0x70, 0xCE, 0x70, 0x63, 0x70, 0xE7, 0x70, 0xD9, 0x70, 0x63, 0x70, 0xD2,
                                       0x70, 0xB3, 0x70, 0xFE, 0x70, 0x63, 0x70, 0xDB, 0x70, 0x7C, 0x70, 0xA2,
                                       0x70, 0x7E };
    static const uint8_t item0[] = { 0x92, 0x00, 0x01, 0xE9 }, item1[] = { 0x92, 0x11, 0x02, 0xE9 },
                         item2[] = { 0x92, 0x22, 0x12, 0xE9 };   /* (up and down neighbours, line) */
    static const uint8_t end[] = { 0x86, 0x01, 0x00, 0x91 };   /* a script's ending */
    const volatile uint32_t *table = (const volatile uint32_t *)GUEST(GA(G_MESSAGES));
    const uint8_t *src = (const uint8_t *)GUEST(table[MSG_CHOICE]);
    const uint8_t *help = (const uint8_t *)GUEST(table[MSG_HELP1]);
    const uint8_t *t0, *t1, *tail;
    uint8_t *out;
    size_t n, n0, n1;

    /* 9D 86 00 00  88 x y w h  8F 02 04 | 92 00 01 E9 text 82 | 92 11 01 E9 text | D2 02 EC 93 81
       | FF FF (where each choice continues: one byte a line, FF = straight on) | 86 01 00 91 */
    if (src[0] != 0x9D || src[4] != 0x88 || src[10] != 2 || src[14] != 0x92 || src[17] != 0xE9 || help[14] != 0x9C)
        return 0;
    t0 = src + 18;
    n0 = text_len(t0);
    if (!n0 || t0[n0] != 0x82 || t0[n0 + 1] != 0x92 || t0[n0 + 4] != 0xE9)
        return 0;
    t1 = t0 + n0 + 5;
    n1 = text_len(t1);
    tail = t1 + n1;
    if (!n1 || tail[0] != 0xD2 || tail[3] != 0x93 || tail[4] != 0x81 || tail[5] != 0xFF || tail[6] != 0xFF ||
        memcmp(tail + 7, end, sizeof end))
        return 0;

    if (!g_choice) {
        g_choice = guest_alloc(256);
        g_help_load = guest_alloc(128);
        if (!g_choice || !g_help_load)
            return 0;
    }
    out = (uint8_t *)GUEST(g_choice);
    memcpy(out, src, 14);
    out[7] = (uint8_t)(src[7] - 8);   /* a line more: the box starts higher */
    out[10] = 3;
    n = 14;
    memcpy(out + n, item0, 4), n += 4;
    memcpy(out + n, t0, n0), n += n0;
    out[n++] = 0x82;
    memcpy(out + n, item1, 4), n += 4;
    if (addr_game == GAME_JP)
        memcpy(out + n, jp_item, sizeof jp_item), n += sizeof jp_item;
    else
        n += put_text(out + n, "Load game");
    out[n++] = 0x82;
    memcpy(out + n, item2, 4), n += 4;
    memcpy(out + n, t1, n1), n += n1;
    memcpy(out + n, tail, 7);   /* D2 02 EC 93 81 FF FF */
    out[n + 4] = 0x82;          /* (93 8x: the line the cursor starts on: still "Resume game") */
    n += 7;
    out[n++] = 0xFF;            /* the third line's byte; without it, and the ending, choosing it */
    memcpy(out + n, end, sizeof end);   /* (B does too) ran on into whatever lay after */

    out = (uint8_t *)GUEST(g_help_load);
    memcpy(out, help, 17);      /* the box, its font, the text's place */
    n = 17;
    if (addr_game == GAME_JP)
        memcpy(out + n, jp_help, sizeof jp_help), n += sizeof jp_help;
    else
        n += put_text(out + n, "Load a saved game.");
    memcpy(out + n, end, sizeof end);
    return 1;
}

static void lend(void)
{
    volatile uint32_t *table = (volatile uint32_t *)GUEST(GA(G_MESSAGES));
    if (g_lent || !build())
        return;
    g_orig[0] = table[MSG_CHOICE];
    g_orig[1] = table[MSG_HELP1];
    g_orig[2] = table[MSG_HELP2];
    table[MSG_CHOICE] = g_choice;
    table[MSG_HELP2] = g_orig[1];   /* "Resume game" is the third line now */
    table[MSG_HELP1] = g_help_load;
    g_lent = 1;
}

static void give_back(void)
{
    volatile uint32_t *table = (volatile uint32_t *)GUEST(GA(G_MESSAGES));
    if (!g_lent)
        return;
    table[MSG_CHOICE] = g_orig[0];
    table[MSG_HELP1] = g_orig[1];
    table[MSG_HELP2] = g_orig[2];
    g_lent = 0;
}

/* the pause screen's LIFE / ZENNY / TIME bar would lie over the card menu's title: its numbers'
   call goes nowhere (its frames are a window, closed and opened apart) */
static void status_bar(int shown)
{
    int32_t rel = shown ? g_bar_call : (int32_t)(G_FN_NOTHING - (G_FN_PAUSE_CALL + 5));
    host_write(GUEST(G_FN_PAUSE_CALL + 1), &rel, 4);
}

static void on_pause_step(regs_t *r)
{
    uint32_t obj = r->ecx;
    uint8_t step = GVAR(uint8_t, obj + 1);

    if (step == 0) {
        g_loading = 0;
        status_bar(1);
        lend();
        return;
    }
    if (step == 1) {
        int was_lent = g_lent;
        if (!(GVAR(uint8_t, G_DONE) & 0x40))
            return;
        if (GVAR(uint8_t, G_CHOICE) == 2)
            return;    /* Resume (B picks it too): still drawn, loadgame_frame gives back */
        give_back();   /* (before the game reads "OK to reset?") */
        if (!was_lent || GVAR(uint8_t, G_CHOICE) != 1)
            return;
        call_game(G_FN_BOXES_CLEAR, 0, 0);
        call_game(G_FN_CARD_CLEAR, 0, 0);
        GVAR(uint16_t, G_PAD) = 0;
        GVAR(uint16_t, G_PAD_HELD) = 0;
        g_was_loaded = GVAR(uint8_t, G_LOADED);
        GVAR(uint8_t, G_LOADED) = (uint8_t)(g_was_loaded & ~1);
        GVAR(uint8_t, obj + 1) = 4;   /* (the game's switch does nothing with it) */
        g_loading = 1;
        status_bar(0);
        call_game(G_FN_WIN_CLOSE, 0, 0);
        call_game(G_FN_CARD_MENU, 0, 0);
        log_printf("loadgame: Load Data from the pause menu");
        return;
    }
    if (step != 4 || !g_loading)
        return;
    if (!(call_game(G_FN_CARD_MENU, 0, 0) & 0xFF))
        return;
    g_loading = 0;
    status_bar(1);
    if (GVAR(uint8_t, G_LOADED) & 1) {
        memcpy(g_block, GUEST(G_BLOCK), sizeof g_block);
        g_pending = 1;
        /* "Reset game", answered Yes: the game's own way back to the title, this frame */
        GVAR(uint8_t, G_CHOICE) = 0;
        GVAR(uint8_t, G_DONE) |= 0x40;
        GVAR(uint8_t, obj + 1) = 2;
        log_printf("loadgame: loaded, restarting into the save");
    } else {
        GVAR(uint8_t, G_LOADED) = g_was_loaded;
        call_game(G_FN_BOXES_CLEAR, 0, 0);
        call_game(G_FN_WIN_OPEN, 0, BAR_WINDOW_KIND);
        GVAR(uint8_t, obj + 1) = 0;   /* the choice again, this frame */
        lend();
        log_printf("loadgame: cancelled");
    }
}

static void on_title_first(regs_t *r)
{
    if (!g_pending)
        return;
    g_pending = 0;
    memcpy(GUEST(G_BLOCK), g_block, sizeof g_block);
    GVAR(uint8_t, G_LOADED) = 1;
    GVAR(uint8_t, r->eax) = 5;       /* Load Data... */
    GVAR(uint8_t, r->eax + 1) = 4;   /* ...its last step: a file is loaded, start it */
}

void loadgame_frame(void)
{
    char name[32];
    int show;
    /* after Resume: the messages go back once the choice is no longer on screen */
    if (g_lent && GVAR(uint8_t, G_PAUSE_PAGE) != PAGE_RESET &&
        (!(GVAR(uint32_t, G_BOX0) & 0x80000000u) || GVAR(uint32_t, G_BOX0 + 0x48) != g_choice))
        give_back();
    show = savepages_hints() && GVAR(uint8_t, G_PAUSE_PAGE) == 1 && (GVAR(uint32_t, G_BOX0) & 0x80000000u) &&
               GVAR(uint32_t, G_BOX0 + 0x48) == GVAR(uint32_t, GA(G_LIST_TEXT));
    if (show && !g_show)
        _snprintf_s(g_key, sizeof g_key, _TRUNCATE, "%s",
                    menu_key_label(controls_menu_select_key(name, sizeof name)));
    g_show = show;
}

/* small and faint in the bottom right corner: (Back) [M] Load / Reset */
static void draw(void *user, int sw, int sh)
{
    static const char WHAT[] = "Load / Reset";
    float u, ts = 0.55f, ch, gap, w, x, cy;
    (void)user;
    if (!g_show || menu_blocks_input())
        return;
    u = gfx_ui_line(1.0f);
    ch = u * 0.58f;
    gap = u * 0.18f;
    w = ui_key_cap_width(ch, "Back") + gap;   /* (named, or an icon, as the controller in use has it) */
#ifndef __ANDROID__
    w += ui_cap_width(ch, g_key) + gap;
#endif
    w += gap + gfx_ui_font_width(UI_FONT_BODY, WHAT, ts);
    x = floorf((float)sw - w - u * 0.8f);
    cy = floorf((float)sh - u * 0.9f);
    ui_alpha = 0.6f;
    x += ui_key_cap(x, cy, ch, "Back") + gap;
#ifndef __ANDROID__
    x += ui_kb_cap(x, cy, ch, g_key) + gap;
#endif
    ui_text(x + gap, cy - gfx_ui_font_line(UI_FONT_BODY, ts) / 2, WHAT, COL_TEXT, ts);
    ui_alpha = 1;
}

void loadgame_draw_install(void)
{
    gfx_ui_add_draw(draw, NULL);
}

int loadgame_install(void)
{
    /* mov dl,[ecx+1]; cmp dl,3 */
    static const uint8_t pause_step[6] = { 0x8A, 0x51, 0x01, 0x80, 0xFA, 0x03 };
    /* push ebx; push ecx; push edx; push esi; mov ecx,eax */
    static const uint8_t title_first[6] = { 0x53, 0x51, 0x52, 0x56, 0x89, 0xC1 };
    /* call FUN_004E4892 */
    static const uint8_t bar_call[5] = { 0xE8, 0x96, 0x0A, 0x00, 0x00 };

    if (!addr_expect(G_FN_PAUSE_CALL, bar_call, sizeof bar_call)) {
        log_printf("loadgame: unexpected bytes, no Load game in the pause menu");
        return 0;
    }
    memcpy(&g_bar_call, GUEST(G_FN_PAUSE_CALL + 1), 4);
    if (!hook_mid(G_FN_TITLE_FIRST, sizeof title_first, title_first, on_title_first) ||
        !hook_mid(G_FN_PAUSE_STEP, sizeof pause_step, pause_step, on_pause_step)) {
        log_printf("loadgame: hook failed, no Load game in the pause menu");
        return 0;
    }
    return 1;
}
