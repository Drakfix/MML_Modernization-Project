#pragma once
/* The PlayStation version's music, made from the player's own disc (ps1music.c): its songs are played
 * by a small model of the console's sound driver and sound chip and kept as WAV files with their loop
 * points, one per song, in <home>\Modernization\PSMUSIC. [general] music=playstation has the game play
 * those instead of BGM\MUSICxx.WAV; the player's BGM folder stays as it is. */
#include <stddef.h>
#include <stdio.h>

/* the songs are there */
int ps1music_built(const char *home);
/* makes them from a disc image (.cue, or its .bin / .iso; img: the open file instead of a path, or NULL;
   it is closed here). 1 = done, else msg says what is wrong and nothing half-made is left.
   *progress goes 0..1 */
int ps1music_build(const char *home, const char *image, FILE *img, char *msg, size_t n, volatile float *progress);
/* in the game: the music files' names lead to the songs (where they are built and the setting asks) */
void ps1music_install(const char *ini, const char *home);
/* the song the start menu plays for a BGM file name ("MUSIC30.WAV"); 0 = not from here */
int ps1music_file(const char *ini, const char *home, const char *bgm_name, char *path, size_t n);
