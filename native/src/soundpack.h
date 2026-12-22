#pragma once
/* Sound packs: the player's own versions of the game's effects and voice lines (soundpack.c) */
#include <stddef.h>
#include <stdint.h>

typedef struct { int channels, rate; uint32_t frames; const int16_t *pcm; } sound_rep;

/* home\Modernization\sounds: the packs; dump: every sound of the game
   in game_dir written to its dump folder, once (jp_voices: the Japanese voices of the US version too) */
void soundpack_install(const char *home, const char *game_dir, int replace, int dump, int jp_voices);
/* a pack has another version of the sound with these samples */
int soundpack_has(const uint8_t *samples, uint32_t size);
/* the game looks up a voice bank's clip (table: its start and end in the file, 8 bytes) */
void soundpack_clip(const char *path, uint32_t clip, const void *table);
/* another version of the clip looked up last, for a recording the game streams (a cutscene's), or NULL; it is
   good until soundpack_stream_free */
const sound_rep *soundpack_stream(void);
void soundpack_stream_free(const sound_rep *r);
/* once a game frame: a conversation waits for a voice line that is longer than the original */
void soundpack_frame(void);
/* that version (kept for good), or NULL */
const sound_rep *soundpack_get(const uint8_t *samples, uint32_t size);
