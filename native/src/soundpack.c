/* Sound packs (GitHub issue #56): the player's own versions of the game's effects and voice lines.
 *
 * As with texture packs, a sound is known by its content: the CRC32 of its samples. [sounds] dump=1 writes
 * every sound of the game to Modernization\sounds\dump, named after where it is in the game's files and
 * ending in that CRC ("effects\ARM01R_3_00_1a2b3c4d.wav", "voices\1806E_012_1a2b3c4d.wav"). A WAV whose
 * name ends in the same 8 digits, anywhere else in Modernization\sounds, plays in its place: any length,
 * rate and usual format. The game's files stay as they are; our mixer (shim_dsound.c) plays the other
 * samples when the game starts the sound, so this needs the recompiled engine.
 *
 * The long recordings of the cutscenes (over 512 KB: 3700E, 3701E; "cutscenes\\3700E_015_1a2b3c4d.wav") are
 * streamed by the game piece by piece. Its stream goes on unheard, so the scene keeps its timing, and the
 * mixer plays the other recording from the same moment. */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "guest.h"
#include "log.h"
#include "soundpack.h"
#include "volume.h"
#include "wavfile.h"

typedef struct { uint32_t crc; char *path; int state; sound_rep r; } pack_entry;   /* state: 0 not read, 1 there, -1 no use */
static pack_entry *g_e;
static int g_n, g_cap;
static uint32_t g_table[256];

static uint32_t rd32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint32_t crc32(const uint8_t *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    if (!g_table[1]) {
        uint32_t i, k, v;
        for (i = 0; i < 256; i++) {
            for (v = i, k = 0; k < 8; k++)
                v = v & 1 ? v >> 1 ^ 0xEDB88320u : v >> 1;
            g_table[i] = v;
        }
    }
    while (n--)
        c = g_table[(c ^ *p++) & 255] ^ c >> 8;
    return ~c;
}

static void add(const char *dir, const char *name)
{
    size_t n = strlen(name);
    char hex[9], *end, path[MAX_PATH];
    uint32_t crc;
    if (n < 12 || _stricmp(name + n - 4, ".wav") != 0)
        return;
    memcpy(hex, name + n - 12, 8);
    hex[8] = 0;
    crc = (uint32_t)strtoul(hex, &end, 16);
    if (*end || strspn(hex, "0123456789abcdefABCDEF") != 8)
        return;
    if (g_n == g_cap) {
        int cap = g_cap ? g_cap * 2 : 256;
        pack_entry *q = (pack_entry *)realloc(g_e, (size_t)cap * sizeof *q);
        if (!q)
            return;
        g_e = q;
        g_cap = cap;
    }
    snprintf(path, sizeof path, "%s\\%s", dir, name);
    memset(&g_e[g_n], 0, sizeof g_e[g_n]);
    g_e[g_n].crc = crc;
    if ((g_e[g_n].path = _strdup(path)) != NULL)
        g_n++;
}

static void scan(const char *dir, int depth)   /* (the same rules as texture packs) */
{
    char p[MAX_PATH];
    WIN32_FIND_DATAA fd;
    HANDLE f;
    snprintf(p, sizeof p, "%s\\*", dir);
    f = FindFirstFileA(p, &fd);
    if (f == INVALID_HANDLE_VALUE)
        return;
    do {
        size_t n = strlen(fd.cFileName);
        if (fd.cFileName[0] == '.')
            continue;
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            add(dir, fd.cFileName);
            continue;
        }
        if ((depth == 0 && _stricmp(fd.cFileName, "dump") == 0) || fd.cFileName[0] == '_' ||
            (n > 4 && _stricmp(fd.cFileName + n - 4, ".off") == 0) || depth >= 8)
            continue;
        snprintf(p, sizeof p, "%s\\%s", dir, fd.cFileName);
        scan(p, depth + 1);
    } while (FindNextFileA(f, &fd));
    FindClose(f);
}

static int by_crc(const void *a, const void *b)
{
    uint32_t x = ((const pack_entry *)a)->crc, y = ((const pack_entry *)b)->crc;
    return x < y ? -1 : x > y;
}

static uint8_t *read_all(const char *path, size_t *n)
{
    FILE *f = NULL;
    uint8_t *d = NULL;
    long size = 0;
    if (fopen_s(&f, path, "rb") != 0 || !f)
        return NULL;
    if (fseek(f, 0, SEEK_END) == 0 && (size = ftell(f)) > 0 && fseek(f, 0, SEEK_SET) == 0 &&
        (d = (uint8_t *)malloc((size_t)size)) != NULL && fread(d, 1, (size_t)size, f) != (size_t)size) {
        free(d);
        d = NULL;
    }
    if (d)
        *n = (size_t)size;
    fclose(f);
    return d;
}

static pack_entry *find(const uint8_t *samples, uint32_t size)
{
    pack_entry key;
    if (!g_n)
        return NULL;
    key.crc = crc32(samples, size);
    return (pack_entry *)bsearch(&key, g_e, (size_t)g_n, sizeof *g_e, by_crc);
}

int soundpack_has(const uint8_t *samples, uint32_t size)
{
    pack_entry *e = find(samples, size);
    return e && e->state >= 0;
}

const sound_rep *soundpack_get(const uint8_t *samples, uint32_t size)
{
    pack_entry *e = find(samples, size);
    if (e && !e->state) {
        size_t n = 0;
        uint8_t *d = read_all(e->path, &n);
        char why[120] = "it can't be read";
        wav_pcm w;
        e->state = -1;
        if (d && wav_decode(d, n, &w, why, sizeof why)) {
            e->r.channels = w.channels;
            e->r.rate = w.rate;
            e->r.frames = w.frames;
            e->r.pcm = w.pcm;
            e->state = 1;
            log_printf("sounds: %s (%.2f s, %d Hz, %d ch)", e->path, (double)w.frames / w.rate, w.rate, w.channels);
        } else
            log_printf("sounds: %s not used: %s", e->path, why);
        free(d);
    }
    return e && e->state > 0 ? &e->r : NULL;
}

/* ---- longer voice lines ----
 * A conversation's lines follow each other by the clock: the message script says for how many frames a
 * message stays (the count at +4 of the message, which its commands FUN_004A1364, FUN_004A140B,
 * FUN_004A1499, FUN_004A1D76 ... take 1 off each frame), and the next voice line cuts the one that plays.
 * So while a line from a pack plays past the end of the original, the count stands still: the frame's 1 is
 * put back. The pause the script leaves between two lines stays as it is. */
#define G_MESSAGES   0x55B99Cu   /* the messages on screen (.bss) */
#define MESSAGE_SIZE 0xC4u
#define NMESSAGES    5

void soundpack_frame(void)
{
#ifdef MML_RUNNER
    static struct { uint32_t script; int16_t count; } last[NMESSAGES];
    static int held;
    int i, hold;
    if (!g_n)
        return;
    hold = dsound_voice_overrun();
    for (i = 0; i < NMESSAGES; i++) {
        uint32_t m = G_MESSAGES + MESSAGE_SIZE * (uint32_t)i;
        uint32_t script = GVAR(uint8_t, m + 3) & 0x80 ? GVAR(uint32_t, m + 0x6C) : 0;
        int16_t count = GVAR(int16_t, m + 4);
        if (hold && script && script == last[i].script && count == last[i].count - 1) {
            count = last[i].count;
            GVAR(int16_t, m + 4) = count;
        }
        last[i].script = script;
        last[i].count = count;
    }
    if (hold != held)
        log_printf(hold ? "sounds: the conversation waits for a longer line" : "sounds: ... and goes on");
    held = hold;
#endif
}

/* ---- the cutscenes' recordings ---- */
static struct { char path[MAX_PATH]; uint32_t from, to; } g_clip;

void soundpack_clip(const char *path, uint32_t clip, const void *table)
{
    (void)clip;
    snprintf(g_clip.path, sizeof g_clip.path, "%s", path);
    g_clip.from = rd32((const uint8_t *)table);
    g_clip.to = rd32((const uint8_t *)table + 4);
}

const sound_rep *soundpack_stream(void)
{
    uint8_t *d, *w;
    size_t n = 0;
    uint32_t size;
    pack_entry *e = NULL;
    sound_rep *r = NULL;
    FILE *f = NULL;
    if (!g_n || !g_clip.path[0] || g_clip.to <= g_clip.from || g_clip.to - g_clip.from > 0x4000000u)
        return NULL;
    size = g_clip.to - g_clip.from;
    w = (uint8_t *)malloc(size);
    if (w && fopen_s(&f, g_clip.path, "rb") == 0 && f) {
        if (fseek(f, (long)g_clip.from, SEEK_SET) == 0 && fread(w, 1, size, f) == size && size > 44 &&
            memcmp(w + 36, "data", 4) == 0 && rd32(w + 40) <= size - 44)
            e = find(w + 44, rd32(w + 40) - rd32(w + 40) % (w[32] ? w[32] : 1u));
        fclose(f);
    }
    free(w);
    if (!e)
        return NULL;
    d = read_all(e->path, &n);
    if (d) {
        char why[120] = "";
        wav_pcm p;
        if (wav_decode(d, n, &p, why, sizeof why) && (r = (sound_rep *)malloc(sizeof *r)) != NULL) {
            r->channels = p.channels;
            r->rate = p.rate;
            r->frames = p.frames;
            r->pcm = p.pcm;
        }
        free(d);
        log_printf("sounds: %s %s%s", e->path, r ? "plays for a cutscene" : "not used: ", r ? "" : why);
    }
    return r;
}

void soundpack_stream_free(const sound_rep *r)
{
    if (r) {
        free((void *)r->pcm);
        free((void *)r);
    }
}

/* ---- the dump ---- */
static uint32_t g_seen[4096];   /* the CRCs written: most banks are in several stage files */
static int g_nseen;

static int seen(uint32_t crc)
{
    int i;
    for (i = 0; i < g_nseen; i++)
        if (g_seen[i] == crc)
            return 1;
    if (g_nseen < (int)(sizeof g_seen / sizeof g_seen[0]))
        g_seen[g_nseen++] = crc;
    return 0;
}

/* one of the game's own WAVs (header of 44 bytes: format, samples) */
static int dump_wav(const char *dir, const char *stem, const uint8_t *w, size_t left)
{
    char p[MAX_PATH];
    uint32_t n, align, crc;
    FILE *f;
    int ok;
    if (left < 44 || memcmp(w, "RIFF", 4) != 0 || memcmp(w + 12, "fmt ", 4) != 0 || memcmp(w + 36, "data", 4) != 0)
        return 0;
    n = rd32(w + 40);
    align = w[32] ? w[32] : 1;
    if (n > left - 44)
        return 0;
    n -= n % align;
    crc = crc32(w + 44, n);
    if (!n || seen(crc))
        return 0;
    snprintf(p, sizeof p, "%s\\%s_%08x.wav", dir, stem, crc);
    if (fopen_s(&f, p, "wb") != 0 || !f)
        return 0;
    ok = fwrite(w, 1, 44 + (size_t)n, f) == 44 + (size_t)n;
    return fclose(f) == 0 && ok;
}

enum { EFFECTS, VOICES, CUTSCENES };

static int dump_file(const char *from, const char *name, const char *to, int what)
{
    char p[MAX_PATH], stem[80];
    size_t n = 0, len = strcspn(name, ".");
    uint8_t *d;
    uint32_t i, count, k, done = 0;
    snprintf(p, sizeof p, "%s\\%s", from, name);
    d = read_all(p, &n);
    if (!d)
        return 0;
    if (n >= 8 && rd32(d) % 4 == 0 && rd32(d) >= 8 && rd32(d) <= n) {
        count = rd32(d) / 4 - 1;
        for (i = 0; i < count; i++) {
            uint32_t a = rd32(d + 4 * i), b = rd32(d + 4 * i + 4), q;
            if (b < a || b > n)
                break;
            if (what != EFFECTS) {
                if ((b - a > 0x80000u) != (what == CUTSCENES))   /* (the longer ones the game streams) */
                    continue;
                snprintf(stem, sizeof stem, "%.*s_%03u", (int)len, name, i);
                done += (uint32_t)dump_wav(to, stem, d + a, b - a);
            } else if (b - a > 8 && d[a] == 'W' && d[a + 1] == 'B' && d[a + 2] == 0)   /* a bank: WAVs, one after another */
                for (q = a + 8, k = 0; q + 44 <= b;) {
                    if (memcmp(d + q, "RIFF", 4) != 0) {
                        q++;
                        continue;
                    }
                    snprintf(stem, sizeof stem, "%.*s_%u_%02u", (int)len, name, i, k++);
                    done += (uint32_t)dump_wav(to, stem, d + q, b - q);
                    q += rd32(d + q + 4) < b - q - 8 ? rd32(d + q + 4) + 8 : 44;
                }
        }
    }
    free(d);
    return (int)done;
}

static int dump_folder(const char *game_dir, const char *folder, const char *dump, const char *name, int what)
{
    char from[MAX_PATH], to[MAX_PATH], p[MAX_PATH];
    WIN32_FIND_DATAA fd;
    HANDLE f;
    int n = 0;
    snprintf(from, sizeof from, "%s\\%s", game_dir, folder);
    snprintf(to, sizeof to, "%s\\%s", dump, name);
    if (GetFileAttributesA(to) != INVALID_FILE_ATTRIBUTES)
        return -1;   /* (there from before) */
    CreateDirectoryA(to, NULL);
    snprintf(p, sizeof p, "%s\\*", from);
    f = FindFirstFileA(p, &fd);
    if (f == INVALID_HANDLE_VALUE)
        return 0;
    do {
        size_t len = strlen(fd.cFileName);   /* (only the game's own: no copies next to them) */
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && len > 4 &&
            _stricmp(fd.cFileName + len - 4, what == EFFECTS ? ".BIN" : ".WBK") == 0)
            n += dump_file(from, fd.cFileName, to, what);
    } while (FindNextFileA(f, &fd));
    FindClose(f);
    return n;
}

void soundpack_install(const char *home, const char *game_dir, int replace, int dump, int jp_voices)
{
    char dir[MAX_PATH], d[MAX_PATH];
    snprintf(dir, sizeof dir, "%s\\Modernization\\sounds", home);
    if (dump) {
        int fx, vo, cu;
        CreateDirectoryA(dir, NULL);
        snprintf(d, sizeof d, "%s\\dump", dir);
        CreateDirectoryA(d, NULL);
        fx = dump_folder(game_dir, "DAT", d, "effects", EFFECTS);   /* (-1: there from before) */
        vo = dump_folder(game_dir, "SPH", d, "voices", VOICES);
        cu = dump_folder(game_dir, "SPH", d, "cutscenes", CUTSCENES);
        log_printf("sounds: dump: %d effects, %d voice lines, %d cutscenes in %s", fx, vo, cu, d);
        if (jp_voices) {
            vo = dump_folder(game_dir, "SPJ", d, "voices-japanese", VOICES);
            cu = dump_folder(game_dir, "SPJ", d, "cutscenes-japanese", CUTSCENES);
            log_printf("sounds: dump: Japanese voices: %d lines, %d cutscenes", vo, cu);
        }
    }
    if (!replace)
        return;
    scan(dir, 0);
    if (g_n) {
        qsort(g_e, (size_t)g_n, sizeof *g_e, by_crc);
        log_printf("sounds: %d replacement%s in %s", g_n, g_n == 1 ? "" : "s", dir);
    }
}
