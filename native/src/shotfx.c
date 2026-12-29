/* How Mega Man's buster shots are shown ([video] shot_fx, on by default). Display only: where a
 * shot is, how big it hits and how far it goes stay the game's own.
 *
 * A shot (pool 0x6DC7FC, type 0x81) and the puff it leaves when it stops (pool 0x572D5C, type
 * 0x82) are sprites drawn by FUN_004EBC9C from a 20-byte description: clut, colour, position
 * (s16 x y z), texture corner, size, angle. It builds a screen quad whose depth is a fixed 0.1,
 * drawn without a depth test, so a shot going away from the camera covered Mega Man. Three things
 * are changed:
 *   - Depth: the quad is tested against the scene at the sprite's own distance (ddshim.c asks
 *     shotfx_find for the packet).
 *   - Muzzle: the game starts a shot at the arm's last joint, inside the cannon. It is shown
 *     leaving the cannon's tip and meets the shot's real path a few updates later.
 *   - Size: it leaves small and grows to its full size, which the Attack stat sets.
 * At 60 and 120 fps ddshim.c also gives each quad its place a tick ago (shot_prevs).
 * The drawer is handed an adjusted copy of the description; the game's own is not touched.
 * MML_SHOT_LOG=1 logs each shot drawn.
 *
 * The same drawer makes every other flat effect of the world (smoke, enemy projectiles, fireballs,
 * sparks), from four pools of objects. With no depth of their own the in-between frames could not
 * place them, so they stood still there while the world moved behind them (issue #64): the drawer's
 * end tells interp.c where each one is (report_sprite), whatever shot_fx says. */
#include <math.h>
#include <stdint.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <stdlib.h>
#endif

#include "game.h"
#include "guest.h"
#include "hook.h"
#include "interp.h"
#include "log.h"
#include "mml.h"
#include "shotfx.h"

#define G_SITE_SPRITE     GA(0x4EBCA9u)   /* FUN_004EBC9C's start: EAX = the sprite description */
#define G_SITE_SPRITE_END GA(0x4EBFE0u)   /* its packet is built: EDX = packet, [esp+0x68] = depth */
#define G_SHOT_POOL       0x6DC7FCu       /* 16 objects of 0x11C */
#define SHOT_N            SHOTFX_SLOTS
#define SHOT_STRIDE       0x11Cu
#define SHOT_SPRITE       0x88u
#define G_PUFF_POOL       0x572D5Cu       /* 64 objects of 0x58 */
#define PUFF_N            64
#define PUFF_STRIDE       0x58u
#define PUFF_SPRITE       0x14u
#define SPRITE_BYTES      0x14u
#define G_CAM_ROT         0x564CB4u       /* the drawer's world -> camera transform: float[9]... */
#define G_CAM_TRANS       0x56F174u       /* ...and s32[3] */
#define G_GTE_H           0x77EBDCu
#define G_GTE_OFX         0x77EBCCu
#define G_GTE_OFY         0x77EBD0u
#define PL_JOINTS         0x4A8u          /* s16 x y z (+pad) per joint, world */
#define JOINT_FOREARM     6               /* the buster arm: elbow... */
#define JOINT_MUZZLE      7               /* ...and the joint the game starts shots at */
#define TIP_PAST_JOINT    26.0f           /* the cannon reaches about 23 past it */
#define DEPTH_LEAD_SHOT   8.0f            /* tested this much nearer than its centre */
#define TAGS              32

typedef struct {
    uint32_t pkt;
    uint32_t xy[4];
    shotfx_quad q;
} tag;

static int g_on = 1, g_log;
static uint32_t g_copy;                     /* the adjusted description, in game memory */
static float g_cur_lead = -1.0f;            /* the sprite being built is ours: its depth lead */
static int g_cur_shot, g_cur_timer;         /* ... and which it is (shotfx_quad) */
static tag g_tags[TAGS];
static unsigned g_tag_next;
static struct {
    uint8_t live, timer;
    float off[3];                           /* from the real path to the cannon's tip, at the start */
} g_shot[SHOT_N];

static int slot_of(uint32_t sprite, uint32_t pool, uint32_t stride, uint32_t member, int count)
{
    uint32_t first = pool + member;
    if (sprite < first || sprite >= first + stride * (uint32_t)count || (sprite - first) % stride)
        return -1;
    return (int)((sprite - first) / stride);
}

/* the cannon's tip now (world) */
static void muzzle(float out[3])
{
    uint32_t a = G_PLAYER + PL_JOINTS + 8 * JOINT_FOREARM, b = G_PLAYER + PL_JOINTS + 8 * JOINT_MUZZLE;
    float d[3], len;
    int i;
    for (i = 0; i < 3; i++) {
        out[i] = GVAR(int16_t, b + 2 * i);
        d[i] = out[i] - GVAR(int16_t, a + 2 * i);
    }
    len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (len < 1.0f)
        return;
    for (i = 0; i < 3; i++)
        out[i] += d[i] * (TIP_PAST_JOINT / len);
}

/* A shot's description in the copy: moved toward the cannon and shrunk while it is new */
static void young_shot(int slot, uint32_t obj)
{
    static const float grow[] = { 0.35f, 0.5f, 0.75f };
    static const float pull[] = { 1.0f, 0.75f, 0.4f, 0.15f };
    uint8_t timer = GVAR(uint8_t, obj + 0xB);
    float w, size;
    int i;
    /* The next shot in a slot can be first seen at the timer the last one ended on (0 against a
     * wall), so every draw at 0 measures again. */
    if (!g_shot[slot].live || timer == 0 || timer < g_shot[slot].timer) {
        /* a new shot: from where it started (its path less the updates it has had) to the tip */
        float tip[3];
        muzzle(tip);
        for (i = 0; i < 3; i++) {
            float start = GVAR(int16_t, g_copy + 8 + 2 * i) - timer * (GVAR(int16_t, obj + 0x44 + 2 * i) / 256.0f);
            g_shot[slot].off[i] = tip[i] - start;
        }
        g_shot[slot].live = 1;
    }
    g_shot[slot].timer = timer;
    w = timer < 4 ? pull[timer] : 0.0f;
    for (i = 0; i < 3; i++) {
        float p = GVAR(int16_t, g_copy + 8 + 2 * i) + w * g_shot[slot].off[i];
        GVAR(int16_t, g_copy + 8 + 2 * i) = (int16_t)lroundf(p);
    }
    if (timer < 3) {
        size = GVAR(uint16_t, g_copy + 0x10) * grow[timer];
        GVAR(uint16_t, g_copy + 0x10) = (uint16_t)lroundf(size);
    }
    if (g_log)
        log_printf("shot fx: slot %d timer %u at %d %d %d size %u (tip offset %.0f %.0f %.0f)", slot, timer,
                   GVAR(int16_t, g_copy + 8), GVAR(int16_t, g_copy + 10), GVAR(int16_t, g_copy + 12),
                   GVAR(uint16_t, g_copy + 0x10), g_shot[slot].off[0], g_shot[slot].off[1], g_shot[slot].off[2]);
}

/* the pools of objects drawn as sprites, and where the description is in an object */
static const struct { uint32_t pool, stride, member; int count; } k_pools[] = {
    { G_SHOT_POOL, SHOT_STRIDE, SHOT_SPRITE, SHOT_N },
    { 0x57098Cu, 0x11Cu, 0x88u, 32 },
    { G_PUFF_POOL, PUFF_STRIDE, PUFF_SPRITE, PUFF_N },
    { 0x56FCB4u, 0x60u, 0x14u, 32 },
};
static uint32_t g_sprite, g_sprite_kind;    /* the sprite being built: its description, its object's type */
static int g_sprite_misses;

/* A sprite's quad is built: tell interp.c where it is in the world. S0..S2 on the drawer's stack
 * are two corners and the centre before rounding, the other two corners are opposite those. */
static void report_sprite(uint32_t esp, uint32_t pkt)
{
    const float *m = (const float *)GUEST(G_CAM_ROT);
    const int32_t *t = (const int32_t *)GUEST(G_CAM_TRANS);
    float w[3], cam[3], sx[4], sy[4], ox[4], oy[4], fx[4], fy[4], mx, my, hx = mml_h_x(), hy = GVAR(float, G_GTE_H);
    int i;
    for (i = 0; i < 3; i++)
        w[i] = GVAR(int16_t, g_sprite + 8 + 2 * i);
    for (i = 0; i < 3; i++)
        cam[i] = m[i * 3] * w[0] + m[i * 3 + 1] * w[1] + m[i * 3 + 2] * w[2] + (float)t[i];
    if (cam[2] < 1.0f || hx < 1.0f || hy < 1.0f)
        return;
    mx = GVAR(float, esp + 0x58);
    my = GVAR(float, esp + 0x5C);
    for (i = 0; i < 2; i++) {
        sx[i] = GVAR(float, esp + 0x48 + 8 * i);
        sy[i] = GVAR(float, esp + 0x4C + 8 * i);
        sx[3 - i] = 2.0f * mx - sx[i];
        sy[3 - i] = 2.0f * my - sy[i];
    }
    /* its point must project to the quad's centre, or this isn't where it is */
    if (fabsf((float)GVAR(int32_t, G_GTE_OFX) + cam[0] * hx / cam[2] - mx) > 2.0f ||
        fabsf((float)GVAR(int32_t, G_GTE_OFY) + cam[1] * hy / cam[2] - my) > 2.0f) {
        if (g_sprite_misses++ < 5)
            log_printf("sprites: %08X at %.0f %.0f %.0f is drawn at %.1f %.1f, not %.1f %.1f", g_sprite, w[0], w[1], w[2],
                       mx, my, (float)GVAR(int32_t, G_GTE_OFX) + cam[0] * hx / cam[2],
                       (float)GVAR(int32_t, G_GTE_OFY) + cam[1] * hy / cam[2]);
        return;
    }
    for (i = 0; i < 4; i++) {
        ox[i] = (sx[i] - mx) * cam[2] / hx;
        oy[i] = (sy[i] - my) * cam[2] / hy;
        fx[i] = sx[i] - (float)GVAR(int16_t, pkt + 8 + 8 * i);
        fy[i] = sy[i] - (float)GVAR(int16_t, pkt + 10 + 8 * i);
        if (fabsf(fx[i]) > 1.5f || fabsf(fy[i]) > 1.5f)
            fx[i] = fy[i] = 0.0f;    /* (past what a packet can hold) */
    }
    interp_sprite(pkt, g_sprite, g_sprite_kind, cam, ox, oy, fx, fy);
}

static void on_sprite(regs_t *r)
{
    uint32_t sprite = r->eax;
    int shot, puff, i;
    g_cur_lead = -1.0f;
    g_sprite = sprite;
    g_sprite_kind = 0;
    for (i = 0; i < (int)(sizeof k_pools / sizeof k_pools[0]); i++)
        if (slot_of(sprite, k_pools[i].pool, k_pools[i].stride, k_pools[i].member, k_pools[i].count) >= 0)
            g_sprite_kind = GVAR(uint16_t, sprite - k_pools[i].member + 1) | 0x10000u;
    if (!g_on || !g_copy)
        return;
    shot = slot_of(sprite, G_SHOT_POOL, SHOT_STRIDE, SHOT_SPRITE, SHOT_N);
    if (shot >= 0 && GVAR(uint8_t, sprite - SHOT_SPRITE + 2) == 0x81) {
        memcpy(GUEST(g_copy), GUEST(sprite), SPRITE_BYTES);
        young_shot(shot, sprite - SHOT_SPRITE);
        g_cur_lead = DEPTH_LEAD_SHOT;
        g_cur_shot = shot;
        g_cur_timer = GVAR(uint8_t, sprite - SHOT_SPRITE + 0xB);
        r->eax = g_copy;
        return;
    }
    puff = slot_of(sprite, G_PUFF_POOL, PUFF_STRIDE, PUFF_SPRITE, PUFF_N);
    if (puff >= 0 && GVAR(uint8_t, sprite - PUFF_SPRITE + 2) == 0x82) {
        /* at the point the shot struck: kept in front of the surface it struck */
        g_cur_lead = GVAR(uint16_t, sprite + 0x10) * 0.75f;
        g_cur_shot = -1;
        g_cur_timer = 0;
    }
}

static void on_sprite_end(regs_t *r)
{
    tag *t;
    int32_t z;
    int i;
    if (g_cur_lead < 0.0f) {
        report_sprite(r->esp + 4, r->edx);
        return;
    }
    z = GVAR(int32_t, r->esp + 4 + 0x68);   /* (+4: the hook's frame, as in packets.c) */
    for (i = 0; i < TAGS && g_tags[i].pkt != r->edx; i++)
        ;
    t = &g_tags[i < TAGS ? i : (int)(g_tag_next++ % TAGS)];
    t->pkt = r->edx;
    for (i = 0; i < 4; i++)
        t->xy[i] = GVAR(uint32_t, r->edx + 8 + 8 * i);
    t->q.z = (float)z - g_cur_lead;
    if (t->q.z < 1.0f)
        t->q.z = 1.0f;
    t->q.shot = g_cur_shot;
    t->q.timer = g_cur_timer;
    g_cur_lead = -1.0f;
}

int shotfx_find(const void *packet, shotfx_quad *q)
{
    uint32_t pkt;
    int i, k;
    if (!g_on || !packet)
        return 0;
    pkt = GADDR(packet);
    for (i = 0; i < TAGS; i++) {
        if (g_tags[i].pkt != pkt)
            continue;
        /* the address is reused every frame: only the packet that was tagged */
        for (k = 0; k < 4; k++)
            if (g_tags[i].xy[k] != GVAR(uint32_t, pkt + 8 + 8 * k))
                return 0;
        *q = g_tags[i].q;
        return 1;
    }
    return 0;
}

int shotfx_install(int on)
{
    static const uint8_t start[] = { 0x89, 0xC3, 0x89, 0x54, 0x24, 0x70 };      /* mov ebx,eax; mov [esp+0x70],edx */
    static const uint8_t end[] = { 0xC7, 0x42, 0x34, 0xCD, 0xCC, 0xCC, 0x3D };  /* mov dword [edx+0x34], 0.1f */
#ifdef _WIN32
    char v[8] = "";
    GetEnvironmentVariableA("MML_SHOT_LOG", v, sizeof v);
    g_log = v[0] == '1';
#else
    g_log = getenv("MML_SHOT_LOG") && getenv("MML_SHOT_LOG")[0] == '1';
#endif
    g_on = on != 0;
    g_copy = guest_alloc(SPRITE_BYTES);
    if (!g_copy || !hook_mid(G_SITE_SPRITE, sizeof start, start, on_sprite) ||
        !hook_mid(G_SITE_SPRITE_END, sizeof end, end, on_sprite_end)) {
        g_on = 0;
        log_printf("shot fx: hook failed");
        return 0;
    }
    log_printf("shot fx: %s", g_on ? "on (depth, muzzle, growing shots)" : "off");
    return 1;
}
