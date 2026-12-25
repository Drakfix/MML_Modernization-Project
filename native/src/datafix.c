/* Mistakes in the game's data files, put right as the game loads them: shim_kernel32.c hands the
 * game a corrected copy, the file on disk stays as it is.
 *
 * DAT\ST0E.BIN, US version (issue #20): the stage's textures are TIM images, each with the place in
 * video memory it is copied to. The green Sharukurusu's (entry 11, palette at 0,242) is addressed
 * to 704,0, where the image of entry 13 then lands on top of it. Its polygons read the page at
 * 512,0, which nothing fills: the enemy is invisible but for its untextured parts, or wears what an
 * earlier area left there. The Japanese file holds the same image addressed to 512,0, the only one
 * of the two versions' stage images placed differently.
 *
 * Also here, [general] magazine=japanese (US version, issue #62): the magazine Mega Man can find was
 * redrawn as a comic book outside Japan. It is one 256 x 128 texture, the same in the 16 stage files that
 * have it, and the Japanese files have theirs as the same entry with the same size and place. Known by its
 * pixels, and copied from the player's own Japanese version, so no art of the game is in here. */
#include <windows.h>   /* (_stricmp; compat/windows.h elsewhere) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "datafix.h"
#include "log.h"

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static unsigned rd16(const uint8_t *p)
{
    return (unsigned)p[0] | (unsigned)p[1] << 8;
}

static int rect_is(const uint8_t *p, unsigned x, unsigned y, unsigned w, unsigned h)
{
    return rd16(p) == x && rd16(p + 2) == y && rd16(p + 4) == w && rd16(p + 6) == h;
}

/* A package entry holding a texture is "TM", 6 bytes, then a TIM: u32 0x10, u32 flags, the
   palette block (u32 its length, its rectangle, its colours) and the image block laid out alike.
   Moves entry k's image from (from_x, y) to (to_x, y) when it is the one described. */
static int move_image(uint8_t *d, size_t size, uint32_t k, unsigned clut_x, unsigned clut_y,
                      unsigned from_x, unsigned to_x, unsigned y, unsigned w, unsigned h)
{
    uint32_t count, from, to, clut_len, image_len = 12 + w * h * 2;
    uint8_t *e, *image;
    if (size < 8)
        return 0;
    count = rd32(d) / 4;   /* the entries' offsets, the last one the file's size */
    if (k + 1 >= count || (size_t)count * 4 > size)
        return 0;
    from = rd32(d + 4 * k);
    to = rd32(d + 4 * k + 4);
    if (from >= to || to > size || to - from < 28)
        return 0;
    e = d + from;
    if (e[0] != 'T' || e[1] != 'M' || rd32(e + 8) != 0x10 || !rect_is(e + 20, clut_x, clut_y, 16, 8))
        return 0;
    clut_len = rd32(e + 16);
    if (clut_len > to - from || 16 + (size_t)clut_len + image_len > to - from)
        return 0;
    image = e + 16 + clut_len;
    if (rd32(image) != image_len || !rect_is(image + 4, from_x, y, w, h))
        return 0;
    image[4] = (uint8_t)to_x;
    image[5] = (uint8_t)(to_x >> 8);
    return 1;
}

/* ---- the magazine ---- */

#define MAG_ENTRY 16680u        /* the entry: "TM", 6 bytes, the TIM */
#define MAG_PIXELS 296u         /* 8 + the TIM's 8 + its palette block's 268 + the image block's 12 */
#define MAG_US 0xC8F699A9u      /* FNV-1a of the pixels, US and Japanese */
#define MAG_JP 0x8C111122u

static char g_jp_dir[MAX_PATH];

void datafix_magazine(const char *jp_dir)
{
    _snprintf_s(g_jp_dir, sizeof g_jp_dir, _TRUNCATE, "%s", jp_dir ? jp_dir : "");
}

static const char *base_of(const char *path)
{
    const char *base = path + strlen(path);
    while (base > path && base[-1] != '\\' && base[-1] != '/')
        base--;
    return base;
}

static uint32_t fnv(const uint8_t *p, size_t n)
{
    uint32_t h = 0x811C9DC5u;
    while (n--)
        h = (h ^ *p++) * 0x01000193u;
    return h;
}

/* entry k when it is a texture of the magazine's size whose pixels have that hash, else NULL */
static uint8_t *magazine_at(uint8_t *d, size_t size, uint32_t k, uint32_t hash)
{
    uint32_t count, from, to;
    if (size < 8)
        return NULL;
    count = rd32(d) / 4;
    if (k + 1 >= count || (size_t)count * 4 > size)
        return NULL;
    from = rd32(d + 4 * k);
    to = rd32(d + 4 * k + 4);
    if (from >= to || to > size || to - from != MAG_ENTRY || d[from] != 'T' || d[from + 1] != 'M' ||
        rd32(d + from + 16) != 268 || !rect_is(d + from + 288, 512, 0, 64, 128))
        return NULL;
    return fnv(d + from + MAG_PIXELS, MAG_ENTRY - MAG_PIXELS) == hash ? d + from : NULL;
}

static uint8_t *read_jp(const char *base, size_t *size)
{
    char path[MAX_PATH];
    FILE *f = NULL;
    uint8_t *d = NULL;
    long n;
    _snprintf_s(path, sizeof path, _TRUNCATE, "%s\\DAT\\%s", g_jp_dir, base);
    if (fopen_s(&f, path, "rb") != 0 || !f) {
        log_printf("datafix: the magazine stays a comic book: can't open %s", path);
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) == 0 && (n = ftell(f)) > 0 && fseek(f, 0, SEEK_SET) == 0 &&
        (d = (uint8_t *)malloc((size_t)n)) != NULL) {
        *size = (size_t)n;
        if (fread(d, 1, *size, f) != *size) {
            free(d);
            d = NULL;
        }
    }
    fclose(f);
    return d;
}

static int magazine(const char *path, uint8_t *d, size_t size)
{
    uint32_t k, count = size < 8 ? 0 : rd32(d) / 4;
    uint8_t *us = NULL, *jp, *j;
    size_t jsize = 0;
    int done = 0;
    for (k = 0; k + 1 < count && !us; k++)
        us = magazine_at(d, size, k, MAG_US);
    if (!us || !(j = read_jp(base_of(path), &jsize)))
        return 0;
    jp = magazine_at(j, jsize, k - 1, MAG_JP);
    if (jp && memcmp(us + 8, jp + 8, 20) == 0) {   /* (the same palette place too) */
        memcpy(us, jp, MAG_ENTRY);
        done = 1;
        log_printf("datafix: %s: the magazine as in the Japanese release", path);
    } else
        log_printf("datafix: %s: the Japanese file's magazine isn't as expected, left alone", path);
    free(j);
    return done;
}

static int is_stage(const char *path)
{
    const char *b = base_of(path), *dot = strrchr(b, '.');
    return _strnicmp(b, "ST", 2) == 0 && dot && _stricmp(dot, ".BIN") == 0;
}

int datafix_wants(const char *path)
{
    return _stricmp(base_of(path), "ST0E.BIN") == 0 || (g_jp_dir[0] && is_stage(path));
}

int datafix_file(const char *path, uint8_t *d, size_t size)
{
    int fixed = 0;
    /* (the Japanese file has the image at 512 already: it doesn't match) */
    if (_stricmp(base_of(path), "ST0E.BIN") == 0 && move_image(d, size, 11, 0, 242, 704, 512, 0, 64, 128)) {
        log_printf("datafix: %s: the green Sharukurusu's texture put where the enemy reads it", path);
        fixed = 1;
    }
    if (g_jp_dir[0] && is_stage(path))
        fixed |= magazine(path, d, size);
    return fixed;
}
