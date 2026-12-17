#pragma once
/* [debug] capture=1: F8 records one frame for debugging rendering (see capture.c). */
#include "gfx.h"

void capture_install(const char *game_dir, int on);
void capture_frame_end(void);   /* game thread, at each present */
void capture_upload(const gfx_tex *t, const uint32_t *rgba, int w, int h);
void capture_forget(const gfx_tex *t);
void capture_state(const gfx_state *s);
void capture_texture(const gfx_tex *t);
void capture_clear(const gfx_rect *r, int color_too, uint32_t color, int depth_too, float depth);
void capture_draw(int prim, const gfx_vertex *v, int count);
/* [debug] capture_on_hit (lockon.c asks): record `frames` consecutive frames without the key. why goes
 * to why.txt in the capture folder. 0 = not taken (capture off, busy, or the cap of 40 reached). */
void capture_set_burst(int frames);
int capture_request(const char *why);
