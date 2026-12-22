/* Loop points for the music (GitHub issue #57).
 *
 * The game plays a track (BGM\MUSICxx.WAV) as one looping buffer, so a track with an intro plays the
 * intro again on every round; on the PlayStation the music goes back to a loop point. The mixer
 * (shim_dsound.c) asks music_loop when a music buffer starts looping, and jumps from the end back to
 * the start given here instead of to the beginning of the file.
 *
 * The points come from
 *   - BGM\loops.ini, for tracks the player adds or changes ([loops] MUSIC07 = 12.5 90.1 7938000 100:
 *     start and end in seconds, then optionally the file's length in frames, so that another file of
 *     that name isn't looped with them, and the milliseconds to fade the end into what precedes the
 *     start; 0 0 turns a track's loop points off);
 *   - the file itself: the first loop of a "smpl" chunk, which audio editors write for loop points;
 *   - the built-in table (music_loops_table.h, written by tools/music_loops.py): the original files, the
 *     same in the US and Japanese versions, and the Unfinished Business mod's. It knows a file by its
 *     length and a fingerprint of its samples, not by its name.
 * [general] music_loops=0: whole files loop, as in the original game. */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "guest.h"
#include "log.h"
#include "music_loops.h"

typedef struct { uint32_t frames, hash, start, end, fade; } known_loop;
static const known_loop g_known[] = {
#include "music_loops_table.h"
};

#define G_FILE_TABLE   GA(0x511520u)   /* char *[]: every file the game loads, by index */
#define G_MUSIC_ENTRY  0x55D430u       /* {intro data, loop data, intro buffer, loop buffer} (music_keep.c) */
#define G_MUSIC_ID     0x55D5D0u       /* the music last started */

static int g_on;
static char g_ini[MAX_PATH];   /* <game folder>\BGM\loops.ini */

void music_loops_install(const char *ini, const char *game_dir)
{
    g_on = GetPrivateProfileIntA("general", "music_loops", 1, ini) != 0;
    snprintf(g_ini, sizeof g_ini, "%s\\BGM\\loops.ini", game_dir);
}

/* FNV-1a over 16 KB from the middle of the samples (the same in tools/music_loops.py) */
static uint32_t fingerprint(const uint8_t *mem, uint32_t size)
{
    uint32_t n = size < 16384u ? size : 16384u, at = ((size - n) / 2u) & ~3u, h = 2166136261u, i;
    for (i = 0; i < n; i++)
        h = (h ^ mem[at + i]) * 16777619u;
    return h;
}

/* "MUSIC07" for the music last started */
static void track(char *name, size_t n)
{
    uint32_t id = GVAR(uint32_t, G_MUSIC_ID), p = 0;
    const char *file = "?", *slash;
    char *dot;
    if (id & 0x80000000u)
        p = GVAR(uint32_t, G_FILE_TABLE + 4u * (id & 0xFFFFu));
    if (p >= 0x509000u)
        file = (const char *)GUEST(p);
    slash = strrchr(file, '\\');
    snprintf(name, n, "%s", slash ? slash + 1 : file);
    dot = strchr(name, '.');
    if (dot)
        *dot = 0;
}

/* loops.ini's line for the track: 1 = usable, -1 = there but not usable (or 0 0), 0 = none for this file */
static int from_ini(const char *name, uint32_t nframes, int rate, uint32_t *start, uint32_t *end, uint32_t *fade)
{
    char val[96], *p, *q;
    double s, e, frames, ms;
    GetPrivateProfileStringA("loops", name, "", val, sizeof val, g_ini);
    if (!val[0])
        return 0;
    s = strtod(val, &p);
    e = strtod(p, &q);
    frames = strtod(q, &p);
    ms = strtod(p, &q);
    if (frames > 0.0 && (uint32_t)frames != nframes)
        return 0;
    if (!(s >= 0.0 && e - s >= 0.1 && e * rate <= (double)nframes + 0.5)) {
        log_printf("bgm: no loop points for %s (loops.ini: %s)", name, val);
        return -1;
    }
    *start = (uint32_t)(s * rate + 0.5);
    *end = (uint32_t)(e * rate + 0.5);
    if (*end > nframes)
        *end = nframes;
    *fade = ms > 0.0 && ms <= 5000.0 ? (uint32_t)(ms * rate / 1000.0 + 0.5) : 0;
    return 1;
}

/* the first loop of the file's "smpl" chunk. The game keeps the whole file in memory (the entry's loop
 * data); chunks have even lengths, a pad byte after an odd one */
static int from_file(uint32_t nframes, uint32_t *start, uint32_t *end)
{
    uint32_t g = GVAR(uint32_t, G_MUSIC_ENTRY + 4), riff, at, n, v[2];
    const uint8_t *f;
    if (!g || g == 0xFFFFFFFFu)
        return 0;
    f = (const uint8_t *)GUEST(g);
    if (memcmp(f, "RIFF", 4) != 0 || memcmp(f + 8, "WAVE", 4) != 0)
        return 0;
    memcpy(&riff, f + 4, 4);
    if (riff > 0x10000000u)
        return 0;
    for (at = 12; at + 8 <= riff + 8; at += 8 + n + (n & 1)) {
        memcpy(&n, f + at + 4, 4);
        if (n > riff || at + 8 + n > riff + 8)
            return 0;
        if (memcmp(f + at, "smpl", 4) != 0)
            continue;
        if (n < 36 + 24)
            return 0;
        memcpy(v, f + at + 8 + 28, 4);          /* how many loops */
        if (!v[0])
            return 0;
        memcpy(v, f + at + 8 + 36 + 8, 8);      /* the first one: start, last frame */
        if (v[1] >= nframes || v[0] >= v[1])
            return 0;
        *start = v[0];
        *end = v[1] + 1;
        return 1;
    }
    return 0;
}

/* A file of the Unfinished Business mod: the built-in table has it with the length of the mod's tracks,
 * 3 minutes at 44100 Hz (none of the original files is that long). Reads the 16 KB of the fingerprint. */
#define MOD_FRAMES 7938000u

static int is_mod_track(const char *path)
{
    static uint8_t mid[16384];
    uint8_t h[12], c[8];
    uint32_t n = 0, at = 12, i;
    int hit = 0;
    FILE *f;
    if (fopen_s(&f, path, "rb") != 0 || !f)
        return 0;
    if (fread(h, 1, 12, f) == 12 && !memcmp(h, "RIFF", 4) && !memcmp(h + 8, "WAVE", 4))
        while (at < 0x10000u && !fseek(f, (long)at, SEEK_SET) && fread(c, 1, 8, f) == 8) {
            memcpy(&n, c + 4, 4);
            if (memcmp(c, "data", 4) != 0) {
                if (n > 0x10000u)
                    break;
                at += 8 + n + (n & 1);
                continue;
            }
            if (n == MOD_FRAMES * 4u && !fseek(f, (long)(at + 8 + (((n - sizeof mid) / 2u) & ~3u)), SEEK_SET) &&
                fread(mid, 1, sizeof mid, f) == sizeof mid) {
                uint32_t v = fingerprint(mid, sizeof mid);
                for (i = 0; i < sizeof g_known / sizeof g_known[0] && !hit; i++)
                    hit = g_known[i].frames == MOD_FRAMES && g_known[i].hash == v;
            }
            break;
        }
    fclose(f);
    return hit;
}

int music_is_unfinished(const char *dir)
{
    /* a few of its tracks: a folder where some were replaced since is still the mod's */
    static const char *const T[] = { "00", "01", "04", "09", "0E", "19", "30", "36" };
    char path[MAX_PATH];
    int i, hits = 0;
    for (i = 0; i < (int)(sizeof T / sizeof T[0]); i++) {
        snprintf(path, sizeof path, "%s\\BGM\\MUSIC%s.WAV", dir, T[i]);
        hits += is_mod_track(path);
    }
    return hits >= 3;
}

int music_loop(uint32_t buf, const uint8_t *mem, uint32_t size, uint32_t nframes, int rate,
               uint32_t *start, uint32_t *end, uint32_t *fade)
{
    char name[32];
    uint32_t i, h = 0;
    int found = 0;
    if (!g_on || !buf || buf != GVAR(uint32_t, G_MUSIC_ENTRY + 12) || rate <= 0)
        return 0;
    track(name, sizeof name);
    if (!GVAR(uint32_t, G_MUSIC_ENTRY + 8))   /* (after an intro file, the name is the intro's) */
        found = from_ini(name, nframes, rate, start, end, fade);
    if (found < 0)
        return 0;
    if (!found && from_file(nframes, start, end)) {
        *fade = 0;
        found = 3;
    }
    for (i = 0; !found && i < sizeof g_known / sizeof g_known[0]; i++) {
        if (g_known[i].frames != nframes)
            continue;
        if (!h)
            h = fingerprint(mem, size);
        if (g_known[i].hash == h) {
            *start = g_known[i].start;
            *end = g_known[i].end;
            *fade = g_known[i].fade;
            found = 2;
        }
    }
    if (!found)
        return 0;
    if (*fade > *start)   /* it fades into what precedes the start */
        *fade = *start;
    if (*fade > (*end - *start) / 2)
        *fade = (*end - *start) / 2;
    log_printf("bgm: %s loops %.3f..%.3f s, fade %.0f ms (%s)", name, (double)*start / rate, (double)*end / rate,
               *fade * 1000.0 / rate, found == 1 ? "loops.ini" : found == 3 ? "in the file" : "built in");
    return 1;
}
