/* Cheats: the switches behind the cheat menu (menu.c draws the panel, F3 or Back + LB opens it).
 *
 * Everything here is data the game already keeps, written from outside, so no cheat needs a hook of its
 * own and none touches the game's code (the recompiled game and the original exe run them the same):
 *   - One-hit kills, Infinite health (the enemies' attacks) and Max Buster: lockon.c patches the hit
 *     volumes and the buster's stats in its per-frame hook (lockon_debug_damage), as it always did for
 *     the old [debug] switches.
 *   - Everything else runs in cheats_tick, called from that same per-frame hook.
 * Nothing runs unless [cheats] enabled=1 (the "Cheat menu" setting, which shows a warning when it is turned
 * on): the individual cheats are remembered in mml.ini but dormant while the menu is off.
 *
 * Where the data is (RE-notes 7.88):
 *   player +0x6E hp, +0xB0 maximum hp (u16)
 *   0x77E7A0 the wallet: refractors (u32, at most 999999; FUN_004B6217 adds to it and spends from it)
 *   0x5F8958 + 8 * w, one record per weapon id w: u8 attack, energy, range, rapid (0..7; the energy level
 *     picks the maximum below), u16 +4, u16 +6 the energy left. Ids 0 and 1 are the buster (its own
 *     stats are the four bytes of id 1, which lockon.c's Max Buster holds), 2..13 the special weapons.
 *     The maximum energy of w at energy level L is the high word of the dword at PTR[w] + 8 * L, with
 *     PTR the table at 0x5513A0 (0x7FFF = unlimited).
 *     Each stat has at most three upgrades: the costs at 0x5507DC + (w - 1) * 0x28 + stat * 8 (four u16, the
 *     game reads the one at the current level and the stat can't go up while that is 0) end where the stat
 *     does, so Max special weapons stops there rather than at 7. Stat 4 (byte +4) is the "special" bar.
 *   0x560D04 the event flags, one bit each (0x80 >> (n & 7) of byte n >> 3). Weapon id w is owned when the
 *     flag 0x4C0 + w is set. The three item screens of the pause menu are flags too (FUN_0047E8B8 sets one
 *     the way the game does, and flag_give below repeats what it does for these ranges):
 *       0x500 + i, i < 32   Buster Parts (the equippable ones; each also has its mirror 0x580 + i and a place
 *                           in the list at 0x5F88B8, which holds i + 1 in the order they were found; i = 16
 *                           is Buster Max, stats 7 7 7 7, which the game never hands out)
 *       0x520 .. 0x53D      Special Items (a stackable one uses three flags in a row, the three levels of
 *                           the 0x53A upgrade are 0x53A, 0x53B, 0x53C); the Energy Canteen's content and
 *                           capacity are the bytes at 0x77E800 and 0x77E801
 *       0x540 .. 0x57F      Normal Items (0x557 is "EMPTY" and 0x57D..0x57F "JUNK-ITEM", never shown)
 */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "cheats.h"
#include "game.h"
#include "guest.h"
#include "lockon.h"
#include "log.h"

#define G_WALLET         0x77E7A0u   /* u32 */
#define WALLET_MAX       999999u
#define WALLET_GIFT      1000u       /* (the HUD and the shops show the wallet times ten: 10,000) */
#define G_WEAPONS        0x5F8958u   /* 8 bytes per weapon id */
#define G_WEAPON_ENERGY  GA(0x5513A0u)   /* u32 per weapon id: the game address of its energy table */
#define W_FIRST          2           /* the special weapons' ids */
#define W_LAST           13
#define G_WEAPON_COSTS   GA(0x5507DCu)   /* 5 stats x 4 u16 upgrade costs per weapon, 0x28 bytes each, slot = id - 1 */
#define F_WEAPON         0x4C0u          /* event flag of weapon id: the weapon is owned */
#define G_FLAGS          0x560D04u
#define G_ITEM_LIST      0x5F88B8u   /* 32 bytes: part index + 1, 0 = free */
#define G_CHEST_LEVEL    0x5F84D0u   /* u8: the 0x53A upgrade as worn (0 = not worn, else its level) */
#define G_CANTEEN        0x77E800u   /* u8 content, u8 capacity */
#define CANTEEN_MAX      10
#define PL_HP            0x6Eu
#define PL_HP_MAX        0xB0u
/* A pickup pays at most 200 (a shard on Easy); a rain of them in one frame stays far below this. Anything
 * the wallet gains beyond it in one frame is a reward or a loaded save, not shards, and isn't multiplied. */
#define MULT_MAX_STEP    1000u

enum { T_ONE_HIT, T_HEALTH, T_ENERGY, T_SPECIALS, T_MULT, N_STATE };
enum { A_REFRACTORS, A_BUSTER_MAX, A_WEAPONS, A_ITEMS, A_HEAL };   /* (the order of the action rows) */

static const cheat_row ROWS[] = {
    { CHR_SECTION, "Combat" },
    { CHR_TOGGLE, "One-hit kills", "Every hit of yours kills an enemy, bosses too. Mega Man's own shots only." },
    { CHR_TOGGLE, "Infinite health", "Nothing hurts Mega Man and his life gauge stays full. Enemies can still push "
      "him around." },
    { CHR_TOGGLE, "Infinite special energy", "The special weapons never run out of energy." },
    { CHR_TOGGLE, "Max special weapons", "Every special weapon at the top level each of its stats can reach "
      "(attack, energy, range, rapid, special)." },
    { CHR_SECTION, "Refractors" },
    { CHR_CHOICE, "Refractor multiplier", "Refractor shards give 2, 3 or 4 times as many refractors. Rewards and "
      "what you spend stay as they are." },
    { CHR_ACTION, "Add 10,000 refractors", "Adds 10,000 to the refractors you carry, up to the most the game can "
      "hold." },
    { CHR_SECTION, "Items" },
    { CHR_ACTION, "Get the Buster Max part", "Puts the Buster Max part in your Buster Parts: all four buster "
      "stats at the top while it is equipped. Equip it in the pause menu, like any part." },
    { CHR_ACTION, "Unlock all special weapons", "Gives you every special weapon, at the levels they have now. "
      "They show up in the pause menu's special weapon list." },
    { CHR_ACTION, "Unlock all items", "Gives you every Normal Item, Special Item and Buster Part, the "
      "upgradeable ones at their top level and the Energy Canteen at its largest. Items that belong to the story "
      "can confuse the people and places that expect you not to have them yet." },
    { CHR_ACTION, "Refill health", "Fills Mega Man's life gauge." },
};
#define N_ROWS ((int)(sizeof ROWS / sizeof ROWS[0]))

static char g_ini[MAX_PATH];
static int g_on;
static int g_val[N_STATE];   /* toggles 0 / 1; the multiplier is 1..4 */
static const char *const KEYS[N_STATE] = { "one_hit", "infinite_health", "infinite_energy", "max_specials",
                                           "refractor_multiplier" };
static char g_msg[160];

/* which state a row is: the rows that are neither a heading nor an action, in order */
static int row_state(int i)
{
    int k, s = 0;
    for (k = 0; k < i; k++)
        if (ROWS[k].kind == CHR_TOGGLE || ROWS[k].kind == CHR_CHOICE)
            s++;
    return s;
}

static int row_action(int i)
{
    int k, a = 0;
    for (k = 0; k < i; k++)
        if (ROWS[k].kind == CHR_ACTION)
            a++;
    return a;
}

int cheats_row_count(void) { return N_ROWS; }
const cheat_row *cheats_row(int i) { return &ROWS[i]; }
int cheats_enabled(void) { return g_on; }

static void apply_hooks(void)
{
    /* the two that lockon.c carries out inside the game's hit checks (its third, the buster's stats, stays off:
     * Max Buster is now a part you are handed, not something done to Mega Man) */
    lockon_debug_damage(g_on && g_val[T_ONE_HIT], g_on && g_val[T_HEALTH], 0);
}

void cheats_load(const char *ini)
{
    int i;
    strcpy_s(g_ini, sizeof g_ini, ini);
    g_on = GetPrivateProfileIntA("cheats", "enabled", 0, ini) != 0;
    for (i = 0; i < N_STATE; i++)
        g_val[i] = GetPrivateProfileIntA("cheats", KEYS[i], i == T_MULT ? 1 : 0, ini);
    if (g_val[T_MULT] < 1 || g_val[T_MULT] > 4)
        g_val[T_MULT] = 1;
    for (i = 0; i < N_STATE; i++)
        if (i != T_MULT && g_val[i])
            g_val[i] = 1;
    apply_hooks();
    if (g_on)
        log_printf("cheats: the cheat menu is on (one_hit=%d health=%d energy=%d specials=%d refractors x%d)",
                   g_val[T_ONE_HIT], g_val[T_HEALTH], g_val[T_ENERGY], g_val[T_SPECIALS],
                   g_val[T_MULT]);
}

void cheats_set_enabled(int on)
{
    g_on = on != 0;
    WritePrivateProfileStringA("cheats", "enabled", g_on ? "1" : "0", g_ini);
    apply_hooks();
    log_printf("cheats: the cheat menu is %s", g_on ? "on" : "off");
}

int cheats_any_on(void)
{
    int i;
    if (!g_on)
        return 0;
    for (i = 0; i < N_STATE; i++)
        if (g_val[i] > (i == T_MULT ? 1 : 0))
            return 1;
    return 0;
}

int cheats_value(int i)
{
    if (ROWS[i].kind == CHR_TOGGLE)
        return g_val[row_state(i)];
    if (ROWS[i].kind == CHR_CHOICE)
        return g_val[row_state(i)] - 1;
    return 0;
}

void cheats_value_text(int i, char *out, size_t n)
{
    if (ROWS[i].kind == CHR_TOGGLE)
        strcpy_s(out, n, g_val[row_state(i)] ? "On" : "Off");
    else if (ROWS[i].kind == CHR_CHOICE && g_val[row_state(i)] == 1)
        strcpy_s(out, n, "Off");
    else if (ROWS[i].kind == CHR_CHOICE)
        _snprintf_s(out, n, _TRUNCATE, "x%d", g_val[row_state(i)]);
    else
        out[0] = 0;
}

static int in_game(void)
{
    return GVAR(uint8_t, G_GAME_STATE) == 5 && GVAR(uint16_t, G_PLAYER + PL_HP_MAX) != 0;
}

static void write_state(int s)
{
    char b[16];
    _snprintf_s(b, sizeof b, _TRUNCATE, "%d", g_val[s]);
    WritePrivateProfileStringA("cheats", KEYS[s], b, g_ini);
}

static int flag_get(uint32_t f)
{
    return (GVAR(uint8_t, G_FLAGS + (f >> 3)) & (0x80u >> (f & 7))) != 0;
}

static void flag_set(uint32_t f)
{
    GVAR(uint8_t, G_FLAGS + (f >> 3)) |= (uint8_t)(0x80u >> (f & 7));
}

static void flag_clear(uint32_t f)
{
    GVAR(uint8_t, G_FLAGS + (f >> 3)) &= (uint8_t)~(0x80u >> (f & 7));
}

/* what FUN_0047E8B8 does when the game hands out item flag f (0x500 .. 0x57F); 1 = it was new to the player */
static int flag_give(uint32_t f)
{
    int k, fresh = !flag_get(f);
    flag_set(f);
    if (f < 0x520u) {   /* a Buster Part: the list, and the mirror 0x80 flags up */
        int have = 0;
        for (k = 0; k < 32; k++)
            if (GVAR(uint8_t, G_ITEM_LIST + k) == f - 0x4FFu)
                have = 1;
        flag_set(f + 0x80u);
        if (!have)
            for (k = 0; k < 32; k++)
                if (GVAR(uint8_t, G_ITEM_LIST + k) == 0) {
                    GVAR(uint8_t, G_ITEM_LIST + k) = (uint8_t)(f - 0x4FFu);
                    fresh = 1;
                    break;
                }
    } else if (f < 0x540u) {   /* a Special Item: a few of them keep other flags in step */
        if (f == 0x528u) {
            for (k = 0x582; k <= 0x587; k++)
                flag_set((uint32_t)k);
            flag_set(0x5C1u);
            flag_set(0x5C2u);
        } else if (f == 0x53Au) {
            flag_clear(0x5BAu);
            flag_set(0x5BBu);
        } else if (f == 0x53Bu) {
            flag_clear(0x5BBu);
            flag_set(0x5BCu);
        } else if (f == 0x53Cu) {
            flag_clear(0x5BCu);
        }
        if (f >= 0x53Au && f <= 0x53Cu && GVAR(uint8_t, G_CHEST_LEVEL))   /* worn: it follows the levels owned */
            GVAR(uint8_t, G_CHEST_LEVEL) = (uint8_t)(flag_get(0x53Au) + flag_get(0x53Bu) + flag_get(0x53Cu));
    } else if (f < 0x544u || f >= 0x558u) {   /* Normal Items: the first four and the last 40 keep a mirror */
        flag_set(f + 0x80u);
    }
    return fresh;
}

static const char *run_action(int a)
{
    if (!in_game())
        return "Start playing first: this works on the game you are in";
    if (a == A_HEAL) {
        GVAR(uint16_t, G_PLAYER + PL_HP) = GVAR(uint16_t, G_PLAYER + PL_HP_MAX);
        return "Life gauge full";
    }
    if (a == A_REFRACTORS) {
        uint32_t w = GVAR(uint32_t, G_WALLET) + WALLET_GIFT;
        GVAR(uint32_t, G_WALLET) = w > WALLET_MAX ? WALLET_MAX : w;
        return "10,000 refractors added";
    }
    if (a == A_WEAPONS) {
        int w;
        for (w = W_FIRST; w <= W_LAST; w++)
            flag_set(F_WEAPON + (uint32_t)w);
        return "All special weapons unlocked: see the pause menu";
    }
    if (a == A_BUSTER_MAX) {
        if (!flag_give(0x510u))
            return "You already have the Buster Max part";
        return "Buster Max added: equip it in the pause menu, Buster Parts";
    }
    if (a == A_ITEMS) {
        unsigned parts = 0, specials = 0, normals = 0;
        uint32_t f;
        for (f = 0x500u; f < 0x520u; f++)
            parts += (unsigned)flag_give(f);
        for (f = 0x520u; f <= 0x53Du; f++)
            specials += (unsigned)flag_give(f);
        for (f = 0x540u; f < 0x580u; f++)
            if (f != 0x557u && f < 0x57Du)   /* (0x557 is "EMPTY", the last three "JUNK-ITEM") */
                normals += (unsigned)flag_give(f);
        if (GVAR(uint8_t, G_CANTEEN + 1) < CANTEEN_MAX || GVAR(uint8_t, G_CANTEEN) < CANTEEN_MAX) {
            GVAR(uint8_t, G_CANTEEN + 1) = CANTEEN_MAX;
            GVAR(uint8_t, G_CANTEEN) = CANTEEN_MAX;
            specials++;
        }
        if (!(parts + specials + normals))
            return "You already have every item";
        _snprintf_s(g_msg, sizeof g_msg, _TRUNCATE, "Added %u Buster Parts, %u Special Items, %u Normal Items",
                    parts, specials, normals);
        return g_msg;
    }
    return NULL;
}

const char *cheats_change(int i, int dir)
{
    int s;
    if (ROWS[i].kind == CHR_ACTION)
        return dir > 0 ? run_action(row_action(i)) : NULL;
    if (ROWS[i].kind == CHR_SECTION)
        return NULL;
    s = row_state(i);
    if (ROWS[i].kind == CHR_TOGGLE)
        g_val[s] = !g_val[s];
    else
        g_val[s] = (g_val[s] - 1 + (dir > 0 ? 1 : 3)) % 4 + 1;
    write_state(s);
    apply_hooks();
    return NULL;
}

/* the multiplier: the wallet grew by a pickup's worth since the last frame, so pay the rest */
static void refractors(void)
{
    static uint32_t prev;
    static int have;
    uint32_t cur = GVAR(uint32_t, G_WALLET);
    if (g_val[T_MULT] > 1 && have && cur > prev && cur - prev <= MULT_MAX_STEP) {
        uint64_t more = (uint64_t)(cur - prev) * (uint32_t)(g_val[T_MULT] - 1) + cur;
        cur = more > WALLET_MAX ? WALLET_MAX : (uint32_t)more;
        GVAR(uint32_t, G_WALLET) = cur;
    }
    prev = cur;
    have = 1;
}

/* the top level of stat k of weapon w: the upgrades the cost table has a price for */
static int top_level(int w, int k)
{
    uint32_t row = G_WEAPON_COSTS + 0x28u * (uint32_t)(w - 1) + 8u * (uint32_t)k;
    int n = 0;
    while (n < 4 && GVAR(uint16_t, row + 2u * (uint32_t)n))
        n++;
    return n;
}

static void specials(void)
{
    int w, k;
    for (w = W_FIRST; w <= W_LAST; w++) {
        uint32_t rec = G_WEAPONS + 8u * (uint32_t)w;
        if (g_val[T_SPECIALS])
            for (k = 0; k < 5; k++) {
                int top = top_level(w, k);
                if (top > (int)GVAR(uint8_t, rec + (uint32_t)k))
                    GVAR(uint8_t, rec + (uint32_t)k) = (uint8_t)top;
            }
        if (g_val[T_ENERGY]) {   /* the most this weapon holds at its energy level */
            uint32_t table = GVAR(uint32_t, G_WEAPON_ENERGY + 4u * (uint32_t)w);
            uint32_t lvl = GVAR(uint8_t, rec + 1) & 7u;
            uint16_t most;
            if (table < 0x400000u || table > 0x900000u)
                continue;
            most = GVAR(uint16_t, table + 8u * lvl + 2);
            if (most)
                GVAR(uint16_t, rec + 6) = most;
        }
    }
}

void cheats_tick(void)
{
    if (!g_on || GVAR(uint8_t, G_GAME_STATE) != 5)
        return;
    if (!in_game())
        return;
    if (g_val[T_HEALTH]) {
        uint16_t hp = GVAR(uint16_t, G_PLAYER + PL_HP);
        if (hp)   /* (a dead Mega Man stays dead) */
            GVAR(uint16_t, G_PLAYER + PL_HP) = GVAR(uint16_t, G_PLAYER + PL_HP_MAX);
    }
    if (g_val[T_SPECIALS] || g_val[T_ENERGY])
        specials();
    refractors();
}
