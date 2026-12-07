/* Frame recorder for interpolation: see frame_rec.h. */
#include <stdlib.h>
#include <string.h>

#include "frame_rec.h"
#include "capture.h"
#include "fps_counter.h"
#include "log.h"

#include <windows.h>   /* (native/compat elsewhere) */
static double now_ms(void)
{
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (!f.QuadPart)
        QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
}
void mml_sleep_ms(double ms);   /* mml.c: high-resolution timer sleep */

static double g_waited;   /* ms the game thread waited for present slots (perf_log) */

static void wait_until(double t)
{
    double start = now_ms(), left = t - start;
    if (left > 0.6)
        mml_sleep_ms(left - 0.5);
    while (now_ms() < t)
        YieldProcessor();
    if (left > 0.0)
        g_waited += now_ms() - start;
}

double rec_take_wait_ms(void)
{
    double ms = g_waited;
    g_waited = 0.0;
    return ms;
}

enum { C_STATE, C_TEX, C_CLEAR, C_DRAW };

typedef struct {
    float x, y, z;
} interp_cam;

typedef struct {
    int kind;
    union {
        struct { int index; } state;              /* into g_states */
        gfx_tex *tex;
        struct { gfx_rect rect; int has_rect, color_too, depth_too; uint32_t color; float depth; } clear;
        struct { int prim, first, count, moves; } draw;  /* into g_verts / g_prevs */
    } u;
} cmd;

/* A game frame's recording. The lists start at these sizes and double as a frame needs them:
 * with full-detail models and ground, the longer draw distance and a wide screen a forest passed
 * 65536 commands on a phone, the in-between frames went up without the draws that didn't fit (the
 * near ground among them), and textures flickered away and back. A frame past the limits (or out
 * of memory) gets no in-between frames: one is never shown incomplete. */
#define FIRST_CMDS   (1 << 16)
#define FIRST_STATES (1 << 15)
#define FIRST_VERTS  (1 << 19)
#define LIMIT_CMDS   (1 << 20)
#define LIMIT_STATES (1 << 19)
#define LIMIT_VERTS  (1 << 21)
#define MAX_DEFER  1024
#define BIG_FRAME  16384   /* draws: frames from this size on are logged as they get bigger */

static cmd *g_cmds;
static gfx_state *g_states;
static gfx_vertex *g_verts;
static rec_prev *g_prevs;
static int g_cap_cmds, g_cap_states, g_cap_verts;
static gfx_vertex g_out[65536];
static gfx_tex *g_defer[MAX_DEFER];
static int g_ncmds, g_nstates, g_nverts, g_ndraws, g_ndefer, g_overflow;
static gfx_tex *g_last_tex;   /* the texture last recorded, if g_has_tex */
static int g_has_tex;
static int g_on;
static volatile int g_mult = 1;      /* presents per 1/60 s (2 = 120 fps) */
static volatile int g_mult_failed;   /* 120 fps couldn't be kept: 60 until it's asked for again */
static volatile int g_drain;         /* game frames still to show without in-between frames */
static int g_check_n, g_check_slow, g_check_logged, g_check_bad;
static double g_check_planned, g_check_took, g_burst0;
static volatile int g_check_paused;   /* the in-game menu is open: its frames don't count */
static int g_mid_only, g_timing;   /* debug */
static double g_last_present, g_gap_sum, g_gap_max;
static unsigned g_presents, g_late, g_cut_draws;

/* on: 0 off (30 fps), 1 60 fps, 2 120 fps */
void rec_enable(int on)
{
    g_on = on;
    g_mult = on >= 2 ? 2 : 1;
    g_mult_failed = 0;   /* (asking again measures again) */
    g_check_n = g_check_slow = g_check_logged = g_check_bad = 0;
    g_check_planned = g_check_took = 0.0;
}
void rec_debug(int mid_only, int timing) { g_mid_only = mid_only; g_timing = timing; }
int rec_enabled(void) { return g_on; }

/* the capacity, from `first` and doubling, that holds `need` items; 0 past `limit` */
static int capacity_for(int cap, int need, int first, int limit)
{
    if (need > limit)
        return 0;
    if (!cap)
        cap = first;
    while (cap < need)
        cap *= 2;
    return cap;
}

/* room for `need` commands / states / vertices; 0 = there is none */
static int room_cmds(int need)
{
    int cap;
    cmd *more;
    if (need <= g_cap_cmds)
        return 1;
    cap = capacity_for(g_cap_cmds, need, FIRST_CMDS, LIMIT_CMDS);
    more = cap ? (cmd *)realloc(g_cmds, sizeof *more * (size_t)cap) : NULL;
    if (!more)
        return 0;
    g_cmds = more;
    g_cap_cmds = cap;
    return 1;
}

static int room_states(int need)
{
    int cap;
    gfx_state *more;
    if (need <= g_cap_states)
        return 1;
    cap = capacity_for(g_cap_states, need, FIRST_STATES, LIMIT_STATES);
    more = cap ? (gfx_state *)realloc(g_states, sizeof *more * (size_t)cap) : NULL;
    if (!more)
        return 0;
    g_states = more;
    g_cap_states = cap;
    return 1;
}

static int room_verts(int need)
{
    int cap;
    gfx_vertex *v;
    rec_prev *p;
    if (need <= g_cap_verts)
        return 1;
    cap = capacity_for(g_cap_verts, need, FIRST_VERTS, LIMIT_VERTS);
    if (!cap || !(v = (gfx_vertex *)realloc(g_verts, sizeof *v * (size_t)cap)))
        return 0;
    g_verts = v;
    if (!(p = (rec_prev *)realloc(g_prevs, sizeof *p * (size_t)cap)))
        return 0;
    g_prevs = p;
    g_cap_verts = cap;
    return 1;
}

static cmd *add(int kind)
{
    if (g_overflow || !room_cmds(g_ncmds + 1)) {
        g_overflow = 1;
        return NULL;
    }
    g_cmds[g_ncmds].kind = kind;
    return &g_cmds[g_ncmds++];
}

/* The replay runs the recorded commands alone, so a state or texture that is already the last one
 * recorded needs no command of its own (the game sets both before every draw). */
void rec_state(const gfx_state *s)
{
    cmd *c;
    gfx_set_state(s);
    capture_state(s);
    if (!g_on || (g_nstates && memcmp(&g_states[g_nstates - 1], s, sizeof *s) == 0))
        return;
    if (!room_states(g_nstates + 1) || !(c = add(C_STATE))) {
        g_overflow = 1;
        return;
    }
    g_states[g_nstates] = *s;
    c->u.state.index = g_nstates++;
}

void rec_texture(gfx_tex *t)
{
    cmd *c;
    gfx_set_texture(t);
    capture_texture(t);
    if (!g_on || (g_has_tex && g_last_tex == t) || !(c = add(C_TEX)))
        return;
    c->u.tex = t;
    g_last_tex = t;
    g_has_tex = 1;
}

void rec_clear(const gfx_rect *rect, int color_too, uint32_t color, int depth_too, float depth)
{
    cmd *c;
    gfx_clear(rect, color_too, color, depth_too, depth);
    capture_clear(rect, color_too, color, depth_too, depth);
    if (!g_on || !(c = add(C_CLEAR)))
        return;
    c->u.clear.has_rect = rect != NULL;
    if (rect)
        c->u.clear.rect = *rect;
    c->u.clear.color_too = color_too;
    c->u.clear.depth_too = depth_too;
    c->u.clear.color = color;
    c->u.clear.depth = depth;
}

void rec_draw(int prim, const gfx_vertex *v, const rec_prev *prev, int count)
{
    cmd *c;
    gfx_draw(prim, v, count);
    capture_draw(prim, v, count);
    if (!g_on || count <= 0)
        return;
    if (!room_verts(g_nverts + count) || !(c = add(C_DRAW))) {
        g_overflow = 1;
        return;
    }
    g_ndraws++;
    memcpy(&g_verts[g_nverts], v, sizeof *v * (size_t)count);
    if (prev)
        memcpy(&g_prevs[g_nverts], prev, sizeof *prev * (size_t)count);
    c->u.draw.prim = prim;
    c->u.draw.first = g_nverts;
    c->u.draw.count = count;
    c->u.draw.moves = prev != NULL;
    g_nverts += count;
}

void rec_tex_destroy(gfx_tex *t)
{
    /* a texture the recording still points at has to live until the replay */
    if (g_on && g_ncmds && !g_overflow) {
        if (g_ndefer < MAX_DEFER) {
            g_defer[g_ndefer++] = t;
            return;
        }
        g_overflow = 1;   /* (then there is no replay to use it) */
    }
    gfx_tex_destroy(t);
}

/* ---- near-plane cut for in-between frames ----
 * A 3D vertex blended part of the way back can land behind the near plane
 * (polygons very close to the camera, which the game itself cut there). Its
 * triangles are cut again at that depth, in camera space, the way the game
 * does: the visible part stays exact and shared edges stay shared. */
static interp_cam g_cam[65536];          /* blended camera-space position per vertex */
static gfx_vertex g_tris[3 * 256];
static int g_ntris;

static void tri_flush(void)
{
    if (g_ntris)
        gfx_draw(GFX_TRILIST, g_tris, g_ntris);
    g_ntris = 0;
}

static void tri_add(const gfx_vertex *a, const gfx_vertex *b, const gfx_vertex *c)
{
    if (g_ntris + 3 > (int)(sizeof g_tris / sizeof g_tris[0]))
        tri_flush();
    g_tris[g_ntris++] = *a;
    g_tris[g_ntris++] = *b;
    g_tris[g_ntris++] = *c;
}

static uint32_t lerp_color(uint32_t a, uint32_t b, float s)
{
    uint32_t out = 0;
    int sh;
    for (sh = 0; sh < 32; sh += 8) {
        float ca = (float)((a >> sh) & 0xFF), cb = (float)((b >> sh) & 0xFF);
        out |= (uint32_t)(ca + (cb - ca) * s + 0.5f) << sh;
    }
    return out;
}

/* the point at fraction s from vertex i to vertex j (camera space), projected */
static gfx_vertex cut_point(const gfx_vertex *v, const rec_prev *p, int i, int j, float s)
{
    gfx_vertex o;
    const interp_cam *a = &g_cam[i], *b = &g_cam[j];
    float x = a->x + (b->x - a->x) * s, y = a->y + (b->y - a->y) * s, z = a->z + (b->z - a->z) * s;
    /* per-vertex screen origin and depth / rhw scales (the same for a whole draw in practice) */
    float oxi = v[i].x - p[i].kx * p[i].cx / p[i].cz, oxj = v[j].x - p[j].kx * p[j].cx / p[j].cz;
    float oyi = v[i].y - p[i].ky * p[i].cy / p[i].cz, oyj = v[j].y - p[j].ky * p[j].cy / p[j].cz;
    float dzi = v[i].z / p[i].cz, dzj = v[j].z / p[j].cz;
    float rwi = v[i].rhw * p[i].cz, rwj = v[j].rhw * p[j].cz;
    o = v[i];
    o.x = oxi + (oxj - oxi) * s + p[i].kx * x / z;
    o.y = oyi + (oyj - oyi) * s + p[i].ky * y / z;
    o.z = (dzi + (dzj - dzi) * s) * z;
    o.rhw = (rwi + (rwj - rwi) * s) / z;
    o.u = v[i].u + (v[j].u - v[i].u) * s;
    o.v = v[i].v + (v[j].v - v[i].v) * s;
    o.diffuse = lerp_color(v[i].diffuse, v[j].diffuse, s);
    o.specular = lerp_color(v[i].specular, v[j].specular, s);
    return o;
}

static void clip_tri(const gfx_vertex *v, const rec_prev *p, const gfx_vertex *out, int i0, int i1, int i2)
{
    int idx[3] = { i0, i1, i2 }, k, n = 0;
    gfx_vertex poly[4];
    float near_z = p[i0].near_z;
    if (p[i0].valid != REC_PERSP || p[i1].valid != REC_PERSP || p[i2].valid != REC_PERSP) {
        /* can't cut what has no 3D position: draw this one as the game drew it */
        if ((p[i0].valid == REC_PERSP && g_cam[i0].z < near_z) || (p[i1].valid == REC_PERSP && g_cam[i1].z < near_z) ||
            (p[i2].valid == REC_PERSP && g_cam[i2].z < near_z))
            tri_add(&v[i0], &v[i1], &v[i2]);
        else
            tri_add(&out[i0], &out[i1], &out[i2]);
        return;
    }
    for (k = 0; k < 3; k++) {
        int a = idx[k], b = idx[(k + 1) % 3];
        int in_a = g_cam[a].z >= near_z, in_b = g_cam[b].z >= near_z;
        if (in_a)
            poly[n++] = out[a];
        if (in_a != in_b)
            poly[n++] = cut_point(v, p, a, b, (g_cam[a].z - near_z) / (g_cam[a].z - g_cam[b].z));
    }
    if (n >= 3)
        tri_add(&poly[0], &poly[1], &poly[2]);
    if (n == 4)
        tri_add(&poly[0], &poly[2], &poly[3]);
}

static void draw_cut(int prim, const gfx_vertex *v, const rec_prev *p, const gfx_vertex *out, int n)
{
    int i;
    g_ntris = 0;
    if (prim == GFX_TRILIST) {
        for (i = 0; i + 2 < n; i += 3)
            clip_tri(v, p, out, i, i + 1, i + 2);
    } else if (prim == GFX_TRISTRIP) {
        for (i = 0; i + 2 < n; i++)
            clip_tri(v, p, out, i, i + 1, i + 2);
    } else if (prim == GFX_TRIFAN) {
        for (i = 1; i + 1 < n; i++)
            clip_tri(v, p, out, 0, i, i + 1);
    }
    tri_flush();
}

/* replay the recording with vertices at fraction t of the way from where they
 * were one tick ago (t = 0) to where they are now (t = 1) */
static void replay(float t)
{
    int i, k;
    for (i = 0; i < g_ncmds; i++) {
        const cmd *c = &g_cmds[i];
        switch (c->kind) {
        case C_STATE:
            gfx_set_state(&g_states[c->u.state.index]);
            break;
        case C_TEX:
            gfx_set_texture(c->u.tex);
            break;
        case C_CLEAR:
            gfx_clear(c->u.clear.has_rect ? &c->u.clear.rect : NULL, c->u.clear.color_too, c->u.clear.color,
                      c->u.clear.depth_too, c->u.clear.depth);
            break;
        case C_DRAW: {
            const gfx_vertex *v = &g_verts[c->u.draw.first];
            const rec_prev *p = &g_prevs[c->u.draw.first];
            int n = c->u.draw.count, cut = 0;
            float u = 1.0f - t;
            if (!c->u.draw.moves || n > (int)(sizeof g_out / sizeof g_out[0])) {
                gfx_draw(c->u.draw.prim, v, n);
                break;
            }
            for (k = 0; k < n; k++) {
                g_out[k] = v[k];
                if (p[k].valid == REC_PERSP) {
                    float x = p[k].px * u + p[k].cx * t, y = p[k].py * u + p[k].cy * t;
                    float z = p[k].pz * u + p[k].cz * t;
                    g_cam[k].x = x;
                    g_cam[k].y = y;
                    g_cam[k].z = z;
                    if (z < p[k].near_z) {
                        cut = 1;
                        continue;
                    }
                    g_out[k].x = v[k].x + p[k].kx * (x / z - p[k].cx / p[k].cz);
                    g_out[k].y = v[k].y + p[k].ky * (y / z - p[k].cy / p[k].cz);
                    g_out[k].z = v[k].z * (z / p[k].cz);
                    g_out[k].rhw = v[k].rhw * p[k].cz / z;
                } else if (p[k].valid == REC_SCREEN) {
                    g_out[k].x = p[k].x + (v[k].x - p[k].x) * t;
                    g_out[k].y = p[k].y + (v[k].y - p[k].y) * t;
                    g_out[k].z = p[k].z + (v[k].z - p[k].z) * t;
                    if (g_out[k].z > 0.0f)
                        g_out[k].rhw = v[k].rhw * v[k].z / g_out[k].z;   /* rhw = 0.1 / z */
                }
            }
            if (cut) {
                draw_cut(c->u.draw.prim, v, p, g_out, n);
                g_cut_draws++;
            } else {
                gfx_draw(c->u.draw.prim, g_out, n);
            }
            break;
        }
        }
    }
}

/* debug: how evenly frames reach the screen */
static void note_present(void)
{
    double t;
    fps_counter_present();
    if (!g_timing)
        return;
    t = now_ms();
    if (g_last_present > 0.0) {
        double gap = t - g_last_present;
        g_gap_sum += gap;
        if (gap > g_gap_max)
            g_gap_max = gap;
        if (gap > 20.0)
            g_late++;
        if (++g_presents == 300) {
            log_printf("interp timing: %u presents, average gap %.2f ms, longest %.2f ms, %u over 20 ms, "
                       "%u draws cut at the near plane", g_presents, g_gap_sum / g_presents, g_gap_max, g_late, g_cut_draws);
            g_presents = g_late = g_cut_draws = 0;
            g_gap_sum = g_gap_max = 0.0;
        }
    }
    g_last_present = t;
}

static void reset(void)
{
    int i;
    g_ncmds = g_nstates = g_nverts = g_ndraws = 0;
    g_has_tex = g_overflow = 0;
    for (i = 0; i < g_ndefer; i++)
        gfx_tex_destroy(g_defer[i]);
    g_ndefer = 0;
}

/* When this frame's in-between frame goes up. Presenting it as soon as the game's frame was
 * drawn put every change in how long the game took for the step on screen: one 9 ms step after
 * a 6 ms one and the gap between two presents grew by 3 ms (the frame counter read 55). The
 * presents follow a steady grid instead, one game step (two ticks) apart, a little after the
 * slower steps finish: a step ready early waits for its slot (time the game thread would spend
 * waiting for its next deadline anyway); a late one goes up at once and moves the grid later;
 * plenty of slack moves it earlier again, a little per step, to keep the latency down. */
static double present_slot(double period)
{
    static double grid;
    double now = now_ms(), slot = grid + period;
    if (grid <= 0.0 || now > slot + period || now < slot - period)
        slot = now;                     /* first frame, or a gap (a skipped draw, loading): start over */
    else if (now > slot)
        slot = now;                     /* late: up at once, and the grid follows */
    else if (slot - now > 4.0)
        slot -= 0.1;                    /* lots of slack: creep earlier */
    grid = slot;
    return slot;
}

/* 120 fps: three in-between frames per game frame instead of one, presented 1/120 s apart. It
 * needs a screen that refreshes at 120 Hz (else every present waits for the next 60 Hz refresh)
 * and the time to draw them; when a frame's in-between presents keep taking much longer than
 * planned, 120 fps can't be kept here and it's back to 60 until it's asked for again. */
#define CHECK_SKIP   30     /* frames left out while the screen switches its refresh rate */
#define CHECK_FRAMES 60     /* frames measured (about 2 s) */
#define CHECK_RATIO  1.4    /* in-between presents this much slower than planned: can't keep up */
#define CHECK_WINDOWS 2     /* windows in a row with most frames slow before going back to 60 */

int rec_rate_hz(void)
{
    return g_on && g_mult == 2 && !g_mult_failed ? 120 : 60;
}

void rec_check_pause(int paused)
{
    g_check_paused = paused;
}

/* one game frame's in-between presents: did they keep to their 1/120 s slots? (presenting thread)
 * A frame is slow when they took CHECK_RATIO times the plan; 120 fps can't be kept when most frames
 * of a window are (a screen at 60 Hz: all of them), not when a few are (a room loading, the textures
 * of a new area going up): the average let one long hitch decide. The in-game menu's frames don't
 * count (its overlay is drawn for every present: a heavy menu says nothing about the game). */
static void check_rate(int s, int sub, double tick, int paused)
{
    double t = now_ms(), took;
    if (s == 1) {
        g_burst0 = paused ? 0.0 : t;
        return;
    }
    if (s != sub - 1 || g_mult_failed || g_burst0 <= 0.0)
        return;
    if (++g_check_n <= CHECK_SKIP)
        return;
    took = t - g_burst0;
    g_check_planned += tick * (sub - 2);
    g_check_took += took;
    if (took > CHECK_RATIO * tick * (sub - 2))
        g_check_slow++;
    if (g_check_n < CHECK_SKIP + CHECK_FRAMES)
        return;
    /* one slow window can be a new area's first second (its textures going up); a screen that
       can't do 120 or a GPU that can't keep up is slow window after window (seen on the Poco:
       a fallback right after a load, 32 of 60 frames slow) */
    if (g_check_slow * 2 > CHECK_FRAMES && ++g_check_bad < CHECK_WINDOWS) {
        log_printf("interp: 120 fps slow for a moment (in-between frames %.1f ms apart, planned %.1f; %d of %d "
                   "frames slow): checking again", g_check_took / g_check_planned * tick, tick, g_check_slow, CHECK_FRAMES);
    } else if (g_check_slow * 2 > CHECK_FRAMES) {
        g_mult_failed = 1;
        /* the presents that didn't keep up are still queued for the screen, and at 60 they never
           drain (as many go in as come out): every present waits for a refresh then, and
           gaps over 20 ms went from 1-2 to 8-45 per 300. A few frames with one present each
           empty the queue. */
        g_drain = 3;
        log_printf("interp: 120 fps can't be kept here (in-between frames %.1f ms apart, planned %.1f; %d of %d "
                   "frames slow): back to 60 fps", g_check_took / g_check_planned * tick, tick, g_check_slow, CHECK_FRAMES);
    } else {
        g_check_bad = 0;
        if (!g_check_logged) {
            g_check_logged = 1;
            log_printf("interp: 120 fps holds (in-between frames %.1f ms apart, planned %.1f; %d of %d frames slow)",
                       g_check_took / g_check_planned * tick, tick, g_check_slow, CHECK_FRAMES);
        }
    }
    g_check_n = CHECK_SKIP;   /* (it keeps checking: a phone that gets hot may fall behind later) */
    g_check_slow = 0;
    g_check_planned = g_check_took = 0.0;
}

/* The present steps run where the presents happen: on the render thread when there is one
 * (gfx_run), so the slot follows when the frame is actually drawn, not when the game thread
 * finished queuing it. arg: paused << 24 | mult << 16 | sub << 8 | s for an in-between frame
 * (sub = presents this game frame covers, mult = presents per 1/60 s, paused = the menu is open). */
static double g_t0;   /* this frame's first slot (the presenting thread's) */

static void present_mid(double arg)
{
    int a = (int)arg, paused = a >> 24 & 1, mult = a >> 16 & 255, sub = a >> 8 & 255, s = a & 255;
    double tick = 1000.0 / (60.0 * mult);
    if (s == 1)
        g_t0 = present_slot(tick * sub);
    wait_until(g_t0 + tick * (s - 1));
    gfx_present_target(1);
    note_present();
    if (mult == 2)
        check_rate(s, sub, tick, paused);
}

static void present_game(double arg)
{
    int a = (int)arg, mult = a >> 16 & 255, sub = a & 255;
    /* the game's frame goes up one present later from the timer thread, so the presenting
       thread can get on with the next frame meanwhile */
    gfx_compose_target(0);
    gfx_flip_at(g_t0 + 1000.0 / (60.0 * mult) * (sub - 1), note_present);
}

static void counted(double arg)
{
    (void)arg;
    fps_counter_present();
}

/* how big the frames being recorded get, in the log: each time a big one is a quarter bigger than
 * the last one noted, and the first that can't be recorded whole */
static void note_size(void)
{
    static int noted, overflow_logged;
    if (g_ndraws >= BIG_FRAME && g_ndraws > noted + noted / 4) {
        noted = g_ndraws;
        log_printf("interp: a frame of %d draws recorded (%d commands, %d states, %d vertices)", g_ndraws, g_ncmds,
                   g_nstates, g_nverts);
    }
    if (g_overflow && !overflow_logged) {
        overflow_logged = 1;
        log_printf("interp: a frame too big to record (%d commands, %d states, %d vertices): shown without "
                   "in-between frames", g_ncmds, g_nstates, g_nverts);
    }
}

void rec_present(int steps)
{
    int s, mult, sub;

    if (g_on)
        note_size();
    if (!g_on || !g_ncmds || steps < 2 || g_drain > 0 || g_overflow) {
        if (g_drain > 0 && g_on && g_ncmds && steps >= 2)
            g_drain--;
        gfx_present();
        gfx_run(counted, 0.0);
        reset();
        return;
    }
    mult = rec_rate_hz() / 60;
    sub = steps * mult;
    if (sub > 255)
        sub = 255;
    gfx_finish_depth(0);   /* the game's frame is complete: its depth is final before the replay */
    for (s = 1; s < sub; s++) {
        gfx_use_target(1);
        replay((float)s / (float)sub);
        gfx_run(present_mid, (double)(g_check_paused << 24 | mult << 16 | sub << 8 | s));
    }
    gfx_use_target(0);
    if (!g_mid_only)
        gfx_run(present_game, (double)(mult << 16 | sub));
    gfx_end_frame();
    reset();
}
