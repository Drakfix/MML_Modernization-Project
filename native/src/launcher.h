#pragma once
/* RecompLauncher support (https://github.com/elripalda/RecompLauncher). When it starts the game it
 * sets RECOMPLAUNCHER=1 (on Android an intent extra of the same name) and, on Windows and Linux,
 * RECOMPLAUNCHER_DATA: the one folder everything the game makes goes into. Without them the app
 * behaves exactly as before. */

/* the launcher started this app: its own updater stays off, the launcher updates the app */
int launcher_active(void);
/* Windows, Linux: the launcher's data folder (the game folder: imported game, mml.ini, saves, log),
   or NULL when it didn't give one */
const char *launcher_data(void);

#ifndef __ANDROID__
/* adds the keys of the default mml.ini that the launcher's own mml.ini lacks */
void launcher_merge_ini(const char *root);
#endif

#if defined(MML_RUNNER) && defined(_WIN32)
/* a shortcut that started the program without the launcher: if a recompdata folder the launcher's setup
   step made is beside the program, the launcher's variables are set (call before anything asks) */
void launcher_adopt_shortcut(void);
#endif

#if defined(MML_RUNNER) && !defined(__ANDROID__)
/* --prepare, the launcher's windowless setup step ("progress 0.4 Text" lines on stdout, 0 when it
   worked): the player's game folder (game, NULL: none given, use what an earlier run kept) imported
   into root and patched, the defaults in place */
int launcher_prepare(const char *root, const char *game);
#endif
