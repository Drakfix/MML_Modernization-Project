#pragma once
#include <stddef.h>
#include "input.h"

/* Modern controls: free-orbit camera (right stick), camera-relative movement
 * (left stick), right-stick aim, directional dodge on X, RT shoot / LT aim,
 * D-pad as left stick, gamepad intro skip. `modern` = 0 keeps stock controls
 * (only the D-pad mapping and intro skip stay on). */
void controls_install(int modern, int intro_pad_skip);

/* Dev aid: accept injected pad input from Local\MML_DEBUG_PAD ([debug] remote_pad=1). */
void controls_debug_pad(void);

/* Dev aid: lock-on always targets the support object ([debug] lock_test=1). */
void controls_debug_lock_test(void);

/* The modern-controls rewrite of what the game sees from the pad (D-pad ->
 * left stick, RT shoot, LT aim, dodge injection, aim stick swap, forward
 * injection). Runs once per pad poll, whichever backend read the pad. */
void controls_filter(pad_t *p);
/* the PS1 buttons controls_filter's pad turned into (default button configuration) -> the buttons
   the game's own button configuration uses for the same actions, while the modern controls drive */
unsigned short controls_remap_bits(unsigned short bits);

/* Apply the debug remote pad (if active) over a physical read. Returns 1 if
 * the result counts as a connected pad. */
int controls_debug_overlay(pad_t *p, int connected);

/* Roll speed (stock cartwheel 0x200), extra roll animation speed in %, the
 * stick tilt (in %) below which Mega Man walks instead of running, and the
 * walk/run speed (in % of stock) at the low end of their tilt ranges.
 * Negative or zero = keep the default. */
void controls_tune(int roll_speed, int roll_anim_pct, int walk_pct, int walk_min_pct, int run_min_pct);

/* Orbit camera speed (% of the default, X = yaw, Y = pitch), inversion, stick
 * deadzone (% of full tilt) and whether the orbit camera starts on.
 * Zero/negative percentages keep the defaults. */
void controls_camera(int speed_x_pct, int speed_y_pct, int invert_x, int invert_y, int deadzone_pct, int orbit_start);

/* Modern controls aiming: camera = firing turns Mega Man to where the camera looks (he keeps
 * moving freely around that direction until a moment after the last shot); otherwise shots go
 * where he faces. crosshair = a marker where those shots go. controls_crosshair: how visible it
 * is now (0 = hidden, 1 = fully; it fades out a few seconds after the last shot). */
void controls_aim(int camera, int crosshair);
/* Lock-on camera: classic (swings behind Mega Man) or over the shoulder (closer, beside him, looking
 * along the line to the enemy); the shoulder side, swapped with the shoulder action (R3) */
void controls_lockon_camera(int shoulder, int left);
/* % camera speed while aiming over the shoulder; whether the aim's line of sight is on an enemy */
void controls_aim_sensitivity(int pct);
/* the aim button: 0 lock-on (Z-targeting), 1 free aim over the shoulder, never locking on */
void controls_aim_button(int free_aim);
/* aim assist: the camera turns slower and the crosshair closes in while it is over an enemy */
void controls_aim_assist(int on);
/* the camera over Mega Man's shoulder all the time (a shooter's camera); aiming then zooms in */
void controls_camera_shoulder(int on);
/* Mega Man fades out as the camera comes close to him; his alpha now, 0..255 (the renderer) */
void controls_camera_fade(int on);
/* no combat style chosen yet ([controls] combat_style_seen): a notice when play starts */
void controls_style_notice(int show);
int controls_player_alpha(void);
int controls_aim_assist_on(void);
int controls_aim_on_enemy(void);
/* Jet Skates: top speed and lightest-tilt speed in % of the stock top speed; toggle = the button toggles */
void controls_skates(int max_pct, int min_pct, int toggle);
/* walking (forward, back, sidestep) keeps going while shooting: the shot plays on the arms */
void controls_walk_shoot(int on);
/* the backpedal while shooting past a light tilt: 0 the walk back, 1 the run played backward (a jog) */
void controls_backpedal_style(int jog);
float controls_crosshair(void);
/* the world point camera-aimed shots go toward (the camera's view, a fixed distance out);
   0 = no vertical aim (shots stay level) */
int controls_aim_point(double *x, double *y, double *z);
/* the buster's shots are aimed at that point now (camera or shoulder aim, nothing locked) */
int controls_shots_aimed(void);

/* Button remapping for the orbit-camera layout: reads [controls] btn_a .. btn_start
 * (jump, shoot, special, talk, roll, aim, orbit, menu, select, none). */
void controls_load_buttons(const char *ini);

/* Keyboard + mouse for the orbit camera: on/off, mouse speed in %, inverted
 * mouse Y. controls_kbm_active: the game is in front and keyboard/mouse count. */
void controls_mouse(int enabled, int sens_pct, int invert_y);
int controls_kbm_active(void);

/* Keyboard bindings ([controls] key_up .. key_orbit, up to two keys each:
 * "W", "SPACE", "MOUSE1", "F5", "W,UP"...). */
void controls_load_keys(const char *ini);
/* 1 while the game's own keyboard bindings should be muted (orbit gameplay, KB+M on). */
int controls_mute_game_keys(void);
/* The keyboard key that is the game's Select while a menu is up, by name ("M", "LSHIFT"...). */
const char *controls_menu_select_key(char *out, size_t n);

/* Called on every pad poll: releases the mouse cursor while the orbit isn't driving (menus). */
void controls_poll_idle(void);

/* 1 in normal play (follow camera running, no script, menu or conversation). */
int controls_in_gameplay(void);
