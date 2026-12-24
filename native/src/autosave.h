#pragma once

/* [general] autosave (experimental, off by default): the game is saved as Mega Man goes through a door */
void autosave_install(const char *ini);
void autosave_load(const char *ini);   /* the setting, read again (the menus) */
void autosave_frame(void);
void autosave_draw_install(void);      /* the "Autosaved" mark, in our UI */
