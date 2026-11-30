#pragma once
/* The packets the game draws after the walk (its drop shadows), put back in their place; see
 * deferred.c. Used by ddshim.c, on the game thread. */
#include "frame_rec.h"

/* one of the world's ground draws: the game's order alone puts it before what lies on it and
   after what it covers (no depth written) */
void deferred_ground(const gfx_state *s, gfx_tex *tex, int prim, const gfx_vertex *v, const rec_prev *prev, int n);
/* a draw of the layers over the world (dialogue, HUD, fades): kept back for after the queued
   packets when there are some. 1: kept, don't draw it now */
int deferred_hold(const gfx_state *s, gfx_tex *tex, int prim, const gfx_vertex *v, const rec_prev *prev, int n);
/* before a queued packet of the world is drawn: the ground in front of it takes its depth */
void deferred_occlude(const gfx_vertex *v, int n);
/* the kept layers are drawn now (before a clear, a present or a texture of theirs changing) */
void deferred_flush(void);
void deferred_flush_if_uses(const gfx_tex *tex);
/* a texture is about to be destroyed: nothing kept may use it afterwards */
void deferred_forget(const gfx_tex *tex);
/* the end of a walk or of a frame: draws what is kept, forgets the ground */
void deferred_end(void);
