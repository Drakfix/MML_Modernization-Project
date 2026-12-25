/* The animals react to kicks and shots as in the Japanese release ([general] animal_reactions=1,
 * US version; GitHub issue #62).
 *
 * The two programs differ in four places here. An object that can be hit adds a hit volume every
 * frame (FUN_004E01FC); the Japanese program makes that call for three animals where the US one
 * doesn't, and keeps making it for a fourth:
 *   - Paprika, with Tron downtown (FUN_004607DA): kicks only. Hit while in states 1 or 2 it goes to state
 *     7: knocked away, event flags 0x42 and 0x642. The US program still has that state (0x4611AF) and
 *     the lines that go with it, and only lost the way in.
 *   - the cats (FUN_00474FFB): kicks, in state 1. The US program still looks for the hit and still has
 *     the reaction (state 6).
 *   - the birds (FUN_00450DF5): in flight, states 6 and 8. Hit, one drops to the ground, blinks and is
 *     gone. Those are states 0xA-0xE of the Japanese program (0x451174); the US one ends at 8 and
 *     does nothing in a higher state, so they run here.
 *   - the dogs that attack (FUN_0047601C): +0x41D counts the hits they take; the US program drops the
 *     volume at 0, the Japanese one doesn't.
 *
 * All of it is data: this runs at our hook in target_and_hits_update (lockon.c), where this frame's
 * volumes are complete and not yet checked, and adds the missing ones. The objects are the 16 of
 * 0x4A0 bytes at 0x6DD9CC; which animal one is shows in the animation table its set-up stores at
 * +0x78, a different one for each (and used by nothing else).
 *
 * A volume is 12 bytes at 0x750DAC: s16 x y z, u16 radius / 4 | group, u32 object id << 24 | flags |
 * address of its hit record; what it does to whoever it touches is a u32 at 0x7510AC. The hit record's
 * top byte collects what touched it (0x20 a kick, 0x38 a kick or any shot).
 *
 * Ours go first in the list, not last as the Japanese program's do. A kick is a pair of volumes, and the
 * check (0x4E0405, the same in both programs) loses its place in the list after comparing a pair with
 * one that comes later: the kick is only right against the first of those, so an animal listed after
 * another character couldn't be kicked. With the animal listed before the pair nothing is lost. */
#include <windows.h>
#include <stdint.h>
#include <string.h>

#include "animals.h"
#include "guest.h"
#include "log.h"
#include "recomp.h"

#define G_POOL           0x6DD9CCu
#define POOL_SIZE        0x4A0u
#define NPOOL            16
#define G_VOLUMES        0x750DACu
#define G_VOLUME_ATTACKS 0x7510ACu
#define G_VOLUME_COUNT   0x77E94Cu
#define MAX_VOLUMES      0x40u
#define GROUP            0x8000u     /* the enemies' side: Mega Man's kicks and shots touch it */
#define V_PUSH           0x800000u   /* the record also gets the direction (+8) */

/* the animation tables (+0x78) */
#define ANIM_PAPRIKA     0x516A42u
#define ANIM_CAT         0x517780u
#define ANIM_BIRD        0x515D30u
#define ANIM_DOG         0x517A4Au

/* game functions (watcall: EAX, EDX, EBX) */
#define FN_SOUND_AT      0x4D8BC3u   /* sound id, position */
#define FN_ANIM          0x4DE96Bu   /* object, animation, 0 */
#define FN_DESPAWN       0x4DE2F6u   /* object */
#define FN_GROUND        0x42C592u   /* object: the ground's height below it (s16) */
#define FN_REPUTATION    0x47EEAEu   /* what the townspeople think of Mega Man: entry n of a table */
#define FN_BIRD_WINGS    0x451302u   /* object, shown */
#define FN_BIRD_LEGS     0x4512EEu   /* object, shown */
#define FN_BIRD_MOVE     0x45144Du   /* object, u32 *touched: 1 = it left the area and is gone */
#define FN_ANIM_STEP     0x4DEB53u   /* object: its animation, a frame on */
#define FN_ROTATION      0x4DF7CBu   /* object: its matrix from its angles */

/* the bird's own record (+0x408) is cleared before our hook sees it: one past what it uses */
#define BIRD_REC         0x480u

static int g_on;
static uint32_t g_touched;           /* guest u32 for FN_BIRD_MOVE */
static uint8_t g_bird_armed[NPOOL];  /* its record at BIRD_REC is ours */

#ifndef MML_RUNNER
#pragma warning(push)
#pragma warning(disable : 4731)   /* (ebp is saved) */
static __declspec(naked) uint32_t __cdecl x86_watcall3(uint32_t fn, uint32_t eax, uint32_t edx, uint32_t ebx)
{
    (void)fn, (void)eax, (void)edx, (void)ebx;
    __asm {
        push ebx
        push esi
        push edi
        push ebp
        mov ecx, [esp + 20]
        mov eax, [esp + 24]
        mov edx, [esp + 28]
        mov ebx, [esp + 32]
        call ecx
        pop ebp
        pop edi
        pop esi
        pop ebx
        ret
    }
}
#pragma warning(pop)
#endif

static uint32_t call_game(uint32_t fn, uint32_t eax, uint32_t edx, uint32_t ebx)
{
#ifndef MML_RUNNER
    if (!recomp_in_shim())
        return x86_watcall3(fn, eax, edx, ebx);
#endif
    {
        uint32_t regs[4];
        regs[0] = eax, regs[1] = edx, regs[2] = ebx, regs[3] = 0;
        return recomp_call_watcall(fn, regs, 0, NULL);
    }
}

/* what FUN_004E01FC does for a volume the game never aims at, but at the front of the list */
static void add_volume(uint32_t o, int x, int y, int z, unsigned radius, uint32_t rec, uint32_t attack,
                       uint32_t flags, uint32_t state)
{
    uint32_t n = GVAR(uint32_t, G_VOLUME_COUNT), v = G_VOLUMES;
    if (n >= MAX_VOLUMES)
        return;
    memmove(GUEST(G_VOLUMES + 12u), GUEST(G_VOLUMES), 12u * n);
    memmove(GUEST(G_VOLUME_ATTACKS + 4u), GUEST(G_VOLUME_ATTACKS), 4u * n);
    GVAR(int16_t, v) = (int16_t)x;
    GVAR(int16_t, v + 2) = (int16_t)y;
    GVAR(int16_t, v + 4) = (int16_t)z;
    GVAR(uint16_t, v + 6) = (uint16_t)(radius >> 2 | GROUP);
    GVAR(uint32_t, v + 8) = (uint32_t)GVAR(uint8_t, o + 1) << 24 | (rec & 0x7FFFFFu) | flags;
    GVAR(uint32_t, G_VOLUME_ATTACKS) = attack;
    GVAR(uint32_t, rec + 4) = state;
    GVAR(uint32_t, G_VOLUME_COUNT) = n + 1;
}

static void paprika(uint32_t o)
{
    uint32_t rec = o + 0x418u;
    uint8_t state = GVAR(uint8_t, o + 8);
    if ((state == 1 || state == 2) && (GVAR(uint8_t, rec + 3) & 0x20)) {
        GVAR(uint16_t, o + 0x15E) = 0x7FFF;
        GVAR(uint32_t, rec) = 0;
        GVAR(uint32_t, rec + 4) = 0;
        GVAR(uint8_t, o + 8) = 7;
        GVAR(uint8_t, o + 0xF) = 0;
        call_game(FN_SOUND_AT, 0xAF, o + 0x14, 0);
        log_printf("animals: Paprika was kicked");
    }
    add_volume(o, GVAR(int16_t, o + 0x14), GVAR(int16_t, o + 0x16) - 0x20, GVAR(int16_t, o + 0x18), 0x20, rec,
               0x4000000u, V_PUSH, 0);
}

static void cat(uint32_t o)
{
    if (GVAR(uint8_t, o + 8) == 1)   /* (+0x41C: where the US program still works the volume out) */
        add_volume(o, GVAR(int16_t, o + 0x41C), GVAR(int16_t, o + 0x41E), GVAR(int16_t, o + 0x420), 0x46,
                   o + 0x414u, 0x4800000u, V_PUSH, 0x80);
}

static void dog(uint32_t o)
{
    if (GVAR(uint8_t, o + 0x41D) == 0)
        add_volume(o, GVAR(int16_t, o + 0x190), GVAR(int16_t, o + 0x192), GVAR(int16_t, o + 0x194), 0x3C,
                   o + 0x448u, GVAR(uint32_t, o + 0x43C), 0, 0);
}

/* the bird's states 0xA-0xE, as in the Japanese program */
static void bird_shot(uint32_t o)
{
    volatile uint8_t *state = &GVAR(uint8_t, o + 8), *timer = &GVAR(uint8_t, o + 9);
    int16_t y;
    switch (*state) {
    case 0xA:
        call_game(FN_ANIM, o, 4, 0);
        call_game(FN_BIRD_WINGS, o, 1, 0);
        call_game(FN_BIRD_LEGS, o, 1, 0);
        GVAR(uint16_t, o + 0x46) = 0x40;
        ++*state;
        break;
    case 0xB:   /* falling */
        if (call_game(FN_BIRD_MOVE, o, g_touched, 0) & 0xFF)
            break;
        if (GVAR(uint32_t, g_touched) & 0x1000) {
            y = (int16_t)call_game(FN_GROUND, o, 0, 0);
            GVAR(int16_t, o + 0x16) = y;
            GVAR(uint32_t, o + 0x20) = (uint32_t)(uint16_t)y << 16;
            ++*state;
            *timer = 15;
        } else {   /* 0x451492, which the recompiled game has no function of its own for */
            int16_t tilt = (int16_t)(GVAR(int16_t, o + 0x54) + 0x20);
            GVAR(uint16_t, o + 0x46) += 4;
            GVAR(int16_t, o + 0x54) = tilt > 0x400 ? 0x400 : tilt;
            call_game(FN_ANIM_STEP, o, 0, 0);
            call_game(FN_ROTATION, o, 0, 0);
        }
        break;
    case 0xC:   /* on the ground */
        if (--*timer == 0) {
            ++*state;
            *timer = 30;
        }
        break;
    case 0xD:   /* blinking */
        if (--*timer == 0)
            ++*state;
        else if (*timer & 2)
            GVAR(uint8_t, o) &= 0xFD;
        else
            GVAR(uint8_t, o) |= 2;
        break;
    default:
        call_game(FN_REPUTATION, 0x17, 0, 0);
        call_game(FN_DESPAWN, o, 0, 0);
        break;
    }
}

static void bird(uint32_t o, int slot)
{
    uint32_t rec = o + BIRD_REC;
    uint8_t state = GVAR(uint8_t, o + 8);
    int hit = g_bird_armed[slot] && (GVAR(uint8_t, rec + 3) & 0x38);
    g_bird_armed[slot] = 0;
    if (state >= 0xA && state <= 0xE) {
        bird_shot(o);
        return;
    }
    if (state != 6 && state != 8)
        return;
    if (hit) {
        GVAR(uint8_t, o + 8) = 0xA;
        log_printf("animals: a bird was hit");
        return;
    }
    GVAR(uint32_t, rec) = 0;
    add_volume(o, GVAR(int16_t, o + 0x14), GVAR(int16_t, o + 0x16), GVAR(int16_t, o + 0x18), 0x28, rec, 0x4880000u,
               0, 0x80);
    g_bird_armed[slot] = 1;
}

void animals_frame(void)
{
    int i;
    if (!g_on)
        return;
    for (i = 0; i < NPOOL; i++) {
        uint32_t o = G_POOL + POOL_SIZE * (uint32_t)i, anim = GVAR(uint32_t, o + 0x78);
        if (!GVAR(uint8_t, o) || (anim == ANIM_BIRD && GVAR(uint8_t, o + 3) != 0)) {
            g_bird_armed[i] = 0;   /* (a free slot; the birds' other kinds are the same in both programs) */
            continue;
        }
        if (anim == ANIM_BIRD)
            bird(o, i);
        else {
            g_bird_armed[i] = 0;
            if (anim == ANIM_PAPRIKA)
                paprika(o);
            else if (anim == ANIM_CAT)
                cat(o);
            else if (anim == ANIM_DOG)
                dog(o);
        }
    }
}

void animals_install(int on)
{
    g_on = on && addr_game == GAME_US;   /* (the Japanese program does it all itself) */
    if (g_on && !g_touched)
        g_touched = guest_alloc(16);
    if (g_on && !g_touched)
        g_on = 0;
    if (g_on)
        log_printf("animals: they react as in the Japanese release");
}
