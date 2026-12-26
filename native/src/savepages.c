/* Save pages: more than ten saves, and the quick saves on a page of their own.
 *
 * The game keeps its save file name in one place, "DASH_xy.MCD" in its data (0x530525; x = slot / 5,
 * y = slot % 5), and only the save menu uses it. Changing the fifth character turns its ten slots
 * into another set of files:
 *   page 1        DASH_xy.MCD   the game's own files
 *   pages 2 to 9  DASH2xy.MCD ... DASH9xy.MCD
 *   quick saves   DASHQxy.MCD   newest in slot 00
 *   autosave      DASHA00.MCD   one slot, written over (autosave.c)
 *
 * On the Load Data or Save Data list, LB / RB (Q / E, Page Up / Down) change the page: the name is
 * changed and the menu goes back to its first state, where the game itself reads the ten headers
 * and opens the list again. Loading skips pages with no saves. The quick saves and the autosave can
 * be loaded but not saved over.
 *
 * Under the list, a row of tabs shows every page (the one up, those with saves, the empty ones)
 * and a line says where the quick saves are or how to make one ([general] save_hints=0 leaves the
 * tabs alone).
 *
 * The lists open on the numbered page last used (DASH_PAGE.txt keeps it): quick saving, or loading
 * a quick save or the autosave, doesn't move them.
 *
 * X (keyboard: Delete) on a line that holds a save deletes its file, after a question that starts on
 * Cancel. The quick saves after a deleted one move up, so that page stays newest first without a
 * gap (a gap would let the next quick saves drop the oldest one while there is still room).
 *
 * Each line that holds a save gets a badge with the difficulty it is played on, and before it a tag
 * if cheats were used in it (read from the files: the headers the game keeps don't reach that far).
 *
 * The menu is one fixed structure (FUN_004A86B8 runs it from 0x55CCF0):
 *   +0  u16  1 while it runs        +4  u8  1 Save Data, 2 Load Data
 *   +5  u8   0 the list, 1 "no data"  +6  u8  the list's state: 1 = waiting for a choice */
#include <windows.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gfx_ui.h"
#include "guest.h"
#include "input.h"
#include "kbm.h"
#include "log.h"
#include "menu.h"
#include "savepages.h"
#include "ui_style.h"

#define G_SAVE_NAME    0x530525u     /* "DASH_00.MCD" */
#define G_MENU         0x55CCF0u
#define G_BOX1         0x55BA60u     /* the second text box: +0 flags (bit 31 open), +0x48 its script */
#define G_LIST_SCRIPT  0x52FD11u     /* pointer to the ten-slot list's script */
#define G_LABEL_PTRS   0x530383u     /* per slot, pointer to its 13-character label in that script */
#define G_SLOT_HEADER(i) (0x55BDF0u + 0x180u * (i))   /* +0x100 area, +0x109 1 = couldn't be read */

#define SLOTS      10
#define QUICK      0                 /* page numbers: 0 the quick saves, 1..PAGES the others, ... */
#define PAGES      9
#define AUTO       (PAGES + 1)       /* ... and the autosave */
#define TABS       (PAGES + 2)
#define MODE_SAVE  1
#define MODE_LOAD  2

static char g_dir[MAX_PATH];
static int g_on, g_ready;
static volatile int g_hints = 1;     /* [general] save_hints */
/* the tabs from left to right (LB / RB go along them); the first two can't be saved over */
static const int ORDER[TABS] = { AUTO, QUICK, 1, 2, 3, 4, 5, 6, 7, 8, 9 };
#define FIRST_NUMBERED 2
static int g_page = 1;               /* the page the game's file name points at */
static int g_last = 1;               /* the page the lists open on: a numbered one */
static int g_open;                   /* the menu was running last frame */
static int g_looked;                 /* ... its "no data" screen was looked at */
static unsigned g_used;              /* bit p: page p has saves (looked up as the list comes up) */
static unsigned g_prev_keys;
static int g_row = -1;               /* the cursor's row, kept over a page change */
static volatile int g_bar, g_bar_page = 1, g_bar_mode;     /* for the draw side */
static volatile unsigned g_bar_used;
static int g_full;                   /* all ten quick saves are taken (looked up with g_used) */
static volatile int g_bar_full;
static volatile int8_t g_diff[SLOTS];     /* the lines' difficulties (looked up with g_used), -1 none */
static volatile int8_t g_cheats[SLOTS];   /* ... and whether cheats were used in their saves */
static volatile int g_cursor;             /* the cursor's line */
static volatile unsigned g_files;         /* bit i: line i has a save file (with the badges) */
static int g_ask = -1;                    /* the line a delete is asked about, -1 none */
static volatile int g_win_x, g_win_y;     /* the list's window, in the game's 320x240 */

/* in a save file, as FUN_0042AE02 gathers it */
#define SAVE_BYTES   0x1F00
#define SAVE_DIFF    0x19F    /* the game's difficulty (difficulty.c, G_DIFF): 0 Easy, 1 Normal, 2 Hard */
#define SAVE_CHEATS  0x1CB8   /* "CH" once cheats were used in this game (cheats.c, G_SAVE_CHEATS) */

static char page_char(int page)
{
    return page == AUTO ? 'A' : page == QUICK ? 'Q' : page == 1 ? '_' : (char)('0' + page);
}

static int numbered(int page)
{
    return page != QUICK && page != AUTO;
}

static void slot_path(char *out, size_t n, int page, int slot)
{
    _snprintf_s(out, n, _TRUNCATE, "%s\\DASH%c%d%d.MCD", g_dir, page_char(page), slot / 5, slot % 5);
}

static int slot_used(int page, int slot)
{
    char path[MAX_PATH];
    FILE *f;
    slot_path(path, sizeof path, page, slot);
    if (fopen_s(&f, path, "rb") != 0)
        return 0;
    fclose(f);
    return 1;
}

static int page_used(int page)
{
    int i;
    for (i = 0; i < SLOTS; i++)
        if (slot_used(page, i))
            return 1;
    return 0;
}

/* the first page that has a save, from page 1 on, then the quick saves, then the autosave; page 1
   when there is none */
static int first_used(void)
{
    int p;
    for (p = 1; p <= PAGES; p++)
        if (page_used(p))
            return p;
    return page_used(QUICK) ? QUICK : page_used(AUTO) ? AUTO : 1;
}

/* point the game's file name at a page */
static void set_page(int page)
{
    char *name = (char *)GUEST(GA(G_SAVE_NAME));
    if (memcmp(name, "DASH", 4) != 0)
        return;
    name[4] = page_char(page);
    g_page = page;
}

static void remember(int page)
{
    char path[MAX_PATH];
    FILE *f;
    if (page == g_last)
        return;
    g_last = page;
    _snprintf_s(path, sizeof path, _TRUNCATE, "%s\\DASH_PAGE.txt", g_dir);
    if (fopen_s(&f, path, "w") == 0) {
        fprintf(f, "%d\n; the save page last used\n", page);
        fclose(f);
    }
}

static void recall(void)
{
    char path[MAX_PATH];
    FILE *f;
    int page = 1;
    _snprintf_s(path, sizeof path, _TRUNCATE, "%s\\DASH_PAGE.txt", g_dir);
    if (fopen_s(&f, path, "r") == 0) {
        if (fscanf_s(f, "%d", &page) != 1 || page < 1 || page > PAGES)
            page = 1;
        fclose(f);
    }
    g_last = page;
    set_page(page_used(page) ? page : first_used());
}

/* the badges of the page's lines, from its files */
static void read_badges(void)
{
    unsigned files = 0;
    int i;
    for (i = 0; i < SLOTS; i++) {
        uint8_t save[SAVE_BYTES];
        char path[MAX_PATH];
        FILE *f;
        size_t got;
        g_diff[i] = -1;
        g_cheats[i] = 0;
        slot_path(path, sizeof path, g_page, i);
        if (slot_used(g_page, i))
            files |= 1u << i;
        if (((const uint8_t *)GUEST(G_SLOT_HEADER(i)))[0x109] || fopen_s(&f, path, "rb") != 0)
            continue;   /* (the game couldn't read it, or there is none) */
        got = fread(save, 1, sizeof save, f);
        fclose(f);
        if (got != sizeof save || save[SAVE_DIFF] > 2)
            continue;
        g_diff[i] = (int8_t)save[SAVE_DIFF];
        g_cheats[i] = save[SAVE_CHEATS] == 'C' && save[SAVE_CHEATS + 1] == 'H';
    }
    g_files = files;
}

static unsigned used_pages(void)
{
    unsigned used = 0;
    int p;
    for (p = 0; p <= AUTO; p++)
        if (page_used(p))
            used |= 1u << p;
    return used;
}

/* the next page LB (dir < 0) or RB goes to: Load Data skips the empty ones, Save Data the quick
 * saves and the autosave; the page itself when there is nowhere else */
static int neighbour(int page, int dir, int mode, unsigned used)
{
    int i, k, p;
    for (i = 0; i < TABS - 1 && ORDER[i] != page; i++)
        ;
    for (k = 1; k < TABS; k++) {
        p = ORDER[(i + dir * k + TABS) % TABS];
        if (mode == MODE_SAVE ? numbered(p) : used >> p & 1)
            return p;
    }
    return page;
}

/* back to the menu's first state: the game reads the ten headers of the new names */
static void reopen(void)
{
    g_bar = 0;   /* (what was looked up for the page, its badges above all, is looked up again) */
    GVAR(uint8_t, G_MENU + 5) = 0;
    GVAR(uint8_t, G_MENU + 6) = 0;
}

/* "Quick save" instead of "No data!" on a slot that does hold a save: one made away from the save
 * points carries no area */
static void label_slots(void)
{
    static const uint8_t no_data[13] = { 0x22, 0x3D, 0x0A, 0x32, 0x2F, 0x42, 0x2F, 0x0D, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A };
    static const uint8_t quick[13] = { 0x25, 0x43, 0x37, 0x31, 0x39, 0x0A, 0x41, 0x2F, 0x44, 0x33, 0x0A, 0x0A, 0x0A };
    static const uint8_t autosave[13] = { 0x15, 0x43, 0x42, 0x3D, 0x41, 0x2F, 0x44, 0x33, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A };
    int i;
    if (addr_game != GAME_US)   /* (the Japanese labels are in its own characters: not mapped yet) */
        return;
    for (i = 0; i < SLOTS; i++) {
        const uint8_t *hdr = (const uint8_t *)GUEST(G_SLOT_HEADER(i));
        uint32_t at = GVAR(uint32_t, G_LABEL_PTRS + 4 * i);
        if (at && hdr[0x109] == 0 && hdr[0x100] == 0 && memcmp(GUEST(at), no_data, sizeof no_data) == 0)
            memcpy(GUEST(at), g_page == AUTO ? autosave : quick, sizeof quick);
    }
}

/* LB / RB and their keys, newly pressed: -1, 1 or 0 */
static int page_pressed(void)
{
    unsigned keys = 0, pressed;
    int pad = menu_pad_buttons();
    if (!(pad & BTN_BACK)) {   /* (Back + LB / RB are the cheat menu and the quick save) */
        if (pad & BTN_LB) keys |= 1;
        if (pad & BTN_RB) keys |= 2;
    }
    if (kbm_key('Q') || kbm_key(VK_PRIOR)) keys |= 1;
    if (kbm_key('E') || kbm_key(VK_NEXT)) keys |= 2;
    pressed = keys & ~g_prev_keys;
    g_prev_keys = keys;
    return pressed & 1 ? -1 : pressed & 2 ? 1 : 0;
}

/* X or the Delete key, newly pressed */
static int delete_pressed(void)
{
    static int was;
    int pad = menu_pad_buttons();
    int down = (!(pad & BTN_BACK) && (pad & BTN_X)) || kbm_key(VK_DELETE);
    int pressed = down && !was;
    was = down;
    return pressed;
}

static void ask_delete(int line)
{
    char what[80], body[200];
    if (g_page == AUTO)
        _snprintf_s(what, sizeof what, _TRUNCATE, "The autosave");
    else if (g_page == QUICK)
        _snprintf_s(what, sizeof what, _TRUNCATE, "Quick save %d", line + 1);
    else
        _snprintf_s(what, sizeof what, _TRUNCATE, "Page %d, save %d", g_page, line + 1);
    _snprintf_s(body, sizeof body, _TRUNCATE, "%s will be deleted. This can't be undone.", what);
    if (menu_confirm("DELETE THIS SAVE?", body, "Delete"))
        g_ask = line;
}

static void delete_save(int line)
{
    char path[MAX_PATH], from[MAX_PATH];
    int i;
    slot_path(path, sizeof path, g_page, line);
    if (!DeleteFileA(path)) {
        log_printf("savepages: couldn't delete %s", path);
        return;
    }
    log_printf("savepages: deleted %s", path);
    if (g_page != QUICK)
        return;
    for (i = line + 1; i < SLOTS; i++) {
        slot_path(from, sizeof from, QUICK, i);
        slot_path(path, sizeof path, QUICK, i - 1);
        MoveFileA(from, path);   /* (fails for a slot that isn't there: nothing to move) */
    }
}

void savepages_frame(void)
{
    int open, mode, sub, state, dir, to, del;
    if (!g_on)
        return;
    if (!g_ready) {
        g_ready = 1;
        recall();
    }
    dir = page_pressed();   /* (every frame: a button held while the menu opens is not a press) */
    del = delete_pressed();
    mode = GVAR(uint8_t, G_MENU + 4);
    open = GVAR(uint16_t, G_MENU) == 1 && (mode == MODE_SAVE || mode == MODE_LOAD);
    if (!open) {
        g_bar = 0;
        if (g_ask >= 0) {
            menu_confirm_close();
            g_ask = -1;
        }
        if (g_open) {   /* the menu closed: the lists open on this page next time, if it is a numbered
                           one that holds anything; else on the one they opened on before */
            g_open = 0;
            g_looked = 0;
            g_row = -1;
            if (numbered(g_page) && page_used(g_page))
                remember(g_page);
            set_page(page_used(g_last) ? g_last : first_used());
        }
        return;
    }
    g_open = 1;
    sub = GVAR(uint8_t, G_MENU + 5);
    state = GVAR(uint8_t, G_MENU + 6);
    if (g_ask >= 0) {   /* the question is up, over the list */
        int answer = menu_confirm_result(), line = g_ask;
        if (answer < 0)
            return;
        g_ask = -1;
        if (answer) {
            delete_save(line);
            g_row = page_used(g_page) ? line : -1;
            g_looked = 0;   /* (the last one of its page: Load Data moves to a page with saves) */
            reopen();
        }
        return;
    }
    if (mode == MODE_SAVE && !numbered(g_page)) {   /* (no saving over the quick saves and autosave) */
        set_page(g_last);
        reopen();
        return;
    }
    if (mode == MODE_LOAD && sub == 1) {   /* "no data" on this page, but another one has saves */
        g_bar = 0;
        if (g_looked)
            return;
        g_looked = 1;
        to = first_used();
        if (to != g_page && page_used(to)) {
            set_page(to);
            reopen();
        }
        return;
    }
    label_slots();
    /* the list is up and waiting: the menu says so and the second box holds the list */
    if (sub != 0 || state != 1 || !(GVAR(uint32_t, G_BOX1) & 0x80000000u) ||
        GVAR(uint32_t, G_BOX1 + 0x48) != GVAR(uint32_t, GA(G_LIST_SCRIPT))) {
        g_bar = 0;
        return;
    }
    if (g_row >= 0 && (GVAR(uint32_t, G_BOX1) & 0x1000000u)) {   /* the new list's cursor is set up */
        GVAR(uint8_t, G_BOX1 + 0x71) = (uint8_t)g_row;
        g_row = -1;
    }
    if (!g_bar) {
        g_used = used_pages();
        g_full = slot_used(QUICK, SLOTS - 1);
        read_badges();
    }
    g_cursor = GVAR(uint8_t, G_BOX1 + 0x71);
    g_win_x = GVAR(int16_t, G_BOX1 + 8);
    g_win_y = GVAR(int16_t, G_BOX1 + 10);
    g_bar_page = g_page;
    g_bar_mode = mode;
    g_bar_used = g_used;
    g_bar_full = g_full;
    g_bar = 1;
    if (del && !menu_blocks_input() && (g_files >> g_cursor & 1)) {
        ask_delete(g_cursor);
        return;
    }
    if (!dir || menu_blocks_input())
        return;
    to = neighbour(g_page, dir, mode, g_used);
    if (to == g_page)
        return;
    g_row = GVAR(uint8_t, G_BOX1 + 0x71);
    set_page(to);
    reopen();
    log_printf("savepages: %s, page %d", mode == MODE_SAVE ? "Save Data" : "Load Data", to);
}

int savepages_add_quick(const void *block, size_t n)
{
    char tmp[MAX_PATH], from[MAX_PATH], to[MAX_PATH];
    FILE *f;
    int i, ok, full = slot_used(QUICK, SLOTS - 1);
    _snprintf_s(tmp, sizeof tmp, _TRUNCATE, "%s\\DASHQ.tmp", g_dir);
    if (fopen_s(&f, tmp, "wb") != 0)
        return 0;
    ok = fwrite(block, 1, n, f) == n;
    ok = fclose(f) == 0 && ok;
    if (!ok) {
        DeleteFileA(tmp);
        return 0;
    }
    slot_path(to, sizeof to, QUICK, SLOTS - 1);
    DeleteFileA(to);
    for (i = SLOTS - 2; i >= 0; i--) {
        slot_path(from, sizeof from, QUICK, i);
        slot_path(to, sizeof to, QUICK, i + 1);
        MoveFileA(from, to);   /* (fails for a slot that isn't there: nothing to move) */
    }
    slot_path(to, sizeof to, QUICK, 0);
    if (!MoveFileA(tmp, to)) {
        DeleteFileA(tmp);
        return 0;
    }
    return full ? QUICK_REPLACED : slot_used(QUICK, SLOTS - 1) ? QUICK_FILLED : QUICK_ADDED;
}

int savepages_write_auto(const void *block, size_t n)
{
    char tmp[MAX_PATH], to[MAX_PATH];
    FILE *f;
    int ok;
    _snprintf_s(tmp, sizeof tmp, _TRUNCATE, "%s\\DASHA.tmp", g_dir);
    if (fopen_s(&f, tmp, "wb") != 0)
        return 0;
    ok = fwrite(block, 1, n, f) == n;
    ok = fclose(f) == 0 && ok;
    slot_path(to, sizeof to, AUTO, 0);
    if (ok) {
#ifdef _WIN32
        ok = MoveFileExA(tmp, to, MOVEFILE_REPLACE_EXISTING);   /* (the old one stays until then) */
#else
        DeleteFileA(to);   /* (compat_posix.c has Windows' MoveFile, which doesn't replace) */
        ok = MoveFileA(tmp, to);
#endif
    }
    if (!ok)
        DeleteFileA(tmp);
    return ok;
}

/* a piece of the hint line: words, a controller button or a keyboard key */
enum { H_TEXT, H_PAD, H_KEY };
typedef struct {
    int kind;
    const char *s;
} hint;

/* draws (or with draw_it 0 only measures) the line from x, centred on cy; returns its width */
static float hint_line(float x, float cy, float u, int draw_it, const hint *h, int n)
{
    float ts = 0.6f, ch = u * 0.6f, gap = u * 0.2f, cx = x;
    float ty = cy - gfx_ui_font_line(UI_FONT_BODY, ts) / 2;
    int i;
    for (i = 0; i < n; i++) {
        if (h[i].kind == H_TEXT) {
            if (draw_it)
                ui_text(cx, ty, h[i].s, COL_TEXT, ts);
            cx += gfx_ui_font_width(UI_FONT_BODY, h[i].s, ts);
        } else if (h[i].kind == H_PAD) {
            cx += draw_it ? ui_key_cap(cx, cy, ch, h[i].s) : ui_key_cap_width(ch, h[i].s);
        } else {
            cx += draw_it ? ui_kb_cap(cx, cy, ch, h[i].s) : ui_cap_width(ch, h[i].s);
        }
        cx += gap;
    }
    return cx - x - gap;
}

/* what to say under the tabs */
static int hint_pieces(hint *h, int page, int mode, unsigned used)
{
    int n = 0;
#define SAY(k, t) (h[n].kind = (k), h[n].s = (t), n++)
    int quick = (used >> QUICK & 1) != 0, autosave = (used >> AUTO & 1) != 0;
    int left = neighbour(page, -1, mode, used);
    if (mode == MODE_LOAD && page == QUICK) {
        SAY(H_TEXT, g_bar_full ? "Quick saves are full.  A new one replaces the last on this list."
                               : "Your quick saves, newest first.");
    } else if (mode == MODE_LOAD && page == AUTO) {
        SAY(H_TEXT, "Saved for you on the way through your last door.");
    } else if (mode == MODE_LOAD && (quick || autosave) && !numbered(left)) {
        SAY(H_TEXT, "Press");
        SAY(H_PAD, "LB");
        SAY(H_TEXT, quick && autosave ? "for your quick saves and autosave."
                    : quick ? "for your quick saves." : "for your autosave.");
    } else if (mode == MODE_LOAD && (quick || autosave)) {
        SAY(H_TEXT, quick && autosave ? "Quick saves and the autosave have their own tabs."
                    : quick ? "Your quick saves are in the Quick Saves tab."
                            : "Your autosave is in the Autosave tab.");
    } else {
        SAY(H_TEXT, mode == MODE_SAVE ? "Save to any page.  Quick save while playing:"
                                      : "No quick saves yet.  To make one while playing:");
        SAY(H_PAD, "Back");
        SAY(H_TEXT, "+");
        SAY(H_PAD, "RB");
#ifndef __ANDROID__
        SAY(H_TEXT, "or");
        SAY(H_KEY, "F6");
#endif
    }
#undef SAY
    return n;
}

/* one tab: a box with cut corners (none when both colours are 0) and its label in the slanted display
 * font. The font's advance box isn't where its ink looks centred: the slant leans it to the right and
 * the capitals sit low in the line, so the label is moved back by that much (u: the UI's line). */
static void tab(float x, float y, float w, float h, float u, const char *label, float ts, uint32_t top,
                uint32_t bottom, uint32_t ink)
{
    float tx = x + (w - gfx_ui_font_width(UI_FONT_DISPLAY, label, ts)) / 2 - u * 0.082f;
    float ty = y + (h - gfx_ui_font_line(UI_FONT_DISPLAY, ts)) / 2 - u * 0.047f;
    if (top || bottom)
        ui_panel(x + u * 0.04f, y, w - u * 0.08f, h, u * 0.22f, top, bottom);
    gfx_ui_font_text(UI_FONT_DISPLAY, floorf(tx + 0.5f), floorf(ty + 0.5f), label, ui_col(ink), ui_col(ink), ts);
}

/* The difficulty badges and the cheats tags, on the list's lines just before the play time: over the
 * game's 640x480 picture in the middle of the window, where the US and Japanese lists lay their
 * lines out alike. */
static void draw_badges(int sw, int sh)
{
    static const struct { const char *name; uint32_t top, bottom, ink; } LOOK[] = {
        { "EASY", 0xFF7BC454, 0xFF4C9438, COL_NAVY },
        { "NORMAL", COL_BLUE, COL_BLUE_DARK, COL_TEXT },
        { "HARD", COL_YELLOW_LO, 0xFFE8701A, COL_NAVY },
    };
    static const char CHEATS[] = "CHEATS";
    float s = (float)sh / 480.0f, h, w, cw, ts, u, x, y;
    int i, d;
    if (s > (float)sw / 640.0f)
        s = (float)sw / 640.0f;
    u = gfx_ui_line(1.0f);
    h = floorf(17.0f * s + 0.5f);             /* a line of the list is 24 */
    ts = 0.5f * h / (u * 0.95f);              /* the lettering of the page tabs, at this height */
    w = floorf(gfx_ui_font_width(UI_FONT_DISPLAY, LOOK[1].name, ts) + h * 0.5f);
    cw = floorf(gfx_ui_font_width(UI_FONT_DISPLAY, CHEATS, ts) + h * 0.5f);
    x = floorf(((float)sw - 640.0f * s) / 2 + (2.0f * (float)g_win_x + 352.0f) * s - w);
    for (i = 0; i < SLOTS; i++) {
        d = g_diff[i];
        if (d < 0)
            continue;
        y = 2.0f * (float)g_win_y + 14.0f + 24.0f * (float)i;   /* the line's middle */
        y = floorf(((float)sh - 480.0f * s) / 2 + y * s - h / 2);
        ui_alpha = i == g_cursor ? 1.0f : 0.6f;   /* (the game dims the other lines too) */
        tab(x, y, w, h, h / 0.95f, LOOK[d].name, ts, LOOK[d].top, LOOK[d].bottom, LOOK[d].ink);
        if (g_cheats[i])
            tab(x - cw - floorf(2.0f * s), y, cw, h, h / 0.95f, CHEATS, ts, COL_TEXT, COL_DIM, COL_NAVY);
    }
    ui_alpha = 1;
}

/* small and faint in the bottom right corner, on a line that holds a save: (X) [Del] Delete */
static void draw_delete_mark(int sw, int sh)
{
    static const char WHAT[] = "Delete";
    float u = gfx_ui_line(1.0f), ch = u * 0.58f, gap = u * 0.18f, ts = 0.55f, w, x, cy;
    if (!g_hints || !(g_files >> g_cursor & 1))
        return;
    w = ui_key_cap_width(ch, "X") + gap;
#ifndef __ANDROID__
    w += ui_cap_width(ch, "Del") + gap;
#endif
    w += gap + gfx_ui_font_width(UI_FONT_BODY, WHAT, ts);
    x = floorf((float)sw - w - u * 0.8f);
    cy = floorf((float)sh - u * 0.9f);
    ui_alpha = 0.6f;
    x += ui_key_cap(x, cy, ch, "X") + gap;
#ifndef __ANDROID__
    x += ui_kb_cap(x, cy, ch, "Del") + gap;
#endif
    ui_text(x + gap, cy - gfx_ui_font_line(UI_FONT_BODY, ts) / 2, WHAT, COL_TEXT, ts);
    ui_alpha = 1;
}

/* under the list: every page as a tab between the two buttons, and the hint line */
static void draw(void *user, int sw, int sh)
{
    static const char *const NAME[PAGES + 2] = { "QUICK SAVES", "1", "2", "3", "4", "5", "6", "7", "8", "9",
                                                 "AUTOSAVE" };
    hint h[8];
    float u, ch, ts = 0.5f, gap, pad, th, num, quick, autow, words, lb, rb, row, line, w, ph, x, y, cx, cy, cut;
    int page = g_bar_page, mode = g_bar_mode, first, i, p, n;
    unsigned used = g_bar_used;
    (void)user;
    if (!g_bar || menu_blocks_input())
        return;
    draw_badges(sw, sh);
    draw_delete_mark(sw, sh);
    u = gfx_ui_line(1.0f);
    ch = u * 0.66f;
    gap = u * 0.45f;
    pad = u * 0.5f;
    cut = u * 0.4f;
    th = floorf(u * 0.95f + 0.5f);           /* a tab's height */
    num = floorf(u * 0.95f + 0.5f);          /* a numbered tab's width */
    quick = floorf(gfx_ui_font_width(UI_FONT_DISPLAY, NAME[QUICK], ts) + u * 0.6f);
    autow = floorf(gfx_ui_font_width(UI_FONT_DISPLAY, NAME[AUTO], ts) + u * 0.6f);
    first = mode == MODE_SAVE ? FIRST_NUMBERED : 0;   /* (no saving over the others: no tabs for them) */
    words = mode == MODE_SAVE ? 0 : autow + quick + gap;
    lb = ui_key_cap_width(ch, "LB");
    rb = ui_key_cap_width(ch, "RB");
#ifndef __ANDROID__
    lb += ui_cap_width(ch, "Q") + u * 0.2f;
    rb += ui_cap_width(ch, "E") + u * 0.2f;
#endif
    row = lb + gap + words + num * PAGES + gap + rb;
    n = g_hints ? hint_pieces(h, page, mode, used) : 0;
    line = n ? hint_line(0, 0, u, 0, h, n) : 0;
    w = (row > line ? row : line) + pad * 2;
    ph = n ? u * 2.4f : th + u * 0.5f;       /* the tabs and the hint line, or the tabs alone */
    x = (sw - w) / 2;
    y = sh * 0.868f;
    ui_alpha = 1;
    ui_panel(x, y, w, ph, cut, COL_PANEL_TOP, COL_PANEL_BOT);
    ui_panel_edge(x, y, w, ph, cut, u * 0.06f, COL_EDGE);

    cx = floorf((sw - row) / 2);
    cy = floorf(y + u * 0.25f + th / 2);
    cx += ui_key_cap(cx, cy, ch, "LB");
#ifndef __ANDROID__
    cx += u * 0.2f;
    cx += ui_kb_cap(cx, cy, ch, "Q");
#endif
    cx = floorf(cx + gap);
    for (i = first; i < TABS; i++) {
        float tw;
        int here, lit;
        p = ORDER[i];
        tw = p == QUICK ? quick : p == AUTO ? autow : num;
        /* the page up: yellow; with saves: blue; empty: a dim label, no box */
        here = p == page;
        lit = (used >> p & 1) != 0;
        tab(cx, cy - floorf(th / 2), tw, th, u, NAME[p], ts,
            here ? COL_YELLOW : lit ? COL_BLUE : 0, here ? COL_YELLOW_LO : lit ? COL_BLUE_DARK : 0,
            here ? COL_NAVY : lit ? COL_TEXT : ui_with_alpha(COL_DIM, 0.5f));
        cx += tw;
        if (p == QUICK)
            cx += gap;
    }
    cx += gap;
#ifndef __ANDROID__
    cx += ui_kb_cap(cx, cy, ch, "E") + u * 0.2f;
#endif
    ui_key_cap(cx, cy, ch, "RB");

    if (n)
        hint_line((sw - line) / 2, y + ph - u * 0.62f, u, 1, h, n);
}

void savepages_load(const char *ini)
{
    g_hints = GetPrivateProfileIntA("general", "save_hints", 1, ini) != 0;
}

int savepages_hints(void)
{
    return g_hints;
}

void savepages_draw_install(void)
{
    gfx_ui_add_draw(draw, NULL);
}

void savepages_install(const char *game_dir)
{
    strcpy_s(g_dir, sizeof g_dir, game_dir);
    g_on = 1;
}
