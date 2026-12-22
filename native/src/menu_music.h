#pragma once
/* The start menu's music, from the player's soundtrack (see menu_music.c). */
void menu_music_start(const char *home, const char *game_dir, const char *ini);   /* home: the app's folder; game_dir: the version's, with BGM */
void menu_music_frame(float volume);   /* each frame: keep it looping, at volume 0..1 */
void menu_music_stop(void);
