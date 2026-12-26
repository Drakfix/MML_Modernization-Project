#pragma once

/* In-game options menu (F1, or Back + Start). See menu.c. */
void menu_install(const char *ini, const char *game_dir);
/* the start menu, before the game: returns 1 on Play, 0 if the app closes */
int menu_start(const char *ini, const char *game_dir);
void menu_frame(void);          /* once per game frame, game thread */
int menu_blocks_input(void);    /* open (or just closed, until everything is let go) */
void menu_filter_buttons(unsigned short *buttons);   /* pad poll: keeps the Back chords from the game */
int menu_take_quicksave(void);   /* Back + RB was pressed (once per press) */
int menu_pad_buttons(void);      /* the controller's buttons now (BTN_*; 0 without SDL's controller) */
/* A question over the game, two answers, the cursor on Cancel; the game gets no input meanwhile.
 * menu_confirm returns 0 when it can't be shown; the result is -1 until answered, then 1 yes, 0 no. */
int menu_confirm(const char *title, const char *body, const char *yes);
int menu_confirm_result(void);
void menu_confirm_close(void);
const char *menu_key_label(const char *name);   /* a bound key's name as the screens show it ("LSHIFT": "Left Shift") */
