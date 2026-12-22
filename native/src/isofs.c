/* The disc image reader (isofs.h). ISO9660: the volume descriptors from sector 16 (the Joliet one, with
 * the long names, if the disc has it; else the primary one), directories as runs of records, files as one
 * run of sectors. The sector layout is found from where "CD001" sits: 2048 bytes a sector (.iso), or the
 * 2352-byte raw sectors of a .bin / .img / .mdf (a 16-byte header for mode 1, 24 for mode 2 form 1). */
#if !defined(_WIN32) && !defined(_FILE_OFFSET_BITS)
#define _FILE_OFFSET_BITS 64
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "isofs.h"

#ifdef _WIN32
#define SEEK64 _fseeki64
#else
#define SEEK64 fseeko
#endif

struct iso {
    FILE *f;
    int ss, doff;                   /* bytes a sector holds on disk, where its 2048 bytes of data start */
    uint32_t root_lba, root_size;
    int joliet;
};

static FILE *open_read(const char *path)
{
    FILE *f = NULL;
#ifdef _WIN32
    if (fopen_s(&f, path, "rb") != 0)
        return NULL;
#else
    f = fopen(path, "rb");
#endif
    return f;
}

static void put(char *out, size_t n, const char *s)
{
    size_t k = strlen(s);
    if (!n)
        return;
    if (k >= n)
        k = n - 1;
    memcpy(out, s, k);
    out[k] = 0;
}

static int ieq(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'a' && x <= 'z')
            x = (char)(x - 32);
        if (y >= 'a' && y <= 'z')
            y = (char)(y - 32);
        if (x != y)
            return 0;
    }
    return *a == *b;
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* the 2048 bytes of sector lba into buf; 0 if the image ends before it */
static int read_sector(iso *d, uint32_t lba, uint8_t *buf)
{
    if (SEEK64(d->f, (int64_t)lba * d->ss + d->doff, SEEK_SET) != 0)
        return 0;
    return fread(buf, 1, 2048, d->f) == 2048;
}

/* a run of sectors, as far as the image has them: bytes read */
static size_t read_run(iso *d, uint32_t lba, uint32_t count, uint8_t *buf)
{
    uint32_t i;
    if (d->ss == 2048 && d->doff == 0) {
        if (SEEK64(d->f, (int64_t)lba * 2048, SEEK_SET) != 0)
            return 0;
        return fread(buf, 1, (size_t)count * 2048, d->f);
    }
    for (i = 0; i < count; i++)
        if (!read_sector(d, lba + i, buf + (size_t)i * 2048))
            break;
    return (size_t)i * 2048;
}

static int volume_at(FILE *f, int ss, int doff, int type, uint8_t sec[2048], uint32_t lba)
{
    if (SEEK64(f, (int64_t)lba * ss + doff, SEEK_SET) != 0 || fread(sec, 1, 2048, f) != 2048)
        return 0;
    return sec[0] == type && memcmp(sec + 1, "CD001", 5) == 0;
}

iso *iso_open(const char *path, char *err, size_t errn)
{
    char real[1024];
    size_t n = strlen(path);
    FILE *f;
    put(real, sizeof real, path);
    if (n > 4 && ieq(path + n - 4, ".cue")) {   /* the .cue: its first FILE, beside it */
        FILE *c = open_read(path);
        char line[1024], name[1024] = "";
        if (!c) {
            put(err, errn, "That .cue file can't be read");
            return NULL;
        }
        while (fgets(line, sizeof line, c)) {
            char *p = line, *e;
            while (*p == ' ' || *p == '\t')
                p++;
            if ((p[0] != 'F' && p[0] != 'f') || (p[1] != 'I' && p[1] != 'i') || (p[2] != 'L' && p[2] != 'l') ||
                (p[3] != 'E' && p[3] != 'e') || (p[4] != ' ' && p[4] != '\t'))
                continue;
            p += 5;
            while (*p == ' ' || *p == '\t')
                p++;
            if (*p == '"') {
                p++;
                e = strchr(p, '"');
            } else {
                e = p;
                while (*e && *e != ' ' && *e != '\t' && *e != '\r' && *e != '\n')
                    e++;
            }
            if (e && e > p && (size_t)(e - p) < sizeof name) {
                memcpy(name, p, (size_t)(e - p));
                name[e - p] = 0;
            }
            break;
        }
        fclose(c);
        if (!name[0]) {
            put(err, errn, "That .cue file names no image file");
            return NULL;
        }
        {   /* (the image sits in the .cue's folder) */
            size_t k = n;
            while (k > 0 && path[k - 1] != '\\' && path[k - 1] != '/')
                k--;
            if (k + strlen(name) + 1 > sizeof real) {
                put(err, errn, "That path is too long");
                return NULL;
            }
            memcpy(real, path, k);
            put(real + k, sizeof real - k, name);
        }
    }
    f = open_read(real);
    if (!f) {
        put(err, errn, "That disc image can't be read");
        return NULL;
    }
    return iso_open_file(f, err, errn);
}

iso *iso_open_file(FILE *f, char *err, size_t errn)
{
    static const int GEO[][2] = { { 2048, 0 }, { 2352, 16 }, { 2352, 24 }, { 2336, 8 } };
    uint8_t sec[2048];
    iso *d;
    int g, found = -1;
    uint32_t lba;
    for (g = 0; g < 4 && found < 0; g++)
        if (volume_at(f, GEO[g][0], GEO[g][1], 1, sec, 16))
            found = g;
    if (found < 0) {
        fclose(f);
        put(err, errn, "That isn't a disc image I can read (ISO9660 data discs: .iso, or .bin with a .cue)");
        return NULL;
    }
    d = (iso *)calloc(1, sizeof *d);
    if (!d) {
        fclose(f);
        put(err, errn, "Out of memory");
        return NULL;
    }
    d->f = f;
    d->ss = GEO[found][0];
    d->doff = GEO[found][1];
    d->root_lba = le32(sec + 156 + 2);
    d->root_size = le32(sec + 156 + 10);
    for (lba = 17; lba < 40; lba++) {   /* the Joliet volume descriptor (long names), if there is one */
        if (!read_sector(d, lba, sec) || memcmp(sec + 1, "CD001", 5) != 0 || sec[0] == 255)
            break;
        if (sec[0] == 2 && sec[88] == '%' && sec[89] == '/' && (sec[90] == '@' || sec[90] == 'C' || sec[90] == 'E')) {
            d->root_lba = le32(sec + 156 + 2);
            d->root_size = le32(sec + 156 + 10);
            d->joliet = 1;
            break;
        }
    }
    return d;
}

void iso_close(iso *d)
{
    if (!d)
        return;
    fclose(d->f);
    free(d);
}

void iso_root(iso *d, iso_ent *root)
{
    memset(root, 0, sizeof *root);
    root->is_dir = 1;
    root->lba = d->root_lba;
    root->size = d->root_size;
}

int iso_each(iso *d, const iso_ent *dir, iso_visit cb, void *user)
{
    uint8_t *buf;
    uint32_t nsec = (dir->size + 2047) / 2048, pos = 0;
    if (!dir->is_dir || nsec == 0 || nsec > 4096)   /* (a directory of 8 MB: not a disc we know) */
        return 0;
    buf = (uint8_t *)malloc((size_t)nsec * 2048);
    if (!buf)
        return 0;
    if (read_run(d, dir->lba, nsec, buf) < dir->size) {
        free(buf);
        return 0;
    }
    while (pos < dir->size) {
        const uint8_t *r = buf + pos;
        unsigned len = r[0], nl;
        iso_ent e;
        unsigned k, o = 0;
        if (len == 0) {   /* (records don't cross a sector: the rest of it is padding) */
            pos = (pos / 2048 + 1) * 2048;
            continue;
        }
        if (len < 34 || pos + len > dir->size)
            break;
        pos += len;
        nl = r[32];
        if (33 + nl > len || (nl == 1 && (r[33] == 0 || r[33] == 1)))   /* (. and ..) */
            continue;
        memset(&e, 0, sizeof e);
        if (d->joliet) {   /* UCS-2, big endian: ours are ASCII */
            for (k = 0; k + 1 < nl && o < sizeof e.name - 1; k += 2)
                e.name[o++] = r[33 + k] == 0 && r[33 + k + 1] >= 32 && r[33 + k + 1] < 127 ? (char)r[33 + k + 1] : '_';
        } else {
            for (k = 0; k < nl && o < sizeof e.name - 1; k++)
                e.name[o++] = (char)r[33 + k];
        }
        e.name[o] = 0;
        {   /* ";1", and the "." an ISO9660 name without an extension ends in */
            char *semi = strchr(e.name, ';');
            if (semi)
                *semi = 0;
            o = (unsigned)strlen(e.name);
            if (o > 1 && e.name[o - 1] == '.')
                e.name[o - 1] = 0;
        }
        e.is_dir = (r[25] & 2) != 0;
        e.lba = le32(r + 2);
        e.size = le32(r + 10);
        if (r[25] & 0x80)   /* (a file in several extents: not on these discs) */
            continue;
        cb(user, &e);
    }
    free(buf);
    return 1;
}

int iso_read(iso *d, const iso_ent *file, uint8_t *out)
{
    uint32_t at;
    uint8_t sec[2048];
    for (at = 0; at < file->size; at += 2048) {
        uint32_t k = file->size - at < 2048 ? file->size - at : 2048;
        if (!read_sector(d, file->lba + at / 2048, sec))
            return 0;
        memcpy(out + at, sec, k);
    }
    return 1;
}

int iso_copy(iso *d, const iso_ent *file, FILE *out, volatile int64_t *done)
{
    enum { CHUNK = 512 };   /* sectors: 1 MB */
    uint8_t *buf = (uint8_t *)malloc((size_t)CHUNK * 2048);
    uint32_t left = file->size, lba = file->lba;
    int ok = 1;
    if (!buf)
        return 0;
    while (left > 0) {
        uint32_t want = left < CHUNK * 2048u ? left : CHUNK * 2048u, nsec = (want + 2047) / 2048;
        size_t got = read_run(d, lba, nsec, buf);
        if (got < want || fwrite(buf, 1, want, out) != want) {
            ok = 0;
            break;
        }
        if (done)
            *done += (int64_t)want;
        left -= want;
        lba += nsec;
    }
    free(buf);
    return ok;
}

typedef struct {
    iso *d;
    int jp;
    char sep;
    iso_add add;
    void *user;
    const char *rel;    /* the folder being walked: "" at the root */
    int top;            /* at the root */
    int *has_us, *has_jp, *has_dat;
} gather;

static void gather_walk(gather *g, const iso_ent *dir, const char *rel);

static void gather_visit(void *user, const iso_ent *e)
{
    gather *g = (gather *)user;
    char rel[1024];
    if (g->top) {
        static const char *const DIRS[] = { "DAT", "BGM", "SPH" };
        int k;
        if (e->is_dir) {
            for (k = 0; k < 3; k++)
                if (ieq(e->name, DIRS[k])) {
                    *g->has_dat |= k == 0;
                    gather_walk(g, e, DIRS[k]);
                }
        } else if (ieq(e->name, "MEGAMAN.EXE")) {
            *g->has_us = 1;
            if (!g->jp)
                g->add(g->user, "MEGAMAN.EXE", e->lba, e->size);
        } else if (ieq(e->name, "ROCKMAN.EXE")) {
            *g->has_jp = 1;
            if (g->jp)
                g->add(g->user, "ROCKMAN.EXE", e->lba, e->size);
        } else if (ieq(e->name, "CAPCOM.AVI")) {
            g->add(g->user, "CAPCOM.AVI", e->lba, e->size);
        }
        return;
    }
    {   /* inside DAT, BGM or SPH */
        size_t n = strlen(g->rel);
        if (n + strlen(e->name) + 2 > sizeof rel)
            return;
        memcpy(rel, g->rel, n);
        rel[n] = g->sep;
        put(rel + n + 1, sizeof rel - n - 1, e->name);
        if (e->is_dir)
            gather_walk(g, e, rel);
        else
            g->add(g->user, rel, e->lba, e->size);
    }
}

static void gather_walk(gather *g, const iso_ent *dir, const char *rel)
{
    gather sub = *g;
    sub.top = 0;
    sub.rel = rel;
    iso_each(g->d, dir, gather_visit, &sub);
}

int iso_gather(iso *d, int jp, char sep, iso_add add, void *user, int *has_us, int *has_jp, int *has_dat)
{
    gather g;
    iso_ent root;
    memset(&g, 0, sizeof g);
    g.d = d;
    g.jp = jp;
    g.sep = sep;
    g.add = add;
    g.user = user;
    g.top = 1;
    g.rel = "";
    g.has_us = has_us;
    g.has_jp = has_jp;
    g.has_dat = has_dat;
    iso_root(d, &root);
    return iso_each(d, &root, gather_visit, &g);
}

static void noop_add(void *user, const char *rel, uint32_t lba, uint32_t size)
{
    (void)user;
    (void)rel;
    (void)lba;
    (void)size;
}

int iso_edition(const char *path)
{
    char err[200];
    int us = 0, jp = 0, dat = 0, ed = -1;
    iso *d = iso_open(path, err, sizeof err);
    if (!d)
        return -1;
    if (iso_gather(d, 0, '\\', noop_add, NULL, &us, &jp, &dat) && dat)
        ed = us ? 0 : jp ? 1 : -1;
    iso_close(d);
    return ed;
}

int iso_looks_like_image(const char *path)
{
    size_t n = strlen(path);
    static const char *const EXT[] = { ".iso", ".bin", ".img", ".mdf", ".cue" };
    int k;
    for (k = 0; k < 5; k++)
        if (n > 4 && ieq(path + n - 4, EXT[k]))
            return 1;
    return 0;
}
