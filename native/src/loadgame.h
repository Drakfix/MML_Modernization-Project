#pragma once

/* "Load game" in the menu Start then Select opens (loadgame.c). */
int loadgame_install(void);
void loadgame_frame(void);          /* once per game frame */
void loadgame_draw_install(void);   /* our renderer only: on the Start menu, the mark saying how to get there */
