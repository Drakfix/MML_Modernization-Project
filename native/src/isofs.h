#pragma once
/* A reader for the player's own disc image of the PC game (ISO9660, with Joliet names where the disc has
 * them): .iso, a raw .bin / .img / .mdf with 2352-byte sectors, or the .cue that names one. The PC discs
 * hold the game's files loose next to their installer (DAT, BGM, SPH, the program, CAPCOM.AVI), so the
 * importers (win_files.c, linux_files.c, launcher.c) read them straight from the image by the same rules
 * as from a folder, and the original installer never runs. Plain C and stdio: no platform headers. */
#include <stdint.h>
#include <stdio.h>

typedef struct iso iso;

typedef struct {
    char name[260];     /* without the ";1" of ISO9660 names */
    int is_dir;
    uint32_t lba, size;
} iso_ent;

/* 0 if it isn't a readable disc image of this kind; err says why */
iso *iso_open(const char *path, char *err, size_t errn);
/* the same from an open file, which becomes the image's (closed here if it isn't one) */
iso *iso_open_file(FILE *f, char *err, size_t errn);
void iso_close(iso *d);
void iso_root(iso *d, iso_ent *root);
typedef void (*iso_visit)(void *user, const iso_ent *e);
/* the entries of a directory (not . and ..); 0 if it can't be read */
int iso_each(iso *d, const iso_ent *dir, iso_visit cb, void *user);
/* a file's bytes into out; done counts them as they go; 0 if the image or out failed */
int iso_copy(iso *d, const iso_ent *file, FILE *out, volatile int64_t *done);

/* a whole file into out (its size bytes); 0 if the image ends before it does */
int iso_read(iso *d, const iso_ent *file, uint8_t *out);

/* The import's rules (the ones for a folder): the DAT, BGM and SPH folders with everything in them,
   the version's program (MEGAMAN.EXE or ROCKMAN.EXE: jp picks which) and CAPCOM.AVI, as add(rel, lba,
   size) with rel's folders joined by sep and named in capitals as the game calls them. The flags say
   what the image holds. */
typedef void (*iso_add)(void *user, const char *rel, uint32_t lba, uint32_t size);
int iso_gather(iso *d, int jp, char sep, iso_add add, void *user, int *has_us, int *has_jp, int *has_dat);

/* which game the image holds: 0 Mega Man Legends (US), 1 Rockman DASH (JP), -1 neither or no image */
int iso_edition(const char *path);
/* a file that isn't a folder is taken for a disc image by the importers */
int iso_looks_like_image(const char *path);
