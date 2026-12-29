/* In-game options menu (F1, or Back + Start on a controller), and the pad
 * chords (Back + Start, Back + RB for the quick save).
 *
 * Drawn by our renderer over the final picture (gfx_ui), so the game keeps
 * running underneath and every change shows at once: good for comparing
 * settings side by side. While it's open the game gets no input (pad, game
 * keys, mouse look). Each change is applied live and written to mml.ini right
 * away; the start menu reads the same keys, so both stay in step.
 *
 * Three pages (LB/RB or Q/E), one setting per row, with a line of help for the
 * selected one. The look borrows from the game's own HUD: Mega Man blue
 * panels with cut corners, yellow accents and green energy-cell gauges.
 *
 * Runs on the game thread: menu_frame() once per game frame (input),
 * menu_filter_buttons() from the pad poll, and the draw callback while each
 * presented frame is composed.
 *
 * The start menu (menu_start) is the same menu before the game starts, on every platform (on
 * Windows in a window of its own, runner.c): every setting, the ones that only
 * count from the start too (renderer, controls, button mapping), on more pages, and Start to
 * play. It only writes mml.ini; the game reads it when it starts. */
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cheats.h"
#include "controls.h"
#include "ddshim.h"
#include "display.h"
#include "fog.h"
#include "terrain.h"
#include "touch.h"
#include "frame_rec.h"
#include "fps_counter.h"
#include "gamefiles.h"
#include "gfx.h"
#include "gfx_ui.h"
#include "mml.h"
#include "input.h"
#include "padprompt.h"
#include "kbm.h"
#include "homing.h"
#include "lockon.h"
#include "lod.h"
#include "log.h"
#include "menu.h"
#include "menu_music.h"
#include "music_loops.h"
#include "plat.h"
#include "toast.h"
#include "texreplace.h"
#include "ui_style.h"
#include "anim_blend.h"
#include "difficulty.h"
#include "updater.h"
#include "ps1music.h"
#include "voice_build.h"
#include "volume.h"
#include "autosave.h"
#include "savepages.h"

#define MAX_PRESETS 4096

enum {
    IT_FPS, IT_SHOWFPS, IT_VSYNC, IT_RES, IT_MSAA, IT_TEXFILTER, IT_UPSCALE, IT_DOWNSCALE,
    IT_SHADER, IT_SHADER_RES, IT_FOG, IT_LOD, IT_HDTEX,
    IT_HUD_SCALE,    /* size of the corner HUD: gauges and minimap ([video] hud_scale) */
    IT_TOUCH_OPACITY,   /* the touch controls' opacity, Android ([controls] touch_opacity) */
    IT_ANIMBLEND,    /* animation blending ([video] anim_blend) */
    IT_CAMSPEED, IT_INVERT_X, IT_INVERT_Y, IT_MOUSE, IT_RETICLE, IT_AIM, IT_CROSSHAIR, IT_LOCKCAM, IT_AIMSENS,
    IT_STYLE,        /* combat style: a preset of the rows below (Classic / Adventure / Shooter), or Custom */
    IT_AIMBTN,       /* aim button: lock-on / free aim ([controls] aim_button) */
    IT_MOVESHOOT,    /* move while shooting ([controls] walk_shoot) */
    IT_BACKPEDAL,    /* backpedal while shooting: walk / jog ([controls] backpedal) */
    IT_ASSIST,       /* aim assist ([controls] aim_assist) */
    IT_HOMING,       /* shot homing ([controls] shot_homing: off, low, high) */
    IT_SHCAM,        /* camera position: behind / over the shoulder ([controls] camera_shoulder) */
    IT_CAMFADE,      /* Mega Man fades when the camera is close ([controls] camera_fade) */
    IT_TRANSITION,   /* room transition speed ([general] transition_speed) */
    IT_MUSIC_VOL, IT_SOUND_VOL, IT_VOICE_VOL,   /* volumes ([general] music_volume, sound_volume, voice_volume) */
    /* the keyboard's keys for the modern controls ([controls] key_*: two each), and putting them back */
    IT_KEY, IT_KEY_RESET,
    IT_CHEATS,   /* the cheat menu on / off ([cheats] enabled): a warning comes first */
    IT_SECTION,  /* a heading over the rows after it (the start menu's): not selectable
                    (keep it before IT_CHOICE: the rows it is told apart from) */
    IT_CHOICE,   /* one of a list, each choice a set of mml.ini values (the start menu's) */
    /* the start menu's game files: the version to play; the US and the Japanese copy (where they
       stand, A imports) */
    IT_GF_EDITION, IT_GF_US, IT_GF_JP,
    /* the US version's extras: the English subtitles (A downloads them), the Japanese voices (A
       builds them from the Japanese version); then on / off */
    IT_GF_SUBS, IT_GF_VOICES,
    /* the music: the PC version's or the PlayStation's (A makes it from the player's own disc, once) */
    IT_GF_MUSIC,
    /* the start menu's updates (updater.h): check / install; the versions (keep these last: menu.c
       tells them apart by being >= IT_UP_ACTION) */
    IT_UP_ACTION, IT_UP_VERSION, IT_UP_LATEST,
};

enum { TEXF_NEAREST, TEXF_BILINEAR, TEXF_ANISO };   /* M.texf (texture filtering), in the order it cycles */

/* an IT_CHOICE's choice: "section.key=value;section.key=value" written when chosen (a choice
   that starts with "=" is the value of the item's own key); choice_read tells which choice
   mml.ini holds */
typedef struct {
    const char *label, *set;
} choice;

/* where an item is offered (0 = everywhere): Windows, everywhere else, Android only (the updater),
   Linux (with Windows: mouse and keyboard, vsync) */
#define PL_WIN 1
#define PL_OTHER 2
#define PL_ANDROID 4
#define PL_LINUX 8
#ifdef _WIN32
#define PL_HERE PL_WIN
#elif defined(__ANDROID__)
#define PL_HERE (PL_OTHER | PL_ANDROID)
#elif defined(__linux__)
#define PL_HERE (PL_OTHER | PL_LINUX)
#else
#define PL_HERE PL_OTHER
#endif

typedef struct {
    int page, kind;
    const char *label, *help;
    const choice *ch;   /* IT_CHOICE: its choices, how many, its own key, the default */
    int nch;
    int plat;
    const char *key;
    int def;
} item;

/* [controls] skates_speed: the Jet Skates' top speed at full tilt, % of the original's */
static const choice CH_SKATES[] = { { "Original", "controls.skates_speed=100" },
                                    { "Fast", "controls.skates_speed=130" } };
/* [controls] button_prompts: how our screens name the controller's buttons (padprompt.h; Auto also
   knows a DualShock 3: ps3, the PS4's look with SELECT / START) */
static const choice CH_PROMPTS[] = { { "Auto", "controls.button_prompts=auto" }, { "Xbox", "controls.button_prompts=xbox" },
                                     { "PlayStation 4", "controls.button_prompts=ps4" },
                                     { "PlayStation 5", "controls.button_prompts=ps5" },
                                     { "Nintendo Switch", "controls.button_prompts=switch" } };
/* [general] autosave: the game saved on the way through a door (autosave.c) */
static const choice CH_AUTOSAVE[] = { { "Off", "general.autosave=0" }, { "On", "general.autosave=1" } };
#define AUTOSAVE_HELP "Saves as Mega Man goes through a door, up a ladder or out of an area, to a slot of its " \
    "own on the Load Data screen (the Autosave tab). Your saves are never written over."
/* [general] save_hints: the line on the save lists and the full quick saves' warning (savepages.c) */
static const choice CH_SAVEHINTS[] = { { "On", "general.save_hints=1" }, { "Off", "general.save_hints=0" } };
#define SAVEHINTS_HELP "The line under the page tabs on the Load and Save Data screens, and the warning when " \
    "the quick saves are full. Off keeps the tabs and a plain Quick Saved notice."
/* [general] all_difficulties: Easy, Normal and Hard on the title menu from the start (difficulty.c) */
static const choice CH_DIFFS[] = { { "Off", "general.all_difficulties=0" }, { "On", "general.all_difficulties=1" } };
/* [video] draw_distance: the level drawn to the horizon, or only a little past the distance fog (terrain.c) */
static const choice CH_DRAWDIST[] = { { "Full", "video.draw_distance=full" }, { "Up to the fog", "video.draw_distance=fog" } };
/* [controls] touch_controls: the on-screen controls (touch.c, Android) */
static const choice CH_TOUCH[] = { { "Auto", "controls.touch_controls=auto" }, { "On", "controls.touch_controls=on" },
                                   { "Off", "controls.touch_controls=off" } };
#define PROMPTS_HELP "How these menus name the controller's buttons. Auto follows the controller connected."

static const char *const GAME_PAGES[] = { "VIDEO", "PICTURE", "CONTROLS", "COMBAT", "GAME" };
#define AIM_HELP "Camera: firing turns Mega Man to where the camera looks. Character: shots go where he faces."
#define XH_HELP "Marks where camera-aimed shots go: while aiming, or always."
#define STYLE_HELP "Sets the aiming options below at once. Classic: as the original. Adventure: lock-on, and you " \
    "move while locked on. Shooter: a camera over the shoulder, free aim that zooms in, no lock-on."
#define AIMBTN_HELP "Lock-on: holding aim locks on to the nearest enemy. Free aim: it aims over the shoulder instead."
#define MOVESHOOT_HELP "On: backpedal while shooting, and move every way while locked on. Off: as the original."
#define BACKPEDAL_HELP "Moving away from the target while shooting. Walk: a quick walk backward. Jog: faster."
#define ASSIST_HELP "Over an enemy, the camera turns slower and the crosshair closes in."
#define HOMING_HELP "Crosshair-aimed shots. High: as the original, they curve onto an enemy anywhere up or down the " \
    "screen. Low: only onto the one under the crosshair. Off: they fly straight."
#define SHCAM_HELP "Over the shoulder: the camera stays beside Mega Man, and aiming zooms in."
#define AIMSENS_HELP "Camera speed while aiming over the shoulder with no target, for finer aim."
#define TRANS_HELP "Plays room changes (doors, ladders) faster: the wipe, the black screen and the room setup. "     "The game was made to hide loading from the disc there; now the next room is ready long before."
#define LOCKCAM_HELP "Over the shoulder: aiming looks past Mega Man's shoulder, at the locked enemy or the horizon, and he keeps moving. " PT_R3 " swaps sides."

#define CHEATS_HELP "A menu of cheats of its own, apart from these settings: infinite health and energy, one-hit " \
    "kills, every item unlocked, a refractor multiplier and more. With a game loaded it opens with F3, or " PT_BACK " + " PT_LB \
    " on a controller. Cheats can break the game: play with them at your own risk."

static const item g_game_items[] = {
    { 0, IT_FPS, "Frame rate", "60 and 120 fps add in-between frames for smooth motion. 120 is experimental and needs a 120 Hz screen. The game itself still runs at 30." },
    { 0, IT_SHOWFPS, "FPS counter", "Shows how many frames per second reach the screen, in the top-right corner." },
    { 0, IT_VSYNC, "Vsync", "Locks frames to your monitor's refresh so the picture never tears. Adds a little lag." },
    { 0, IT_RES, "Resolution", "Display renders at your monitor's resolution. 1x to 4x are multiples of the game's 480 lines." },
    { 0, IT_DOWNSCALE, "Downscale", "Shrinks the picture to 480 or 240 lines. With a higher Resolution this gives a smooth low-resolution look." },
    { 0, IT_MSAA, "Antialiasing", "Smooths jagged polygon edges. ReShade depth effects stop working while it's on." },
    { 0, IT_TEXFILTER, "Texture filter", "Nearest keeps the original pixel-art look. Anisotropic keeps floors and walls sharp when you look along them." },
    { 0, IT_UPSCALE, "Upscaling", "How a lower resolution is stretched to the screen. Nearest keeps the pixels crisp." },
    { 1, IT_SHADER, "Shader", "RetroArch shader presets (CRT looks and more) from the Modernization\\shaders folder." },
    { 1, IT_SHADER_RES, "Shader input", "What the shader works on. CRT presets look right at the game's own resolution." },
    { 1, IT_FOG, "Distance fog", "The original fog, a lighter one that lets you see further, or none at all." },
    { 1, IT_CHOICE, "Draw distance", "Up to the fog stops drawing a little past the fog: faster on slow devices, "
      "but in some open areas the sky shows where faraway scenery stood in the fog.", CH_DRAWDIST,
      (int)(sizeof CH_DRAWDIST / sizeof CH_DRAWDIST[0]) },
    { 1, IT_LOD, "Model detail", "Full detail keeps faraway models at their best instead of swapping in low-poly ones." },
    { 1, IT_HDTEX, "HD textures", "Replacement textures from the Modernization\\textures folder." },
    { 1, IT_HUD_SCALE, "HUD size", "Shrinks the life and weapon gauges and the minimap into their corners of the screen." },
    { 1, IT_ANIMBLEND, "Animation blending", "Mega Man's animation changes cross-fade instead of snapping." },
    { 2, IT_CAMSPEED, "Camera speed", "How fast the right stick turns the camera." },
    { 2, IT_INVERT_X, "Invert camera X", "Flips left and right on the camera stick." },
    { 2, IT_INVERT_Y, "Invert camera Y", "Flips up and down on the camera stick and the mouse." },
    { 2, IT_MOUSE, "Mouse & keyboard", "Mouse look speed. Off turns the mouse and keyboard controls off." },
    { 2, IT_CHOICE, "Button prompts", PROMPTS_HELP, CH_PROMPTS, (int)(sizeof CH_PROMPTS / sizeof CH_PROMPTS[0]) },
    { 2, IT_CHOICE, "Jet Skates speed", "Original is the skates' top speed in the 1997 game. Fast is 30% above it.",
      CH_SKATES, (int)(sizeof CH_SKATES / sizeof CH_SKATES[0]), 0, NULL, 1 },
    { 2, IT_CHOICE, "Touch controls", "On-screen controls. Auto shows them only while no controller is connected.",
      CH_TOUCH, (int)(sizeof CH_TOUCH / sizeof CH_TOUCH[0]), PL_ANDROID },
    { 2, IT_TOUCH_OPACITY, "Touch opacity", "How see-through the touch controls are. A pressed button shows "
      "stronger.", NULL, 0, PL_ANDROID },
    { 3, IT_STYLE, "Combat style", STYLE_HELP },
    { 3, IT_SHCAM, "Camera position", SHCAM_HELP },
    { 3, IT_CAMFADE, "Fade up close", "Mega Man turns see-through when the camera comes close to him." },
    { 3, IT_AIMBTN, "Aim button", AIMBTN_HELP },
    { 3, IT_LOCKCAM, "Lock-on camera", LOCKCAM_HELP },
    { 3, IT_AIM, "Shots aim", AIM_HELP },
    { 3, IT_AIMSENS, "Aim sensitivity", AIMSENS_HELP },
    { 3, IT_ASSIST, "Aim assist", ASSIST_HELP },
    { 3, IT_HOMING, "Shot homing", HOMING_HELP },
    { 3, IT_MOVESHOOT, "Move while shooting", MOVESHOOT_HELP },
    { 3, IT_BACKPEDAL, "Backpedal", BACKPEDAL_HELP },
    { 3, IT_CROSSHAIR, "Crosshair", XH_HELP },
    { 3, IT_RETICLE, "Lock-on reticle", "Colour of the marker on the enemy you're locked on to, and of the crosshair." },
    { 4, IT_MUSIC_VOL, "Music volume", "The background music. Above 100% plays it louder, each track only as far as "
      "it goes without distorting." },
    { 4, IT_SOUND_VOL, "Effects volume", "Sound effects: shots, jumps, enemies, machines, the forest's ambience." },
    { 4, IT_VOICE_VOL, "Voice volume", "The voice acting in cutscenes and conversations." },
    { 4, IT_TRANSITION, "Room transitions", TRANS_HELP },
    { 4, IT_CHOICE, "Autosave (experimental)", AUTOSAVE_HELP, CH_AUTOSAVE, (int)(sizeof CH_AUTOSAVE / sizeof CH_AUTOSAVE[0]) },
    { 4, IT_CHOICE, "Save hints", SAVEHINTS_HELP, CH_SAVEHINTS, (int)(sizeof CH_SAVEHINTS / sizeof CH_SAVEHINTS[0]) },
    { 4, IT_CHOICE, "All difficulties", "Easy, Normal and Hard on the title menu without clearing the game first. "
      "Saves aren't changed.", CH_DIFFS, (int)(sizeof CH_DIFFS / sizeof CH_DIFFS[0]) },
    { 4, IT_CHEATS, "Cheat menu", CHEATS_HELP },
};

/* ---- the start menu's pages: every setting ----
   Names and descriptions say what each setting technically is and what it costs, as a PC game's
   settings do; the description is also where a newcomer finds out what it means. */
static const char *const START_PAGES[] = { "GAME", "DISPLAY", "GRAPHICS", "CONTROLS", "COMBAT", "BUTTONS", "DEVELOPER" };
#define PAGE_FILES 0   /* GAME: the versions (imported where there is an importer), language, launch, updates */
#define PG_DISPLAY 1
#define PG_GRAPHICS 2
#define PG_CONTROLS 3
#define PG_COMBAT 4    /* the combat style and every aiming / shooting option */
#define PG_BUTTONS 5
#define PG_DEV 6       /* for modders and testing: a last tab that held Y opens and that goes when it is left */

static const choice CH_RENDERER[] = { { "Direct3D 11", "video.renderer=mml;video.backend=d3d11" },
                                      { "Vulkan", "video.renderer=mml;video.backend=vulkan" },
                                      { "DirectDraw (legacy)", "video.renderer=ddrawcompat" } };
static const choice CH_WINDOW[] = { { "Borderless window", "video.windowed=0;video.exclusive=0" },
                                    { "Exclusive fullscreen", "video.windowed=0;video.exclusive=1" },
                                    { "Windowed", "video.windowed=1;video.exclusive=0" } };
/* (native_width=0: the width follows the aspect and the monitor; the old Windows launcher wrote a
   fixed one, which would keep the previous aspect's width) */
static const choice CH_ASPECT[] = { { "Fill screen (experimental)", "video.aspect=fill;video.native_width=0" },
                                    { "16:9", "video.aspect=16:9;video.native_width=0" },
                                    { "4:3 original", "video.aspect=4:3;video.native_width=0" } };
static const choice CH_ENGINE[] = { { "Original (32-bit)", "general.engine=classic" },
                                    { "Recompiled (64-bit)", "general.engine=standalone" } };
static const choice CH_INTRO[] = { { "Play", "general.intro=play" }, { "Skip", "general.intro=skip" } };
static const choice CH_NAMES[] = { { "US", "general.names=us" }, { "Japanese", "general.names=japanese" } };
/* [general] animal_reactions, magazine: what the US release changed (animals.c, datafix.c) */
static const choice CH_ANIMALS[] = { { "US", "general.animal_reactions=0" }, { "Japanese", "general.animal_reactions=1" } };
static const choice CH_MAGAZINE[] = { { "US", "general.magazine=us" }, { "Japanese", "general.magazine=japanese" } };
static const choice CH_STARTMENU[] = { { "Show", "general.start_menu=1" }, { "Skip", "general.start_menu=0" } };
/* [general] music_continue: an area with the same track keeps it playing (music_keep.c) */
static const choice CH_MUSICCONT[] = { { "On", "general.music_continue=1" }, { "Off", "general.music_continue=0" } };
/* [general] louder_explosions: explosions as loud as the other effects, and overlapping (music_keep.c) */
static const choice CH_EXPLOSIONS[] = { { "Original", "general.louder_explosions=0" }, { "Louder", "general.louder_explosions=1" } };
static const choice CH_HINTS[] = { { "On", "general.title_hints=1" }, { "Off", "general.title_hints=0" } };
static const choice CH_CONTROLS[] = { { "Modern", "controls.mode=modern" }, { "Original (1997)", "controls.mode=vanilla" } };
static const choice CH_ORBIT[] = { { "Off", "controls.orbit_start=0" }, { "On", "controls.orbit_start=1" } };
static const choice CH_JPBTN[] = { { "US layout", "controls.jp_buttons=us" },
                                   { "Japanese layout", "controls.jp_buttons=japanese" } };
static const choice CH_INPUT[] = { { "SDL3", "controls.input=sdl" }, { "DirectInput (legacy)", "controls.input=legacy" } };
static const choice CH_DEADZONE[] = { { "12%", "controls.deadzone=12" }, { "24% (default)", "controls.deadzone=24" },
                                      { "32%", "controls.deadzone=32" } };
static const choice CH_TILT[] = { { "Walk", "controls.walk_tilt=55" }, { "Run", "controls.walk_tilt=0" } };
static const choice CH_ROLL[] = { { "Original", "controls.roll_speed=512;controls.roll_anim=0" },
                                  { "Fast", "controls.roll_speed=768;controls.roll_anim=50" },
                                  { "Snappy", "controls.roll_speed=896;controls.roll_anim=80" } };
static const choice CH_UPDATES[] = { { "On", "general.check_updates=1" }, { "Off", "general.check_updates=0" } };
static const choice CH_SOUNDPACKS[] = { { "On", "sounds.replace=1" }, { "Off", "sounds.replace=0" } };
static const choice CH_SOUNDDUMP[] = { { "Off", "sounds.dump=0" }, { "On", "sounds.dump=1" } };
static const choice CH_LOOPS[] = { { "On", "general.music_loops=1" }, { "Off", "general.music_loops=0" } };
static const choice CH_ONEHIT[] = { { "Off", "debug.one_hit=0" }, { "On", "debug.one_hit=1" } };
static const choice CH_NODAMAGE[] = { { "Off", "debug.no_damage=0" }, { "On", "debug.no_damage=1" } };
static const choice CH_MAXBUSTER[] = { { "Off", "debug.max_buster=0" }, { "On", "debug.max_buster=1" } };
static const choice CH_CAPTURE[] = { { "Off", "debug.capture=0" }, { "F8", "debug.capture=1" } };
static const choice CH_SOUNDLOG[] = { { "Off", "debug.bgm_log=0" }, { "Music", "debug.bgm_log=1" },
                                      { "Music and effects", "debug.bgm_log=2" } };
static const choice CH_VOICELOG[] = { { "Off", "debug.voice_log=0" }, { "On", "debug.voice_log=1" } };
static const choice CH_PERFLOG[] = { { "Off", "debug.perf_log=0" }, { "On", "debug.perf_log=1" } };
static const choice CH_TEXDUMP[] = { { "Off", "textures.dump=0" }, { "On", "textures.dump=1" } };
static const choice CH_ACTION[] = { { "Jump", "=jump" }, { "Shoot", "=shoot" }, { "Special", "=special" },
                                    { "Talk / check", "=talk" }, { "Roll", "=roll" }, { "Aim / lock-on", "=aim" },
                                    { "Modern on/off", "=orbit" }, { "Menu", "=menu" }, { "Select", "=select" },
                                    { "Jet Skates", "=skates" }, { "Nothing", "=none" }, { "Shoulder swap", "=shoulder" },
                                    { "Camera reset", "=recenter" } };
#define NCH(a) ((int)(sizeof a / sizeof a[0]))
/* the confirm button in a help text: A with a controller, Space with the keyboard (button_words) */
#define OK_KEY "\x01"
#define BTN_HELP "What this button does with the modern controls. With the original controls the game uses its own " \
    "1997 layout."
#define KEY_HELP "This action's key with mouse and keyboard (modern controls): " OK_KEY " and then the new key or " \
    "mouse button (Esc or " PT_B " cancels; hold Esc to bind Esc itself). A second key, such as the arrows for moving, stays as it is."
#define START_AIM_HELP "Camera: firing turns Mega Man toward where the camera looks, so shots go there, up and down " \
    "included. Character: shots go where Mega Man faces, as in the original."
#define START_XH_HELP "Marks where your shots go when they follow the camera. While aiming: with camera aim it " \
    "appears with the first shot and fades a few seconds after the last, and it shows the whole time you aim over " \
    "the shoulder. Always: shown all the time with camera aim. Off: never."
#define WL (PL_WIN | PL_LINUX)

static const item g_start_items[] = {
    /* ---- GAME ---- */
    { PAGE_FILES, IT_SECTION, "Versions" },
    { PAGE_FILES, IT_GF_EDITION, "Version to play", "Which version Play starts: Mega Man Legends (the US release) "
      "or Rockman DASH (the Japanese release). Each version keeps its own saves; settings and mods are shared." },
    { PAGE_FILES, IT_GF_US, "Mega Man Legends (US)", OK_KEY " imports the US PC release: copy its folder (the one "
      "with MEGAMAN.EXE) to this device, then pick it. The game is copied into the app's storage and patched there; "
      "the folder you pick isn't changed. Left picks a disc image (.iso, or the .bin) of the CD instead.", NULL, 0,
      PL_ANDROID },
    { PAGE_FILES, IT_GF_JP, "Rockman DASH (JP)", OK_KEY " imports the Japanese PC release: copy its folder (the one "
      "with ROCKMAN.EXE) to this device, then pick it. It's kept apart from the US version, with its own saves. "
      "Left picks a disc image (.iso, or the .bin) of the CD instead.", NULL, 0, PL_ANDROID },
    { PAGE_FILES, IT_GF_US, "Mega Man Legends (US)", OK_KEY " imports the US PC release: pick the folder with "
      "MEGAMAN.EXE. The game is copied into this app's folder and patched there; the folder you pick isn't "
      "changed. Left picks a disc image (.iso) of the CD instead.", NULL, 0, PL_WIN | PL_LINUX },
    { PAGE_FILES, IT_GF_JP, "Rockman DASH (JP)", OK_KEY " imports the Japanese PC release: pick the folder with "
      "ROCKMAN.EXE. It's copied into this app's folder, apart from the US version and with its own saves; the "
      "folder you pick isn't changed. Left picks a disc image (.iso) of the CD instead.", NULL, 0,
      PL_WIN | PL_LINUX },
    { PAGE_FILES, IT_SECTION, "Language" },
    { PAGE_FILES, IT_GF_SUBS, "English subtitles", "Subtitles for the cutscenes, which the original release never "
      "had: US version, with either voice language. They are the Rockman DASH PSP English project's work "
      "(github.com/JamesAZ0/RockmanDASH-PSP-English-Patcher): the English voice acting, transcribed and timed. "
      OK_KEY " downloads them from there, then turns them on and off. Experimental." },
    { PAGE_FILES, IT_GF_VOICES, "Voice language", "The voice acting in the US version: English, or the original "
      "Japanese voices. " OK_KEY " builds the Japanese voices from your imported Rockman DASH (about 260 MB, once), "
      "then switches between the two. Experimental: lines only the Japanese release voices stay silent." },
    { PAGE_FILES, IT_CHOICE, "Localization names", "The names of characters, places and things in the US version's "
      "text and subtitles: the US localization's, or the original Japanese release's. Japanese: Rock for Mega Man "
      "(Rockman in Trigger's and Juno's titles), the Rock Buster, the Kobun for the Servbots, Digouters for "
      "Diggers, Reaverbirds for Reaverbots, deflectors for refractors and the Great Legacy for the Mother Lode. "
      "The lines stay the US script's. Experimental.", CH_NAMES, NCH(CH_NAMES) },
    { PAGE_FILES, IT_SECTION, "Original content" },
    { PAGE_FILES, IT_CHOICE, "Animal reactions", "How animals react in the US version. US: cats, birds and Paprika "
      "can't be hit. Japanese: they can, as in the original Japanese release, and people think less of Mega Man for "
      "it.", CH_ANIMALS, NCH(CH_ANIMALS) },
    { PAGE_FILES, IT_CHOICE, "Magazine", "The magazine Mega Man can find in the US version. US: a comic book. "
      "Japanese: the adult magazine of the original Japanese release, taken from your imported Rockman DASH. Its "
      "name in the text stays the US script's.", CH_MAGAZINE, NCH(CH_MAGAZINE) },
    { PAGE_FILES, IT_SECTION, "Audio" },
    { PAGE_FILES, IT_GF_MUSIC, "Music", "The soundtrack: the PC release's own files, or the PlayStation version's songs in "
      "higher quality. " OK_KEY " makes them from the disc image of your own US PlayStation copy (about 400 MB, once), then "
      "switches between the two. Pick its .cue, or the .bin of its first track. Both versions of the game use them; your "
      "BGM folder isn't changed. Needs the Recompiled executable (Display page).", NULL, 0, PL_WIN | PL_LINUX },
    { PAGE_FILES, IT_GF_MUSIC, "Music", "The soundtrack: the PC release's own files, or the PlayStation version's songs in "
      "higher quality. " OK_KEY " makes them from the disc image of your own US PlayStation copy (about 400 MB, once; it can "
      "take a few minutes), then switches between the two. Pick the .bin (the first track's, if there are two). Both "
      "versions of the game use them; your BGM folder isn't changed.", NULL, 0, PL_ANDROID },
    { PAGE_FILES, IT_MUSIC_VOL, "Music volume", "The volume of the background music, apart from the other sounds. "
      "100% plays the music files as they are. Above 100% makes them louder, each track only as far as its loudest "
      "moment allows without distortion: quiet tracks (such as those of some audio mods, which can be 20 dB quieter "
      "than the original release's) gain the most, the original tracks little or nothing. This menu's music follows "
      "it too. The change is heard at once, in game as well (F1 menu)." },
    { PAGE_FILES, IT_SOUND_VOL, "Effects volume", "The volume of the sound effects: shots, jumps, footsteps, enemies, "
      "machines, menu sounds and the forest's ambience." },
    { PAGE_FILES, IT_VOICE_VOL, "Voice volume", "The volume of the voice acting in cutscenes and conversations, in "
      "either voice language." },
    { PAGE_FILES, IT_CHOICE, "Continuous music", "On: going into an area with the same music, such as a shop, keeps "
      "the track playing. Off: every new area starts its track from the beginning, as in the original.",
      CH_MUSICCONT, NCH(CH_MUSICCONT) },
    { PAGE_FILES, IT_CHOICE, "Explosions", "Original: the PC release's explosion sounds, which are very quiet "
      "(the Tron Bonne fight's are 20 dB below the other effects) and cut each other off. Louder: they are as loud "
      "as the other effects and several play at once. Applies the next time the game starts.",
      CH_EXPLOSIONS, NCH(CH_EXPLOSIONS) },
    { PAGE_FILES, IT_SECTION, "Launch" },
    { PAGE_FILES, IT_CHOICE, "Start menu at launch", "Show opens this menu every time. Skip starts the game straight "
      "away with the saved settings. To come back here, hold " PT_BACK " (controller) or F2 (keyboard) on the game's "
      "title screen.", CH_STARTMENU, NCH(CH_STARTMENU) },
    { PAGE_FILES, IT_CHOICE, "Intro video", "Plays the project's intro video when the game starts. Any button skips "
      "it while it plays.", CH_INTRO, NCH(CH_INTRO) },
    { PAGE_FILES, IT_CHOICE, "Title screen hints", "A card on the title screen listing the shortcuts: the settings "
      "menu, quick save, the modern controls switch, and the way back to this menu.", CH_HINTS, NCH(CH_HINTS) },
    { PAGE_FILES, IT_SECTION, "Gameplay" },
    { PAGE_FILES, IT_TRANSITION, "Room transitions", "How fast room changes play: going through a door, up a "
      "ladder, into a building. Original keeps the 1997 timing, made to hide loading from the disc. 2x to 8x play "
      "the wipe, the black screen and the room setup that many times faster; the game itself never runs faster "
      "than normal." },
    { PAGE_FILES, IT_CHOICE, "Autosave (experimental)", AUTOSAVE_HELP, CH_AUTOSAVE, NCH(CH_AUTOSAVE) },
    { PAGE_FILES, IT_CHOICE, "Save hints", SAVEHINTS_HELP, CH_SAVEHINTS, NCH(CH_SAVEHINTS) },
    { PAGE_FILES, IT_CHOICE, "All difficulties", "Offers Easy, Normal and Hard on the title menu from the start: "
      "pick one there before NEW GAME. In the original, clearing the game adds the difficulty choice with Hard, "
      "and clearing it on Hard or in under three hours adds Easy. The difficulty plays exactly as an unlocked "
      "one. Saves aren't changed: the unlocks the game keeps in them stay as they are.", CH_DIFFS, NCH(CH_DIFFS) },
    { PAGE_FILES, IT_CHEATS, "Cheat menu", CHEATS_HELP },
    { PAGE_FILES, IT_SECTION, "Updates", NULL, NULL, 0, PL_ANDROID | PL_WIN | PL_LINUX },
    { PAGE_FILES, IT_UP_ACTION, "Update", "Looks for a newer release on GitHub, downloads its APK and hands it to "
      "Android's installer. Android may ask once to allow installs from this app, and to confirm.",
      NULL, 0, PL_ANDROID },
    { PAGE_FILES, IT_UP_ACTION, "Update", "Looks for a newer release on GitHub, downloads its MML-Setup.exe, checks "
      "it against the SHA-256 GitHub lists and runs it on this folder. This menu closes while Setup updates the "
      "files; imported games, settings and saves stay.", NULL, 0, PL_WIN },
    { PAGE_FILES, IT_UP_ACTION, "Update", "Looks for a newer release on GitHub, downloads its Linux archive (with "
      "curl or wget), checks it against the SHA-256 GitHub lists, copies the new files over this app's and starts "
      "it again. Other files in the app's folder, the imported games, settings and saves stay.", NULL, 0, PL_LINUX },
    { PAGE_FILES, IT_UP_VERSION, "Installed version", "The version of the app you're running. With RecompLauncher, it keeps the app up to date.", NULL, 0,
      PL_ANDROID | PL_WIN | PL_LINUX },
    { PAGE_FILES, IT_UP_LATEST, "Newest release", "The newest release on GitHub (pre-releases aren't counted).",
      NULL, 0, PL_ANDROID | PL_WIN | PL_LINUX },
    { PAGE_FILES, IT_CHOICE, "Check on launch", "Asks GitHub for the newest release when the app opens. Only the "
      "release list is requested; nothing about you or your system is sent. With the start menu set to Skip, "
      "the game checks instead and its title screen says when a new version is out.", CH_UPDATES, NCH(CH_UPDATES),
      PL_ANDROID | PL_WIN | PL_LINUX },

    /* ---- DISPLAY ---- */
    { PG_DISPLAY, IT_CHOICE, "Graphics API", "The API the project's renderer draws with. Direct3D 11 is the default "
      "and the most tested; Vulkan is the alternative. Both support every feature: widescreen, 60 fps, the in-game "
      "menu. DirectDraw (legacy) runs the game's own 1997 DirectDraw / Direct3D output through the DDrawCompat "
      "wrapper, without those features: a fallback for systems where the other two fail.",
      CH_RENDERER, NCH(CH_RENDERER), PL_WIN },
    { PG_DISPLAY, IT_CHOICE, "Display mode", "Borderless window covers the screen as a normal window: instant "
      "Alt+Tab, overlays and screen capture work. Exclusive fullscreen hands the display to the game: slightly "
      "lower latency and GPU use, slower Alt+Tab, limited capture (Direct3D 11 only: Vulkan has no exclusive "
      "mode yet and runs as a borderless window). Windowed: a movable window, three quarters of "
      "the screen.", CH_WINDOW, NCH(CH_WINDOW), PL_WIN },
    { PG_DISPLAY, IT_RES, "Render resolution", "The resolution the 3D scene is rendered at before it's scaled to "
      "the screen. Native renders at your display's resolution. 1x to 4x are multiples of the game's original 480 "
      "lines: lower values keep the original pixelated look and cost less GPU time." },
    { PG_DISPLAY, IT_DOWNSCALE, "Downscale", "Averages the rendered picture down to 480 or 240 lines before "
      "it's scaled to the screen: 3D and 2D share one pixel size, without the shimmering of rendering that low. "
      "Set Render resolution higher than this, 4x for the smoothest result." },
    { PG_DISPLAY, IT_CHOICE, "Aspect ratio", "Fill screen (experimental) makes the picture as wide as your "
      "screen (16:10, ultrawide, a phone): a wider field of view, the HUD at the screen's edges, 4:3 backgrounds stretched to fit. "
      "Screens wider than 16:9 now draw all the way to the sides, but that hasn't been tested much yet. 16:9 keeps "
      "the widescreen view the game's scenes are made for, with bars on wider or narrower screens. 4:3 original keeps the original "
      "framing.", CH_ASPECT, NCH(CH_ASPECT) },
    { PG_DISPLAY, IT_FPS, "Frame rate", "The game's logic always runs at 30 fps. At 60 fps the renderer draws an "
      "interpolated frame between every two game frames: smoother camera and motion, a little more GPU time, no "
      "change to game speed. 120 fps (experimental, so far tested on Android only) draws three, for screens that "
      "refresh at 120 Hz; where the screen or the GPU "
      "can't keep up it goes back to 60 by itself. 30 fps shows the original frames only." },
    { PG_DISPLAY, IT_SHOWFPS, "FPS counter", "Shows in the top-right corner how many frames per second reach "
      "the screen while you play, the in-between frames included." },
    { PG_DISPLAY, IT_VSYNC, "V-Sync", "Synchronizes frames with the monitor's refresh rate. On removes screen "
      "tearing and adds up to one frame of input latency. Off presents frames as soon as they're ready.",
      NULL, 0, WL },
    { PG_DISPLAY, IT_CHOICE, "Executable", "Original runs Capcom's 2001 MEGAMAN.EXE (32-bit) with the project's "
      "runtime, mml.dll, loaded into it. Recompiled runs the game's code translated to C and compiled into a "
      "native 64-bit program, mml_run64.exe: the original executable's code never runs, only its data is read. "
      "DirectDraw (legacy) always uses Original.",
      CH_ENGINE, NCH(CH_ENGINE), PL_WIN },

    /* ---- GRAPHICS ---- */
    { PG_GRAPHICS, IT_MSAA, "Anti-aliasing", "Multisample anti-aliasing (MSAA) smooths jagged polygon edges by "
      "sampling each pixel 4 or 8 times. Costs GPU time and video memory, and turns off depth-based ReShade "
      "effects." },
    { PG_GRAPHICS, IT_TEXFILTER, "Texture filtering", "How textures are sampled. Nearest neighbor keeps every "
      "texel a sharp square, like the original PlayStation. Bilinear blends neighbouring texels. Anisotropic 16x keeps surfaces sharp at steep viewing angles, such as floors and walls into the "
      "distance, at a small GPU cost." },
    { PG_GRAPHICS, IT_UPSCALE, "Upscaling filter", "How the rendered image is scaled to the screen when Render "
      "resolution is below your display's. Bilinear smooths the pixels; Nearest neighbor keeps them sharp and "
      "square." },
    { PG_GRAPHICS, IT_SHADER, "Shader preset", "A RetroArch shader preset (.slangp: CRT, scanlines, LCD and more) "
      "applied to the final image. Presets go in Modernization\\shaders; RetroArch's slang-shaders collection "
      "works.", NULL, 0, PL_WIN | PL_ANDROID | PL_LINUX },
    { PG_GRAPHICS, IT_SHADER_RES, "Shader input resolution", "The resolution the shader preset processes. Native "
      "(480p) feeds it the game's original resolution, which CRT presets are made for; Output feeds it the full "
      "render resolution.", NULL, 0, PL_WIN | PL_ANDROID | PL_LINUX },
    { PG_GRAPHICS, IT_FOG, "Fog distance", "The game's distance fog. Original keeps it as released; Reduced pushes "
      "it further out, so more of the level is visible; Off removes it." },
    { PG_GRAPHICS, IT_CHOICE, "Draw distance", "How far away the level is drawn. Full draws whole areas out to the "
      "horizon. Up to the fog stops a little past the point where the distance fog hides everything, so less is "
      "drawn and slower devices run faster; in some open areas (Lake Jyun) the sky then shows where faraway "
      "scenery stood as a shape in the fog. With Fog distance Off, both draw the whole area.", CH_DRAWDIST,
      NCH(CH_DRAWDIST) },
    { PG_GRAPHICS, IT_LOD, "Level of detail", "Original swaps distant models for low-polygon versions, as the 2001 "
      "release did. Maximum keeps the full-detail models at any distance, at a small GPU cost." },
    { PG_GRAPHICS, IT_HDTEX, "Texture replacement", "Loads replacement textures (HD texture packs) from "
      "Modernization\\textures. Off uses the game's original textures." },
    { PG_GRAPHICS, IT_ANIMBLEND, "Animation blending", "Mega Man's animation changes cross-fade over a "
      "fraction of a second instead of snapping from one pose to the next: raising and lowering the buster, "
      "starting and stopping, turning a run into a backpedal, landing." },
    { PG_GRAPHICS, IT_HUD_SCALE, "HUD size", "The size of the HUD in the screen corners: the life and weapon "
      "gauges and the minimap. Each one shrinks toward its own corner, so it stays in one piece. Widescreen only; "
      "dialogue, menus and the boss gauge keep their size." },

    /* ---- DEVELOPER ---- */
    { PG_DEV, IT_SECTION, "Mods" },
    { PG_DEV, IT_CHOICE, "Sound packs", "Plays the WAV files in Modernization\\sounds in place of the game's effects, "
      "voice lines and cutscene recordings. Off plays the game's own. Needs the Recompiled executable (Display page). The guide is "
      "docs/SOUND-PACKS.md in the project's repository.", CH_SOUNDPACKS, NCH(CH_SOUNDPACKS) },
    { PG_DEV, IT_CHOICE, "Sound dump", "For making sound packs: the next time the game starts, it writes every effect, "
      "voice line and cutscene recording to Modernization\\sounds\\dump as WAV files (about 300 MB). That start takes "
      "longer. It happens once: delete the dump folder to write it again. Needs the Recompiled executable (Display page).", CH_SOUNDDUMP,
      NCH(CH_SOUNDDUMP) },
    { PG_DEV, IT_CHOICE, "Texture dump", "For making texture packs: writes every texture the game uses, once, "
      "to Modernization\\textures\\dump as a PNG. Turn it off again for normal play: writing the files costs a little "
      "time whenever a new texture appears.", CH_TEXDUMP, NCH(CH_TEXDUMP) },
    { PG_DEV, IT_CHOICE, "Music loop points", "On: a track repeats from its loop point, so its intro plays once. The point "
      "comes from BGM\\loops.ini, the WAV file itself or the built-in list. Off: the whole file repeats, as in the "
      "original. Needs the Recompiled executable (Display page).", CH_LOOPS, NCH(CH_LOOPS) },
    { PG_DEV, IT_SECTION, "Testing" },
    { PG_DEV, IT_CHOICE, "One-hit kills", "Every hit on an enemy defeats it. For getting through fights quickly while "
      "testing.", CH_ONEHIT, NCH(CH_ONEHIT) },
    { PG_DEV, IT_CHOICE, "No damage", "Enemy hits don't take any health.", CH_NODAMAGE, NCH(CH_NODAMAGE) },
    { PG_DEV, IT_CHOICE, "Full buster power", "The buster has its highest attack, energy, range and rapid values, "
      "whatever is equipped.", CH_MAXBUSTER, NCH(CH_MAXBUSTER) },
    { PG_DEV, IT_CHOICE, "Frame capture", "F8 writes what the game draws in one frame to the capture folder, for "
      "reporting a graphics problem.", CH_CAPTURE, NCH(CH_CAPTURE), WL },
    { PG_DEV, IT_SECTION, "Log file (mml.log)" },
    { PG_DEV, IT_CHOICE, "Sounds", "Names each music track as it starts, or every effect too: useful for finding out "
      "which file a sound is.", CH_SOUNDLOG, NCH(CH_SOUNDLOG) },
    { PG_DEV, IT_CHOICE, "Voice lines", "Names the bank and the number of each voice line and cutscene recording as it "
      "plays, the same as in the sound dump's file names.", CH_VOICELOG, NCH(CH_VOICELOG) },
    { PG_DEV, IT_CHOICE, "Performance", "Writes how long frames take to draw.", CH_PERFLOG, NCH(CH_PERFLOG) },

    /* ---- CONTROLS ---- */
    { PG_CONTROLS, IT_SECTION, "Scheme" },
    { PG_CONTROLS, IT_CHOICE, "Control scheme", "Modern: camera-relative movement, a free camera on the right "
      "stick, lock-on targeting and dodge rolls in any direction. Original (1997): the game's own tank-style "
      "controls and camera.", CH_CONTROLS, NCH(CH_CONTROLS) },
    { PG_CONTROLS, IT_CHOICE, "Modern controls on launch", "Whether the game starts with the modern controls "
      "active. In game, " PT_L3 " (F5 on the keyboard) switches them on and off.", CH_ORBIT, NCH(CH_ORBIT), 0, NULL,
      1 },
    { PG_CONTROLS, IT_CHOICE, "Input API", "SDL3 reads Xbox, PlayStation, Switch and most other controllers, with "
      "the right button layouts. DirectInput (legacy) goes through the Xidi wrapper: use it only if SDL3 doesn't "
      "detect your controller.", CH_INPUT, NCH(CH_INPUT), PL_WIN },
    { PG_CONTROLS, IT_CHOICE, "Confirm button (Rockman DASH)", "Rockman DASH only. US layout: the bottom face "
      "button (" PT_A ") confirms and the top one (" PT_Y ") goes back. Japanese layout: the right face "
      "button (" PT_B ") confirms and the bottom one goes back.", CH_JPBTN, NCH(CH_JPBTN) },
    { PG_CONTROLS, IT_CHOICE, "Button prompts", "How these menus and the title screen's hints name the "
      "controller's buttons, each as its own controller shows them: Xbox letters on their colours, the "
      "PlayStation 4's coloured symbols, the PlayStation 5's plain symbols and icons, or the Switch's white "
      "buttons. Auto follows the controller connected (Xbox for one it doesn't recognize).", CH_PROMPTS, NCH(CH_PROMPTS) },
    { PG_CONTROLS, IT_CHOICE, "Touch controls", "On-screen controls drawn over the game, for playing without a "
      "controller. Auto shows them only while no controller is connected: they hide when one connects and come back "
      "when it disconnects. Touch the left side of the screen to move, drag on the right side to turn the camera, "
      "and double-tap and hold there for " PT_R3 " (on the left side: " PT_L3 "). The buttons are named as Button prompts sets (Xbox for Auto).",
      CH_TOUCH, NCH(CH_TOUCH), PL_ANDROID },
    { PG_CONTROLS, IT_TOUCH_OPACITY, "Touch opacity", "How solid the touch controls are drawn over the game, "
      "from 20% (faint) to 80% (nearly solid). A button or stick you are pressing is drawn stronger, so you "
      "can see it react. The change shows at once.", NULL, 0, PL_ANDROID },
    { PG_CONTROLS, IT_SECTION, "Camera" },
    { PG_CONTROLS, IT_CAMSPEED, "Camera sensitivity", "How fast the right stick turns the camera, relative to the "
      "default." },
    { PG_CONTROLS, IT_INVERT_X, "Invert camera X", "Reverses left and right on the camera stick." },
    { PG_CONTROLS, IT_INVERT_Y, "Invert camera Y", "Reverses up and down on the camera stick and the mouse." },
    { PG_CONTROLS, IT_SECTION, "Movement" },
    { PG_CONTROLS, IT_CHOICE, "Stick dead zone", "How far a stick must move before the game reacts, as a share of "
      "its travel. A larger dead zone hides stick drift; a smaller one reacts sooner.", CH_DEADZONE,
      NCH(CH_DEADZONE), 0, NULL, 1 },
    { PG_CONTROLS, IT_CHOICE, "Light stick tilt", "What a light push of the left stick does. Walk: a light push "
      "walks and a full push runs (analog movement). Run: any push runs, as in the original.", CH_TILT,
      NCH(CH_TILT) },
    { PG_CONTROLS, IT_CHOICE, "Dodge roll speed", "Original is the 1997 cartwheel. Fast and Snappy cover the "
      "distance sooner, with a faster animation.", CH_ROLL, NCH(CH_ROLL), 0, NULL, 1 },
    { PG_CONTROLS, IT_CHOICE, "Jet Skates speed", "Original is the skates' top speed in the 1997 game. Fast is 30% "
      "above it at a full push of the stick; a lighter push skates slower in both.", CH_SKATES, NCH(CH_SKATES), 0,
      NULL, 1 },
    { PG_CONTROLS, IT_SECTION, "Mouse and keyboard", NULL, NULL, 0, WL },
    { PG_CONTROLS, IT_MOUSE, "Mouse sensitivity", "Mouse look speed for the camera, relative to the default. Off "
      "turns the mouse and keyboard controls off entirely.", NULL, 0, WL },

    /* ---- COMBAT ---- */
    { PG_COMBAT, IT_SECTION, "Style" },
    { PG_COMBAT, IT_STYLE, "Combat style", "Sets every aiming option below at once. Classic: lock-on with the "
      "classic camera and shots where Mega Man faces; lock-on keeps him in place, as in the original. Adventure: "
      "lock-on over the shoulder, and Mega Man strafes around the target and jogs backward while shooting. "
      "Shooter: the camera stays over the shoulder, the aim button zooms in to aim freely with no lock-on, "
      "shots go to the crosshair, and aim assist slows the camera over enemies. Shot homing: High for Classic, "
      "Low for Adventure, Off for Shooter. Changing an option below "
      "shows Custom." },
    { PG_COMBAT, IT_SECTION, "Aiming" },
    { PG_COMBAT, IT_SHCAM, "Camera position", "Behind: the camera follows behind Mega Man, as usual. Over the "
      "shoulder: it stays beside his shoulder all the time, like a third-person shooter, so the crosshair has the "
      "middle of the screen to itself; holding the aim button moves it closer and zooms in for precise aim." },
    { PG_COMBAT, IT_CAMFADE, "Fade up close", "Mega Man turns see-through when the camera comes close to him, with "
      "a wall at his back or in a narrow hallway, so he doesn't fill the view." },
    { PG_COMBAT, IT_AIMBTN, "Aim button", "Lock-on: holding the aim button locks on to the nearest enemy "
      "(Z-targeting), and Mega Man keeps facing it. Free aim: holding it always aims over the shoulder at the "
      "crosshair, with no lock-on, like a third-person shooter." },
    { PG_COMBAT, IT_LOCKCAM, "Lock-on camera", "Classic: while locked on, the camera swings behind Mega Man, and aiming with no target " 
      "roots him in place. Over the shoulder: the camera moves in beside him and looks past his shoulder, at " 
      "the locked enemy or, with no target, the horizon; he keeps moving and shots go to the crosshair. The " "shoulder swap button (" PT_R3 ") switches sides." },
    { PG_COMBAT, IT_AIM, "Shots aim", START_AIM_HELP },
    { PG_COMBAT, IT_AIMSENS, "Aim sensitivity", "Camera and mouse speed while aiming over the shoulder with no "
      "target, relative to the normal camera speed. Lower is finer aim." },
    { PG_COMBAT, IT_ASSIST, "Aim assist", "While the crosshair is over an enemy, the camera turns slower and "
      "the crosshair closes in, so it's easier to stay on target." },
    { PG_COMBAT, IT_HOMING, "Shot homing", "How the buster's shots aimed with the crosshair home in on "
      "enemies. High: as in the original game, a shot curves onto an enemy near the middle of the screen at any "
      "height, even one above or below where you aimed. Low: it follows only the enemy under the crosshair. "
      "Off: it flies straight. Lock-on and the special weapons keep their homing." },
    { PG_COMBAT, IT_SECTION, "Moving while shooting" },
    { PG_COMBAT, IT_MOVESHOOT, "Move while shooting", "On: Mega Man can walk backward while shooting (the "
      "shot plays on his arms), and while locked on or aiming he moves every way around the target instead of "
      "standing still, backpedaling when you move away from it. Off: as in the original, where he runs and "
      "strafes while shooting but can't backpedal, and lock-on keeps him in place." },
    { PG_COMBAT, IT_BACKPEDAL, "Backpedal", "How Mega Man moves away from the target while shooting. Walk: a "
      "quick walk backward. Jog: the run played backward, faster." },
    { PG_COMBAT, IT_SECTION, "Crosshair and reticle" },
    { PG_COMBAT, IT_CROSSHAIR, "Crosshair", START_XH_HELP },
    { PG_COMBAT, IT_RETICLE, "Reticle colour", "Colour of the lock-on marker on the targeted enemy, and of the "
      "crosshair." },

    /* ---- BUTTONS ---- */
    { PG_BUTTONS, IT_SECTION, "Controller" },
    { PG_BUTTONS, IT_CHOICE, PT_A, BTN_HELP, CH_ACTION, NCH(CH_ACTION), 0, "controls.btn_a", 0 },
    { PG_BUTTONS, IT_CHOICE, PT_B, BTN_HELP, CH_ACTION, NCH(CH_ACTION), 0, "controls.btn_b", 2 },
    { PG_BUTTONS, IT_CHOICE, PT_X, BTN_HELP, CH_ACTION, NCH(CH_ACTION), 0, "controls.btn_x", 4 },
    { PG_BUTTONS, IT_CHOICE, PT_Y, BTN_HELP, CH_ACTION, NCH(CH_ACTION), 0, "controls.btn_y", 3 },
    { PG_BUTTONS, IT_CHOICE, PT_LB, BTN_HELP, CH_ACTION, NCH(CH_ACTION), 0, "controls.btn_lb", 12 },
    { PG_BUTTONS, IT_CHOICE, PT_RB, BTN_HELP, CH_ACTION, NCH(CH_ACTION), 0, "controls.btn_rb", 9 },
    { PG_BUTTONS, IT_CHOICE, PT_LT, BTN_HELP, CH_ACTION, NCH(CH_ACTION), 0, "controls.btn_lt", 5 },
    { PG_BUTTONS, IT_CHOICE, PT_RT, BTN_HELP, CH_ACTION, NCH(CH_ACTION), 0, "controls.btn_rt", 1 },
    { PG_BUTTONS, IT_CHOICE, PT_L3 " (left stick)", BTN_HELP, CH_ACTION, NCH(CH_ACTION), 0, "controls.btn_l3", 6 },
    { PG_BUTTONS, IT_CHOICE, PT_R3 " (right stick)", BTN_HELP, CH_ACTION, NCH(CH_ACTION), 0, "controls.btn_r3", 11 },
    { PG_BUTTONS, IT_CHOICE, PT_BACK, BTN_HELP, CH_ACTION, NCH(CH_ACTION), 0, "controls.btn_back", 8 },
    { PG_BUTTONS, IT_CHOICE, PT_START, BTN_HELP, CH_ACTION, NCH(CH_ACTION), 0, "controls.btn_start", 7 },
    { PG_BUTTONS, IT_SECTION, "Keyboard and mouse", NULL, NULL, 0, WL },
    { PG_BUTTONS, IT_KEY, "Move forward", KEY_HELP, NULL, 0, WL, "key_up" },
    { PG_BUTTONS, IT_KEY, "Move back", KEY_HELP, NULL, 0, WL, "key_down" },
    { PG_BUTTONS, IT_KEY, "Move left", KEY_HELP, NULL, 0, WL, "key_left" },
    { PG_BUTTONS, IT_KEY, "Move right", KEY_HELP, NULL, 0, WL, "key_right" },
    { PG_BUTTONS, IT_KEY, "Walk (hold)", KEY_HELP, NULL, 0, WL, "key_walk" },
    { PG_BUTTONS, IT_KEY, "Jump", KEY_HELP, NULL, 0, WL, "key_jump" },
    { PG_BUTTONS, IT_KEY, "Shoot", KEY_HELP, NULL, 0, WL, "key_shoot" },
    { PG_BUTTONS, IT_KEY, "Aim / lock-on", KEY_HELP, NULL, 0, WL, "key_aim" },
    { PG_BUTTONS, IT_KEY, "Dodge roll", KEY_HELP, NULL, 0, WL, "key_roll" },
    { PG_BUTTONS, IT_KEY, "Talk / check", KEY_HELP, NULL, 0, WL, "key_talk" },
    { PG_BUTTONS, IT_KEY, "Special weapon", KEY_HELP, NULL, 0, WL, "key_special" },
    { PG_BUTTONS, IT_KEY, "Game menu", KEY_HELP, NULL, 0, WL, "key_menu" },
    { PG_BUTTONS, IT_KEY, "Select", KEY_HELP, NULL, 0, WL, "key_select" },
    { PG_BUTTONS, IT_KEY, "Modern controls on/off", KEY_HELP, NULL, 0, WL, "key_orbit" },
    { PG_BUTTONS, IT_KEY, "Jet Skates", KEY_HELP, NULL, 0, WL, "key_skates" },
    { PG_BUTTONS, IT_KEY, "Shoulder swap", KEY_HELP, NULL, 0, WL, "key_shoulder" },
    { PG_BUTTONS, IT_KEY_RESET, "Reset keys", "Puts every key above back to its default: WASD, Space, the mouse "
      "buttons and the rest.", NULL, 0, WL },
};

/* the tables in use: the in-game menu's, or the start menu's before the game */
static const item *g_items = g_game_items;
static int NITEMS = (int)(sizeof g_game_items / sizeof g_game_items[0]);
static const char *const *PAGES = GAME_PAGES;
static int NPAGES = (int)(sizeof GAME_PAGES / sizeof GAME_PAGES[0]);
#define MAX_ITEMS 160
/* (the per-item state below is MAX_ITEMS long: a table that outgrows it stops the build) */
typedef char start_items_fit[sizeof g_start_items / sizeof g_start_items[0] <= MAX_ITEMS ? 1 : -1];
typedef char game_items_fit[sizeof g_game_items / sizeof g_game_items[0] <= MAX_ITEMS ? 1 : -1];

static const int SPEEDS[] = { 50, 75, 100, 125, 150, 200 };
static const int MOUSE[] = { 0, 50, 75, 100, 150, 200 };
static const int AIMSENS[] = { 40, 60, 80, 100 };
static const int TRANS[] = { 1, 2, 4, 8 };
static const int HUD_SCALES[] = { 100, 90, 80, 70, 60 };
static const int TOUCH_OPACITIES[] = { 20, 30, 40, 50, 60, 70, 80 };
/* volumes: the music can go above 100% (volume.c: as far as each track's peak allows) */
static const int MUSIC_VOLS[] = { 0, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100, 125, 150, 200, 300, 400 };
static const int VOLS[] = { 0, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100 };
#define NMUSIC_VOL ((int)(sizeof MUSIC_VOLS / sizeof MUSIC_VOLS[0]))
#define NVOL ((int)(sizeof VOLS / sizeof VOLS[0]))
#define NTOUCH_OP ((int)(sizeof TOUCH_OPACITIES / sizeof TOUCH_OPACITIES[0]))
static const struct { const char *name; unsigned rgb; } RETICLES[] = {
    { "Yellow", 0xFFD840 }, { "Orange", 0xFF9A2E }, { "Red", 0xFF4040 }, { "Pink", 0xFF6EC7 },
    { "Purple", 0xB47CFF }, { "Blue", 0x4AA3FF }, { "Cyan", 0x3EE0E0 }, { "Green", 0x5BE36B },
    { "White", 0xFFFFFF },
};

static struct {
    int ready, open, page, cursor, block;
    int cap, cap_armed;                     /* the IT_KEY row waiting for a key (+ 1; 0 none); keys let go */   /* block: input held back until everything is released */
    int start;                              /* the start menu (before the game) */
    int play, quit;                         /* the start menu: Play / close the app */
    int on_play;                            /* the start menu: the PLAY button has the focus */
    int welcome, welcome_sel;               /* the start menu: the first-run import prompt (nothing imported); its button */
    int welcome_img;                        /* ... on its second step: which game the disc image is of */
    int onboard, onboard_sel, onboard_next; /* the start menu: the combat style prompt (none chosen yet); its button;
                                               shown after the import prompt */
    int music_mod[2];                       /* each version's BGM folder has the Unfinished Business mod */
    int modcard, modcard_sel;               /* the start menu: the prompt about it; its button */
    WORD pad_now;                           /* the controller's buttons this frame (menu_pad_buttons) */
    double back_at;                         /* in the game: the last Back press (twice quits) */
    int hold_kind, hold_ready;              /* in the game's menu: the way out being held (HOLD_*, 0); things were let go since it opened */
    double hold_since;                      /* ... since when */
    int dev_from;                           /* the page the DEVELOPER page was opened from */
    int dev_ready;                          /* the start menu: Y was let go since the last time */
    double dev_since;                       /* Y (the keyboard's too) held since, 0: not held */
    /* the start menu's game files (gamefiles.h) */
    int gf_ready[2], gf_state, gf_jp;       /* each version there (US, Japanese); the one importing */
    int gf_image;                           /* ... from a disc image (not a folder) */
    int edition;                            /* the version to play (gamefiles_edition) */
    float gf_progress;
    char gf_line[200];
    /* the US version's extras (gamefiles_task_poll): the one running (IT_GF_SUBS / IT_GF_VOICES, 0) */
    int tk_kind, tk_state, subs_there, subs_on, voices_built, voices_jp, ps1_built, ps1_on;
    float tk_progress;
    char tk_line[200];
    /* the start menu's updates (updater.h) */
    int up_state, up_started, up_manual;
    float up_progress;
    char up_line[200], up_ver[48];
    int scroll;                            /* the first row shown (long pages) */
    int chv[MAX_ITEMS];                     /* IT_CHOICE values, by item */
    int pad_ui;                             /* button prompts for the pad (else the keyboard) */
    int win_w, win_h;                       /* the window the menu was last drawn in */
    char ini[MAX_PATH], game_dir[MAX_PATH];
    /* values */
    int fps, showfps, vsync, res, down, msaa, shader_game_res, nearest, texf, fog, lod_full, hdtex;   /* texf: TEXF_* */
    int cam_speed, inv_x, inv_y, mouse, reticle, aim_camera, crosshair, lock_shoulder, aim_sens, trans;
    int aim_free, walk_shoot, backjog, assist, homing, shcam, anim_blend, camfade;   /* crosshair: 0 off, 1 while aiming, 2 always */
    int hud_scale;                      /* index into HUD_SCALES */
    int touch_op;                       /* index into TOUCH_OPACITIES */
    int music_vol, sound_vol, voice_vol; /* indices into MUSIC_VOLS, VOLS, VOLS */
    unsigned reticle_rgb;               /* [controls] reticle_color when it isn't one of RETICLES (else 0) */
    int shader;                         /* index into presets, -1 = off */
    char shader_custom[MAX_PATH];       /* a preset from the ini outside the shaders folder */
    char **presets;
    int npresets;
    char note[160];
    double note_until;
    /* input */
    int prev_keys;
    int held_dir;
    double held_since, last_repeat;
    /* animation (draw side) */
    double last_draw, page_since, kick_at;
    float shown, sel_y;
    int kick_dir, sel_page;
    LARGE_INTEGER qpf;
} M;

/* the reticle colour: a preset, or (M.reticle == NRETICLES) a colour of its own from mml.ini, which
   stays one of the choices (M.reticle_rgb) */
#define NRETICLES ((int)(sizeof RETICLES / sizeof RETICLES[0]))
static unsigned reticle_rgb(void)
{
    return M.reticle < NRETICLES ? RETICLES[M.reticle].rgb : M.reticle_rgb;
}

static const char *item_help(const item *it);

static int gf_busy(void)
{
    return M.gf_state == IMPORT_PICKING || M.gf_state == IMPORT_COPYING;
}

static double now_s(void)
{
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)M.qpf.QuadPart;
}

static void note(const char *msg)
{
    strcpy_s(M.note, sizeof M.note, msg);
    M.note_until = now_s() + 4.0;
}

static void ini_int(const char *sec, const char *key, int v)
{
    char b[16];
    _snprintf_s(b, sizeof b, _TRUNCATE, "%d", v);
    WritePrivateProfileStringA(sec, key, b, M.ini);
}

static void ini_str(const char *sec, const char *key, const char *v)
{
    WritePrivateProfileStringA(sec, key, v, M.ini);
}

/* one "section.key=value" of a choice (a leading "=": the item's own key) */
static const char *choice_pair(const item *it, const char *p, char *sec, char *key, char *val, size_t n)
{
    const char *full = p, *eq, *end, *dot;
    char own[96];
    if (*p == '=') {
        _snprintf_s(own, sizeof own, _TRUNCATE, "%s%.*s", it->key ? it->key : "", (int)strcspn(p, ";"), p);
        full = own;
    }
    end = full + strcspn(full, ";");
    eq = memchr(full, '=', (size_t)(end - full));
    dot = memchr(full, '.', (size_t)(end - full));
    if (!eq || !dot || dot > eq)
        return NULL;
    _snprintf_s(sec, n, _TRUNCATE, "%.*s", (int)(dot - full), full);
    _snprintf_s(key, n, _TRUNCATE, "%.*s", (int)(eq - dot - 1), dot + 1);
    _snprintf_s(val, n, _TRUNCATE, "%.*s", (int)(end - eq - 1), eq + 1);
    p += strcspn(p, ";");
    return *p == ';' ? p + 1 : p;
}

/* which choice mml.ini holds (by each choice's first value), else the item's default */
/* ---- the keyboard's keys (IT_KEY rows) ---- */
static const struct { const char *key, *def; } KEY_DEFS[] = {   /* (controls.c) */
    { "key_up", "W,UP" }, { "key_down", "S,DOWN" }, { "key_left", "A,LEFT" }, { "key_right", "D,RIGHT" },
    { "key_walk", "LCTRL" }, { "key_jump", "SPACE" }, { "key_shoot", "MOUSE1" }, { "key_aim", "MOUSE2" },
    { "key_roll", "LSHIFT" }, { "key_talk", "E" }, { "key_special", "Q" }, { "key_menu", "TAB" },
    { "key_select", "M" }, { "key_orbit", "F5" }, { "key_skates", "C,MOUSE4" }, { "key_shoulder", "MOUSE3" },
};

static const char *key_default(const char *key)
{
    size_t i;
    for (i = 0; i < sizeof KEY_DEFS / sizeof KEY_DEFS[0]; i++)
        if (_stricmp(KEY_DEFS[i].key, key) == 0)
            return KEY_DEFS[i].def;
    return "";
}

static void key_trim_upper(char *s)
{
    char *a = s, *b;
    while (*a == ' ' || *a == '\t')
        a++;
    memmove(s, a, strlen(a) + 1);
    for (b = s + strlen(s); b > s && (b[-1] == ' ' || b[-1] == '\t'); b--)
        b[-1] = 0;
    for (b = s; *b; b++)
        if (*b >= 'a' && *b <= 'z')
            *b = (char)(*b - 'a' + 'A');
}

/* an IT_KEY row's two keys (names as mml.ini has them; the second may be "") */
static void key_get(const item *it, char *a, char *b, size_t n)
{
    char v[96], *c;
    GetPrivateProfileStringA("controls", it->key, key_default(it->key), v, sizeof v, M.ini);
    c = strchr(v, ',');
    if (c)
        *c++ = 0;
    strcpy_s(a, n, v);
    strcpy_s(b, n, c ? c : "");
    key_trim_upper(a);
    key_trim_upper(b);
}

/* a key's name as the screen shows it */
const char *menu_key_label(const char *name)
{
    static const struct { const char *name, *label; } L[] = {
        { "MOUSE1", "Left click" }, { "MOUSE2", "Right click" }, { "MOUSE3", "Middle click" },
        { "ESC", "Esc" }, { "MOUSE4", "Mouse 4" }, { "MOUSE5", "Mouse 5" }, { "SHIFT", "Shift" }, { "LSHIFT", "Left Shift" }, { "RSHIFT", "Right Shift" },
        { "LCTRL", "Left Ctrl" }, { "RCTRL", "Right Ctrl" }, { "LALT", "Left Alt" }, { "RALT", "Right Alt" },
        { "SPACE", "Space" }, { "TAB", "Tab" }, { "ENTER", "Enter" }, { "BACKSPACE", "Backspace" },
        { "CAPSLOCK", "Caps Lock" }, { "UP", "Up" }, { "DOWN", "Down" }, { "LEFT", "Left" }, { "RIGHT", "Right" },
        { "PGUP", "Page Up" }, { "PGDN", "Page Down" }, { "INSERT", "Insert" }, { "DELETE", "Delete" },
        { "HOME", "Home" }, { "END", "End" },
    };
    size_t i;
    for (i = 0; i < sizeof L / sizeof L[0]; i++)
        if (_stricmp(L[i].name, name) == 0)
            return L[i].label;
    return name;
}

/* while an IT_KEY row waits: the first key or mouse button pressed after everything was let go
   becomes its first key; Esc (or B) gives up */
static void key_capture(WORD buttons)
{
    const item *it = &g_items[M.cap - 1];
    int vk, any = buttons != 0;
    static DWORD esc_since;   /* when Esc went down (0: not held): a short press cancels, holding binds it */
#ifdef _WIN32
    if (!kbm_foreground())
        return;
#endif
    if (!M.cap_armed || !(GetAsyncKeyState(VK_ESCAPE) & 0x8000)) {
        if (esc_since && M.cap_armed) {   /* let go before the hold was up: cancel */
            esc_since = 0;
            M.cap = 0;
            M.block = 1;
            return;
        }
        esc_since = 0;
    }
    if (M.cap_armed && (buttons & BTN_B)) {
        M.cap = 0;
        M.block = 1;
        return;
    }
    for (vk = 1; vk < 255; vk++) {
        char name[32], a[32], b[32], v[80];
        if (!(GetAsyncKeyState(vk) & 0x8000))
            continue;
        any = 1;
        if (!M.cap_armed)
            break;
        if (vk == VK_ESCAPE) {   /* held for a second it is the key (to bind Esc itself) */
            if (!esc_since)
                esc_since = GetTickCount() | 1;
            if (GetTickCount() - esc_since < 1000)
                return;
            esc_since = 0;
        }
        if (!kbm_vk_name(vk, name, sizeof name))
            continue;   /* (Shift, Ctrl and Alt also show as their either-side codes) */
        key_get(it, a, b, sizeof a);
        if (b[0] && _stricmp(b, name) != 0)
            _snprintf_s(v, sizeof v, _TRUNCATE, "%s,%s", name, b);
        else
            strcpy_s(v, sizeof v, name);
        WritePrivateProfileStringA("controls", it->key, v, M.ini);
        log_printf("menu: %s = %s", it->key, v);
        M.cap = 0;
        M.block = 1;   /* (that key doesn't also act on the menu) */
        return;
    }
    if (!any)
        M.cap_armed = 1;
}

/* Which choice mml.ini holds. A choice sets several keys and its first one can be shared (Direct3D 11 and
   Vulkan both set renderer=mml, Borderless and Exclusive both set windowed=0), so the choice whose every
   key matches wins. Only when none does (a key the file lacks, a value from an older version) the first
   key decides, as before. */
static int choice_read(const item *it)
{
    int c, pass;
    for (pass = 0; pass < 2; pass++) {
        for (c = 0; c < it->nch; c++) {
            const char *p = it->ch[c].set;
            int ok = 0;
            while (p && *p) {
                char sec[48], key[48], val[48], cur[64];
                p = choice_pair(it, p, sec, key, val, sizeof sec);
                if (!p)
                    break;
                GetPrivateProfileStringA(sec, key, "\x01", cur, sizeof cur, M.ini);
                if (_stricmp(cur, val) != 0) {
                    ok = 0;
                    break;
                }
                ok = 1;
                if (pass)
                    break;   /* (second pass: the first key alone) */
            }
            if (ok)
                return c;
        }
    }
    return it->def;
}

static void choice_write(const item *it, int c)
{
    const char *p = it->ch[c].set;
    char sec[48], key[48], val[48];
    while (p && *p && (p = choice_pair(it, p, sec, key, val, sizeof sec)) != NULL)
        ini_str(sec, key, val);
    pad_prompts_load(M.ini);   /* (button prompts: the new names show at once) */
    difficulty_load(M.ini);    /* (all difficulties: the title menu follows at once) */
    autosave_load(M.ini);      /* (autosave: from the next door) */
    savepages_load(M.ini);     /* (save hints: at once) */
    terrain_draw_distance_load(M.ini);   /* (draw distance: from the next frame) */
    touch_load(M.ini);                   /* (touch controls: shown or hidden at once) */
    controls_skates(GetPrivateProfileIntA("controls", "skates_speed", 130, M.ini),   /* (skates speed: at once) */
                    GetPrivateProfileIntA("controls", "skates_min", -1, M.ini),
                    GetPrivateProfileIntA("controls", "skates_toggle", 0, M.ini));
}

static int item_index(const item *it)
{
    return (int)(it - g_items);
}

/* ---- shader presets under Modernization\shaders ---- */

static int by_name(const void *a, const void *b)
{
    return _stricmp(*(char *const *)a, *(char *const *)b);
}

static void scan_presets(const char *dir, int depth)
{
    char pat[MAX_PATH];
    WIN32_FIND_DATAA fd;
    HANDLE f;
    _snprintf_s(pat, sizeof pat, _TRUNCATE, "%s\\*", dir);
    f = FindFirstFileA(pat, &fd);
    if (f == INVALID_HANDLE_VALUE)
        return;
    do {
        char path[MAX_PATH];
        size_t n = strlen(fd.cFileName);
        if (fd.cFileName[0] == '.')
            continue;
        _snprintf_s(path, sizeof path, _TRUNCATE, "%s\\%s", dir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            /* slang-shaders keeps its internal passes (and helper presets that need
               shaders we may not have) in folders called "shaders"; only list the
               user-facing presets */
            if (depth < 6 && _stricmp(fd.cFileName, "shaders") != 0)
                scan_presets(path, depth + 1);
        } else if (n > 7 && _stricmp(fd.cFileName + n - 7, ".slangp") == 0 && M.npresets < MAX_PRESETS) {
            M.presets[M.npresets++] = _strdup(path);
        }
    } while (FindNextFileA(f, &fd));
    FindClose(f);
}

static void full_path(const char *in, char *out, size_t n)
{
    if (!in[0])
        out[0] = 0;
    else if (in[0] == '/' || in[1] == ':' || (in[0] == '\\' && in[1] == '\\'))
        strcpy_s(out, n, in);
    else
        _snprintf_s(out, n, _TRUNCATE, "%s\\%s", M.game_dir, in);
}

static const char *shader_path(void)
{
    if (M.shader >= 0 && M.shader < M.npresets)
        return M.presets[M.shader];
    return M.shader_custom;
}

/* ---- applying ---- */

static int effective_scale(void)
{
    /* CRT presets want the game's own resolution */
    if (shader_path()[0] && M.res == 0 && !M.down)
        return M.shader_game_res ? 1 : 0;
    return M.res;
}

/* Combat styles: presets of the aiming rows. The row shows the one the rows match, or Custom. */
static const struct {
    const char *name;
    int aim_free, lock_shoulder, aim_camera, walk_shoot, backjog, crosshair, assist, shcam, homing;
} STYLES[] = {
    { "Classic",   0, 0, 0, 0, 0, 0, 0, 0, HOMING_HIGH },
    { "Adventure", 0, 1, 0, 1, 1, 1, 0, 0, HOMING_LOW },
    { "Shooter",   1, 1, 1, 1, 1, 2, 1, 1, HOMING_OFF },
};
#define NSTYLES ((int)(sizeof STYLES / sizeof STYLES[0]))

static int style_index(void)
{
    int c;
    for (c = 0; c < NSTYLES; c++)
        if (STYLES[c].aim_free == M.aim_free && STYLES[c].lock_shoulder == M.lock_shoulder &&
            STYLES[c].aim_camera == M.aim_camera && STYLES[c].walk_shoot == M.walk_shoot &&
            STYLES[c].backjog == M.backjog && STYLES[c].crosshair == M.crosshair && STYLES[c].assist == M.assist &&
            STYLES[c].shcam == M.shcam && STYLES[c].homing == M.homing)
            return c;
    return -1;
}

static void style_set(int c)
{
    M.aim_free = STYLES[c].aim_free;
    M.lock_shoulder = STYLES[c].lock_shoulder;
    M.aim_camera = STYLES[c].aim_camera;
    M.walk_shoot = STYLES[c].walk_shoot;
    M.backjog = STYLES[c].backjog;
    M.crosshair = STYLES[c].crosshair;
    M.assist = STYLES[c].assist;
    M.shcam = STYLES[c].shcam;
    M.homing = STYLES[c].homing;
}

static void apply(int kind)
{
    switch (kind) {
    case IT_FPS:
        if (!M.start)
            rec_enable(M.fps);
        ini_int("video", "interp", M.fps);
        break;
    case IT_SHOWFPS:
        if (!M.start)
            fps_counter_set(M.showfps);
        ini_int("video", "show_fps", M.showfps);
        break;
    case IT_VSYNC:
        gfx_set_vsync(M.vsync);
        ini_int("video", "vsync", M.vsync);
        break;
    case IT_RES:
    case IT_MSAA:
    case IT_SHADER_RES:
        gfx_set_scene(effective_scale(), M.msaa);
        ini_int("video", "render_scale", M.res);
        ini_int("video", "msaa", M.msaa);
        ini_int("video", "shader_scale", M.shader_game_res);
        if (M.msaa > 1)
            note("Antialiasing hides depth from ReShade effects");
        break;
    case IT_SHADER: {
        const char *p = shader_path();
        char rel[MAX_PATH];
        size_t gl = strlen(M.game_dir);
        if (!gfx_set_shader(p) && p[0])
            note("That preset failed to load (see mml.log)");
        gfx_set_scene(effective_scale(), M.msaa);
        if (p[0] && _strnicmp(p, M.game_dir, gl) == 0 && p[gl] == '\\')
            strcpy_s(rel, sizeof rel, p + gl + 1);   /* inside the game folder: relative, so the folder can move */
        else
            strcpy_s(rel, sizeof rel, p);
        ini_str("video", "shader", rel);
        break;
    }
    case IT_DOWNSCALE:
        gfx_set_output_lines(M.down == 1 ? 480 : M.down == 2 ? 240 : 0);
        gfx_set_scene(effective_scale(), M.msaa);
        ini_int("video", "output_lines", M.down == 1 ? 480 : M.down == 2 ? 240 : 0);
        break;
    case IT_UPSCALE:
        gfx_set_nearest_upscale(M.nearest);
        ini_int("video", "nearest_upscale", M.nearest);
        break;
    case IT_TEXFILTER:
        gfx_set_anisotropy(M.texf == TEXF_NEAREST ? -1 : M.texf == TEXF_ANISO ? 16 : 0);
        ini_int("video", "nearest_textures", M.texf == TEXF_NEAREST);
        if (M.texf != TEXF_NEAREST)
            ini_int("video", "anisotropy", M.texf == TEXF_ANISO ? 16 : 0);
        break;
    case IT_FOG:
        if (!M.start)
            fog_set_mode(M.fog);
        ini_str("video", "fog", M.fog == FOG_OFF ? "off" : M.fog == FOG_LIGHT ? "light" : "original");
        break;
    case IT_LOD:
        if (!M.start)
            lod_set(M.lod_full, !GetPrivateProfileIntA("debug", "near_subdiv", 0, M.ini));
        ini_str("video", "lod", M.lod_full ? "full" : "original");
        break;
    case IT_HDTEX:
        if (!M.start) {
            texreplace_set_replace(M.hdtex);
            ddshim_reupload_textures();
        }
        ini_int("textures", "replace", M.hdtex);
        break;
    case IT_CAMSPEED:
    case IT_INVERT_X:
    case IT_INVERT_Y:
        if (!M.start)
            controls_camera(SPEEDS[M.cam_speed], SPEEDS[M.cam_speed], M.inv_x, M.inv_y, 0, 0);
        ini_int("controls", "camera_speed_x", SPEEDS[M.cam_speed]);
        ini_int("controls", "camera_speed_y", SPEEDS[M.cam_speed]);
        ini_int("controls", "invert_x", M.inv_x);
        ini_int("controls", "invert_y", M.inv_y);
        if (kind != IT_INVERT_Y)
            break;
        /* invert Y covers the mouse too */
        ini_int("controls", "mouse_invert_y", M.inv_y);
        /* fall through */
    case IT_MOUSE:
        if (!M.start)
            controls_mouse(MOUSE[M.mouse] > 0, MOUSE[M.mouse] > 0 ? MOUSE[M.mouse] : 100, M.inv_y);
        ini_int("controls", "mouse_keyboard", MOUSE[M.mouse] > 0);
        if (MOUSE[M.mouse] > 0)
            ini_int("controls", "mouse_speed", MOUSE[M.mouse]);
        break;
    case IT_RETICLE: {
        char hex[8];
        if (!M.start)
            lockon_set_color(reticle_rgb());
        _snprintf_s(hex, sizeof hex, _TRUNCATE, "%06X", reticle_rgb());
        ini_str("controls", "reticle_color", hex);
        break;
    }
    case IT_AIM:
    case IT_CROSSHAIR:
        if (!M.start)
            controls_aim(M.aim_camera, M.crosshair);
        ini_str("controls", "aim", M.aim_camera ? "camera" : "character");
        ini_str("controls", "crosshair", M.crosshair == 2 ? "always" : M.crosshair ? "1" : "0");
        break;
    case IT_AIMBTN:
        if (!M.start)
            controls_aim_button(M.aim_free);
        ini_str("controls", "aim_button", M.aim_free ? "free" : "lockon");
        break;
    case IT_MOVESHOOT:
        if (!M.start)
            controls_walk_shoot(M.walk_shoot);
        ini_int("controls", "walk_shoot", M.walk_shoot);
        break;
    case IT_BACKPEDAL:
        if (!M.start)
            controls_backpedal_style(M.backjog);
        ini_str("controls", "backpedal", M.backjog ? "jog" : "walk");
        break;
    case IT_ASSIST:
        if (!M.start)
            controls_aim_assist(M.assist);
        ini_int("controls", "aim_assist", M.assist);
        break;
    case IT_HOMING: {
        static const char *const names[] = { "off", "low", "high" };
        if (!M.start)
            homing_set(M.homing);
        ini_str("controls", "shot_homing", names[M.homing]);
        break;
    }
    case IT_SHCAM:
        if (!M.start)
            controls_camera_shoulder(M.shcam);
        ini_int("controls", "camera_shoulder", M.shcam);
        break;
    case IT_CAMFADE:
        if (!M.start)
            controls_camera_fade(M.camfade);
        ini_int("controls", "camera_fade", M.camfade);
        break;
    case IT_ANIMBLEND:
        if (!M.start)
            anim_blend_set(M.anim_blend);
        ini_int("video", "anim_blend", M.anim_blend);
        break;
    case IT_STYLE:   /* (change() already set the rows' values from the preset) */
        ini_int("controls", "combat_style_seen", 1);   /* (no more onboarding prompt or in-game notice) */
        apply(IT_AIMBTN);
        apply(IT_LOCKCAM);
        apply(IT_AIM);
        apply(IT_MOVESHOOT);
        apply(IT_BACKPEDAL);
        apply(IT_ASSIST);
        apply(IT_HOMING);
        apply(IT_SHCAM);
        break;
    case IT_LOCKCAM: {
        char side[16];
        GetPrivateProfileStringA("controls", "shoulder", "right", side, sizeof side, M.ini);   /* (the game keeps the side there) */
        if (!M.start)
            controls_lockon_camera(M.lock_shoulder, _stricmp(side, "left") == 0);
        ini_str("controls", "lockon_camera", M.lock_shoulder ? "shoulder" : "classic");
        break;
    }
    case IT_AIMSENS:
        if (!M.start)
            controls_aim_sensitivity(AIMSENS[M.aim_sens]);
        ini_int("controls", "aim_sensitivity", AIMSENS[M.aim_sens]);
        break;
    case IT_TRANSITION:
        if (!M.start)
            mml_set_transition_speed(TRANS[M.trans]);
        ini_int("general", "transition_speed", TRANS[M.trans]);
        break;
    case IT_HUD_SCALE: {
        char b[16];
        if (!M.start)
            display_set_hud_scale((float)HUD_SCALES[M.hud_scale] / 100.0f);
        _snprintf_s(b, sizeof b, _TRUNCATE, "%.2f", (float)HUD_SCALES[M.hud_scale] / 100.0f);
        ini_str("video", "hud_scale", b);
        break;
    }
    case IT_MUSIC_VOL:
        volume_set(VOL_MUSIC, MUSIC_VOLS[M.music_vol]);   /* (the start menu's music too) */
        ini_int("general", "music_volume", MUSIC_VOLS[M.music_vol]);
        break;
    case IT_SOUND_VOL:
        volume_set(VOL_SOUND, VOLS[M.sound_vol]);
        ini_int("general", "sound_volume", VOLS[M.sound_vol]);
        break;
    case IT_VOICE_VOL:
        volume_set(VOL_VOICE, VOLS[M.voice_vol]);
        ini_int("general", "voice_volume", VOLS[M.voice_vol]);
        break;
    case IT_TOUCH_OPACITY:
        ini_int("controls", "touch_opacity", TOUCH_OPACITIES[M.touch_op]);
        touch_load(M.ini);   /* (shown at once, the start menu too) */
        break;
    default:
        break;
    }
}

static int cycle(int v, int n, int dir)
{
    return (v + dir + n) % n;
}

static int nearest_index(const int *list, int n, int v)
{
    int i, best = 0;
    for (i = 0; i < n; i++)
        if (abs(list[i] - v) < abs(list[best] - v))
            best = i;
    return best;
}

static void change_item(const item *it, int dir);
static void cheat_warn_open(void);
static void cheat_panel_close(void);

static void change(int kind, int dir)
{
    switch (kind) {
    case IT_FPS: M.fps = cycle(M.fps, 3, dir); break;
    case IT_SHOWFPS: M.showfps = !M.showfps; break;
    case IT_VSYNC: M.vsync = !M.vsync; break;
    case IT_RES: M.res = cycle(M.res, 5, dir); break;
    case IT_MSAA: M.msaa = M.msaa == 1 ? (dir > 0 ? 4 : 8) : M.msaa == 4 ? (dir > 0 ? 8 : 1) : (dir > 0 ? 1 : 4); break;
    case IT_SHADER:
        /* -1 = off, then every preset found */
        M.shader = M.npresets ? cycle(M.shader + 1, M.npresets + 1, dir) - 1 : -1;
        M.shader_custom[0] = 0;
        break;
    case IT_SHADER_RES: M.shader_game_res = !M.shader_game_res; break;
    case IT_UPSCALE: M.nearest = !M.nearest; break;
    case IT_DOWNSCALE: M.down = cycle(M.down, 3, dir); break;
    case IT_TEXFILTER: M.texf = cycle(M.texf, 3, dir); break;
    case IT_FOG: M.fog = cycle(M.fog, 3, dir); break;
    case IT_LOD: M.lod_full = !M.lod_full; break;
    case IT_HDTEX: M.hdtex = !M.hdtex; break;
    case IT_CAMSPEED: M.cam_speed = cycle(M.cam_speed, 6, dir); break;
    case IT_INVERT_X: M.inv_x = !M.inv_x; break;
    case IT_INVERT_Y: M.inv_y = !M.inv_y; break;
    case IT_MOUSE: M.mouse = cycle(M.mouse, 6, dir); break;
    case IT_RETICLE: M.reticle = cycle(M.reticle, NRETICLES + (M.reticle_rgb != 0), dir); break;
    case IT_AIM: M.aim_camera = !M.aim_camera; break;
    case IT_LOCKCAM: M.lock_shoulder = !M.lock_shoulder; break;
    case IT_AIMSENS: M.aim_sens = cycle(M.aim_sens, 4, dir); break;
    case IT_TRANSITION: M.trans = cycle(M.trans, 4, dir); break;
    case IT_HUD_SCALE: M.hud_scale = cycle(M.hud_scale, 5, dir); break;
    case IT_TOUCH_OPACITY: M.touch_op = cycle(M.touch_op, NTOUCH_OP, dir); break;
    case IT_MUSIC_VOL: M.music_vol = cycle(M.music_vol, NMUSIC_VOL, dir); break;
    case IT_SOUND_VOL: M.sound_vol = cycle(M.sound_vol, NVOL, dir); break;
    case IT_VOICE_VOL: M.voice_vol = cycle(M.voice_vol, NVOL, dir); break;
    case IT_CROSSHAIR: M.crosshair = cycle(M.crosshair, 3, dir); break;
    case IT_AIMBTN: M.aim_free = !M.aim_free; break;
    case IT_MOVESHOOT: M.walk_shoot = !M.walk_shoot; break;
    case IT_BACKPEDAL: M.backjog = !M.backjog; break;
    case IT_ASSIST: M.assist = !M.assist; break;
    case IT_HOMING: M.homing = cycle(M.homing, 3, dir); break;
    case IT_SHCAM: M.shcam = !M.shcam; break;
    case IT_ANIMBLEND: M.anim_blend = !M.anim_blend; break;
    case IT_CAMFADE: M.camfade = !M.camfade; break;
    case IT_STYLE: {
        int c = style_index();
        c = c < 0 ? (dir > 0 ? 0 : NSTYLES - 1) : cycle(c, NSTYLES, dir);
        style_set(c);
        break;
    }
    default: return;
    }
    M.kick_dir = dir;
    M.kick_at = now_s();
    apply(kind);
}

/* the game menu's ways out, by holding a button (there is no row for them): back to the start
   menu, or close the game */
enum { HOLD_MENU = 1, HOLD_QUIT };
#define HOLD_S 1.5

static void leave_game(int kind)
{
    char home[MAX_PATH], *slash;
    if (kind == HOLD_QUIT) {
        log_printf("menu: quit game (held)");
        plat_quit();
        return;
    }
    strcpy_s(home, sizeof home, M.ini);   /* (the folder with mml.ini: the app's, with the start menu) */
    slash = strrchr(home, '\\');
    if (!slash)
        slash = strrchr(home, '/');
    if (slash)
        *slash = 0;
    log_printf("menu: back to the start menu (held)");
    WritePrivateProfileStringA("general", "menu_once", "1", M.ini);   /* (it shows even when set to Skip) */
    if (!plat_relaunch_menu(home)) {
        WritePrivateProfileStringA("general", "menu_once", NULL, M.ini);
        note("There is no start menu to go back to");
    }
}

/* the start menu's music from its beginning, with the version and soundtrack chosen now */
static void menu_music_again(void)
{
    char d[MAX_PATH];
    gamefiles_dir(M.game_dir, M.edition, d, sizeof d);
    menu_music_stop();
    menu_music_start(M.game_dir, d, M.ini);
}

static void change_item(const item *it, int dir)
{
    if (it->kind == IT_GF_EDITION) {
        M.edition = !M.edition;
        WritePrivateProfileStringA("general", "edition", M.edition ? "japanese" : "us", M.ini);
        M.kick_dir = dir;
        M.kick_at = now_s();
        return;
    }
    if (it->kind == IT_GF_MUSIC) {
        if (M.tk_state == TASK_RUNNING || gf_busy())
            return;
        if (M.ps1_built) {
            M.ps1_on = !M.ps1_on;
            WritePrivateProfileStringA("general", "music", M.ps1_on ? "playstation" : "original", M.ini);
            menu_music_again();
            M.kick_dir = dir;
            M.kick_at = now_s();
        } else if (dir > 0) {
            M.tk_kind = it->kind;
            M.tk_state = TASK_RUNNING;
            M.tk_progress = 0;
            M.tk_line[0] = 0;
            gamefiles_ps1music_begin(M.game_dir);
        }
        return;
    }
    if (it->kind == IT_GF_SUBS || it->kind == IT_GF_VOICES) {
        int subs = it->kind == IT_GF_SUBS;
        if (M.tk_state == TASK_RUNNING || gf_busy())
            return;
        if (subs ? M.subs_there : M.voices_built) {   /* there: on / off */
            if (subs) {
                M.subs_on = !M.subs_on;
                WritePrivateProfileStringA("general", "subtitles", M.subs_on ? "1" : "0", M.ini);
            } else {
                M.voices_jp = !M.voices_jp;
                WritePrivateProfileStringA("general", "voices", M.voices_jp ? "japanese" : "english", M.ini);
            }
            M.kick_dir = dir;
            M.kick_at = now_s();
        } else if (dir > 0 && !M.gf_ready[0]) {
            note("Import the US version first");
        } else if (dir > 0 && !subs && !M.gf_ready[1]) {
            note("Import the Japanese version first: the voices are built from it");
        } else if (dir > 0) {
            M.tk_kind = it->kind;
            M.tk_state = TASK_RUNNING;
            M.tk_progress = 0;
            M.tk_line[0] = 0;
            if (subs) {
                gamefiles_subtitles_begin(M.game_dir);
            } else {
                char jp[MAX_PATH];
                gamefiles_dir(M.game_dir, 1, jp, sizeof jp);
                gamefiles_voices_begin(M.game_dir, jp);
            }
        }
        return;
    }
    if (it->kind == IT_GF_US || it->kind == IT_GF_JP) {
        int image = dir < 0 && gamefiles_can_import_image();   /* (Left: from a disc image of the CD) */
        if (!gf_busy() && M.tk_state != TASK_RUNNING && (dir > 0 || image)) {
            char d[MAX_PATH], rock[MAX_PATH];
            _snprintf_s(rock, sizeof rock, _TRUNCATE, "%s\\ROCKMAN.EXE", M.game_dir);
            if (it->kind == IT_GF_US && GetFileAttributesA(rock) != INVALID_FILE_ATTRIBUTES) {
                /* (the app in a Rockman DASH folder: the US version's DAT would land on its own) */
                note("This app's folder is your Rockman DASH folder: for the US version too, install the "
                     "app into a folder of its own");
                return;
            }
            M.gf_jp = it->kind == IT_GF_JP;
            M.gf_state = IMPORT_PICKING;
            M.gf_line[0] = 0;
            gamefiles_dir(M.game_dir, M.gf_jp, d, sizeof d);
            M.gf_image = image;
            if (image)
                gamefiles_import_image_begin(d, M.gf_jp);
            else
                gamefiles_import_begin(d, M.gf_jp);
        }
        return;
    }
    if (it->kind == IT_CHEATS) {   /* off -> on asks first (the warning); on -> off at once */
        if (cheats_enabled()) {
            cheats_set_enabled(0);
            cheat_panel_close();
        } else {
            cheat_warn_open();
        }
        return;
    }
    if (it->kind == IT_UP_VERSION || it->kind == IT_UP_LATEST)
        return;
    if (it->kind == IT_UP_ACTION) {
        if (dir <= 0)
            return;
        if (M.up_state == UPD_AVAILABLE || M.up_state == UPD_READY) {
            update_install_begin();
        } else if (M.up_state != UPD_CHECKING && M.up_state != UPD_DOWNLOADING && M.up_state != UPD_INSTALLING) {
            M.up_manual = 1;
            update_check_begin();
        }
        M.up_started = 1;
        return;
    }
    if (it->kind == IT_KEY) {
        if (dir > 0) {
            M.cap = item_index(it) + 1;
            M.cap_armed = 0;
        }
        return;
    }
    if (it->kind == IT_KEY_RESET) {
        if (dir > 0) {
            size_t k;
            for (k = 0; k < sizeof KEY_DEFS / sizeof KEY_DEFS[0]; k++)
                WritePrivateProfileStringA("controls", KEY_DEFS[k].key, KEY_DEFS[k].def, M.ini);
            note("Every key is back to its default");
        }
        return;
    }
    if (it->kind != IT_CHOICE) {
        change(it->kind, dir);
        return;
    }
    M.chv[item_index(it)] = cycle(M.chv[item_index(it)], it->nch, dir);
    choice_write(it, M.chv[item_index(it)]);
    M.kick_dir = dir;
    M.kick_at = now_s();
}

static void value_text(int kind, char *out, size_t n)
{
    static const char *RES[] = { "Native", "1x (480p)", "2x (960p)", "3x (1440p)", "4x (1920p)" };
    static const char *FOG[] = { "Original", "Reduced", "Off" };
    switch (kind) {
    case IT_FPS:
        strcpy_s(out, n, M.fps == 2 ? (!M.start && rec_enabled() && rec_rate_hz() < 120 ? "120 fps (60 here)" : "120 fps (experimental)")
                         : M.fps ? "60 fps (interpolated)" : "30 fps (original)");
        break;
    case IT_SHOWFPS: strcpy_s(out, n, M.showfps ? "On" : "Off"); break;
    case IT_CHEATS: strcpy_s(out, n, cheats_enabled() ? "On" : "Off"); break;
    case IT_VSYNC: strcpy_s(out, n, M.vsync ? "On" : "Off"); break;
    case IT_RES: strcpy_s(out, n, RES[M.res]); break;
    case IT_MSAA: strcpy_s(out, n, M.msaa > 1 ? (M.msaa == 4 ? "MSAA 4x" : "MSAA 8x") : "Off"); break;
    case IT_SHADER: {
        const char *p = shader_path(), *b = strrchr(p, '\\');
        if (!p[0]) {
            strcpy_s(out, n, "Off");
            break;
        }
        strcpy_s(out, n, b ? b + 1 : p);
        if (strlen(out) > 7)
            out[strlen(out) - 7] = 0;   /* drop .slangp */
        break;
    }
    case IT_SHADER_RES: strcpy_s(out, n, M.shader_game_res ? "Native (480p)" : "Output"); break;
    case IT_DOWNSCALE: strcpy_s(out, n, M.down == 1 ? "480p" : M.down == 2 ? "240p" : "Off"); break;
    case IT_UPSCALE: strcpy_s(out, n, M.nearest ? "Nearest neighbor" : "Bilinear"); break;
    case IT_TEXFILTER:
        strcpy_s(out, n, M.texf == TEXF_NEAREST ? "Nearest neighbor" : M.texf == TEXF_ANISO ? "Anisotropic 16x" : "Bilinear");
        break;
    case IT_FOG: strcpy_s(out, n, FOG[M.fog]); break;
    case IT_LOD: strcpy_s(out, n, M.lod_full ? "Maximum" : "Original"); break;
    case IT_HDTEX: strcpy_s(out, n, M.hdtex ? "On" : "Off"); break;
    case IT_CAMSPEED: _snprintf_s(out, n, _TRUNCATE, "%d%%", SPEEDS[M.cam_speed]); break;
    case IT_INVERT_X: strcpy_s(out, n, M.inv_x ? "On" : "Off"); break;
    case IT_INVERT_Y: strcpy_s(out, n, M.inv_y ? "On" : "Off"); break;
    case IT_MOUSE:
        if (MOUSE[M.mouse])
            _snprintf_s(out, n, _TRUNCATE, "%d%%", MOUSE[M.mouse]);
        else
            strcpy_s(out, n, "Off");
        break;
    case IT_RETICLE:
        if (M.reticle < NRETICLES)
            strcpy_s(out, n, RETICLES[M.reticle].name);
        else
            _snprintf_s(out, n, _TRUNCATE, "Custom (%06X)", M.reticle_rgb);
        break;
    case IT_AIM: strcpy_s(out, n, M.aim_camera ? "Camera" : "Character"); break;
    case IT_LOCKCAM: strcpy_s(out, n, M.lock_shoulder ? "Over the shoulder" : "Classic"); break;
    case IT_AIMSENS: _snprintf_s(out, n, _TRUNCATE, "%d%%", AIMSENS[M.aim_sens]); break;
    case IT_HUD_SCALE: _snprintf_s(out, n, _TRUNCATE, "%d%%", HUD_SCALES[M.hud_scale]); break;
    case IT_TOUCH_OPACITY: _snprintf_s(out, n, _TRUNCATE, "%d%%", TOUCH_OPACITIES[M.touch_op]); break;
    case IT_MUSIC_VOL:
        if (MUSIC_VOLS[M.music_vol])
            _snprintf_s(out, n, _TRUNCATE, "%d%%", MUSIC_VOLS[M.music_vol]);
        else
            strcpy_s(out, n, "Off");
        break;
    case IT_SOUND_VOL:
    case IT_VOICE_VOL: {
        int v = VOLS[kind == IT_SOUND_VOL ? M.sound_vol : M.voice_vol];
        if (v)
            _snprintf_s(out, n, _TRUNCATE, "%d%%", v);
        else
            strcpy_s(out, n, "Off");
        break;
    }
    case IT_TRANSITION:
        if (TRANS[M.trans] == 1)
            strcpy_s(out, n, "Original");
        else
            _snprintf_s(out, n, _TRUNCATE, "%dx faster", TRANS[M.trans]);
        break;
    case IT_CROSSHAIR: strcpy_s(out, n, M.crosshair == 2 ? "Always" : M.crosshair ? "While aiming" : "Off"); break;
    case IT_AIMBTN: strcpy_s(out, n, M.aim_free ? "Free aim" : "Lock-on"); break;
    case IT_MOVESHOOT: strcpy_s(out, n, M.walk_shoot ? "On" : "Off"); break;
    case IT_BACKPEDAL: strcpy_s(out, n, M.backjog ? "Jog" : "Walk"); break;
    case IT_ASSIST: strcpy_s(out, n, M.assist ? "On" : "Off"); break;
    case IT_HOMING: strcpy_s(out, n, M.homing == HOMING_HIGH ? "High" : M.homing == HOMING_LOW ? "Low" : "Off"); break;
    case IT_SHCAM: strcpy_s(out, n, M.shcam ? "Over the shoulder" : "Behind"); break;
    case IT_ANIMBLEND: strcpy_s(out, n, M.anim_blend ? "On" : "Off"); break;
    case IT_CAMFADE: strcpy_s(out, n, M.camfade ? "On" : "Off"); break;
    case IT_STYLE: {
        int c = style_index();
        strcpy_s(out, n, c < 0 ? "Custom" : STYLES[c].name);
        break;
    }
    case IT_GF_EDITION: strcpy_s(out, n, M.edition ? "Rockman DASH (JP)" : "Mega Man Legends (US)"); break;
    case IT_KEY_RESET: strcpy_s(out, n, "Reset"); break;
    case IT_GF_US:
    case IT_GF_JP: {
        int k = kind == IT_GF_JP;
        if (gf_busy() && M.gf_jp == k && M.gf_state == IMPORT_COPYING)
            _snprintf_s(out, n, _TRUNCATE, "Copying %d%%", (int)(M.gf_progress * 100));
        else if (gf_busy() && M.gf_jp == k)
            strcpy_s(out, n, M.gf_image ? "Choosing a disc image" : "Choosing a folder");
        else
            strcpy_s(out, n, M.gf_ready[k] ? "Ready" : "Not imported");
        break;
    }
    case IT_GF_SUBS:
        if (M.tk_state == TASK_RUNNING && M.tk_kind == kind)
            strcpy_s(out, n, "Downloading");
        else
            strcpy_s(out, n, !M.subs_there ? "Not downloaded" : M.subs_on ? "On" : "Off");
        break;
    case IT_GF_VOICES:
        if (M.tk_state == TASK_RUNNING && M.tk_kind == kind)
            _snprintf_s(out, n, _TRUNCATE, "Building %d%%", (int)(M.tk_progress * 100));
        else
            strcpy_s(out, n, !M.voices_built ? "Not built" : M.voices_jp ? "Japanese" : "English");
        break;
    case IT_GF_MUSIC:
        if (M.tk_state == TASK_RUNNING && M.tk_kind == kind) {
            if (M.tk_progress > 0)
                _snprintf_s(out, n, _TRUNCATE, "Making it %d%%", (int)(M.tk_progress * 100));
            else
                strcpy_s(out, n, "Choosing a disc");
        } else
            strcpy_s(out, n, M.ps1_built && M.ps1_on ? "PlayStation" : M.music_mod[M.edition] ? "Unfinished Business" : "Original");
        break;
    case IT_UP_ACTION:
        switch (M.up_state) {
        case UPD_AVAILABLE: _snprintf_s(out, n, _TRUNCATE, "Install %s", M.up_ver); break;
        case UPD_READY: strcpy_s(out, n, "Install"); break;
        case UPD_UPTODATE: strcpy_s(out, n, "Check again"); break;
        case UPD_FAILED: strcpy_s(out, n, "Try again"); break;
        case UPD_CHECKING:
        case UPD_DOWNLOADING:
        case UPD_INSTALLING: strcpy_s(out, n, "Busy"); break;
        default: strcpy_s(out, n, "Check now"); break;
        }
        break;
    case IT_UP_VERSION: strcpy_s(out, n, update_current()); break;
    case IT_UP_LATEST:
        switch (M.up_state) {
        case UPD_CHECKING: strcpy_s(out, n, "Checking"); break;
        case UPD_UPTODATE: strcpy_s(out, n, "Up to date"); break;
        case UPD_AVAILABLE:
        case UPD_READY: strcpy_s(out, n, M.up_ver); break;
        case UPD_DOWNLOADING: _snprintf_s(out, n, _TRUNCATE, "Downloading %d%%", (int)(M.up_progress * 100)); break;
        case UPD_INSTALLING: strcpy_s(out, n, "Installing"); break;
        case UPD_FAILED: strcpy_s(out, n, "Failed"); break;
        default: strcpy_s(out, n, "Not checked"); break;
        }
        break;
    default: out[0] = 0; break;
    }
}

/* on/off rows get a status light; stepped ones an energy gauge */
static int toggle_state(int kind)
{
    switch (kind) {
    case IT_GF_US:
    case IT_GF_JP: return gf_busy() && M.gf_jp == (kind == IT_GF_JP) ? -1 : M.gf_ready[kind == IT_GF_JP];
    case IT_GF_SUBS: return M.tk_state == TASK_RUNNING && M.tk_kind == kind ? -1 : M.subs_there ? M.subs_on : 0;
    case IT_GF_VOICES: return M.tk_state == TASK_RUNNING && M.tk_kind == kind ? -1 : M.voices_built && M.voices_jp;
    case IT_GF_MUSIC: return M.tk_state == TASK_RUNNING && M.tk_kind == kind ? -1 : M.ps1_built && M.ps1_on;
    case IT_CHEATS: return cheats_enabled();
    case IT_VSYNC: return M.vsync;
    case IT_SHOWFPS: return M.showfps;
    case IT_HDTEX: return M.hdtex;
    case IT_INVERT_X: return M.inv_x;
    case IT_INVERT_Y: return M.inv_y;
    default: return -1;
    }
}

static int gauge(int kind, int *total)
{
    switch (kind) {
    case IT_CAMSPEED: *total = 6; return M.cam_speed + 1;
    case IT_MOUSE: *total = 5; return M.mouse;
    case IT_TRANSITION: *total = 3; return M.trans;
    case IT_HUD_SCALE: *total = 4; return 4 - M.hud_scale;
    case IT_TOUCH_OPACITY: *total = NTOUCH_OP; return M.touch_op + 1;   /* (the faintest still shows a cell) */
    case IT_MUSIC_VOL: *total = 10; return MUSIC_VOLS[M.music_vol] >= 100 ? 10 : M.music_vol;   /* (100% fills it) */
    case IT_SOUND_VOL: *total = 10; return M.sound_vol;
    case IT_VOICE_VOL: *total = 10; return M.voice_vol;
    case IT_MSAA: *total = 2; return M.msaa == 1 ? 0 : M.msaa == 4 ? 1 : 2;
    case IT_GF_US:
    case IT_GF_JP:
        if (M.gf_state != IMPORT_COPYING || M.gf_jp != (kind == IT_GF_JP))
            return -1;
        *total = 10;
        return (int)(M.gf_progress * 10 + 0.5f);
    case IT_GF_VOICES:
    case IT_GF_MUSIC:
        if (M.tk_state != TASK_RUNNING || M.tk_kind != kind)
            return -1;
        *total = 10;
        return (int)(M.tk_progress * 10 + 0.5f);
    case IT_UP_LATEST:
        if (M.up_state != UPD_DOWNLOADING)
            return -1;
        *total = 10;
        return (int)(M.up_progress * 10 + 0.5f);
    default: return -1;
    }
}

/* ---- drawing ---- */

static float dpad_glyph(float x, float cy, float s)
{
    float t = s * 0.36f;
    gfx_ui_rect(x + (s - t) / 2, cy - s / 2, t, s, ui_col(0xFF2B3A50));
    gfx_ui_rect(x, cy - t / 2, s, t, ui_col(0xFF2B3A50));
    gfx_ui_rect(x + (s - t) / 2 + t * 0.25f, cy - s / 2 + t * 0.15f, t * 0.5f, t * 0.6f, ui_col(0xFF9FB3C8));
    gfx_ui_rect(x + (s - t) / 2 + t * 0.25f, cy + s / 2 - t * 0.75f, t * 0.5f, t * 0.6f, ui_col(0xFF9FB3C8));
    return s;
}

/* word-wrapped help text (draw 0: only measured); returns the height used */
static float wrap_text(float x, float y, float maxw, const char *s, uint32_t col, float scale, int draw)
{
    char buf[256];
    float lh = gfx_ui_font_line(UI_FONT_BODY, scale) * 1.05f, yy = y;
    while (*s) {
        int n = 0, last_space = -1, last_soft = -1;
        while (s[n] && s[n] != '\n') {   /* (a line break ends the line) */
            buf[n] = s[n];
            buf[n + 1] = 0;
            if (s[n] == ' ')
                last_space = n;
            if (gfx_ui_font_width(UI_FONT_BODY, buf, scale) > maxw && n > 0) {
                /* at the last space; a word wider than the line (a web address): after its last / or -,
                   else where it runs out */
                n = last_space > 0 ? last_space : last_soft > 0 ? last_soft + 1 : n;
                break;
            }
            if (s[n] == '/' || s[n] == '-')
                last_soft = n;
            if (++n >= (int)sizeof buf - 2)
                break;
        }
        buf[n] = 0;
        if (draw)
            ui_text(x, yy, buf, col, scale);
        yy += lh;
        s += n;
        if (*s == '\n')
            s++;
        else
            while (*s == ' ')
                s++;
    }
    return yy - y;
}

/* A release's text (its GitHub notes, Markdown) made short for the update rows: the first line
 * (the summary), then the items of its "## In short" list, or without one, the bold titles of the
 * top-level points under "## New" and "## Fixes" (at most 6, one line each). Markdown marks
 * (**, `, links) are dropped, and characters the menu font lacks (curly quotes, dashes) made plain. */
static void md_plain(const char *a, const char *b, char *out, size_t n)
{
    size_t o = 0;
    const char *start = a;
    while (a < b && o + 1 < n) {
        unsigned char c = (unsigned char)*a;
        if (c == '*' || c == '`' || c == '[' || c == ']') {
            a++;
            continue;
        }
        if (c == '(' && a > start && a[-1] == ']') {   /* (a link's address: skipped) */
            while (a < b && *a != ')')
                a++;
            a++;
            continue;
        }
        if (c == 0xE2 && a + 2 < b && (unsigned char)a[1] == 0x80) {   /* U+2010..U+201F, U+2026 */
            unsigned char d = (unsigned char)a[2];
            const char *r = d == 0x98 || d == 0x99 ? "'" : d == 0x9C || d == 0x9D ? "\"" : d == 0xA6 ? "..." : "-";
            while (*r && o + 1 < n)
                out[o++] = *r++;
            a += 3;
            continue;
        }
        if (c >= 0x80) {   /* other non-ASCII: dropped */
            a++;
            continue;
        }
        out[o++] = (char)c;
        a++;
    }
    while (o && out[o - 1] == ' ')
        o--;
    out[o] = 0;
}

static void short_notes(const char *md, char *out, size_t n)
{
    const char *p = md, *eol;
    char line[200];
    int section = 0, items = 0, in_short = strstr(md, "## In short") != NULL;   /* section: 1 listed */
    size_t o = 0;
    out[0] = 0;
    for (; *p; p = *eol ? eol + 1 : eol) {
        const char *a = p, *b;
        eol = strchr(p, '\n');
        if (!eol)
            eol = p + strlen(p);
        b = eol;
        while (b > a && (b[-1] == '\r' || b[-1] == ' '))
            b--;
        if (a == b)
            continue;
        if (a[0] == '#') {
            if (in_short)
                section = strncmp(a, "## In short", 11) == 0;
            else
                section = strncmp(a, "## New", 6) == 0 || strncmp(a, "## Fix", 6) == 0;
            continue;
        }
        if (!out[0] && !o && section == 0 && a[0] != '|' && a[0] != '-' && a[0] != '*') {   /* the summary */
            md_plain(a, b, line, sizeof line);
            o = (size_t)_snprintf_s(out, n, _TRUNCATE, "%s", line);
            continue;
        }
        if (!section || items >= 6 || !(a[0] == '-' && a[1] == ' '))
            continue;   /* (only top-level points: indented ones start with spaces) */
        a += 2;
        if (!in_short && a[0] == '*' && a[1] == '*') {   /* the bold title */
            const char *e = strstr(a + 2, "**");
            if (e && e < b)
                b = e;
        }
        md_plain(a, b, line, sizeof line);
        if (line[0]) {
            size_t len = strlen(line);
            if (len && line[len - 1] == '.')
                line[--len] = 0;
            o += (size_t)_snprintf_s(out + o, n - o, _TRUNCATE, "%s- %s", o ? "\n" : "", line);
            items++;
        }
    }
}

static float g_help_h = 1e9f;   /* the room the help has (set where it is drawn) */

/* help text, smaller where it would run past its room */
static float wrapped(float x, float y, float maxw, const char *s, uint32_t col, float scale)
{
    while (scale > 0.5f && wrap_text(x, y, maxw, s, col, scale, 0) > g_help_h)
        scale -= 0.03f;
    return wrap_text(x, y, maxw, s, col, scale, 1);
}

/* the items a page shows here, in order (list may be NULL); their count */
/* a help text with its OK_KEY marks as the button the player uses now */
static void button_words(const char *src, char *out, size_t n)
{
    char tmp[1024];
    const char *key = M.pad_ui ? PT_A : "Space";
    size_t o = 0, k;
    for (; *src && o + 1 < sizeof tmp; src++) {
        if (*src == OK_KEY[0]) {
            for (k = 0; key[k] && o + 1 < sizeof tmp; k++)
                tmp[o++] = key[k];
        } else
            tmp[o++] = *src;
    }
    tmp[o] = 0;
    pad_expand(tmp, out, (unsigned)n);   /* (and every button by the controller's names) */
}

/* an item's name as shown: the BUTTONS page's rows are named by the controller's buttons */
static const char *item_label(const item *it)
{
    static char buf[4][64];
    static int k;
    const char *p;
    for (p = it->label; *p; p++)
        if ((unsigned char)*p < 0x20)
            break;
    if (!*p)
        return it->label;
    k = (k + 1) & 3;
    pad_expand(it->label, buf[k], sizeof buf[k]);
    return buf[k];
}

static int page_list(int page, int *list)
{
    int i, n = 0;
    for (i = 0; i < NITEMS; i++)
        if (g_items[i].page == page && (!g_items[i].plat || (g_items[i].plat & PL_HERE)) &&
            !(M.start && !update_can() &&   /* (RecompLauncher updates the app: only the version stays) */
              (g_items[i].kind == IT_UP_ACTION || g_items[i].kind == IT_UP_LATEST ||
               (g_items[i].kind == IT_CHOICE && g_items[i].ch == CH_UPDATES))) &&
            !(g_items[i].kind == IT_CHOICE && g_items[i].ch == CH_MAGAZINE && !M.gf_ready[1])) {   /* (its art comes from there) */
            if (list)
                list[n] = i;
            n++;
        }
    return n;
}

static int list_pos(const int *list, int n, int item)
{
    int i;
    for (i = 0; i < n; i++)
        if (list[i] == item)
            return i;
    return 0;
}

static float g_value_room = 9;   /* the widest a value gets, in body lines (the wide start menu: more) */

static void draw_value(const item *it, float vx, float cy, float u, int selected, double t)
{
    char v[MAX_PATH];
    float sc = 0.86f, th = gfx_ui_font_line(UI_FONT_BODY, sc), x = vx, kick = 0, aw = u * 0.42f;
    int on = toggle_state(it->kind), total = 0, filled = gauge(it->kind, &total);
    if (it->kind == IT_CHOICE)
        strcpy_s(v, sizeof v, it->ch[M.chv[item_index(it)]].label);
    else if (it->kind == IT_KEY && M.cap == item_index(it) + 1)
        strcpy_s(v, sizeof v, "Press a key");   /* (the help line says how to give up) */
    else if (it->kind == IT_KEY) {   /* its key(s): "W / Up" */
        char a[32], b[32];
        key_get(it, a, b, sizeof a);
        if (b[0])
            _snprintf_s(v, sizeof v, _TRUNCATE, "%s / %s", menu_key_label(a), menu_key_label(b));
        else
            strcpy_s(v, sizeof v, a[0] ? menu_key_label(a) : "None");
    } else
        value_text(it->kind, v, sizeof v);
    if (selected) {
        double since = t - M.kick_at;
        if (since < 0.18)
            kick = (float)(1 - since / 0.18) * u * 0.22f;
        ui_arrow(x - aw / 2 + (M.kick_dir > 0 ? kick : 0), cy, aw, 1, COL_YELLOW);
        x -= aw + u * 0.35f;
    }
    if (filled >= 0) {   /* energy cells, filled from the left */
        float cw = u * 0.36f, ch = u * 0.62f, gap = u * 0.1f, gx;
        int i;
        x -= total * (cw + gap) - gap;
        gx = x;
        for (i = 0; i < total; i++) {
            float sx = gx + i * (cw + gap);
            if (i < filled) {
                ui_slant(sx, cy - ch / 2, cw, ch, ch * 0.25f, COL_GREEN_HI, COL_GREEN_LO);
            } else {
                ui_slant(sx, cy - ch / 2, cw, ch, ch * 0.25f, 0xFF2A3E5A, 0xFF1C2C44);
            }
        }
        x -= u * 0.4f;
    }
    if (on >= 0) {   /* status light */
        float r = u * 0.2f;
        x -= r * 2;
        if (on) {
            gfx_ui_circle(x + r, cy, r * 2.0f, ui_col(0x3062F06E));
            gfx_ui_circle(x + r, cy, r, ui_col(0xFF62F06E));
            gfx_ui_circle(x + r * 0.75f, cy - r * 0.3f, r * 0.35f, ui_col(0xC0FFFFFF));
        } else {
            gfx_ui_circle(x + r, cy, r, ui_col(0xFF3A4656));
        }
        x -= u * 0.3f;
    }
    if (it->kind == IT_RETICLE) {   /* a little lock-on marker in that colour */
        float r = u * 0.3f;
        uint32_t c = 0xFF000000 | reticle_rgb();
        x -= r * 2;
        gfx_ui_ring(x + r, cy, r, r * 0.25f, ui_col(c));
        ui_line(x + r, cy - r * 1.5f, x + r, cy - r * 0.6f, r * 0.25f, c);
        ui_line(x + r, cy + r * 0.6f, x + r, cy + r * 1.5f, r * 0.25f, c);
        ui_line(x - r * 0.5f, cy, x + r * 0.4f, cy, r * 0.25f, c);
        ui_line(x + r * 1.6f, cy, x + r * 2.5f, cy, r * 0.25f, c);
        x -= u * 0.45f;
    }
    if (it->kind == IT_SHADER && M.shader >= 0) {   /* preset number, small */
        char cnt[32];
        _snprintf_s(cnt, sizeof cnt, _TRUNCATE, "%d/%d", M.shader + 1, M.npresets);
        x -= gfx_ui_font_width(UI_FONT_BODY, cnt, 0.6f);
        ui_text(x, cy - gfx_ui_font_line(UI_FONT_BODY, 0.6f) / 2 + u * 0.04f, cnt, COL_DIM, 0.6f);
        x -= u * 0.3f;
    }
    {
        /* long preset names: trim from the end so they fit */
        float maxw = u * g_value_room;
        size_t n = strlen(v);
        while (n > 4 && gfx_ui_font_width(UI_FONT_BODY, v, sc) > maxw) {
            v[--n] = 0;
            v[n - 1] = v[n - 2] = '.';
        }
    }
    x -= gfx_ui_font_width(UI_FONT_BODY, v, sc);
    ui_text(x, cy - th / 2, v, selected ? 0xFFFFFFFF : (on == 0 ? COL_DIM : COL_TEXT), sc);
    if (selected)
        ui_arrow(x - u * 0.35f - aw / 2 - (M.kick_dir < 0 ? kick : 0), cy, aw, -1, COL_YELLOW);
}

static void draw_start_backdrop(float w, float h, float u, double t, int title);
static int selectable(int item);

/* ---- the start menu on a wide screen ----
   A small title at the top left, the page tabs across, the settings in a box on the left and the
   selected one's details in a box on the right (its full description, its choices, what a task is
   doing), the PLAY button under the details. Narrow screens keep the one-panel layout (draw). */

/* a box in the menu's style: the panel, its edges, the yellow brackets on two corners */
static void start_box(float x, float y, float w, float h, float u, float cut)
{
    float b = u * 0.6f, th = u * 0.1f, o = u * 0.02f;
    int i;
    ui_panel(x + u * 0.2f, y + u * 0.25f, w, h, cut, 0x60000000, 0x60000000);   /* drop shadow */
    ui_panel(x, y, w, h, cut, COL_PANEL_TOP, COL_PANEL_BOT);
    for (i = 0; i < (int)(h / 3); i++)   /* faint scanlines */
        gfx_ui_rect(x + (i * 3 > h - cut ? cut * (1 - (h - i * 3) / cut) : 0), y + i * 3,
                    w - (i * 3 < cut ? cut - i * 3 : 0) - (i * 3 > h - cut ? cut * (1 - (h - i * 3) / cut) : 0),
                    1, ui_col(0x0C000000));
    ui_panel_edge(x, y, w, h, cut, u * 0.08f, COL_EDGE);
    ui_panel_edge(x + u * 0.16f, y + u * 0.16f, w - u * 0.32f, h - u * 0.32f, cut * 0.85f, 1.0f, 0x405CC8FF);
    ui_line(x - o, y + b, x - o, y - o - th / 2, th, COL_YELLOW);
    ui_line(x - o - th / 2, y - o, x + b, y - o, th, COL_YELLOW);
    ui_line(x + w + o, y + h - b, x + w + o, y + h + o + th / 2, th, COL_YELLOW);
    ui_line(x + w + o + th / 2, y + h + o, x + w - b, y + h + o, th, COL_YELLOW);
}

/* the title at the top left: a Mega Man blue band with a yellow rule, the project's name beside */
static float start_title(float x, float y, float u, double t)
{
    const char *title = "MEGA MAN LEGENDS", *sub = "MODERNIZATION PROJECT";
    float ts = 0.8f, tw = gfx_ui_font_width(UI_FONT_DISPLAY, title, ts), band = u * 1.7f, bw = tw + u * 1.6f;
    float sweep = (float)fmod(t, 4.0) / 0.7f;
    ui_slant(x, y, bw, band, band * 0.4f, COL_BLUE, COL_BLUE_DARK);
    if (sweep < 1)   /* a glint across the band now and then */
        ui_slant(x + sweep * bw, y, band * 0.5f, band, band * 0.4f, 0x00FFFFFF, 0x40FFFFFF);
    gfx_ui_rect(x, y + band - u * 0.09f, bw - band * 0.3f, u * 0.09f, ui_col(COL_YELLOW));
    ui_text_outlined(UI_FONT_DISPLAY, x + u * 0.6f, y + (band - gfx_ui_font_line(UI_FONT_DISPLAY, ts)) / 2 - u * 0.05f,
                     title, 0xFFFFFFFF, 0xFF9EE2FF, ts, u * 0.06f, 0xFF061226);
    gfx_ui_font_text(UI_FONT_DISPLAY, x + bw + u * 0.3f, y + band - gfx_ui_font_line(UI_FONT_DISPLAY, 0.42f) - u * 0.12f,
                     sub, ui_col(0xFF8FD3FF), ui_col(0xFF8FD3FF), 0.42f);
    return band;
}

/* a section heading in the settings list */
static void start_section(float x, float y, float w, float rowh, float u, const char *label)
{
    float ls = 0.48f, lh = gfx_ui_font_line(UI_FONT_DISPLAY, ls), lw = gfx_ui_font_width(UI_FONT_DISPLAY, label, ls);
    float cy = y + rowh * 0.62f;
    gfx_ui_font_text(UI_FONT_DISPLAY, x, cy - lh / 2, label, ui_col(COL_YELLOW), ui_col(COL_YELLOW_LO), ls);
    gfx_ui_hgrad(x + lw + u * 0.4f, cy, w - lw - u * 0.4f, 1.5f, ui_col(0x805CC8FF), ui_col(0x005CC8FF));
}

/* the PLAY button (Start, or A with the focus on it) */
static void start_play(float x, float y, float w, float h, float u, double t)
{
    float pulse = 0.5f + 0.5f * sinf((float)t * 5.0f), lw = gfx_ui_font_width(UI_FONT_DISPLAY, "PLAY", 0.8f);
    float lh = gfx_ui_font_line(UI_FONT_DISPLAY, 0.8f), kh = u * 0.62f, gap = u * 0.6f, capw, lx;
    const char *cap = M.pad_ui ? "Start" : "Enter";
    /* the label and its key cap, centred together */
    capw = ui_key_cap_width(kh, cap);
    lx = x + (w - lw - gap - capw) / 2;
    if (M.on_play) {
        ui_slant(x - u * 0.12f, y - u * 0.12f, w + u * 0.24f, h + u * 0.24f, h * 0.45f,
                 ui_with_alpha(COL_YELLOW, 0.35f + 0.35f * pulse), 0x00FFD23A);
        ui_slant(x, y, w, h, h * 0.4f, COL_YELLOW, COL_YELLOW_LO);
        ui_arrow(x - u * 0.45f + sinf((float)t * 6.0f) * u * 0.08f, y + h / 2, u * 0.45f, 1, COL_YELLOW);
        gfx_ui_font_text(UI_FONT_DISPLAY, lx, y + (h - lh) / 2, "PLAY", ui_col(COL_NAVY),
                         ui_col(COL_NAVY), 0.8f);
    } else {
        ui_slant(x, y, w, h, h * 0.4f, COL_BLUE, COL_BLUE_DARK);
        gfx_ui_font_text(UI_FONT_DISPLAY, lx, y + (h - lh) / 2, "PLAY", ui_col(COL_YELLOW),
                         ui_col(COL_YELLOW_LO), 0.8f);
    }
    ui_key_cap(lx + lw + gap, y + h / 2, kh, cap);
}

/* a progress bar (0..1) */
static void start_bar(float x, float y, float w, float u, float f)
{
    if (f < 0)
        f = 0;
    if (f > 1)
        f = 1;
    gfx_ui_rect(x, y, w, u * 0.22f, ui_col(0xFF16304F));
    gfx_ui_rect(x, y, w * f, u * 0.22f, ui_col(COL_YELLOW));
}

static void draw_start(int w, int h, float u, double t, float dt)
{
    float m = u * 1.1f, x0 = m, x1 = (float)w - m, pad = u * 0.8f, cut = u * 0.8f;
    float tab_h = u * 1.35f, foot_h = u * 1.4f, rowh = u * 1.45f;
    float title_h, tabs_y, body_y, body_b, lx, lw, dx, dw, bh, rows_y, play_h = u * 1.9f;
    int list[MAX_ITEMS], n, i, shown_n, pos;
    draw_start_backdrop((float)w, (float)h, u, t, 0);
    title_h = start_title(x0, u * 0.7f, u, t);
    /* tabs */
    tabs_y = u * 0.7f + title_h + u * 0.6f;
    {
        float cy = tabs_y + tab_h / 2, kh = u * 0.62f, slant = tab_h * 0.35f, tw, tx, capw;
        capw = ui_key_cap(x0, cy, kh, M.pad_ui ? "LB" : "Q");
        tx = x0 + capw + u * 0.35f;
        tw = (x1 - tx - capw - u * 0.35f) / NPAGES;
        if (tw > u * 7.5f)
            tw = u * 7.5f;
        for (i = 0; i < NPAGES; i++) {
            float ls = 0.5f, room = tw - slant - u * 0.4f, sx = tx + i * tw, lw2, lh;
            lw2 = gfx_ui_font_width(UI_FONT_DISPLAY, PAGES[i], ls);
            if (lw2 > room && lw2 > 0) {
                ls *= room / lw2;
                lw2 = room;
            }
            lh = gfx_ui_font_line(UI_FONT_DISPLAY, ls);
            if (i == M.page)
                ui_slant(sx, tabs_y, tw - u * 0.15f, tab_h, slant, COL_YELLOW, COL_YELLOW_LO);
            else
                ui_slant(sx, tabs_y, tw - u * 0.15f, tab_h, slant, 0xFF183052, 0xFF122440);
            gfx_ui_font_text(UI_FONT_DISPLAY, sx + (tw + slant - lw2) / 2 - u * 0.1f, cy - lh / 2, PAGES[i],
                             ui_col(i == M.page ? COL_NAVY : COL_DIM), ui_col(i == M.page ? COL_NAVY : COL_DIM), ls);
            if (i == PAGE_FILES && (M.up_state == UPD_AVAILABLE || M.up_state == UPD_READY))   /* an update waits */
                gfx_ui_circle(sx + tw - u * 0.5f, tabs_y + u * 0.3f, u * 0.16f,
                              ui_col(i == M.page ? COL_NAVY : COL_YELLOW));
        }
        ui_key_cap(tx + NPAGES * tw + u * 0.2f, cy, kh, M.pad_ui ? "RB" : "E");
    }
    /* the two boxes */
    body_y = tabs_y + tab_h + u * 0.55f;
    body_b = (float)h - foot_h - u * 0.75f;
    bh = body_b - body_y;
    lx = x0;
    lw = (x1 - x0) * 0.6f;
    dx = lx + lw + u * 0.7f;
    dw = x1 - dx;
    start_box(lx, body_y, lw, bh, u, cut);
    start_box(dx, body_y, dw, bh, u, cut);

    /* the settings */
    rows_y = body_y + u * 0.45f;
    n = page_list(M.page, list);
    shown_n = (int)((bh - u * 0.9f) / rowh);
    if (shown_n > n)
        shown_n = n;
    pos = list_pos(list, n, M.cursor);
    if (pos < M.scroll)
        M.scroll = pos;
    if (pos >= M.scroll + shown_n)
        M.scroll = pos - shown_n + 1;
    if (M.scroll > 0 && M.scroll == pos && !selectable(list[pos - 1]))
        M.scroll--;   /* (the heading over the first row stays in view) */
    if (M.scroll > n - shown_n)
        M.scroll = n - shown_n;
    if (M.scroll < 0)
        M.scroll = 0;
    {
        float target = rows_y + (pos - M.scroll) * rowh, fade_in = ui_ease_out((float)((t - M.page_since) / 0.16));
        if (M.sel_page != M.page || M.sel_y <= 0) {
            M.sel_y = target;
            M.sel_page = M.page;
        }
        M.sel_y += (target - M.sel_y) * (dt * 20 > 1 ? 1 : dt * 20);
        if (!M.on_play) {
            float sy = M.sel_y, bob = sinf((float)t * 6.0f) * u * 0.08f, pulse = 0.75f + 0.25f * sinf((float)t * 4.0f);
            ui_slant(lx + pad * 0.6f, sy + u * 0.08f, lw - pad * 1.4f, rowh - u * 0.16f, u * 0.25f,
                     ui_with_alpha(0xFF2F8FE8, 0.85f * pulse), 0x302F8FE8);
            gfx_ui_rect(lx + pad * 0.6f, sy + u * 0.08f, u * 0.09f, rowh - u * 0.16f, ui_col(COL_YELLOW));
            ui_arrow(lx + pad * 0.35f + bob, sy + rowh / 2, u * 0.38f, 1, COL_YELLOW);
        }
        if (M.scroll > 0) {
            float ax = lx + lw / 2, ay = rows_y - u * 0.1f, s = u * 0.22f;
            gfx_ui_tri(ax, ay - s, ax + s, ay, ax - s, ay, ui_col(COL_DIM));
        }
        if (M.scroll + shown_n < n) {
            float ax = lx + lw / 2, ay = rows_y + shown_n * rowh + u * 0.05f, s = u * 0.22f;
            gfx_ui_tri(ax - s, ay, ax + s, ay, ax, ay + s, ui_col(COL_DIM));
        }
        g_value_room = lw * 0.5f / u;
        for (i = 0; i < shown_n; i++) {
            const item *it = &g_items[list[M.scroll + i]];
            float ry = rows_y + i * rowh + (1 - fade_in) * u * 0.3f * (i + 1), cy = ry + rowh / 2, save = ui_alpha;
            int sel = list[M.scroll + i] == M.cursor && !M.on_play;
            ui_alpha *= fade_in;
            if (it->kind == IT_SECTION) {
                start_section(lx + pad * 1.4f, ry, lw - pad * 2.6f, rowh, u, it->label);
            } else {
                if (i > 0 && g_items[list[M.scroll + i - 1]].kind != IT_SECTION)
                    gfx_ui_rect(lx + pad * 1.4f, ry, lw - pad * 2.6f, 1, ui_col(0x14FFFFFF));
                ui_text(lx + pad * 1.8f, cy - gfx_ui_font_line(UI_FONT_BODY, 1.0f) / 2, item_label(it),
                        sel ? 0xFFFFFFFF : 0xFFC4D3E2, 1.0f);
                draw_value(it, lx + lw - pad * 1.3f, cy, u, sel, t);
            }
            ui_alpha = save;
        }
        g_value_room = 9;
    }

    /* the details */
    {
        float ix = dx + pad, iw = dw - pad * 2, y = body_y + pad, play_y = body_b - pad - play_h, low = play_y - u * 1.0f;
        const item *it = M.cursor >= 0 && !M.on_play ? &g_items[M.cursor] : NULL;
        const char *name = it ? item_label(it) : "PLAY";
        float ns = 0.7f, status_h = 0;
        char help[700], line[300] = "";
        uint32_t line_col = 0xFFB4C6D8;
        float progress = -1;
        /* what a task on this row is doing (the import, an extra, the update), or a warning */
        if (M.note[0] && t < M.note_until) {
            strcpy_s(line, sizeof line, M.note);
            line_col = COL_WARN;
        } else if (it && M.page == PAGE_FILES && it->kind >= IT_UP_ACTION && M.up_line[0]) {
            strcpy_s(line, sizeof line, M.up_line);
            line_col = M.up_state == UPD_FAILED ? COL_WARN : line_col;
            if (M.up_state == UPD_DOWNLOADING)
                progress = M.up_progress;
        } else if (M.page == PAGE_FILES && M.gf_line[0] &&
                   (gf_busy() || (it && it->kind == (M.gf_jp ? IT_GF_JP : IT_GF_US)))) {
            strcpy_s(line, sizeof line, M.gf_line);
            line_col = M.gf_state == IMPORT_FAILED ? COL_WARN : line_col;
            if (M.gf_state == IMPORT_COPYING)
                progress = M.gf_progress;
        } else if (it && M.page == PAGE_FILES && M.tk_line[0] && it->kind == M.tk_kind) {
            strcpy_s(line, sizeof line, M.tk_line);
            line_col = M.tk_state == TASK_FAILED ? COL_WARN : line_col;
            if (M.tk_state == TASK_RUNNING && (M.tk_kind == IT_GF_VOICES || (M.tk_kind == IT_GF_MUSIC && M.tk_progress > 0)))
                progress = M.tk_progress;
        }
        /* the name */
        if (gfx_ui_font_width(UI_FONT_DISPLAY, name, ns) > iw)
            ns *= iw / gfx_ui_font_width(UI_FONT_DISPLAY, name, ns);
        ui_text_outlined(UI_FONT_DISPLAY, ix, y, name, 0xFFFFFFFF, 0xFF9EE2FF, ns, u * 0.05f, 0xFF061226);
        y += gfx_ui_font_line(UI_FONT_DISPLAY, ns) + u * 0.25f;
        gfx_ui_hgrad(ix, y, iw, 1.5f, ui_col(0xA05CC8FF), ui_col(0x005CC8FF));
        y += u * 0.4f;
        /* the status line, above PLAY */
        if (line[0]) {
            float th = wrap_text(ix, 0, iw, line, line_col, 0.8f, 0);   /* (its own height: no shrinking) */
            status_h = th + (progress >= 0 ? u * 0.5f : 0);
            g_help_h = th + 1;
            {
                float sy = low - status_h;
                gfx_ui_rect(ix, sy - u * 0.25f, iw, 1, ui_col(0x24FFFFFF));
                wrapped(ix, sy, iw, line, line_col, 0.8f);
                if (progress >= 0)
                    start_bar(ix, low - u * 0.35f, iw, u, progress);
            }
            low -= status_h + u * 0.4f;
        }
        /* the choices (a short list): every one, the current one marked */
        if (it && ((it->kind == IT_CHOICE && it->nch <= 6) || it->kind == IT_GF_EDITION)) {
            static const char *const EDITIONS[] = { "Mega Man Legends (US)", "Rockman DASH (JP)" };
            int nch = it->kind == IT_CHOICE ? it->nch : 2;
            float ch_h = u * 0.95f, cy0 = low - nch * ch_h;
            int cur = it->kind == IT_CHOICE ? M.chv[item_index(it)] : M.edition, c;
            for (c = 0; c < nch; c++) {
                float cy = cy0 + c * ch_h;
                if (c == cur) {
                    gfx_ui_rect(ix, cy + u * 0.08f, iw, ch_h - u * 0.16f, ui_col(0x402F8FE8));
                    gfx_ui_rect(ix, cy + u * 0.08f, u * 0.08f, ch_h - u * 0.16f, ui_col(COL_YELLOW));
                }
                ui_text(ix + u * 0.4f, cy + (ch_h - gfx_ui_font_line(UI_FONT_BODY, 0.82f)) / 2,
                        it->kind == IT_CHOICE ? it->ch[c].label : EDITIONS[c],
                        c == cur ? COL_YELLOW : 0xFFC4D3E2, 0.82f);
            }
            low = cy0 - u * 0.4f;
        }
        /* the description: in what room is left (wrapped() shrinks it to fit) */
        g_help_h = low - y;
        if (it && M.page == PAGE_FILES && it->kind >= IT_UP_ACTION &&
            (M.up_state == UPD_AVAILABLE || M.up_state == UPD_READY || M.up_state == UPD_DOWNLOADING) &&
            update_release_notes()[0]) {
            /* an update waits: what it brings (short), instead of the row's description */
            char notes[600];
            short_notes(update_release_notes(), notes, sizeof notes);
            _snprintf_s(help, sizeof help, _TRUNCATE, "What's new in %s:\n%s", M.up_ver, notes);
            wrapped(ix, y, iw, help, 0xFFD2DEEA, 0.86f);
        } else if (it) {
            button_words(item_help(it), help, sizeof help);
            wrapped(ix, y, iw, help, 0xFFD2DEEA, 0.86f);
        } else {
            button_words("Starts the game with these settings. They're saved, and the in-game menu "
                         "(" PT_BACK " + " PT_START ", or F1) changes most of them while you play.", help, sizeof help);
            wrapped(ix, y, iw, help, 0xFFD2DEEA, 0.86f);
        }
        start_play(ix + u * 0.3f, play_y, iw - u * 0.6f, play_h, u, t);
    }

    /* button prompts, along the bottom */
    {
        float fy = (float)h - foot_h / 2 - u * 0.45f, fx = x0 + u * 0.2f, r = u * 0.36f, sc = 0.72f;
        float lh = gfx_ui_font_line(UI_FONT_BODY, sc);
        if (M.pad_ui) {
            fx += dpad_glyph(fx, fy, r * 2) + u * 0.3f;
            fx += ui_text(fx, fy - lh / 2, "Choose", COL_DIM, sc) + u * 1.0f;
            fx += ui_pad_face(fx, fy, r, PB_A) + u * 0.3f;
            fx += ui_text(fx, fy - lh / 2, "Change", COL_DIM, sc) + u * 1.0f;
            fx += ui_key_cap(fx, fy, r * 1.9f, "LB") + u * 0.2f;
            fx += ui_key_cap(fx, fy, r * 1.9f, "RB") + u * 0.3f;
            fx += ui_text(fx, fy - lh / 2, "Page", COL_DIM, sc) + u * 1.0f;
            fx += ui_key_cap(fx, fy, r * 1.9f, "Start") + u * 0.3f;
            fx += ui_text(fx, fy - lh / 2, "Play", COL_YELLOW, sc) + u * 1.0f;
            fx += ui_pad_face(fx, fy, r, PB_B) + u * 0.3f;
            ui_text(fx, fy - lh / 2, M.page == PG_DEV ? "Back" : "Quit", COL_DIM, sc);
        } else {
            static const char *const K[] = { "Arrows", "Choose", "Space", "Change", "Q / E", "Page", "Enter", "Play",
                                             "Esc", "Quit" };
            int k;
            for (k = 0; k < 5; k++) {
                fx += ui_key_cap(fx, fy, r * 1.9f, K[2 * k]) + u * 0.3f;
                fx += ui_text(fx, fy - lh / 2, k == 4 && M.page == PG_DEV ? "Back" : K[2 * k + 1], k == 3 ? COL_YELLOW : COL_DIM, sc) + u * 1.0f;
            }
        }
        if (M.dev_since > 0 && t - M.dev_since > 0.2) {   /* at the right, only while Y is held: filling up */
            const char *what = M.page == PG_DEV ? "Back" : "Developer page";
            float hold = (float)((t - M.dev_since) / HOLD_S), cap = M.pad_ui ? r * 2 : ui_cap_width(r * 1.9f, "Y");
            float hw = gfx_ui_font_width(UI_FONT_BODY, "Hold", sc), ww = gfx_ui_font_width(UI_FONT_BODY, what, sc);
            float all = hw + cap + ww + u * 0.6f, rx = x1 - u * 0.2f - all;
            if (hold > 1)
                hold = 1;
            ui_text(rx, fy - lh / 2, "Hold", COL_DIM, sc);
            if (M.pad_ui)
                ui_pad_face(rx + hw + u * 0.3f, fy, r, PB_Y);
            else
                ui_key_cap(rx + hw + u * 0.3f, fy, r * 1.9f, "Y");
            ui_text(rx + hw + cap + u * 0.6f, fy - lh / 2, what, COL_YELLOW, sc);
            gfx_ui_rect(rx, fy + r + u * 0.08f, all * hold, u * 0.09f, ui_col(COL_YELLOW));
        }
    }
}

static void draw_welcome(int w, int h);
static void draw_onboard(int w, int h);
static void draw_modcard(int w, int h);
static void draw_cheats(int w, int h);
static void draw_menu(void *user, int w, int h);

static void draw(void *user, int w, int h)
{
    draw_menu(user, w, h);
    if (M.start && M.welcome && M.shown > 0)
        draw_welcome(w, h);
    else if (M.start && M.onboard && M.shown > 0)
        draw_onboard(w, h);
    else if (M.start && M.modcard && M.shown > 0)
        draw_modcard(w, h);
    draw_cheats(w, h);
}

static void draw_menu(void *user, int w, int h)
{
    float u, pad, pw, ph, x, y, cut, rowh, head_h, tab_h, help_h, foot_h, rows_y, slide, dt;
    int list[MAX_ITEMS], n, i, maxrows = 0, fit;
    double t = now_s();
    (void)user;
    M.win_w = w;
    M.win_h = h;
    dt = M.last_draw > 0 ? (float)(t - M.last_draw) : 0;
    if (dt > 0.1f)
        dt = 0.1f;
    M.last_draw = t;
    /* open/close animation */
    if (M.open)
        M.shown = M.shown + dt / 0.18f > 1 ? 1 : M.shown + dt / 0.18f;
    else
        M.shown = M.shown - dt / 0.12f < 0 ? 0 : M.shown - dt / 0.12f;
    if (M.shown <= 0)
        return;
    ui_alpha = ui_ease_out(M.shown);

    u = gfx_ui_line(1.0f);
    if (M.start && w >= u * 34 && h >= u * 20) {   /* a wide screen: the two-box layout */
        draw_start(w, h, u, t, dt);
        return;
    }
    pad = u * 0.75f;
    cut = u * 0.9f;
    rowh = u * 1.3f;
    head_h = u * 2.3f;
    tab_h = u * 1.25f;
    help_h = u * 2.5f;
    foot_h = M.start ? u * 1.4f : u * 2.5f;   /* (the game's menu: a second line for the ways out) */
    for (i = 0; i < NPAGES; i++) {
        n = page_list(i, NULL);
        if (n > maxrows)
            maxrows = n;
    }
    /* as many rows as the screen holds (the start menu leaves room for its title); longer
       pages scroll */
    /* (the start menu: the title above, 4.6 lines, the PLAY button and the stripes below) */
    fit = (int)((h - (M.start ? u * 4.6f + u * 2.0f + u * 0.8f : u * 1.0f) -
                 (head_h + tab_h + u * 0.9f + help_h + foot_h + pad)) / rowh);
    if (fit < 4)
        fit = 4;
    if (maxrows > fit)
        maxrows = fit;
    pw = u * 19;
    if (pw > w - 2 * u)
        pw = w - 2 * u;
    ph = head_h + tab_h + u * 0.5f + maxrows * rowh + u * 0.4f + help_h + foot_h + pad +
         (M.start ? u * 2.0f : 0);   /* (the start menu's PLAY button under the rows) */
    slide = (1 - ui_alpha) * u * 4;
    if (M.start) {   /* centred, under the title */
        draw_start_backdrop((float)w, (float)h, u, t, 1);
        x = (w - pw) / 2;
        y = u * 4.6f + (h - u * 4.6f - u * 0.6f - ph) / 2;
    } else {
        x = u * 1.2f - slide;
        y = (h - ph) / 2;
        /* dim the game behind the panel so the text reads, but keep the right side clear for comparing */
        gfx_ui_hgrad(0, 0, w * 0.62f, (float)h, ui_col(0x99030812), ui_col(0x00030812));
    }
    if (y < u * 0.5f)
        y = u * 0.5f;

    /* body */
    ui_panel(x + u * 0.25f, y + u * 0.3f, pw, ph, cut, 0x60000000, 0x60000000);   /* drop shadow */
    ui_panel(x, y, pw, ph, cut, COL_PANEL_TOP, COL_PANEL_BOT);
    for (i = 0; i < (int)(ph / 3); i++)   /* faint scanlines */
        gfx_ui_rect(x + (i * 3 > ph - cut ? cut * (1 - (ph - i * 3) / cut) : 0), y + i * 3,
                    pw - (i * 3 < cut ? cut - i * 3 : 0) - (i * 3 > ph - cut ? cut * (1 - (ph - i * 3) / cut) : 0),
                    1, ui_col(0x0C000000));
    ui_panel_edge(x, y, pw, ph, cut, u * 0.08f, COL_EDGE);
    ui_panel_edge(x + u * 0.18f, y + u * 0.18f, pw - u * 0.36f, ph - u * 0.36f, cut * 0.85f, 1.0f, 0x405CC8FF);
    {   /* yellow brackets on the two square corners */
        float b = u * 0.7f, th = u * 0.12f, o = u * 0.02f;
        ui_line(x - o, y + b, x - o, y - o - th / 2, th, COL_YELLOW);
        ui_line(x - o - th / 2, y - o, x + b, y - o, th, COL_YELLOW);
        ui_line(x + pw + o, y + ph - b, x + pw + o, y + ph + o + th / 2, th, COL_YELLOW);
        ui_line(x + pw + o + th / 2, y + ph + o, x + pw - b, y + ph + o, th, COL_YELLOW);
    }

    /* header: a Mega Man blue band with the title, and a strip of hazard stripes */
    {
        float bx = x + u * 0.18f, by = y + u * 0.18f, bw = pw * 0.66f, bh = head_h - u * 0.55f;
        float ts = 0.62f, tx = x + pad, ty;
        float xy[8], sweep;
        uint32_t c[4];
        /* square on the left (inside the frame), cut on the right */
        xy[0] = bx; xy[1] = by;
        xy[2] = bx + bw; xy[3] = by;
        xy[4] = bx + bw - bh * 0.5f; xy[5] = by + bh;
        xy[6] = bx; xy[7] = by + bh;
        c[0] = ui_col(COL_BLUE); c[1] = ui_col(COL_BLUE_DARK); c[2] = ui_col(COL_BLUE_DARK); c[3] = ui_col(0xFF1854B8);
        gfx_ui_quad(xy, c);
        /* a glint that runs across the band every few seconds */
        sweep = (float)fmod(t, 3.5) / 0.6f;
        if (sweep < 1) {
            float gx = bx + sweep * (bw + bh), gw = bh * 0.5f;
            if (gx + gw < bx + bw - bh * 0.5f)
                ui_slant(gx, by, gw, bh, bh * 0.5f, 0x00FFFFFF, 0x50FFFFFF);
        }
        gfx_ui_rect(bx, by + bh - u * 0.08f, bw - bh * 0.5f, u * 0.08f, ui_col(COL_YELLOW));
        ty = by + (bh - gfx_ui_font_line(UI_FONT_DISPLAY, ts)) / 2;
        ui_text_outlined(UI_FONT_DISPLAY, tx, ty, M.start ? "OPTIONS" : "SETTINGS", 0xFFFFFFFF, 0xFF9EE2FF, ts,
                         u * 0.06f, 0xFF061226);
        /* hazard stripes */
        {
            float sx0 = bx + bw + u * 0.2f, sx1 = x + pw - cut - u * 0.1f, sh = u * 0.32f, sy = by + bh - sh;
            float step = sh * 1.6f, sxx;
            for (sxx = sx0; sxx + step <= sx1; sxx += step)
                ui_slant(sxx, sy, step * 0.5f, sh, sh, COL_YELLOW, COL_YELLOW_LO);
            ui_text(sx0, by + u * 0.05f, M.start ? "saved for the game" : "changes apply live", COL_DIM, 0.58f);
        }
    }

    /* page tabs, LB / RB on either side */
    {
        float ty = y + head_h, cy = ty + tab_h / 2, capw, slant = tab_h * 0.35f, tx, tw;
        float kh = u * 0.62f;
        capw = M.pad_ui ? ui_key_cap(x + pad, cy, kh, "LB") : ui_key_cap(x + pad, cy, kh, "Q");
        if (M.pad_ui)
            ui_key_cap(x + pw - pad - capw, cy, kh, "RB");
        else
            ui_key_cap(x + pw - pad - capw, cy, kh, "E");
        tx = x + pad + capw + u * 0.35f;
        tw = (pw - 2 * pad - 2 * capw - u * 0.7f - slant) / NPAGES;
        for (i = 0; i < NPAGES; i++) {
            float ls = 0.42f, room = tw - slant - u * 0.3f, sx = tx + i * tw, lw, lh;
            lw = gfx_ui_font_width(UI_FONT_DISPLAY, PAGES[i], ls);
            if (lw > room && lw > 0) {   /* a wide font: the label shrinks to fit its tab */
                ls *= room / lw;
                lw = room;
            }
            lh = gfx_ui_font_line(UI_FONT_DISPLAY, ls);
            if (i == M.page) {
                ui_slant(sx, ty + u * 0.12f, tw - u * 0.12f, tab_h - u * 0.24f, slant, COL_YELLOW, COL_YELLOW_LO);
                gfx_ui_font_text(UI_FONT_DISPLAY, sx + (tw + slant - lw) / 2 - u * 0.06f, cy - lh / 2, PAGES[i],
                                 ui_col(COL_NAVY), ui_col(COL_NAVY), ls);
            } else {
                ui_slant(sx, ty + u * 0.12f, tw - u * 0.12f, tab_h - u * 0.24f, slant, 0xFF183052, 0xFF122440);
                gfx_ui_font_text(UI_FONT_DISPLAY, sx + (tw + slant - lw) / 2 - u * 0.06f, cy - lh / 2, PAGES[i],
                                 ui_col(COL_DIM), ui_col(COL_DIM), ls);
            }
            if (M.start && i == PAGE_FILES && (M.up_state == UPD_AVAILABLE || M.up_state == UPD_READY))   /* an update waits */
                gfx_ui_circle(sx + tw - u * 0.3f, ty + u * 0.3f, u * 0.16f, ui_col(i == M.page ? COL_NAVY : COL_YELLOW));
        }
    }

    /* rows */
    rows_y = y + head_h + tab_h + u * 0.5f;
    n = page_list(M.page, list);
    {
        int pos = list_pos(list, n, M.cursor), shown_n = n < maxrows ? n : maxrows;
        float target, fade_in;
        /* keep the selection in view */
        if (pos < M.scroll)
            M.scroll = pos;
        if (pos >= M.scroll + shown_n)
            M.scroll = pos - shown_n + 1;
        if (M.scroll > n - shown_n)
            M.scroll = n - shown_n;
        if (M.scroll < 0)
            M.scroll = 0;
        target = rows_y + (pos - M.scroll) * rowh;
        if (M.sel_page != M.page || M.sel_y <= 0) {
            M.sel_y = target;
            M.sel_page = M.page;
        }
        M.sel_y += (target - M.sel_y) * (dt * 20 > 1 ? 1 : dt * 20);
        fade_in = ui_ease_out((float)((t - M.page_since) / 0.16));
        /* selection: a slanted light bar with the yellow pointer at its left */
        if (!(M.start && M.on_play)) {
            float sy = M.sel_y, bob = sinf((float)t * 6.0f) * u * 0.08f;
            float pulse = 0.75f + 0.25f * sinf((float)t * 4.0f);
            ui_slant(x + pad * 0.6f, sy + u * 0.08f, pw - pad * 1.4f, rowh - u * 0.16f, u * 0.25f,
                      ui_with_alpha(0xFF2F8FE8, 0.85f * pulse), 0x302F8FE8);
            gfx_ui_rect(x + pad * 0.6f, sy + u * 0.08f, u * 0.09f, rowh - u * 0.16f, ui_col(COL_YELLOW));
            ui_arrow(x + pad * 0.35f + bob, sy + rowh / 2, u * 0.38f, 1, COL_YELLOW);
        }
        if (M.scroll > 0) {   /* more above / below */
            float ax = x + pw / 2, ay = rows_y - u * 0.05f, s = u * 0.22f;
            gfx_ui_tri(ax, ay - s, ax + s, ay, ax - s, ay, ui_col(COL_DIM));
        }
        if (M.scroll + shown_n < n) {
            float ax = x + pw / 2, ay = rows_y + shown_n * rowh + u * 0.05f, s = u * 0.22f;
            gfx_ui_tri(ax - s, ay, ax + s, ay, ax, ay + s, ui_col(COL_DIM));
        }
        for (i = 0; i < shown_n; i++) {
            const item *it = &g_items[list[M.scroll + i]];
            float ry = rows_y + i * rowh + (1 - fade_in) * u * 0.3f * (i + 1), cy = ry + rowh / 2;
            float save = ui_alpha;
            int sel = list[M.scroll + i] == M.cursor && !(M.start && M.on_play);
            ui_alpha *= fade_in;
            if (it->kind == IT_SECTION) {
                start_section(x + pad * 1.2f, ry, pw - pad * 2.4f, rowh, u, it->label);
            } else {
                if (i > 0 && g_items[list[M.scroll + i - 1]].kind != IT_SECTION)
                    gfx_ui_rect(x + pad * 1.2f, ry, pw - pad * 2.2f, 1, ui_col(0x14FFFFFF));
                ui_text(x + pad * 1.6f, cy - gfx_ui_font_line(UI_FONT_BODY, 0.9f) / 2, item_label(it),
                        sel ? 0xFFFFFFFF : 0xFFC4D3E2, 0.9f);
                draw_value(it, x + pw - pad * 1.2f, cy, u, sel, t);
            }
            ui_alpha = save;
        }
    }

    if (M.start) {   /* the PLAY button: Start, or A with the focus on it */
        float bh = u * 1.5f, bw = pw * 0.5f, bx = x + (pw - bw) / 2, by = rows_y + maxrows * rowh + u * 0.35f;
        float pulse = 0.5f + 0.5f * sinf((float)t * 5.0f), lw = gfx_ui_font_width(UI_FONT_DISPLAY, "PLAY", 0.75f);
        float lh = gfx_ui_font_line(UI_FONT_DISPLAY, 0.75f);
        if (M.on_play) {
            ui_slant(bx - u * 0.12f, by - u * 0.12f, bw + u * 0.24f, bh + u * 0.24f, bh * 0.45f,
                     ui_with_alpha(COL_YELLOW, 0.35f + 0.35f * pulse), 0x00FFD23A);
            ui_slant(bx, by, bw, bh, bh * 0.4f, COL_YELLOW, COL_YELLOW_LO);
            ui_arrow(bx - u * 0.45f + sinf((float)t * 6.0f) * u * 0.08f, by + bh / 2, u * 0.45f, 1, COL_YELLOW);
            gfx_ui_font_text(UI_FONT_DISPLAY, bx + (bw - lw) / 2 - u * 0.5f, by + (bh - lh) / 2, "PLAY",
                             ui_col(COL_NAVY), ui_col(COL_NAVY), 0.75f);
        } else {
            ui_slant(bx, by, bw, bh, bh * 0.4f, COL_BLUE, COL_BLUE_DARK);
            gfx_ui_font_text(UI_FONT_DISPLAY, bx + (bw - lw) / 2 - u * 0.5f, by + (bh - lh) / 2, "PLAY",
                             ui_col(COL_YELLOW), ui_col(COL_YELLOW_LO), 0.75f);
        }
        if (M.pad_ui)
            ui_key_cap(bx + (bw + lw) / 2 - u * 0.2f, by + bh / 2, u * 0.6f, "Start");
        else
            ui_key_cap(bx + (bw + lw) / 2 - u * 0.2f, by + bh / 2, u * 0.6f, "Enter");
        rows_y += u * 2.0f;   /* (the help goes below it) */
    }

    /* help for the selected setting (or a warning) */
    {
        float hy = rows_y + maxrows * rowh + u * 0.4f, hx = x + pad * 1.2f, hw = pw - pad * 2.4f;
        gfx_ui_hgrad(hx, hy, hw, 1.5f, ui_col(0xA05CC8FF), ui_col(0x005CC8FF));
        hy += u * 0.35f;
        g_help_h = (y + ph - foot_h - pad * 0.5f) - hy - u * 0.1f;   /* (down to the button prompts' line) */
        if (M.note[0] && t < M.note_until) {
            float s = u * 0.55f;
            gfx_ui_tri(hx + s / 2, hy + u * 0.05f, hx + s, hy + s + u * 0.05f, hx, hy + s + u * 0.05f, ui_col(COL_WARN));
            ui_text(hx + s * 0.38f, hy + s * 0.18f, "!", COL_NAVY, 0.5f);
            wrapped(hx + s + u * 0.3f, hy, hw - s - u * 0.3f, M.note, COL_WARN, 0.72f);
        } else if (M.start && M.page == PAGE_FILES && M.up_line[0] && !M.on_play && M.cursor >= 0 &&
                   g_items[M.cursor].kind >= IT_UP_ACTION) {
            /* (the update's progress or outcome, on its rows) */
            wrapped(hx, hy, hw, M.up_line, M.up_state == UPD_FAILED ? COL_WARN : 0xFFB4C6D8, 0.72f);
        } else if (M.start && M.page == PAGE_FILES && M.gf_line[0] && !M.on_play &&
                   (gf_busy() || (M.cursor >= 0 && g_items[M.cursor].kind == (M.gf_jp ? IT_GF_JP : IT_GF_US)))) {
            /* (the import's progress or outcome, on its version's row) */
            wrapped(hx, hy, hw, M.gf_line, M.gf_state == IMPORT_FAILED ? COL_WARN : 0xFFB4C6D8, 0.72f);
        } else if (M.start && M.page == PAGE_FILES && M.tk_line[0] && !M.on_play && M.cursor >= 0 &&
                   g_items[M.cursor].kind == M.tk_kind) {
            /* (an extra's progress or outcome, on its row) */
            wrapped(hx, hy, hw, M.tk_line, M.tk_state == TASK_FAILED ? COL_WARN : 0xFFB4C6D8, 0.72f);
        } else if (M.start && M.on_play) {
            char help[300];
            button_words("Starts the game with these settings. They're saved, and the in-game menu "
                         "(" PT_BACK " + " PT_START ") changes most of them while you play.", help, sizeof help);
            wrapped(hx, hy, hw, help, 0xFFB4C6D8, 0.72f);
        } else if (M.cursor >= 0) {
            char help[600];
            const item *row = &g_items[M.cursor];
            button_words(row->kind == IT_UPSCALE ? item_help(row) : row->help, help, sizeof help);
            wrapped(hx, hy, hw, help, 0xFFB4C6D8, 0.72f);
        }
    }

    /* button prompts */
    {
        float fy = y + ph - foot_h / 2 - pad * 0.5f, fx = x + pad * 1.2f, r = u * 0.34f, sc = 0.68f;
        float lh = gfx_ui_font_line(UI_FONT_BODY, sc);
        gfx_ui_rect(x + pad * 1.2f, fy - foot_h / 2, pw - pad * 2.4f, 1, ui_col(0x14FFFFFF));
        if (!M.start)
            fy = y + ph - foot_h - pad * 0.5f + u * 0.7f;   /* (the first line; the second has the ways out) */
        if (M.pad_ui) {
            fx += dpad_glyph(fx, fy, r * 2) + u * 0.25f;
            fx += ui_text(fx, fy - lh / 2, "Choose", COL_DIM, sc) + u * 0.7f;
            fx += ui_pad_face(fx, fy, r, PB_A) + u * 0.25f;
            fx += ui_text(fx, fy - lh / 2, "Change", COL_DIM, sc) + u * 0.7f;
            if (M.start) {
                fx += ui_key_cap(fx, fy, r * 1.9f, "Start") + u * 0.25f;
                fx += ui_text(fx, fy - lh / 2, "Play", COL_YELLOW, sc) + u * 0.7f;
                fx += ui_pad_face(fx, fy, r, PB_B) + u * 0.25f;
                fx += ui_text(fx, fy - lh / 2, "Quit", COL_DIM, sc) + u * 0.7f;
            } else {
                fx += ui_pad_face(fx, fy, r, PB_B) + u * 0.25f;
                fx += ui_text(fx, fy - lh / 2, "Close", COL_DIM, sc) + u * 0.7f;
            }
        } else {   /* the keyboard (start menu: Space is A, Enter is Start, Esc is B) */
            static const char *const START_KEYS[] = { "Arrows", "Choose", "Space", "Change", "Enter", "Play",
                                                      "Esc", "Quit" };
            static const char *const GAME_KEYS[] = { "Arrows", "Choose", "Enter", "Change", "Esc", "Close" };
            const char *const *kv = M.start ? START_KEYS : GAME_KEYS;
            int pairs = M.start ? 4 : 3, k;
            float caps = 0, rest = 0, gap = u * 0.7f, room = pw - pad * 2.4f;
            for (k = 0; k < pairs; k++) {   /* a wide system font: the labels and gaps give way (caps stay) */
                caps += ui_cap_width(r * 1.9f, kv[2 * k]) + u * 0.25f;
                rest += gfx_ui_font_width(UI_FONT_BODY, kv[2 * k + 1], sc) + (k + 1 < pairs ? gap : 0);
            }
            if (caps + rest > room && rest > 0 && room > caps) {
                float shrink = (room - caps) / rest;
                sc *= shrink;
                gap *= shrink;
                lh = gfx_ui_font_line(UI_FONT_BODY, sc);
            }
            for (k = 0; k < pairs; k++) {
                fx += ui_key_cap(fx, fy, r * 1.9f, kv[2 * k]) + u * 0.25f;
                fx += ui_text(fx, fy - lh / 2, kv[2 * k + 1], M.start && k == 2 ? COL_YELLOW : COL_DIM, sc) + gap;
            }
        }
        if (!M.start) {   /* the ways out: held (there are no rows for them) */
            float fy2 = fy + u * 1.15f, fx2 = x + pad * 1.2f, sc2 = 0.62f, lh2 = gfx_ui_font_line(UI_FONT_BODY, sc2);
            float bar_w = pw - pad * 2.4f, hold = M.hold_kind ? (float)((now_s() - M.hold_since) / HOLD_S) : 0;
            int k;
            if (hold > 1)
                hold = 1;
            for (k = 0; k < 2; k++) {
                const char *cap = M.pad_ui ? (k ? pad_cap(PB_START) : pad_cap(PB_BACK)) : (k ? "F4" : "F2");
                const char *lab = k ? "Quit game" : "Start menu";
                int on = M.hold_kind == (k ? HOLD_QUIT : HOLD_MENU);
                fx2 += ui_text(fx2, fy2 - lh2 / 2, "Hold", COL_DIM, sc2) + u * 0.25f;
                fx2 += (M.pad_ui ? ui_key_cap(fx2, fy2, r * 1.9f, cap) : ui_kb_cap(fx2, fy2, r * 1.9f, cap)) + u * 0.25f;
                fx2 += ui_text(fx2, fy2 - lh2 / 2, lab, on ? COL_YELLOW : COL_DIM, sc2) + u * 0.8f;
            }
            if (hold > 0)   /* it fills while held */
                gfx_ui_rect(x + pad * 1.2f, fy2 + u * 0.55f, bar_w * hold, 3, ui_col(COL_YELLOW));
        }
    }
}

/* ---- input ---- */

enum { K_UP = 1, K_DOWN = 2, K_LEFT = 4, K_RIGHT = 8, K_OK = 16, K_BACK = 32, K_TOGGLE = 64,
       K_PREV = 128, K_NEXT = 256, K_PLAY = 512,
       K_HOLD_MENU = 1024, K_HOLD_QUIT = 2048, K_DEV = 8192,
       K_CHEATS = 4096 };   /* F3 / Back + LB: the cheat menu */   /* Back / F2 alone, Start / F4 alone: held, the game menu's ways out */

static int read_keys(WORD *buttons)
{
    pad_t p;
    int conn, k = 0, kb = 0;
    memset(&p, 0, sizeof p);
    conn = input_sdl_snapshot(&p);
    conn = controls_debug_overlay(&p, conn);
    *buttons = conn ? p.wButtons : 0;
    if (conn) {
        if ((p.wButtons & BTN_DPAD_UP) || p.sThumbLY > 16000) k |= K_UP;
        if ((p.wButtons & BTN_DPAD_DOWN) || p.sThumbLY < -16000) k |= K_DOWN;
        if ((p.wButtons & BTN_DPAD_LEFT) || p.sThumbLX < -16000) k |= K_LEFT;
        if ((p.wButtons & BTN_DPAD_RIGHT) || p.sThumbLX > 16000) k |= K_RIGHT;
        if (p.wButtons & BTN_A) k |= K_OK;
        if (p.wButtons & BTN_B) k |= K_BACK;
        if (M.start && p.wButtons == BTN_Y) k |= K_DEV;
        if (p.wButtons & BTN_LB) k |= K_PREV;
        if (p.wButtons & BTN_RB) k |= K_NEXT;
        if ((p.wButtons & (BTN_BACK | BTN_LB | BTN_START)) == (BTN_BACK | BTN_LB)) k |= K_CHEATS;
        if ((p.wButtons & (BTN_BACK | BTN_START)) == (BTN_BACK | BTN_START)) k |= K_TOGGLE;
        else if (M.start && (p.wButtons & BTN_START)) k |= K_PLAY;
        else if (p.wButtons == BTN_BACK) k |= K_HOLD_MENU;
        else if (p.wButtons == BTN_START && !M.start) k |= K_HOLD_QUIT;
        if (k)
            M.pad_ui = 1;
    }
#ifdef _WIN32
    if (kbm_foreground()) {
#else
    {   /* (SDL keeps the keyboard's state only while its window has the focus) */
#endif
#define KEY(vk) ((GetAsyncKeyState(vk) & 0x8000) != 0)
        if (KEY(VK_UP)) kb |= K_UP;
        if (KEY(VK_DOWN)) kb |= K_DOWN;
        if (KEY(VK_LEFT)) kb |= K_LEFT;
        if (KEY(VK_RIGHT)) kb |= K_RIGHT;
        if (M.start && KEY(VK_RETURN)) kb |= K_PLAY;
        else if (KEY(VK_RETURN) || KEY(VK_SPACE)) kb |= K_OK;
        if (KEY(VK_ESCAPE) || KEY(VK_BACK)) kb |= K_BACK;
        if (KEY('Q') || KEY(VK_PRIOR)) kb |= K_PREV;
        if (KEY('E') || KEY(VK_NEXT)) kb |= K_NEXT;
        if (M.start && KEY('Y')) kb |= K_DEV;
        if (KEY(VK_F1)) kb |= K_TOGGLE;
        if (KEY(VK_F3)) kb |= K_CHEATS;
        if (KEY(VK_F2)) kb |= K_HOLD_MENU;
        if (KEY(VK_F4)) kb |= K_HOLD_QUIT;
#undef KEY
        if (kb)
            M.pad_ui = 0;
        k |= kb;
    }
    return k;
}

/* a row the cursor can be on (section headings are not) */
static int selectable(int item)
{
    return g_items[item].kind != IT_SECTION;
}

/* the list position of the first (dir > 0) or last (dir < 0) selectable row; -1 if none */
static int end_row(const int *list, int n, int dir)
{
    int k;
    for (k = 0; k < n; k++) {
        int pos = dir > 0 ? k : n - 1 - k;
        if (selectable(list[pos]))
            return pos;
    }
    return -1;
}

static void set_page(int page)
{
    int list[MAX_ITEMS], n, first;
    M.on_play = 0;
    M.page = (page + NPAGES) % NPAGES;
    if (M.start && M.page != PG_DEV)
        NPAGES = PG_DEV;   /* (the DEVELOPER page goes when it is left) */
    n = page_list(M.page, list);
    first = end_row(list, n, 1);
    M.cursor = first >= 0 ? list[first] : 0;
    M.scroll = 0;
    M.page_since = now_s();
}

static void move_cursor(int dir)
{
    int list[MAX_ITEMS], n = page_list(M.page, list), pos, first = end_row(list, n, 1), last = end_row(list, n, -1);
    if (first < 0)
        return;
    pos = list_pos(list, n, M.cursor);
    if (M.start) {   /* rows, then PLAY, then round again */
        if (M.on_play) {
            M.on_play = 0;
            M.cursor = list[dir > 0 ? first : last];
            return;
        }
        if ((dir > 0 && pos >= last) || (dir < 0 && pos <= first)) {
            M.on_play = 1;
            return;
        }
    }
    do   /* (over the headings) */
        pos = (pos + dir + n) % n;
    while (!selectable(list[pos]));
    M.cursor = list[pos];
}

static void set_open(int open)
{
    M.open = open;
    rec_check_pause(open);
    M.block = 1;   /* until every key/button is let go: nothing leaks into the game */
    if (open) {
        M.page_since = now_s();
        M.sel_y = 0;
    }
    log_printf("menu: %s", open ? "open" : "closed");
}

/* ---- the first run: nothing imported yet ----
   Before anything else, a prompt over the menu says what the app needs (the player's own copy of
   the game) and offers the two imports, or Later. It comes up whenever no version is there, so an
   updated app, or a folder Setup patched in place, never sees it. */

/* the prompt's buttons: the last one is Later (Back on the second step, where the player says which game the
   disc image is of); a platform with no disc image import has no button for it */
static const char *const WELCOME_BTN[] = { "Import Mega Man Legends (US)", "Import Rockman DASH (JP)",
                                           "Import from a disc image", "Later" };
static const char *const WELCOME_NOIMG[] = { "Import Mega Man Legends (US)", "Import Rockman DASH (JP)", "Later" };
static const char *const WELCOME_IMG[] = { "Mega Man Legends (US) disc image", "Rockman DASH (JP) disc image", "Back" };

static int welcome_labels(const char *const **l)
{
    if (M.welcome_img) {
        *l = WELCOME_IMG;
        return 3;
    }
    if (gamefiles_can_import_image()) {
        *l = WELCOME_BTN;
        return 4;
    }
    *l = WELCOME_NOIMG;
    return 3;
}

/* the GAME page's row of this kind shown here (the importers have a row per platform) */
static int start_row(int kind)
{
    int list[MAX_ITEMS], n = page_list(PAGE_FILES, list), i;
    for (i = 0; i < n; i++)
        if (g_items[list[i]].kind == kind)
            return list[i];
    return -1;
}

static void welcome_input(int pressed)
{
    const char *const *l;
    int row, n = welcome_labels(&l), image = M.welcome_img, jp;
    if (plat_take_back() || (pressed & K_BACK)) {
        if (M.welcome_img) {   /* (Back from the second step: the first, on its disc image button) */
            M.welcome_img = 0;
            M.welcome_sel = 2;
            return;
        }
        M.welcome_sel = n - 1;
        pressed |= K_OK;
    }
    if (pressed & (K_UP | K_LEFT))
        M.welcome_sel = (M.welcome_sel + n - 1) % n;
    if (pressed & (K_DOWN | K_RIGHT))
        M.welcome_sel = (M.welcome_sel + 1) % n;
    if (!(pressed & (K_OK | K_PLAY)))
        return;
    if (M.welcome_sel == 2 && n == 4) {   /* Import from a disc image: which game is it? */
        M.welcome_img = 1;
        M.welcome_sel = 0;
        return;
    }
    if (image && M.welcome_sel == 2) {   /* Back */
        M.welcome_img = 0;
        M.welcome_sel = 2;
        return;
    }
    M.welcome = 0;
    M.welcome_img = 0;
    M.onboard = M.onboard_next;   /* (the combat style prompt next, if it's due) */
    log_printf("menu: first run: %s%s", image ? "disc image: " : "", l[M.welcome_sel]);
    set_page(PAGE_FILES);
    if (M.welcome_sel == n - 1)
        return;
    jp = M.welcome_sel == 1;
    row = start_row(jp ? IT_GF_JP : IT_GF_US);
    if (row >= 0) {   /* (its row shows the import's progress from here) */
        M.cursor = row;
        M.on_play = 0;
        change_item(&g_items[row], image ? -1 : 1);   /* (Left: from a disc image) */
    }
}

/* a prompt over the start menu: a title, a text and a column of buttons (the last one is the way out) */
static void draw_card(int w, int h, const char *title, const char *body, const char *const *l, int n, int cur,
                      const char *back)
{
    float u = gfx_ui_line(1.0f), pw = u * 24, ph, x, y, pad = u * 1.1f, ts = 0.7f, bh = u * 1.6f, ty;
    double t = now_s();
    int i;
    float save = ui_alpha;
    if (pw > w - u * 2)
        pw = w - u * 2;
    g_help_h = 1e9f;
    ph = pad + gfx_ui_font_line(UI_FONT_DISPLAY, ts) + u * 0.7f + wrap_text(0, 0, pw - pad * 2, body, 0, 0.9f, 0) +
         u * 0.8f + n * (bh + u * 0.35f) + u * 0.3f + u * 1.3f + pad * 0.6f;
    x = (w - pw) / 2;
    y = (h - ph) / 2;
    if (y < u * 0.5f)
        y = u * 0.5f;
    gfx_ui_rect(0, 0, (float)w, (float)h, ui_col(0xB0020610));   /* the menu behind, dimmed */
    ui_panel(x + u * 0.25f, y + u * 0.3f, pw, ph, u * 0.9f, 0x60000000, 0x60000000);
    ui_panel(x, y, pw, ph, u * 0.9f, COL_PANEL_TOP, COL_PANEL_BOT);
    ui_panel_edge(x, y, pw, ph, u * 0.9f, u * 0.08f, COL_EDGE);
    {
        float b = u * 0.7f, th = u * 0.12f;
        ui_line(x, y + b, x, y - th / 2, th, COL_YELLOW);
        ui_line(x - th / 2, y, x + b, y, th, COL_YELLOW);
        ui_line(x + pw, y + ph - b, x + pw, y + ph + th / 2, th, COL_YELLOW);
        ui_line(x + pw + th / 2, y + ph, x + pw - b, y + ph, th, COL_YELLOW);
    }
    ty = y + pad;
    ui_text_outlined(UI_FONT_DISPLAY, x + pad, ty, title, 0xFFFFFFFF, 0xFF9EE2FF, ts, u * 0.06f,
                     0xFF061226);
    ty += gfx_ui_font_line(UI_FONT_DISPLAY, ts) + u * 0.25f;
    gfx_ui_hgrad(x + pad, ty, pw - pad * 2, 1.5f, ui_col(0xA05CC8FF), ui_col(0x005CC8FF));
    ty += u * 0.45f;
    ty += wrap_text(x + pad, ty, pw - pad * 2, body, 0xFFD2DEEA, 0.9f, 1) + u * 0.8f;
    for (i = 0; i < n; i++) {
        float bx = x + pad, bw = pw - pad * 2, lw = gfx_ui_font_width(UI_FONT_BODY, l[i], 0.95f);
        float lh = gfx_ui_font_line(UI_FONT_BODY, 0.95f);
        int sel = i == cur;
        if (sel) {
            float pulse = 0.5f + 0.5f * sinf((float)t * 5.0f);
            ui_slant(bx - u * 0.1f, ty - u * 0.1f, bw + u * 0.2f, bh + u * 0.2f, bh * 0.4f,
                     ui_with_alpha(COL_YELLOW, 0.3f + 0.3f * pulse), 0x00FFD23A);
            ui_slant(bx, ty, bw, bh, bh * 0.35f, COL_YELLOW, COL_YELLOW_LO);
            ui_arrow(bx - u * 0.4f + sinf((float)t * 6.0f) * u * 0.08f, ty + bh / 2, u * 0.4f, 1, COL_YELLOW);
        } else {
            ui_slant(bx, ty, bw, bh, bh * 0.35f, i < n - 1 ? COL_BLUE : 0xFF183052, i < n - 1 ? COL_BLUE_DARK : 0xFF122440);
        }
        ui_text(bx + (bw - lw) / 2, ty + (bh - lh) / 2, l[i], sel ? COL_NAVY : (i < n - 1 ? 0xFFFFFFFF : COL_DIM),
                0.95f);
        ty += bh + u * 0.35f;
    }
    {   /* the prompts */
        float fy = ty + u * 0.65f, fx = x + pad, r = u * 0.34f, sc = 0.7f, lh = gfx_ui_font_line(UI_FONT_BODY, sc);
        gfx_ui_rect(x + pad, ty + u * 0.05f, pw - pad * 2, 1, ui_col(0x14FFFFFF));
        if (M.pad_ui) {
            fx += dpad_glyph(fx, fy, r * 2) + u * 0.25f;
            fx += ui_text(fx, fy - lh / 2, "Choose", COL_DIM, sc) + u * 0.7f;
            fx += ui_pad_face(fx, fy, r, PB_A) + u * 0.25f;
            fx += ui_text(fx, fy - lh / 2, "Select", COL_DIM, sc) + u * 0.7f;
            fx += ui_pad_face(fx, fy, r, PB_B) + u * 0.25f;
            ui_text(fx, fy - lh / 2, back, COL_DIM, sc);
        } else {
            fx += ui_key_cap(fx, fy, r * 1.9f, "Arrows") + u * 0.25f;
            fx += ui_text(fx, fy - lh / 2, "Choose", COL_DIM, sc) + u * 0.7f;
            fx += ui_key_cap(fx, fy, r * 1.9f, "Enter") + u * 0.25f;
            fx += ui_text(fx, fy - lh / 2, "Select", COL_DIM, sc) + u * 0.7f;
            fx += ui_key_cap(fx, fy, r * 1.9f, "Esc") + u * 0.25f;
            ui_text(fx, fy - lh / 2, back, COL_DIM, sc);
        }
    }
    ui_alpha = save;
}

static void draw_welcome(int w, int h)
{
    const char *const *l;
    int n = welcome_labels(&l);
    draw_card(w, h, "IMPORT YOUR GAME", M.welcome_img
        ? "Pick the disc image of your game's CD: an .iso, or a .bin with its .cue. The game's files are read "
          "straight from the image, so the original installer isn't needed, and the image isn't changed. Which "
          "game is it?"
        : "The project runs on your own copy of the PC game. Import it to start: pick the folder that has "
          "MEGAMAN.EXE (Mega Man Legends, the US release) or ROCKMAN.EXE (Rockman DASH, the Japanese one), or "
          "import straight from a disc image of the CD. Its files are copied into this app's folder; what you pick "
          "isn't changed. The other version can be imported any time on the GAME page.",
              l, n, M.welcome_sel, M.welcome_img ? "Back" : "Later");
}

/* The Unfinished Business music mod (music_loops.c knows its files) and the start menu: the Music row
 * names it, and a prompt tells once how it differs and recommends the PlayStation music
 * ([general] music_mod_seen). Not where the PlayStation music is on already. */
static const char *const MODCARD_BTN[] = { "Use the PlayStation music", "Keep the mod's music" };

static void music_mod_look(void)
{
    char d[MAX_PATH];
    int k;
    for (k = 0; k < 2; k++) {
        gamefiles_dir(M.game_dir, k, d, sizeof d);
        M.music_mod[k] = M.gf_ready[k] && music_is_unfinished(d);
    }
    M.modcard = M.music_mod[M.edition] && !M.ps1_on && !GetPrivateProfileIntA("general", "music_mod_seen", 0, M.ini);
    M.modcard_sel = 0;
    if (M.music_mod[0] || M.music_mod[1])
        log_printf("menu: the BGM folder has the Unfinished Business mod's music%s", M.modcard ? " (told now)" : "");
}

static int classic_engine(void)   /* the 32-bit executable plays: Windows' own DirectSound, none of our music options */
{
#ifdef _WIN32
    char s[32];
    GetPrivateProfileStringA("general", "engine", "classic", s, sizeof s, M.ini);
    return _stricmp(s, "standalone") != 0;
#else
    return 0;
#endif
}

static void modcard_input(int pressed)
{
    int row;
    if (plat_take_back() || (pressed & K_BACK)) {
        M.modcard_sel = 1;
        pressed |= K_OK;
    }
    if (pressed & (K_UP | K_LEFT | K_DOWN | K_RIGHT))
        M.modcard_sel = !M.modcard_sel;
    if (!(pressed & (K_OK | K_PLAY)))
        return;
    M.modcard = 0;
    WritePrivateProfileStringA("general", "music_mod_seen", "1", M.ini);
    log_printf("menu: Unfinished Business: %s", MODCARD_BTN[M.modcard_sel]);
    if (M.modcard_sel == 1)
        return;
    set_page(PAGE_FILES);
    row = start_row(IT_GF_MUSIC);
    if (row >= 0) {   /* (its row shows the progress; made before: only switched on) */
        M.cursor = row;
        M.on_play = 0;
        change_item(&g_items[row], 1);
    }
}

static void draw_modcard(int w, int h)
{
    char body[900];
    _snprintf_s(body, sizeof body, _TRUNCATE, "%s%s",
                "Your music files come from the Unfinished Business mod. It works here, but it differs from the original: "
                "the tracks are cut at 3 minutes, many are quieter, and the Game Over song is another one. The PlayStation "
                "music is recommended instead, made from the disc image of your own US PlayStation copy. The GAME page "
                "switches between the two at any time.",
                classic_engine() ? " It needs the Recompiled executable (DISPLAY page)." : "");
    draw_card(w, h, "MUSIC MOD FOUND", body, MODCARD_BTN, 2, M.modcard_sel, "Keep");
}

/* The Upscaling filter changes nothing with at least as many lines in the picture as the screen shows
 * it on, or with a shader preset (its own last pass does the scaling). Its help says so then: players
 * set it, saw no difference and took it for broken. NULL: it has an effect. */
static const char *upscale_idle(void)
{
    char a[16];
    int w = M.win_w, h = M.win_h, shown, lines, res;
    GetPrivateProfileStringA("video", "renderer", "", a, sizeof a, M.ini);
    if (w <= 0 || h <= 0 || _stricmp(a, "ddrawcompat") == 0)
        return NULL;
    if (shader_path()[0])
        return "NO EFFECT NOW: the shader preset does the scaling. ";
    /* (the start menu fills the screen; a windowed game is 3/4 of it unless mml.ini sizes it) */
    if (M.start && GetPrivateProfileIntA("video", "windowed", 0, M.ini)) {
        int ww = GetPrivateProfileIntA("video", "window_w", 0, M.ini);
        int wh = GetPrivateProfileIntA("video", "window_h", 0, M.ini);
        w = ww > 0 && wh > 0 ? ww : w * 3 / 4;
        h = ww > 0 && wh > 0 ? wh : h * 3 / 4;
    }
    /* the lines the picture is shown on: fewer than the window's when it has bars above and below */
    GetPrivateProfileStringA("video", "aspect", "fill", a, sizeof a, M.ini);
    shown = h;
    if (strcmp(a, "16:9") == 0 && w * 9 / 16 < h)
        shown = w * 9 / 16;
    else if (strcmp(a, "4:3") == 0 && w * 3 / 4 < h)
        shown = w * 3 / 4;
    res = effective_scale();
    lines = res ? 480 * res : shown;
    if (M.down && lines > (M.down == 1 ? 480 : 240))
        lines = M.down == 1 ? 480 : 240;
    if (lines < shown - 4)
        return NULL;
    return M.start ? "NO EFFECT NOW: the picture isn't being upscaled. Set Render resolution to 1x to see this filter. "
                   : "NO EFFECT NOW: the picture isn't being upscaled. Set Resolution to 1x to see this filter. ";
}

/* the row's help, the Music row's with the mod in the BGM folder, the Upscaling filter's with its note */
static const char *item_help(const item *it)
{
    if (it->kind == IT_UPSCALE) {
        static char buf[512];
        const char *idle = upscale_idle();
        if (idle) {
            _snprintf_s(buf, sizeof buf, _TRUNCATE, "%s%s", idle, it->help ? it->help : "");
            return buf;
        }
    }
    if (it->kind != IT_GF_MUSIC || !M.music_mod[M.edition])
        return it->help ? it->help : "";
    return "The soundtrack. Your BGM folder has the Unfinished Business mod: its tracks are cut at 3 minutes (loop points "
           "hide this in most of them), many are quieter (Music volume raises them) and the Game Over song is another "
           "one. Recommended instead: the PlayStation version's songs. " OK_KEY " makes them from the disc image of your "
           "own US PlayStation copy (about 400 MB, once), then switches between the two. Pick "
#ifdef __ANDROID__
           "the .bin (the first track's, if there are two).";
#elif defined(_WIN32)
           "its .cue, or the .bin of its first track. Needs the Recompiled executable (Display page).";
#else
           "its .cue, or the .bin of its first track.";
#endif
}

/* The combat style prompt: shown in the start menu until a style is chosen ([controls]
 * combat_style_seen), on a new install (after the import prompt) and after the update that brought
 * the styles, so nobody finds the controls changed without being asked. Starts on the style the
 * settings match (Adventure when none). Later (B / Esc) asks again next time. */
static const char *const ONBOARD_DESC[] = {
    "The controls you know: lock-on with the classic camera, shots go where Mega Man faces, and lock-on "
    "keeps him in place.",
    "Lock-on over the shoulder, and Mega Man moves while locked on: he strafes around enemies and jogs "
    "backward facing them.",
    "A third-person shooter: the camera stays over his shoulder, the aim button zooms in to aim freely at a "
    "crosshair, and aim assist helps you stay on target.",
};

static void onboard_input(int pressed)
{
    if (plat_take_back() || (pressed & K_BACK)) {
        M.onboard = 0;
        log_printf("menu: combat style: later");
        return;
    }
    if (pressed & (K_UP | K_LEFT))
        M.onboard_sel = (M.onboard_sel + NSTYLES - 1) % NSTYLES;
    if (pressed & (K_DOWN | K_RIGHT))
        M.onboard_sel = (M.onboard_sel + 1) % NSTYLES;
    if (!(pressed & (K_OK | K_PLAY)))
        return;
    M.onboard = 0;
    style_set(M.onboard_sel);
    apply(IT_STYLE);
    log_printf("menu: combat style chosen: %s", STYLES[M.onboard_sel].name);
}

static void draw_onboard(int w, int h)
{
    float u = gfx_ui_line(1.0f), pw = u * 26, ph, x, y, pad = u * 1.1f, ts = 0.7f, bh = u * 1.5f, ty, dh;
    double t = now_s();
    const char *body = "This version brings new ways to aim and shoot. Pick the style that suits you. Every option "
                       "can be changed any time in the settings, on the COMBAT page.";
    int i;
    float save = ui_alpha;
    if (pw > w - u * 2)
        pw = w - u * 2;
    g_help_h = 1e9f;
    dh = 0;
    for (i = 0; i < NSTYLES; i++) {   /* (room for the longest description) */
        float hh = wrap_text(0, 0, pw - pad * 2 - u * 0.6f, ONBOARD_DESC[i], 0, 0.86f, 0);
        if (hh > dh)
            dh = hh;
    }
    ph = pad + gfx_ui_font_line(UI_FONT_DISPLAY, ts) + u * 0.7f + wrap_text(0, 0, pw - pad * 2, body, 0, 0.9f, 0) +
         u * 0.8f + NSTYLES * (bh + u * 0.35f) + u * 0.3f + dh + u * 1.0f + u * 1.3f + pad * 0.6f;
    x = (w - pw) / 2;
    y = (h - ph) / 2;
    if (y < u * 0.5f)
        y = u * 0.5f;
    gfx_ui_rect(0, 0, (float)w, (float)h, ui_col(0xB0020610));   /* the menu behind, dimmed */
    ui_panel(x + u * 0.25f, y + u * 0.3f, pw, ph, u * 0.9f, 0x60000000, 0x60000000);
    ui_panel(x, y, pw, ph, u * 0.9f, COL_PANEL_TOP, COL_PANEL_BOT);
    ui_panel_edge(x, y, pw, ph, u * 0.9f, u * 0.08f, COL_EDGE);
    {
        float b = u * 0.7f, th = u * 0.12f;
        ui_line(x, y + b, x, y - th / 2, th, COL_YELLOW);
        ui_line(x - th / 2, y, x + b, y, th, COL_YELLOW);
        ui_line(x + pw, y + ph - b, x + pw, y + ph + th / 2, th, COL_YELLOW);
        ui_line(x + pw + th / 2, y + ph, x + pw - b, y + ph, th, COL_YELLOW);
    }
    ty = y + pad;
    ui_text_outlined(UI_FONT_DISPLAY, x + pad, ty, "CHOOSE YOUR COMBAT STYLE", 0xFFFFFFFF, 0xFF9EE2FF, ts, u * 0.06f,
                     0xFF061226);
    ty += gfx_ui_font_line(UI_FONT_DISPLAY, ts) + u * 0.25f;
    gfx_ui_hgrad(x + pad, ty, pw - pad * 2, 1.5f, ui_col(0xA05CC8FF), ui_col(0x005CC8FF));
    ty += u * 0.45f;
    ty += wrap_text(x + pad, ty, pw - pad * 2, body, 0xFFD2DEEA, 0.9f, 1) + u * 0.8f;
    for (i = 0; i < NSTYLES; i++) {
        float bx = x + pad, bw = pw - pad * 2, lw = gfx_ui_font_width(UI_FONT_BODY, STYLES[i].name, 0.95f);
        float lh = gfx_ui_font_line(UI_FONT_BODY, 0.95f);
        int sel = i == M.onboard_sel;
        if (sel) {
            float pulse = 0.5f + 0.5f * sinf((float)t * 5.0f);
            ui_slant(bx - u * 0.1f, ty - u * 0.1f, bw + u * 0.2f, bh + u * 0.2f, bh * 0.4f,
                     ui_with_alpha(COL_YELLOW, 0.3f + 0.3f * pulse), 0x00FFD23A);
            ui_slant(bx, ty, bw, bh, bh * 0.35f, COL_YELLOW, COL_YELLOW_LO);
            ui_arrow(bx - u * 0.4f + sinf((float)t * 6.0f) * u * 0.08f, ty + bh / 2, u * 0.4f, 1, COL_YELLOW);
        } else {
            ui_slant(bx, ty, bw, bh, bh * 0.35f, COL_BLUE, COL_BLUE_DARK);
        }
        ui_text(bx + (bw - lw) / 2, ty + (bh - lh) / 2, STYLES[i].name, sel ? COL_NAVY : 0xFFFFFFFF, 0.95f);
        ty += bh + u * 0.35f;
    }
    /* what the chosen one does */
    ty += u * 0.3f;
    gfx_ui_rect(x + pad, ty - u * 0.2f, u * 0.08f, dh + u * 0.4f, ui_col(COL_YELLOW));
    wrap_text(x + pad + u * 0.6f, ty, pw - pad * 2 - u * 0.6f, ONBOARD_DESC[M.onboard_sel], 0xFFD2DEEA, 0.86f, 1);
    ty += dh + u * 1.0f;
    {   /* the prompts */
        float fy = ty + u * 0.65f, fx = x + pad, r = u * 0.34f, sc = 0.7f, lh = gfx_ui_font_line(UI_FONT_BODY, sc);
        gfx_ui_rect(x + pad, ty + u * 0.05f, pw - pad * 2, 1, ui_col(0x14FFFFFF));
        if (M.pad_ui) {
            fx += dpad_glyph(fx, fy, r * 2) + u * 0.25f;
            fx += ui_text(fx, fy - lh / 2, "Choose", COL_DIM, sc) + u * 0.7f;
            fx += ui_pad_face(fx, fy, r, PB_A) + u * 0.25f;
            fx += ui_text(fx, fy - lh / 2, "Select", COL_DIM, sc) + u * 0.7f;
            fx += ui_pad_face(fx, fy, r, PB_B) + u * 0.25f;
            ui_text(fx, fy - lh / 2, "Later", COL_DIM, sc);
        } else {
            fx += ui_key_cap(fx, fy, r * 1.9f, "Arrows") + u * 0.25f;
            fx += ui_text(fx, fy - lh / 2, "Choose", COL_DIM, sc) + u * 0.7f;
            fx += ui_key_cap(fx, fy, r * 1.9f, "Enter") + u * 0.25f;
            fx += ui_text(fx, fy - lh / 2, "Select", COL_DIM, sc) + u * 0.7f;
            fx += ui_key_cap(fx, fy, r * 1.9f, "Esc") + u * 0.25f;
            ui_text(fx, fy - lh / 2, "Later", COL_DIM, sc);
        }
    }
    ui_alpha = save;
}

/* ---- the cheat menu (cheats.h) ----
   Its own panel, apart from the settings: F3 or Back + LB opens it in play, once the "Cheat menu" setting is on.
   Turning that setting on shows a warning first (draw_cheat_warning); the panel repeats it at its foot. */

static struct {
    int open, warn, warn_sel, cursor, scroll;
    int held_dir;
    double held_since, last_repeat, note_until;
    float shown, warn_shown, sel_y;
    int sel_valid;
    char note[160];
} CH;

/* a question asked from elsewhere (menu_confirm): sel 0 = yes, 1 = Cancel */
static struct {
    int open, sel, result;
    float shown;
    char title[64], body[240], yes[48];
} CF;

static const char CHEAT_WARNING[] =
    "Cheats change the game while you play, and they can break it. They can skip or lock story events, give "
    "you things the game doesn't expect you to have yet, leave a save impossible to finish or damage it.\n\n"
    "Back up your saves first, and play with cheats at your own risk.\n\n"
    "Once on, load a game and open the cheat menu with F3, or " PT_BACK " + " PT_LB " on a controller. The "
    "cheats you turn on belong to that save: your other saves don't get them.";

static void cheat_set_open(int open)
{
    CH.open = open;
    CH.cursor = -1;
    CH.sel_valid = 0;
    rec_check_pause(open || M.open);
    M.block = 1;   /* until every key/button is let go: nothing leaks into the game */
    CH.note[0] = 0;
    log_printf("menu: cheat menu %s", open ? "open" : "closed");
}

static void cheat_panel_close(void)
{
    if (CH.open)
        cheat_set_open(0);
}

static void cheat_warn_open(void)
{
    CH.warn = 1;
    CH.warn_sel = 1;   /* (Cancel) */
    M.block = 1;
}

static int cheat_row_ok(int i)
{
    return i >= 0 && i < cheats_row_count() && cheats_row(i)->kind != CHR_SECTION;
}

static void cheat_move(int dir)
{
    int n = cheats_row_count(), i = CH.cursor;
    do
        i = (i + dir + n) % n;
    while (!cheat_row_ok(i));
    CH.cursor = i;
}

int menu_confirm(const char *title, const char *body, const char *yes)
{
    if (!M.ready)
        return 0;
    strncpy_s(CF.title, sizeof CF.title, title, _TRUNCATE);
    strncpy_s(CF.body, sizeof CF.body, body, _TRUNCATE);
    strncpy_s(CF.yes, sizeof CF.yes, yes, _TRUNCATE);
    CF.sel = 1;
    CF.result = -1;
    CF.open = 1;
    M.block = 1;   /* (the button that asked isn't an answer) */
    return 1;
}

int menu_confirm_result(void)
{
    return CF.result;
}

void menu_confirm_close(void)
{
    if (CF.open)
        M.block = 1;
    CF.open = 0;
}

static void confirm_input(int pressed)
{
    if (M.block) {
        plat_take_back();
        return;
    }
    if (plat_take_back() || (pressed & K_BACK)) {
        CF.result = 0;
        menu_confirm_close();
        return;
    }
    if (pressed & (K_UP | K_DOWN | K_LEFT | K_RIGHT))
        CF.sel = !CF.sel;
    if (pressed & (K_OK | K_PLAY)) {
        CF.result = !CF.sel;
        menu_confirm_close();
    }
}

static void cheat_input(int keys, int pressed, WORD buttons)
{
    int dir = 0;
    double t;
    if (M.block) {
        plat_take_back();
        return;
    }
    (void)buttons;
    if (CH.warn) {   /* the warning: Turn on / Cancel (Cancel first, so a stray press doesn't enable it) */
        if (plat_take_back() || (pressed & (K_BACK | K_CHEATS))) {
            CH.warn = 0;
            M.block = 1;
            return;
        }
        if (pressed & (K_UP | K_DOWN | K_LEFT | K_RIGHT))
            CH.warn_sel = !CH.warn_sel;
        if (pressed & (K_OK | K_PLAY)) {
            CH.warn = 0;
            M.block = 1;
            if (!CH.warn_sel) {
                cheats_set_enabled(1);
                note("Cheat menu on: open it in play with F3, or Back + LB on a controller");
            }
        }
        return;
    }
    if (plat_take_back() || (pressed & (K_BACK | K_CHEATS))) {
        cheat_set_open(0);
        return;
    }
    if (CH.cursor < 0)
        cheat_move(1);
    t = now_s();
    if (keys & K_UP) dir = K_UP;
    else if (keys & K_DOWN) dir = K_DOWN;
    else if (keys & K_LEFT) dir = K_LEFT;
    else if (keys & K_RIGHT) dir = K_RIGHT;
    if (dir != CH.held_dir) {
        CH.held_dir = dir;
        CH.held_since = CH.last_repeat = t;
        if (!dir)
            return;
    } else if (!dir || t - CH.held_since < 0.35 || t - CH.last_repeat < 0.07) {
        dir = 0;
    } else {
        CH.last_repeat = t;
    }
    if (dir == K_UP)
        cheat_move(-1);
    else if (dir == K_DOWN)
        cheat_move(1);
    else if ((dir == K_LEFT || dir == K_RIGHT) && cheats_row(CH.cursor)->kind != CHR_ACTION) {
        const char *m = cheats_change(CH.cursor, dir == K_RIGHT ? 1 : -1);
        if (m) {
            strcpy_s(CH.note, sizeof CH.note, m);
            CH.note_until = t + 4.0;
        }
        M.kick_dir = dir == K_RIGHT ? 1 : -1;
        M.kick_at = t;
    }
    if (pressed & K_OK) {
        const char *m = cheats_change(CH.cursor, 1);
        if (m) {
            strcpy_s(CH.note, sizeof CH.note, m);
            CH.note_until = t + 4.0;
        }
        M.kick_dir = 1;
        M.kick_at = t;
    }
}

/* a row's value on the right: a light and On / Off, the multiplier, or Run for an action */
static void cheat_value(int i, float vx, float cy, float u, int selected, double t)
{
    const cheat_row *r = cheats_row(i);
    char v[32];
    float sc = 0.86f, th = gfx_ui_font_line(UI_FONT_BODY, sc), x = vx, kick = 0, aw = u * 0.42f;
    int on = r->kind == CHR_TOGGLE ? cheats_value(i) : -1;
    if (r->kind == CHR_ACTION)
        strcpy_s(v, sizeof v, "Run");
    else
        cheats_value_text(i, v, sizeof v);
    if (selected) {
        double since = t - M.kick_at;
        if (since < 0.18)
            kick = (float)(1 - since / 0.18) * u * 0.22f;
        if (r->kind != CHR_ACTION) {
            ui_arrow(x - aw / 2 + (M.kick_dir > 0 ? kick : 0), cy, aw, 1, COL_YELLOW);
            x -= aw + u * 0.35f;
        }
    }
    if (on >= 0) {   /* status light */
        float rr = u * 0.2f;
        x -= rr * 2;
        if (on) {
            gfx_ui_circle(x + rr, cy, rr * 2.0f, ui_col(0x3062F06E));
            gfx_ui_circle(x + rr, cy, rr, ui_col(0xFF62F06E));
            gfx_ui_circle(x + rr * 0.75f, cy - rr * 0.3f, rr * 0.35f, ui_col(0xC0FFFFFF));
        } else {
            gfx_ui_circle(x + rr, cy, rr, ui_col(0xFF3A4656));
        }
        x -= u * 0.3f;
    }
    x -= gfx_ui_font_width(UI_FONT_BODY, v, sc);
    ui_text(x, cy - th / 2, v, r->kind == CHR_ACTION ? COL_YELLOW : selected ? 0xFFFFFFFF : (on == 0 ? COL_DIM : COL_TEXT),
            sc);
    if (selected && r->kind != CHR_ACTION)
        ui_arrow(x - u * 0.35f - aw / 2 - (M.kick_dir < 0 ? kick : 0), cy, aw, -1, COL_YELLOW);
}

static void draw_cheat_panel(int w, int h, float u, double t, float dt)
{
    float pad = u * 0.75f, cut = u * 0.9f, rowh = u * 1.3f, head_h = u * 2.3f, help_h = u * 2.3f, warn_h = u * 1.7f;
    float foot_h = u * 1.5f, pw = u * 19, ph, x, y, rows_y, slide;
    int n = cheats_row_count(), fit, shown_n, i;
    if (CH.open)
        CH.shown = CH.shown + dt / 0.18f > 1 ? 1 : CH.shown + dt / 0.18f;
    else
        CH.shown = CH.shown - dt / 0.12f < 0 ? 0 : CH.shown - dt / 0.12f;
    if (CH.shown <= 0)
        return;
    ui_alpha = ui_ease_out(CH.shown);
    if (pw > w - 2 * u)
        pw = w - 2 * u;
    fit = (int)((h - u * 1.0f - (head_h + u * 0.5f + u * 0.4f + help_h + warn_h + foot_h + pad)) / rowh);
    if (fit < 4)
        fit = 4;
    shown_n = n < fit ? n : fit;
    ph = head_h + u * 0.5f + shown_n * rowh + u * 0.4f + help_h + warn_h + foot_h + pad;
    slide = (1 - ui_alpha) * u * 4;
    x = u * 1.2f - slide;
    y = (h - ph) / 2;
    if (y < u * 0.5f)
        y = u * 0.5f;
    gfx_ui_hgrad(0, 0, w * 0.62f, (float)h, ui_col(0x99030812), ui_col(0x00030812));
    ui_panel(x + u * 0.25f, y + u * 0.3f, pw, ph, cut, 0x60000000, 0x60000000);
    ui_panel(x, y, pw, ph, cut, COL_PANEL_TOP, COL_PANEL_BOT);
    for (i = 0; i < (int)(ph / 3); i++)
        gfx_ui_rect(x + (i * 3 > ph - cut ? cut * (1 - (ph - i * 3) / cut) : 0), y + i * 3,
                    pw - (i * 3 < cut ? cut - i * 3 : 0) - (i * 3 > ph - cut ? cut * (1 - (ph - i * 3) / cut) : 0),
                    1, ui_col(0x0C000000));
    ui_panel_edge(x, y, pw, ph, cut, u * 0.08f, COL_EDGE);
    ui_panel_edge(x + u * 0.18f, y + u * 0.18f, pw - u * 0.36f, ph - u * 0.36f, cut * 0.85f, 1.0f, 0x405CC8FF);
    {   /* yellow brackets on the two square corners */
        float b = u * 0.7f, th = u * 0.12f, o = u * 0.02f;
        ui_line(x - o, y + b, x - o, y - o - th / 2, th, COL_YELLOW);
        ui_line(x - o - th / 2, y - o, x + b, y - o, th, COL_YELLOW);
        ui_line(x + pw + o, y + ph - b, x + pw + o, y + ph + o + th / 2, th, COL_YELLOW);
        ui_line(x + pw + o + th / 2, y + ph + o, x + pw - b, y + ph + o, th, COL_YELLOW);
    }
    {   /* header: the blue band with the title, hazard stripes */
        float bx = x + u * 0.18f, by = y + u * 0.18f, bw = pw * 0.5f, bh = head_h - u * 0.55f;
        float ts = 0.62f, tx = x + pad, ty, xy[8];
        uint32_t c[4];
        xy[0] = bx; xy[1] = by;
        xy[2] = bx + bw; xy[3] = by;
        xy[4] = bx + bw - bh * 0.5f; xy[5] = by + bh;
        xy[6] = bx; xy[7] = by + bh;
        c[0] = ui_col(COL_BLUE); c[1] = ui_col(COL_BLUE_DARK); c[2] = ui_col(COL_BLUE_DARK); c[3] = ui_col(0xFF1854B8);
        gfx_ui_quad(xy, c);
        gfx_ui_rect(bx, by + bh - u * 0.08f, bw - bh * 0.5f, u * 0.08f, ui_col(COL_YELLOW));
        ty = by + (bh - gfx_ui_font_line(UI_FONT_DISPLAY, ts)) / 2;
        ui_text_outlined(UI_FONT_DISPLAY, tx, ty, "CHEATS", 0xFFFFFFFF, 0xFF9EE2FF, ts, u * 0.06f, 0xFF061226);
        {
            float sx0 = bx + bw + u * 0.2f, sx1 = x + pw - cut - u * 0.1f, sh = u * 0.32f, sy = by + bh - sh;
            float step = sh * 1.6f, sxx;
            for (sxx = sx0; sxx + step <= sx1; sxx += step)
                ui_slant(sxx, sy, step * 0.5f, sh, sh, COL_YELLOW, COL_YELLOW_LO);
            ui_text(sx0, by + u * 0.05f, "kept in this save", COL_DIM, 0.58f);
        }
    }
    rows_y = y + head_h + u * 0.5f;
    {   /* the rows */
        float fade_in = 1, target, sy;
        if (CH.cursor >= 0) {
            if (CH.cursor < CH.scroll)
                CH.scroll = CH.cursor;
            if (CH.cursor >= CH.scroll + shown_n)
                CH.scroll = CH.cursor - shown_n + 1;
        }
        if (CH.scroll > n - shown_n)
            CH.scroll = n - shown_n;
        if (CH.scroll < 0)
            CH.scroll = 0;
        if (CH.cursor >= 0) {
            target = rows_y + (CH.cursor - CH.scroll) * rowh;
            if (!CH.sel_valid) {
                CH.sel_y = target;
                CH.sel_valid = 1;
            }
            CH.sel_y += (target - CH.sel_y) * (dt * 20 > 1 ? 1 : dt * 20);
            sy = CH.sel_y;
            {
                float bob = sinf((float)t * 6.0f) * u * 0.08f, pulse = 0.75f + 0.25f * sinf((float)t * 4.0f);
                ui_slant(x + pad * 0.6f, sy + u * 0.08f, pw - pad * 1.4f, rowh - u * 0.16f, u * 0.25f,
                         ui_with_alpha(0xFF2F8FE8, 0.85f * pulse), 0x302F8FE8);
                gfx_ui_rect(x + pad * 0.6f, sy + u * 0.08f, u * 0.09f, rowh - u * 0.16f, ui_col(COL_YELLOW));
                ui_arrow(x + pad * 0.35f + bob, sy + rowh / 2, u * 0.38f, 1, COL_YELLOW);
            }
        }
        if (CH.scroll > 0) {
            float ax = x + pw / 2, ay = rows_y - u * 0.05f, s = u * 0.22f;
            gfx_ui_tri(ax, ay - s, ax + s, ay, ax - s, ay, ui_col(COL_DIM));
        }
        if (CH.scroll + shown_n < n) {
            float ax = x + pw / 2, ay = rows_y + shown_n * rowh + u * 0.05f, s = u * 0.22f;
            gfx_ui_tri(ax - s, ay, ax + s, ay, ax, ay + s, ui_col(COL_DIM));
        }
        for (i = 0; i < shown_n; i++) {
            int row = CH.scroll + i;
            const cheat_row *r = cheats_row(row);
            float ry = rows_y + i * rowh, cy = ry + rowh / 2;
            int sel = row == CH.cursor;
            if (r->kind == CHR_SECTION) {
                start_section(x + pad * 1.2f, ry, pw - pad * 2.4f, rowh, u, r->label);
                continue;
            }
            if (i > 0 && cheats_row(row - 1)->kind != CHR_SECTION)
                gfx_ui_rect(x + pad * 1.2f, ry, pw - pad * 2.2f, 1, ui_col(0x14FFFFFF));
            ui_text(x + pad * 1.6f, cy - gfx_ui_font_line(UI_FONT_BODY, 0.9f) / 2, r->label,
                    sel ? 0xFFFFFFFF : 0xFFC4D3E2, 0.9f);
            cheat_value(row, x + pw - pad * 1.2f, cy, u, sel, t);
        }
        (void)fade_in;
    }
    {   /* help for the selected row, or what the last action did */
        float hy = rows_y + shown_n * rowh + u * 0.4f, hx = x + pad * 1.2f, hw = pw - pad * 2.4f;
        gfx_ui_hgrad(hx, hy, hw, 1.5f, ui_col(0xA05CC8FF), ui_col(0x005CC8FF));
        hy += u * 0.35f;
        g_help_h = help_h - u * 0.45f;
        if (CH.note[0] && t < CH.note_until) {
            wrapped(hx, hy, hw, CH.note, COL_YELLOW, 0.72f);
        } else if (CH.cursor >= 0) {
            char help[600];
            button_words(cheats_row(CH.cursor)->help, help, sizeof help);
            wrapped(hx, hy, hw, help, 0xFFB4C6D8, 0.72f);
        }
        hy += help_h - u * 0.1f;
        {   /* the warning, always */
            float s = u * 0.55f, wy = hy + (warn_h - s) / 2 - u * 0.1f;
            gfx_ui_hgrad(hx, hy - u * 0.15f, hw, 1.5f, ui_col(0x80FFB347), ui_col(0x00FFB347));
            gfx_ui_tri(hx + s / 2, wy + u * 0.05f, hx + s, wy + s + u * 0.05f, hx, wy + s + u * 0.05f, ui_col(COL_WARN));
            ui_text(hx + s * 0.38f, wy + s * 0.18f, "!", COL_NAVY, 0.5f);
            g_help_h = warn_h;
            wrapped(hx + s + u * 0.3f, hy, hw - s - u * 0.3f,
                    "Cheats can break the game. Play with them at your own risk.", COL_WARN, 0.7f);
        }
    }
    {   /* button prompts */
        float fy = y + ph - foot_h / 2 - pad * 0.1f, fx = x + pad * 1.2f, r = u * 0.34f, sc = 0.68f;
        float lh = gfx_ui_font_line(UI_FONT_BODY, sc);
        gfx_ui_rect(x + pad * 1.2f, fy - foot_h / 2, pw - pad * 2.4f, 1, ui_col(0x14FFFFFF));
        if (M.pad_ui) {
            fx += dpad_glyph(fx, fy, r * 2) + u * 0.25f;
            fx += ui_text(fx, fy - lh / 2, "Choose", COL_DIM, sc) + u * 0.7f;
            fx += ui_pad_face(fx, fy, r, PB_A) + u * 0.25f;
            fx += ui_text(fx, fy - lh / 2, "Change", COL_DIM, sc) + u * 0.7f;
            fx += ui_pad_face(fx, fy, r, PB_B) + u * 0.25f;
            ui_text(fx, fy - lh / 2, "Close", COL_DIM, sc);
        } else {
            fx += ui_key_cap(fx, fy, r * 1.9f, "Arrows") + u * 0.25f;
            fx += ui_text(fx, fy - lh / 2, "Choose", COL_DIM, sc) + u * 0.7f;
            fx += ui_key_cap(fx, fy, r * 1.9f, "Enter") + u * 0.25f;
            fx += ui_text(fx, fy - lh / 2, "Change", COL_DIM, sc) + u * 0.7f;
            fx += ui_key_cap(fx, fy, r * 1.9f, "F3") + u * 0.25f;
            ui_text(fx, fy - lh / 2, "Close", COL_DIM, sc);
        }
    }
}

/* the warning over the settings, when the Cheat menu setting is turned on */
/* a question in a box over everything: a warning sign and title, the text, two answers */
static void draw_question(int w, int h, float u, double t, float shown, float pw, const char *title,
                          const char *text, const char *const labels[2], int choice)
{
    float ph, x, y, pad = u * 1.1f, ts = 0.7f, bh = u * 1.5f, ty;
    char body[900];
    int i;
    ui_alpha = ui_ease_out(shown);
    button_words(text, body, sizeof body);
    if (pw > w - u * 2)
        pw = w - u * 2;
    g_help_h = 1e9f;
    ph = pad + gfx_ui_font_line(UI_FONT_DISPLAY, ts) + u * 0.7f + wrap_text(0, 0, pw - pad * 2, body, 0, 0.9f, 0) +
         u * 0.8f + 2 * (bh + u * 0.35f) + u * 0.3f + u * 1.3f + pad * 0.6f;
    x = (w - pw) / 2;
    y = (h - ph) / 2;
    if (y < u * 0.5f)
        y = u * 0.5f;
    gfx_ui_rect(0, 0, (float)w, (float)h, ui_col(0xB0020610));
    ui_panel(x + u * 0.25f, y + u * 0.3f, pw, ph, u * 0.9f, 0x60000000, 0x60000000);
    ui_panel(x, y, pw, ph, u * 0.9f, COL_PANEL_TOP, COL_PANEL_BOT);
    ui_panel_edge(x, y, pw, ph, u * 0.9f, u * 0.08f, COL_WARN);
    {
        float b = u * 0.7f, th = u * 0.12f;
        ui_line(x, y + b, x, y - th / 2, th, COL_YELLOW);
        ui_line(x - th / 2, y, x + b, y, th, COL_YELLOW);
        ui_line(x + pw, y + ph - b, x + pw, y + ph + th / 2, th, COL_YELLOW);
        ui_line(x + pw + th / 2, y + ph, x + pw - b, y + ph, th, COL_YELLOW);
    }
    ty = y + pad;
    {   /* the warning sign, then the title */
        float s = gfx_ui_font_line(UI_FONT_DISPLAY, ts) * 0.9f;
        gfx_ui_tri(x + pad + s / 2, ty, x + pad + s, ty + s, x + pad, ty + s, ui_col(COL_WARN));
        ui_text(x + pad + s * 0.4f, ty + s * 0.3f, "!", COL_NAVY, 0.6f);
        ui_text_outlined(UI_FONT_DISPLAY, x + pad + s + u * 0.4f, ty, title, 0xFFFFFFFF, 0xFFFFD090,
                         ts, u * 0.06f, 0xFF061226);
    }
    ty += gfx_ui_font_line(UI_FONT_DISPLAY, ts) + u * 0.25f;
    gfx_ui_hgrad(x + pad, ty, pw - pad * 2, 1.5f, ui_col(0xA0FFB347), ui_col(0x00FFB347));
    ty += u * 0.45f;
    ty += wrap_text(x + pad, ty, pw - pad * 2, body, 0xFFD2DEEA, 0.9f, 1) + u * 0.8f;
    for (i = 0; i < 2; i++) {
        float bx = x + pad, bw = pw - pad * 2, lw = gfx_ui_font_width(UI_FONT_BODY, labels[i], 0.95f);
        float lh = gfx_ui_font_line(UI_FONT_BODY, 0.95f);
        int sel = i == choice;
        if (sel) {
            float pulse = 0.5f + 0.5f * sinf((float)t * 5.0f);
            ui_slant(bx - u * 0.1f, ty - u * 0.1f, bw + u * 0.2f, bh + u * 0.2f, bh * 0.4f,
                     ui_with_alpha(COL_YELLOW, 0.3f + 0.3f * pulse), 0x00FFD23A);
            ui_slant(bx, ty, bw, bh, bh * 0.35f, COL_YELLOW, COL_YELLOW_LO);
            ui_arrow(bx - u * 0.4f + sinf((float)t * 6.0f) * u * 0.08f, ty + bh / 2, u * 0.4f, 1, COL_YELLOW);
        } else {
            ui_slant(bx, ty, bw, bh, bh * 0.35f, i == 0 ? COL_BLUE : 0xFF183052, i == 0 ? COL_BLUE_DARK : 0xFF122440);
        }
        ui_text(bx + (bw - lw) / 2, ty + (bh - lh) / 2, labels[i], sel ? COL_NAVY : (i == 0 ? 0xFFFFFFFF : COL_DIM), 0.95f);
        ty += bh + u * 0.35f;
    }
    {
        float fy = ty + u * 0.65f, fx = x + pad, r = u * 0.34f, sc = 0.7f, lh = gfx_ui_font_line(UI_FONT_BODY, sc);
        gfx_ui_rect(x + pad, ty + u * 0.05f, pw - pad * 2, 1, ui_col(0x14FFFFFF));
        if (M.pad_ui) {
            fx += dpad_glyph(fx, fy, r * 2) + u * 0.25f;
            fx += ui_text(fx, fy - lh / 2, "Choose", COL_DIM, sc) + u * 0.7f;
            fx += ui_pad_face(fx, fy, r, PB_A) + u * 0.25f;
            fx += ui_text(fx, fy - lh / 2, "Select", COL_DIM, sc) + u * 0.7f;
            fx += ui_pad_face(fx, fy, r, PB_B) + u * 0.25f;
            ui_text(fx, fy - lh / 2, "Cancel", COL_DIM, sc);
        } else {
            fx += ui_key_cap(fx, fy, r * 1.9f, "Arrows") + u * 0.25f;
            fx += ui_text(fx, fy - lh / 2, "Choose", COL_DIM, sc) + u * 0.7f;
            fx += ui_key_cap(fx, fy, r * 1.9f, "Enter") + u * 0.25f;
            fx += ui_text(fx, fy - lh / 2, "Select", COL_DIM, sc) + u * 0.7f;
            fx += ui_key_cap(fx, fy, r * 1.9f, "Esc") + u * 0.25f;
            ui_text(fx, fy - lh / 2, "Cancel", COL_DIM, sc);
        }
    }
}

static void draw_cheat_warning(int w, int h, float u, double t, float dt)
{
    static const char *const labels[2] = { "I understand: turn the cheat menu on", "Cancel" };
    if (CH.warn)
        CH.warn_shown = CH.warn_shown + dt / 0.15f > 1 ? 1 : CH.warn_shown + dt / 0.15f;
    else
        CH.warn_shown = CH.warn_shown - dt / 0.1f < 0 ? 0 : CH.warn_shown - dt / 0.1f;
    if (CH.warn_shown > 0)
        draw_question(w, h, u, t, CH.warn_shown, u * 24, "CHEATS CAN BREAK THE GAME", CHEAT_WARNING, labels,
                      CH.warn_sel);
}

static void draw_confirm(int w, int h, float u, double t, float dt)
{
    const char *labels[2];
    if (CF.open)
        CF.shown = CF.shown + dt / 0.15f > 1 ? 1 : CF.shown + dt / 0.15f;
    else
        CF.shown = CF.shown - dt / 0.1f < 0 ? 0 : CF.shown - dt / 0.1f;
    if (CF.shown <= 0)
        return;
    labels[0] = CF.yes;
    labels[1] = "Cancel";
    draw_question(w, h, u, t, CF.shown, u * 18, CF.title, CF.body, labels, CF.sel);
}

static void draw_cheats(int w, int h)
{
    static double last;
    double t = now_s();
    float u = gfx_ui_line(1.0f), dt = last > 0 ? (float)(t - last) : 0;
    if (dt > 0.1f)
        dt = 0.1f;
    last = t;
    draw_cheat_panel(w, h, u, t, dt);
    draw_cheat_warning(w, h, u, t, dt);
    draw_confirm(w, h, u, t, dt);
    /* a reminder, small, in the top right corner: only in a game that has had a cheat used in it */
    if (!M.start && !CH.open && cheats_enabled() && cheats_save_marked()) {
        float sc = 0.55f, tw = gfx_ui_font_width(UI_FONT_BODY, "CHEATS ON", sc);
        ui_alpha = 0.8f;
        ui_text((float)w - u * 0.6f - tw, u * 0.5f, "CHEATS ON", COL_WARN, sc);
    }
}

int menu_pad_buttons(void)
{
    return M.ready ? M.pad_now : 0;
}

void menu_frame(void)
{
    WORD buttons;
    int keys, pressed, dir = 0;
    double t;
    if (!M.ready)
        return;
    cheats_frame();
    if (CH.open && !cheats_in_game())   /* the game it belonged to is gone (back to the title) */
        cheat_set_open(0);
    keys = read_keys(&buttons);
    M.pad_now = buttons;
    pressed = keys & ~M.prev_keys;
    M.prev_keys = keys;
    if (M.cap) {   /* a key row waits for its new key: nothing else counts */
        key_capture(buttons);
        return;
    }
    if (M.block && !keys && !buttons)
        M.block = 0;
    if (CF.open) {   /* a question is up: it has the controls */
        confirm_input(pressed);
        return;
    }
    if (CH.warn || CH.open) {   /* the cheat menu (or its warning) has the controls */
        cheat_input(keys, pressed, buttons);
        return;
    }
    if (M.start) {
        if (gf_busy()) {   /* the import goes on */
            char line[200], d[MAX_PATH];
            int st = gamefiles_import_poll(line, sizeof line, &M.gf_progress);
            /* The folder picker takes the pad while it is open: the A (or B) that closes it is
               still down when we are back, and would count as a press here (A on the row would
               open the picker again, B would close the app). Nothing counts until all is let go. */
            M.block = 1;
            if (line[0])
                strcpy_s(M.gf_line, sizeof M.gf_line, line);
            if (st == IMPORT_DONE) {
                M.gf_state = IMPORT_IDLE;
                strcpy_s(M.gf_line, sizeof M.gf_line, "Checking the game...");
                gamefiles_dir(M.game_dir, M.gf_jp, d, sizeof d);
                if (gamefiles_finish(d, line, sizeof line)) {
                    M.gf_ready[M.gf_jp] = 1;
                    {   /* (subtitles and voices can come with the imported folder) */
                        char sp[MAX_PATH];
                        _snprintf_s(sp, sizeof sp, _TRUNCATE, "%s\\Modernization\\subtitles_en.txt", M.game_dir);
                        M.subs_there = GetFileAttributesA(sp) != INVALID_FILE_ATTRIBUTES;
                        M.voices_built = voice_built(M.game_dir);
                    }
                    gamefiles_defaults(M.game_dir);   /* (the intro, CAPCOM.AVI) */
                    M.edition = M.gf_jp;   /* (the one just imported plays) */
                    WritePrivateProfileStringA("general", "edition", M.edition ? "japanese" : "us", M.ini);
                    _snprintf_s(M.gf_line, sizeof M.gf_line, _TRUNCATE, "Ready. Press %s to play.",
                                M.pad_ui ? pad_word(PB_START) : "Enter");
                    music_mod_look();
                    log_printf("menu: game files imported (the %s version)", M.gf_jp ? "Japanese" : "US");
                } else {
                    M.gf_ready[M.gf_jp] = 0;
                    M.gf_state = IMPORT_FAILED;
                    strcpy_s(M.gf_line, sizeof M.gf_line, line);
                }
            } else if (st == IMPORT_FAILED || st == IMPORT_CANCELLED || st == IMPORT_IDLE) {
                M.gf_state = st;
                log_printf("menu: game files: %s", M.gf_line);
            } else if (st == IMPORT_COPYING)   /* (the row shows the progress from now on) */
                M.gf_state = st;
        }
        if (M.tk_state == TASK_RUNNING) {   /* an extra goes on (the menu stays in use) */
            char line[200];
            int st = gamefiles_task_poll(line, sizeof line, &M.tk_progress);
            if (M.tk_kind == IT_GF_MUSIC && M.tk_progress <= 0)
                M.block = 1;   /* (the file picker is open: as for the import above) */
            if (line[0])
                strcpy_s(M.tk_line, sizeof M.tk_line, line);
            if (st == TASK_DONE && M.tk_kind == IT_GF_SUBS) {
                M.subs_there = M.subs_on = 1;
                WritePrivateProfileStringA("general", "subtitles", "1", M.ini);
                strcpy_s(M.tk_line, sizeof M.tk_line, "Subtitles downloaded and on. The Rockman DASH PSP English "
                         "project made them: github.com/JamesAZ0/RockmanDASH-PSP-English-Patcher");
            } else if (st == TASK_DONE && M.tk_kind == IT_GF_MUSIC) {
                M.ps1_built = M.ps1_on = 1;
                WritePrivateProfileStringA("general", "music", "playstation", M.ini);
                strcpy_s(M.tk_line, sizeof M.tk_line, "PlayStation music made and on.");
                menu_music_again();
            } else if (st == TASK_DONE) {
                M.voices_built = M.voices_jp = 1;
                WritePrivateProfileStringA("general", "voices", "japanese", M.ini);
                strcpy_s(M.tk_line, sizeof M.tk_line, "Japanese voices built and on.");
            }
            if (st != TASK_RUNNING) {
                M.tk_state = st == TASK_DONE ? TASK_DONE : TASK_FAILED;
                log_printf("menu: %s", M.tk_line);
            }
        }
        if (update_can() && M.up_started) {   /* the update goes on in its own thread */
            char line[200], ver[48];
            int st = update_poll(line, sizeof line, ver, sizeof ver, &M.up_progress);
            strcpy_s(M.up_line, sizeof M.up_line, line);
            strcpy_s(M.up_ver, sizeof M.up_ver, ver);
            if (st != M.up_state) {
                log_printf("menu: update %d -> %d (%s)", M.up_state, st, line);
                if (st == UPD_AVAILABLE && M.up_state == UPD_CHECKING && !M.up_manual)
                    note("A new version is out: see the GAME page");
            }
            M.up_state = st;
#ifdef _WIN32
            if (st == UPD_INSTALLING) {   /* Setup runs: it replaces this program's files */
                M.quit = 1;
                return;
            }
#elif defined(__linux__) && !defined(__ANDROID__)
            if (st == UPD_INSTALLING) {   /* the new files are in: the new program, back in this menu */
                WritePrivateProfileStringA("general", "menu_once", "1", M.ini);
                if (!plat_relaunch_menu(M.game_dir))
                    note("Updated: close the app and start it again");
                return;
            }
#endif
        }
        if (M.block) {   /* (see above) */
            plat_take_back();
            return;
        }
        if (M.welcome) {
            welcome_input(pressed);
            return;
        }
        if (M.onboard) {
            onboard_input(pressed);
            return;
        }
        if (M.modcard) {
            modcard_input(pressed);
            return;
        }
        if (M.page == PG_DEV && (plat_take_back() || (pressed & K_BACK))) {   /* back to where it was opened */
            set_page(M.dev_from);
            return;
        }
        if (plat_take_back() || (pressed & K_BACK)) {   /* B or Android's Back: close the app */
            M.quit = 1;
            return;
        }
        if ((pressed & K_PLAY) || (M.on_play && (pressed & K_OK))) {
            if (M.tk_state == TASK_RUNNING) {   /* (the game reads what is being written) */
                set_page(PAGE_FILES);
                note(M.tk_kind == IT_GF_SUBS ? "Wait for the subtitles to finish downloading"
                                             : "Wait for the voices to finish building");
                return;
            }
            if (gamefiles_can_import() && !M.gf_ready[M.edition]) {   /* nothing to play yet */
                set_page(PAGE_FILES);
                note(M.gf_ready[!M.edition] ? (M.edition ? "Import the Japanese version first, or play the US one"
                                                         : "Import the US version first, or play the Japanese one")
                                            : "Import your game files first");
                return;
            }
            M.play = 1;
            return;
        }
    } else if (plat_take_back()) {   /* Android's Back: closes the menu, else twice quits the game */
        double now = now_s();
        if (M.open) {
            set_open(0);
        } else if (now - M.back_at < 2.5) {
            log_printf("menu: Back twice, the game closes");
            plat_quit();
        } else {
            M.back_at = now;
            toast_post(TOAST_ICON_WARN, TOAST_OFF, "PRESS BACK AGAIN", NULL, "to close the game");
        }
    }
    if (pressed & K_TOGGLE && !M.start) {
        set_open(!M.open);
        return;
    }
    if ((pressed & K_CHEATS) && !M.start && cheats_enabled() && cheats_in_game()) {
        if (M.open)
            set_open(0);
        cheat_set_open(1);
        return;
    }
    if (!M.open) {
        M.hold_kind = 0;
        M.hold_ready = 0;
        return;
    }
    if (!M.start) {   /* held Back / F2: the start menu; held Start / F4: quit (not while the chord that opened this is still down) */
        int h = (keys & K_HOLD_MENU) ? HOLD_MENU : (keys & K_HOLD_QUIT) ? HOLD_QUIT : 0;
        if (!(keys & (K_HOLD_MENU | K_HOLD_QUIT)) && !(buttons & (BTN_BACK | BTN_START)))
            M.hold_ready = 1;
        if (!h || !M.hold_ready) {
            M.hold_kind = 0;
        } else if (M.hold_kind != h) {
            M.hold_kind = h;
            M.hold_since = now_s();
        } else if (now_s() - M.hold_since >= HOLD_S) {
            M.hold_kind = 0;
            M.hold_ready = 0;
            leave_game(h);
            return;
        }
    }
    if (M.start) {   /* held Y: the DEVELOPER page, or back from it */
        if (!(keys & K_DEV)) {
            M.dev_ready = 1;
            M.dev_since = 0;
        } else if (M.dev_ready && !M.dev_since) {
            M.dev_since = now_s();
        } else if (M.dev_ready && now_s() - M.dev_since >= HOLD_S) {
            M.dev_ready = 0;
            M.dev_since = 0;
            if (M.page == PG_DEV) {
                set_page(M.dev_from);
            } else {
                M.dev_from = M.page;
                NPAGES = PG_DEV + 1;
                set_page(PG_DEV);
            }
            return;
        }
    }
    if ((pressed & K_BACK) && !M.start) {
        set_open(0);
        return;
    }
    if (pressed & K_PREV)
        set_page(M.page - 1);
    if (pressed & K_NEXT)
        set_page(M.page + 1);
    /* direction with hold-to-repeat */
    t = now_s();
    if (keys & K_UP) dir = K_UP;
    else if (keys & K_DOWN) dir = K_DOWN;
    else if (keys & K_LEFT) dir = K_LEFT;
    else if (keys & K_RIGHT) dir = K_RIGHT;
    if (dir != M.held_dir) {
        M.held_dir = dir;
        M.held_since = M.last_repeat = t;
        if (!dir)
            return;
    } else if (!dir || t - M.held_since < 0.35 || t - M.last_repeat < 0.07) {
        dir = 0;
    } else {
        M.last_repeat = t;
    }
    if (dir == K_UP)
        move_cursor(-1);
    else if (dir == K_DOWN)
        move_cursor(1);
    else if (M.start && M.on_play)
        ;   /* (left / right: nothing on the PLAY button) */
    else if (dir == K_LEFT)
        change_item(&g_items[M.cursor], -1);
    else if (dir == K_RIGHT)
        change_item(&g_items[M.cursor], 1);
    if ((pressed & K_OK) && !(M.start && M.on_play))
        change_item(&g_items[M.cursor], 1);
}

/* Pad chords with Back: Back + Start opens the menu, Back + RB quick saves.
 * Back and Start also mean something to the game (Start pauses), and people
 * never press two buttons on the same frame, so a lone Back or Start is held
 * back for a moment: if the partner follows, it was a chord and the game never
 * sees either; if not, the game gets it late (held) or as a short tap (let go
 * in time). RB isn't held back (nothing is bound to it by default). */
#define CHORD_S 0.12

static struct {
    WORD prev, pending, tap, swallow;
    int tap_polls;
    double since;
} F;
static volatile LONG g_save_req;

static void chord(unsigned short *buttons, WORD which)
{
    F.swallow = which;   /* keep these from the game until they're let go */
    F.pending = F.tap = 0;
    F.tap_polls = 0;
    *buttons &= (WORD)~which;
}

void menu_filter_buttons(unsigned short *buttons)
{
    const WORD HELD = BTN_BACK | BTN_START, MENU = BTN_BACK | BTN_START, SAVE = BTN_BACK | BTN_RB;
    const WORD CHEAT = BTN_BACK | BTN_LB;   /* the cheat menu (only with the Cheat menu setting on) */
    WORD cur, newly;
    if (!M.ready)
        return;
    cur = (WORD)(*buttons & (HELD | BTN_RB | BTN_LB));
    newly = (WORD)(cur & HELD & ~F.prev);
    F.prev = (WORD)(cur & HELD);
    if (F.swallow) {
        WORD sw = F.swallow;
        if (!(cur & sw))
            F.swallow = 0;
        *buttons &= (WORD)~sw;
        return;
    }
    if ((cur & MENU) == MENU) {   /* menu_frame sees it too and opens / closes the menu */
        chord(buttons, MENU);
        return;
    }
    if ((cur & CHEAT) == CHEAT && !(cur & BTN_START) && cheats_enabled() && cheats_in_game()) {   /* menu_frame sees it too */
        chord(buttons, CHEAT);
        return;
    }
    if ((cur & SAVE) == SAVE) {
        chord(buttons, SAVE);
        if (!M.open)
            InterlockedExchange(&g_save_req, 1);
        return;
    }
    if (F.pending) {
        if (cur & F.pending) {
            if (now_s() - F.since < CHORD_S)
                *buttons &= (WORD)~F.pending;   /* still waiting for a partner */
            else
                F.pending = 0;                  /* a plain hold: pass it on */
        } else {
            F.tap = F.pending;                  /* let go in time: replay it as a tap */
            F.tap_polls = 2;
            F.pending = 0;
        }
    } else if (newly) {
        F.pending = newly;
        F.since = now_s();
        *buttons &= (WORD)~newly;
    }
    if (F.tap_polls > 0) {
        *buttons |= F.tap;
        F.tap_polls--;
    }
}

int menu_take_quicksave(void)
{
    return InterlockedExchange(&g_save_req, 0) != 0;
}

int menu_blocks_input(void)
{
    return M.open || M.block || CH.open || CH.warn || CF.open;
}

/* every value from mml.ini */
static void load_values(const char *ini, const char *game_dir)
{
    char s[MAX_PATH], full[MAX_PATH], dir[MAX_PATH];
    int i;
    QueryPerformanceFrequency(&M.qpf);
    strcpy_s(M.ini, sizeof M.ini, ini);
    strcpy_s(M.game_dir, sizeof M.game_dir, game_dir);
    pad_prompts_load(ini);
    cheats_load(ini);   /* (the Cheat menu setting reads and writes this ini) */
    touch_load(ini);   /* (Android: the touch controls, from the start menu on) */
    M.fps = GetPrivateProfileIntA("video", "interp", 1, ini);
    if (M.fps < 0 || M.fps > 2)
        M.fps = 1;
    M.vsync = GetPrivateProfileIntA("video", "vsync", 0, ini) != 0;
    M.showfps = GetPrivateProfileIntA("video", "show_fps", 0, ini) != 0;
    M.res = GetPrivateProfileIntA("video", "render_scale", 0, ini);
    if (M.res < 0 || M.res > 4)
        M.res = 0;
    M.down = GetPrivateProfileIntA("video", "output_lines", 0, ini);
    M.down = M.down == 480 ? 1 : M.down == 240 ? 2 : 0;
    M.msaa = GetPrivateProfileIntA("video", "msaa", 1, ini);
    if (M.msaa != 4 && M.msaa != 8)
        M.msaa = 1;
    M.shader_game_res = GetPrivateProfileIntA("video", "shader_scale", 1, ini) != 0;
    M.nearest = GetPrivateProfileIntA("video", "nearest_upscale", 0, ini) != 0;
    M.texf = GetPrivateProfileIntA("video", "nearest_textures", 0, ini) ? TEXF_NEAREST
           : GetPrivateProfileIntA("video", "anisotropy", 16, ini) > 1 ? TEXF_ANISO : TEXF_BILINEAR;
    GetPrivateProfileStringA("video", "fog", "original", s, sizeof s, ini);
    M.fog = _stricmp(s, "off") == 0 ? FOG_OFF : _stricmp(s, "light") == 0 ? FOG_LIGHT : FOG_ORIGINAL;
    GetPrivateProfileStringA("video", "lod", "full", s, sizeof s, ini);
    M.lod_full = _stricmp(s, "original") != 0;
    GetPrivateProfileStringA("video", "hud_scale", "1", s, sizeof s, ini);
    M.hud_scale = nearest_index(HUD_SCALES, 5, (int)(atof(s) * 100.0 + 0.5));
    M.touch_op = nearest_index(TOUCH_OPACITIES, NTOUCH_OP, GetPrivateProfileIntA("controls", "touch_opacity", 40, ini));
    M.music_vol = nearest_index(MUSIC_VOLS, NMUSIC_VOL, GetPrivateProfileIntA("general", "music_volume", 100, ini));
    M.sound_vol = nearest_index(VOLS, NVOL, GetPrivateProfileIntA("general", "sound_volume", 100, ini));
    M.voice_vol = nearest_index(VOLS, NVOL, GetPrivateProfileIntA("general", "voice_volume", 100, ini));
    M.hdtex = GetPrivateProfileIntA("textures", "replace", 1, ini) != 0;
    M.cam_speed = nearest_index(SPEEDS, 6, GetPrivateProfileIntA("controls", "camera_speed_x", 100, ini));
    M.inv_x = GetPrivateProfileIntA("controls", "invert_x", 0, ini) != 0;
    M.inv_y = GetPrivateProfileIntA("controls", "invert_y", 0, ini) != 0;
    M.mouse = GetPrivateProfileIntA("controls", "mouse_keyboard", 1, ini)
                  ? nearest_index(MOUSE + 1, 5, GetPrivateProfileIntA("controls", "mouse_speed", 100, ini)) + 1 : 0;
    GetPrivateProfileStringA("controls", "reticle_color", "FFD840", s, sizeof s, ini);
    {
        const char *h = s[0] == '#' ? s + 1 : s;
        char *end;
        unsigned rgb = (unsigned)strtoul(h, &end, 16) & 0xFFFFFF;
        M.reticle = 0;
        M.reticle_rgb = 0;
        for (i = 0; i < NRETICLES; i++)
            if (RETICLES[i].rgb == rgb)
                break;
        if (i < NRETICLES)
            M.reticle = i;
        else if (end != h && rgb) {   /* (a colour of its own: from the old Windows launcher, or set by hand) */
            M.reticle = NRETICLES;
            M.reticle_rgb = rgb;
        }
    }
    GetPrivateProfileStringA("controls", "aim", "character", s, sizeof s, ini);
    M.aim_camera = _stricmp(s, "camera") == 0;
    GetPrivateProfileStringA("controls", "crosshair", "1", s, sizeof s, ini);
    M.crosshair = _stricmp(s, "always") == 0 ? 2 : atoi(s) != 0;
    GetPrivateProfileStringA("controls", "aim_button", "lockon", s, sizeof s, ini);
    M.aim_free = _stricmp(s, "free") == 0;
    M.walk_shoot = GetPrivateProfileIntA("controls", "walk_shoot", 1, ini) != 0;
    GetPrivateProfileStringA("controls", "backpedal", "walk", s, sizeof s, ini);
    M.backjog = _stricmp(s, "jog") == 0;
    M.assist = GetPrivateProfileIntA("controls", "aim_assist", 0, ini) != 0;
    M.homing = homing_read(ini);
    M.shcam = GetPrivateProfileIntA("controls", "camera_shoulder", 0, ini) != 0;
    M.anim_blend = GetPrivateProfileIntA("video", "anim_blend", 1, ini) != 0;
    M.camfade = GetPrivateProfileIntA("controls", "camera_fade", 1, ini) != 0;
    GetPrivateProfileStringA("controls", "lockon_camera", "classic", s, sizeof s, ini);
    M.lock_shoulder = _stricmp(s, "shoulder") == 0;
    M.aim_sens = nearest_index(AIMSENS, 4, GetPrivateProfileIntA("controls", "aim_sensitivity", 60, ini));
    M.trans = nearest_index(TRANS, 4, GetPrivateProfileIntA("general", "transition_speed", 1, ini));
    /* presets */
    if (!M.presets && (M.presets = (char **)calloc(MAX_PRESETS, sizeof *M.presets)) != NULL) {   /* (once) */
        _snprintf_s(dir, sizeof dir, _TRUNCATE, "%s\\Modernization\\shaders", game_dir);
        scan_presets(dir, 0);
        qsort(M.presets, (size_t)M.npresets, sizeof *M.presets, by_name);
    }
    GetPrivateProfileStringA("video", "shader", "", s, sizeof s, ini);
    full_path(s, full, sizeof full);
    M.shader = -1;
    M.shader_custom[0] = 0;
    for (i = 0; full[0] && i < M.npresets; i++)
        if (_stricmp(M.presets[i], full) == 0)
            M.shader = i;
    if (full[0] && M.shader < 0)
        strcpy_s(M.shader_custom, sizeof M.shader_custom, full);
    for (i = 0; i < NITEMS && i < MAX_ITEMS; i++)
        if (g_items[i].kind == IT_CHOICE)
            M.chv[i] = choice_read(&g_items[i]);
    {
        pad_t p;
        M.pad_ui = input_sdl_snapshot(&p);
    }
}

static void add_draw_once(void)
{
    static int added;
    if (!added++)
        gfx_ui_add_draw(draw, NULL);
}

void menu_install(const char *ini, const char *game_dir)
{
    load_values(ini, game_dir);
    set_page(0);
    add_draw_once();
    M.ready = 1;
    log_printf("menu: F1 or Back + Start (%d shader presets found)", M.npresets);
}

/* ---- the start menu ---- */

/* behind the start menu's panel: the project's colours, a slow sweep of light, the title */
static void draw_start_backdrop(float w, float h, float u, double t, int with_title)
{
    float band = u * 2.6f, ty, tw, sweep;
    const char *title = "MEGA MAN LEGENDS", *sub = "MODERNIZATION PROJECT";
    gfx_ui_vgrad(0, 0, w, h, ui_col(0xFF0E2452), ui_col(0xFF040A18));
    sweep = (float)fmod(t * 0.07, 1.0);
    ui_slant(-w * 0.3f + sweep * w * 1.6f, 0, w * 0.18f, h, h * 0.35f, 0x00FFFFFF, 0x0CFFFFFF);
    {   /* hazard stripes along the bottom */
        float sh = u * 0.35f, step = sh * 1.6f, sx;
        for (sx = -sh; sx < w; sx += step)
            ui_slant(sx, h - sh, step * 0.5f, sh, sh, 0x50FFD23A, 0x50FFA81C);
    }
    if (!with_title)
        return;
    tw = gfx_ui_font_width(UI_FONT_DISPLAY, title, 1.15f);
    ty = u * 0.7f;
    ui_slant((w - tw) / 2 - u * 1.2f, ty - u * 0.1f, tw + u * 2.4f, band, band * 0.4f, COL_BLUE, COL_BLUE_DARK);
    gfx_ui_rect((w - tw) / 2 - u * 1.2f, ty + band - u * 0.2f, tw + u * 1.6f, u * 0.1f, ui_col(COL_YELLOW));
    ui_text_outlined(UI_FONT_DISPLAY, (w - tw) / 2, ty + (band - gfx_ui_font_line(UI_FONT_DISPLAY, 1.15f)) / 2 - u * 0.1f,
                     title, 0xFFFFFFFF, 0xFF9EE2FF, 1.15f, u * 0.08f, 0xFF061226);
    tw = gfx_ui_font_width(UI_FONT_DISPLAY, sub, 0.5f);
    gfx_ui_font_text(UI_FONT_DISPLAY, (w - tw) / 2, ty + band + u * 0.15f, sub, ui_col(0xFF8FD3FF),
                     ui_col(0xFF8FD3FF), 0.5f);
}

int menu_start(const char *ini, const char *game_dir)
{
    mml_ini_migrate(ini);
    controls_load_buttons(ini);   /* (older button settings are updated here: the BUTTONS page shows the new ones) */
    g_items = g_start_items;
    NITEMS = (int)(sizeof g_start_items / sizeof g_start_items[0]);
    PAGES = START_PAGES;
    NPAGES = PG_DEV;   /* (without the DEVELOPER page: held Y opens it) */
    M.start = 1;
    load_values(ini, game_dir);
    {
        char jp[MAX_PATH], music[MAX_PATH];
        gamefiles_dir(game_dir, 1, jp, sizeof jp);
        M.gf_ready[0] = gamefiles_version_ready(game_dir, 0);
        M.gf_ready[1] = gamefiles_can_import() && gamefiles_version_ready(game_dir, 1);
        M.welcome = gamefiles_can_import() && !M.gf_ready[0] && !M.gf_ready[1];
        M.welcome_sel = 0;
        M.welcome_img = 0;
        M.onboard_next = !GetPrivateProfileIntA("controls", "combat_style_seen", 0, ini);
        M.onboard = M.onboard_next && !M.welcome;
        M.onboard_sel = style_index() >= 0 ? style_index() : 1;   /* (Adventure when the settings match none) */
        M.edition = gamefiles_edition(game_dir);
        {
            char p[MAX_PATH];
            _snprintf_s(p, sizeof p, _TRUNCATE, "%s\\Modernization\\subtitles_en.txt", game_dir);
            M.subs_there = GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES;
            M.subs_on = GetPrivateProfileIntA("general", "subtitles", 1, ini) != 0;
            M.voices_built = voice_built(game_dir);
            GetPrivateProfileStringA("general", "voices", "english", p, sizeof p, ini);
            M.voices_jp = _stricmp(p, "japanese") == 0;
            M.ps1_built = ps1music_built(game_dir);
            GetPrivateProfileStringA("general", "music", "original", p, sizeof p, ini);
            M.ps1_on = _stricmp(p, "playstation") == 0;
            music_mod_look();
        }
        if (update_can() && GetPrivateProfileIntA("general", "check_updates", 1, ini)) {   /* (Check on start) */
            M.up_started = 1;
            update_check_begin();
        }
        set_page(gamefiles_can_import() && !M.gf_ready[M.edition] ? PAGE_FILES : 0);
        {   /* [general] menu_once: the game asked for this menu (hints.c); 2: for its update */
            int once = GetPrivateProfileIntA("general", "menu_once", 0, ini), row;
            if (once)
                WritePrivateProfileStringA("general", "menu_once", NULL, ini);
            if (once == 2 && !M.welcome && (row = start_row(IT_UP_ACTION)) >= 0)
                M.cursor = row;
        }
        add_draw_once();
        M.ready = M.open = 1;
        M.shown = 1;
        log_printf("menu: the start menu (US version %s, Japanese version %s; the %s one plays)",
                   M.gf_ready[0] ? "there" : "not there", M.gf_ready[1] ? "there" : "not there",
                   M.edition ? "Japanese" : "US");
        gamefiles_dir(game_dir, M.edition, music, sizeof music);   /* (its BGM folder) */
        menu_music_start(game_dir, music, ini);
    }
    while (!M.play) {
        if (!plat_pump() || M.quit) {
            menu_music_stop();
            log_printf("menu: closed from the start menu");
            return 0;
        }
        menu_frame();
        menu_music_frame(1.0f);
        gfx_clear(NULL, 1, 0xFF000000u, 1, 1.0f);
        gfx_present();
    }
    {   /* the music fades and the menu slides away (half a second) */
        double t0 = now_s(), f;
        M.open = 0;
        while ((f = (now_s() - t0) / 0.5) < 1.0) {
            plat_pump();
            menu_music_frame((float)(1.0 - f));
            gfx_clear(NULL, 1, 0xFF000000u, 1, 1.0f);
            gfx_present();
        }
        menu_music_stop();
    }
    /* the game's own menu from here (menu_install) */
    M.start = M.play = M.open = M.ready = 0;
    M.shown = 0;
    M.block = 1;   /* (the Start that started the game doesn't reach it) */
    g_items = g_game_items;
    NITEMS = (int)(sizeof g_game_items / sizeof g_game_items[0]);
    PAGES = GAME_PAGES;
    NPAGES = (int)(sizeof GAME_PAGES / sizeof GAME_PAGES[0]);
    log_printf("menu: play");
    return 1;
}
