#pragma once
#include <stddef.h>

/* Save pages (see savepages.c): LB / RB on the Load Data and Save Data lists show more pages of
 * ten saves, and the quick saves have a page of their own. */
void savepages_install(const char *game_dir);
void savepages_draw_install(void);   /* our renderer only: the page bar under the list */
void savepages_frame(void);          /* game thread, once per frame */
/* a new quick save of n bytes: it becomes the first one on the quick-save page, the older ones
 * move down, the eleventh is dropped. 0 if it couldn't be written. */
int savepages_add_quick(const void *block, size_t n);
