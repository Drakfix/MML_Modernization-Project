#pragma once
#include <stddef.h>

/* Save pages (see savepages.c): LB / RB on the Load Data and Save Data lists show more pages of
 * ten saves, and the quick saves have a page of their own. */
void savepages_install(const char *game_dir);
/* [general] save_hints (on by default): the line under the tabs and the full quick saves' warning */
void savepages_load(const char *ini);   /* the setting, read again (the menus) */
int savepages_hints(void);
void savepages_draw_install(void);   /* our renderer only: the page bar under the list */
void savepages_frame(void);          /* game thread, once per frame */
/* a new quick save of n bytes: it becomes the first one on the quick-save page, the older ones
 * move down, the eleventh is dropped. 0 if it couldn't be written. */
/* 0: it couldn't be written; else what became of the ten slots */
enum { QUICK_FAILED, QUICK_ADDED, QUICK_FILLED /* that was the last free one */, QUICK_REPLACED /* the oldest went */ };
int savepages_add_quick(const void *block, size_t n);
/* the autosave's one slot, written over (autosave.c); 0: it couldn't be written */
int savepages_write_auto(const void *block, size_t n);
