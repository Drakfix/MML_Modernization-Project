#pragma once
/* Loop points for the music: BGM\loops.ini and the built-in table, [general] music_loops (music_loops.c) */
#include <stdint.h>

void music_loops_install(const char *ini, const char *game_dir);
/* the BGM folder in dir has the tracks of the Unfinished Business mod (the start menu tells) */
int music_is_unfinished(const char *dir);
/* for the music buffer (the DirectSound object buf) that starts looping; mem / size = its samples, nframes
   of them at rate Hz. 1 = go back from frame end to start, fading the last fade frames before end into
   those before start; 0 = loop the whole buffer */
int music_loop(uint32_t buf, const uint8_t *mem, uint32_t size, uint32_t nframes, int rate,
               uint32_t *start, uint32_t *end, uint32_t *fade);
