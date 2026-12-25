#pragma once
/* Mistakes in the game's data files, put right as the game loads them; see datafix.c. */
#include <stddef.h>
#include <stdint.h>

/* the magazine as the Japanese release drew it: jp_dir is the player's Japanese version (NULL: off) */
void datafix_magazine(const char *jp_dir);
int datafix_wants(const char *path);   /* a file one of the fixes is for */
/* fixes the file's contents in place; 1 when something was changed */
int datafix_file(const char *path, uint8_t *data, size_t size);
