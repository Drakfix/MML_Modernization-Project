#pragma once
#include <stddef.h>

/* The cheat menu's cheats (see cheats.c); the panel that lists them is in menu.c. */

enum {
    CHR_SECTION,   /* a heading over the rows after it */
    CHR_TOGGLE,    /* off / on */
    CHR_CHOICE,    /* one of a short list (the refractor multiplier) */
    CHR_ACTION,    /* does something once when pressed */
};

typedef struct {
    int kind;
    const char *label, *help;
} cheat_row;

/* the rows, in the order the panel lists them */
int cheats_row_count(void);
const cheat_row *cheats_row(int i);
/* what a row shows on the right: "Off" / "On", "x2", "Run" ... */
void cheats_value_text(int i, char *out, size_t n);
int cheats_value(int i);   /* a toggle's 0 / 1, a choice's index */
/* change a row (dir > 0: next, < 0: previous; an action runs on dir > 0): the new value is written to mml.ini.
 * Returns a line to show the player ("Health filled up", "You need to be in the game"), or NULL. */
const char *cheats_change(int i, int dir);

/* the master switch: [cheats] enabled, the "Cheat menu" setting. With it off no cheat does anything and the
 * panel doesn't open. */
void cheats_load(const char *ini);   /* at startup: reads [cheats] and sets the cheats that need a hook */
int cheats_enabled(void);
void cheats_set_enabled(int on);     /* the setting (it writes mml.ini itself) */
int cheats_any_on(void);             /* any cheat on right now (the "CHEATS ON" marker) */

void cheats_tick(void);              /* once per game frame, in play, before the game's own checks (lockon.c) */
