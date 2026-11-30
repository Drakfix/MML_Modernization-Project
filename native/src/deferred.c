/* The game queues some packets during its walk of the ordering table and draws them after all of
 * it: the semi-transparent ones with the PlayStation's subtractive blend, which are the drop
 * shadows (FUN_004F2F35, list 0x77EBE4, issue #19). The PlayStation drew them at their place in
 * the table. Drawn last, with only a depth test, they came out on top of two things that write no
 * depth:
 * - the layers over the world: a shadow showed on text boxes and on the HUD. Those layers are
 *   kept back while packets are queued and drawn after them.
 * - the ground: a shadow behind a raised floor or a ledge showed through it. Before each queued
 *   packet is drawn, the ground in front of it is drawn once more into the depth buffer alone
 *   (its colour is left as it is). */
#include <stdlib.h>
#include <string.h>

#include "deferred.h"

/* The ground's depth is written this much farther than it is, so that a shadow lying on a floor
   (or on a slope, which its flat quad dips into) stays on it: 1/32 of the distance and 64 units
   (z is the camera's depth / 16384). */
#define SLACK_SCALE (1.0f + 1.0f / 32.0f)
#define SLACK_Z     (64.0f / 16384.0f)

enum { D3D_ZERO = 1, D3D_ONE = 2, D3D_LESSEQUAL = 4 };

typedef struct {
    gfx_state s;
    gfx_tex *tex;
    int prim, n;
    size_t first;       /* in the list's vertices (and previous positions) */
    int has_prev;
    int done;           /* ground: its depth is in the buffer */
    float x0, y0, x1, y1, z0;
} draw;

typedef struct {
    draw *d;
    gfx_vertex *v;
    rec_prev *p;
    size_t nd, cap_d, nv, cap_v;
} list;

static list g_ground, g_held;

static void bounds(const gfx_vertex *v, int n, draw *d, float *z1)
{
    int k;
    d->x0 = d->x1 = v[0].x;
    d->y0 = d->y1 = v[0].y;
    d->z0 = *z1 = v[0].z;
    for (k = 1; k < n; k++) {
        if (v[k].x < d->x0) d->x0 = v[k].x;
        if (v[k].x > d->x1) d->x1 = v[k].x;
        if (v[k].y < d->y0) d->y0 = v[k].y;
        if (v[k].y > d->y1) d->y1 = v[k].y;
        if (v[k].z < d->z0) d->z0 = v[k].z;
        if (v[k].z > *z1) *z1 = v[k].z;
    }
}

/* a copy of the draw at the end of the list; NULL when there is no memory for it */
static draw *keep(list *l, const gfx_state *s, gfx_tex *tex, int prim, const gfx_vertex *v, const rec_prev *prev,
                  int n)
{
    draw *d;
    float z1;
    if (n <= 0)
        return NULL;
    if (l->nd == l->cap_d) {
        size_t cap = l->cap_d ? l->cap_d * 2 : 1024;
        draw *more = (draw *)realloc(l->d, cap * sizeof *more);
        if (!more)
            return NULL;
        l->d = more;
        l->cap_d = cap;
    }
    if (l->nv + (size_t)n > l->cap_v) {
        size_t cap = l->cap_v ? l->cap_v * 2 : 8192;
        gfx_vertex *mv;
        rec_prev *mp;
        while (cap < l->nv + (size_t)n)
            cap *= 2;
        mv = (gfx_vertex *)realloc(l->v, cap * sizeof *mv);
        if (!mv)
            return NULL;
        l->v = mv;
        mp = (rec_prev *)realloc(l->p, cap * sizeof *mp);
        if (!mp)
            return NULL;
        l->p = mp;
        l->cap_v = cap;
    }
    d = &l->d[l->nd++];
    d->s = *s;
    d->tex = tex;
    d->prim = prim;
    d->n = n;
    d->first = l->nv;
    d->has_prev = prev != NULL;
    d->done = 0;
    memcpy(l->v + l->nv, v, (size_t)n * sizeof *v);
    if (prev)
        memcpy(l->p + l->nv, prev, (size_t)n * sizeof *prev);
    l->nv += (size_t)n;
    bounds(v, n, d, &z1);
    return d;
}

static void send(const list *l, const draw *d)
{
    rec_texture(d->tex);
    rec_state(&d->s);
    rec_draw(d->prim, l->v + d->first, d->has_prev ? l->p + d->first : NULL, d->n);
}

void deferred_ground(const gfx_state *s, gfx_tex *tex, int prim, const gfx_vertex *v, const rec_prev *prev, int n)
{
    keep(&g_ground, s, tex, prim, v, prev, n);
}

int deferred_hold(const gfx_state *s, gfx_tex *tex, int prim, const gfx_vertex *v, const rec_prev *prev, int n)
{
    return keep(&g_held, s, tex, prim, v, prev, n) != NULL;
}

void deferred_occlude(const gfx_vertex *v, int n)
{
    draw q;
    float far_z;
    size_t i;
    if (n <= 0 || v[0].rhw * v[0].z < 0.0999f || v[0].rhw * v[0].z > 0.1001f)
        return;   /* (world geometry has rhw = 0.1 / z: a 2D overlay keeps the game's way) */
    bounds(v, n, &q, &far_z);
    for (i = 0; i < g_ground.nd; i++) {
        draw *d = &g_ground.d[i];
        draw depth_only;
        int k;
        if (d->done || d->x1 < q.x0 || d->x0 > q.x1 || d->y1 < q.y0 || d->y0 > q.y1 ||
            d->z0 * SLACK_SCALE + SLACK_Z >= far_z)   /* (nowhere in front of it) */
            continue;
        d->done = 1;
        for (k = 0; k < d->n; k++) {
            gfx_vertex *g = &g_ground.v[d->first + k];
            g->z = g->z * SLACK_SCALE + SLACK_Z;
        }
        depth_only = *d;
        depth_only.s.blend = 1;   /* the colour stays: source * 0 + what is there * 1 */
        depth_only.s.src_blend = D3D_ZERO;
        depth_only.s.dst_blend = D3D_ONE;
        depth_only.s.z_enable = 1;
        depth_only.s.z_write = 1;
        depth_only.s.z_func = D3D_LESSEQUAL;
        depth_only.s.z_bias = 0;
        depth_only.s.scene_depth = 0;
        send(&g_ground, &depth_only);   /* (alpha test as drawn: holes write nothing) */
    }
}

void deferred_flush(void)
{
    size_t i;
    for (i = 0; i < g_held.nd; i++)
        send(&g_held, &g_held.d[i]);
    g_held.nd = g_held.nv = 0;
}

void deferred_flush_if_uses(const gfx_tex *tex)
{
    size_t i;
    if (!tex)
        return;
    for (i = 0; i < g_held.nd; i++)
        if (g_held.d[i].tex == tex) {
            deferred_flush();
            return;
        }
}

void deferred_forget(const gfx_tex *tex)
{
    size_t i;
    if (!tex)
        return;
    deferred_flush_if_uses(tex);
    for (i = 0; i < g_ground.nd; i++)
        if (g_ground.d[i].tex == tex)
            g_ground.d[i].done = 1;
}

void deferred_end(void)
{
    deferred_flush();
    g_ground.nd = g_ground.nv = 0;
}
