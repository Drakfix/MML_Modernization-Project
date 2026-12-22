#pragma once

/* How Mega Man's buster shots are drawn: tested against the scene's depth, leaving the cannon's
 * tip, growing to full size (shotfx.c). on: [video] shot_fx. */
int shotfx_install(int on);

#define SHOTFX_SLOTS 16   /* the game's shots */

typedef struct {
    float z;      /* the view depth to test the quad at */
    int shot;     /* the shot's slot; -1: the puff a shot leaves */
    int timer;    /* the updates the shot has had, 0 when just fired */
} shotfx_quad;

/* is the walker's packet a buster shot's or a puff's quad? */
int shotfx_find(const void *packet, shotfx_quad *q);
