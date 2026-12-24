#pragma once

#define SAVE_BLOCK_SIZE 0x1F00u

/* Quick save (on by default; [debug] quick_save=0 turns it off): F6 saves from normal play,
 * loadable from the quick saves' page of the game's Load Data screen (savepages.c). */
void quicksave_install(void);
void quicksave_frame(void);   /* game thread, once per frame */

/* the game's own gather and seal, as its save menu does: the save block, SAVE_BLOCK_SIZE bytes
 * (autosave.c too) */
const void *quicksave_gather(void);
