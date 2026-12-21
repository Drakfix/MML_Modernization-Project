/* RecompLauncher support (launcher.h): who started us, where its data folder is, and the windowless
 * setup step it runs before Play (--prepare). The step reuses the start menu's importer
 * (gamefiles.h): the same copy rules, the same exe patch. */
#include <windows.h>   /* (native/compat off Windows) */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __ANDROID__
#include <jni.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_system.h>
#elif !defined(_WIN32)
#include <unistd.h>
#endif

#include "gamefiles.h"
#include "isofs.h"
#include "launcher.h"
#include "log.h"

#ifdef __ANDROID__
/* MmlActivity.underLauncher(): the intent that started the app carried RECOMPLAUNCHER=1 */
int launcher_active(void)
{
    static int known = -1;
    JNIEnv *env;
    jobject a;
    jclass c;
    jmethodID m;
    if (known >= 0)
        return known;
    known = 0;
    env = (JNIEnv *)SDL_GetAndroidJNIEnv();
    a = env ? (jobject)SDL_GetAndroidActivity() : NULL;
    if (!a)
        return 0;   /* (asked again until the activity is there) */
    c = (*env)->GetObjectClass(env, a);
    m = (*env)->GetStaticMethodID(env, c, "underLauncher", "()Z");
    if (m)
        known = (*env)->CallStaticBooleanMethod(env, c, m) ? 1 : 0;
    if ((*env)->ExceptionCheck(env))
        (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, c);
    (*env)->DeleteLocalRef(env, a);
    return known;
}

const char *launcher_data(void)
{
    return NULL;
}
#else
int launcher_active(void)
{
    char v[8];
    DWORD n = GetEnvironmentVariableA("RECOMPLAUNCHER", v, sizeof v);
    return n == 1 && v[0] == '1';
}

const char *launcher_data(void)
{
    static char data[MAX_PATH];
    DWORD n;
    if (data[0])
        return data;
    n = GetEnvironmentVariableA("RECOMPLAUNCHER_DATA", data, sizeof data);
    if (!launcher_active() || n == 0 || n >= sizeof data) {
        data[0] = 0;
        return NULL;
    }
    while (n > 3 && (data[n - 1] == '\\' || data[n - 1] == '/'))   /* (no trailing slash) */
        data[--n] = 0;
    return data;
}
#endif

#ifndef __ANDROID__
/* The launcher writes its settings into mml.ini before this app has put its own in place, so the file
   may hold only those. Every key of the default mml.ini that the file doesn't have is added (the
   player's values stay). The start menu stays on by default: it holds the settings the launcher
   doesn't list. */
void launcher_merge_ini(const char *root)
{
    char tmpdir[MAX_PATH], tmp[MAX_PATH], ini[MAX_PATH], line[1024], sec[64] = "";
    FILE *f = NULL;
    int added = 0;
    _snprintf_s(ini, sizeof ini, _TRUNCATE, "%s\\mml.ini", root);
    if (GetFileAttributesA(ini) == INVALID_FILE_ATTRIBUTES)
        return;   /* (none: gamefiles_defaults puts the whole file there) */
    _snprintf_s(tmpdir, sizeof tmpdir, _TRUNCATE, "%s\\Modernization", root);
    CreateDirectoryA(tmpdir, NULL);
    _snprintf_s(tmpdir, sizeof tmpdir, _TRUNCATE, "%s\\Modernization\\defaults", root);
    CreateDirectoryA(tmpdir, NULL);
    if (!gamefiles_bundled_file("mml.ini", tmpdir))
        return;
    _snprintf_s(tmp, sizeof tmp, _TRUNCATE, "%s\\mml.ini", tmpdir);
    if (fopen_s(&f, tmp, "rb") == 0 && f) {
        while (fgets(line, sizeof line, f)) {
            char *p = line, *eq, *end;
            while (*p == ' ' || *p == '\t')
                p++;
            if (*p == ';' || *p == '#' || *p == '\r' || *p == '\n' || !*p)
                continue;
            if (*p == '[') {
                end = strchr(p, ']');
                if (end && (size_t)(end - p) < sizeof sec) {
                    *end = 0;
                    strcpy_s(sec, sizeof sec, p + 1);
                }
                continue;
            }
            eq = strchr(p, '=');
            if (!eq || !sec[0])
                continue;
            *eq++ = 0;
            for (end = eq + strlen(eq); end > eq && (end[-1] == '\r' || end[-1] == '\n' || end[-1] == ' '); )
                *--end = 0;
            for (end = p + strlen(p); end > p && (end[-1] == ' ' || end[-1] == '\t'); )
                *--end = 0;
            {
                char got[8];
                GetPrivateProfileStringA(sec, p, "\x01", got, sizeof got, ini);
                if (got[0] == '\x01' && !got[1]) {
                    WritePrivateProfileStringA(sec, p, eq, ini);
                    added++;
                }
            }
        }
        fclose(f);
    }
    DeleteFileA(tmp);
    if (added)
        log_printf("launcher: %d settings of the default mml.ini were missing and are added", added);
}
#endif

#if defined(MML_RUNNER) && defined(_WIN32)
/* RecompLauncher's desktop shortcut starts the program itself, "straight to the game", without the
   variables it sets when it plays the game. This app's folder then holds a recompdata folder the
   setup step made: that is the launcher's data (settings, the patched game, saves), so the variables
   are set here as the launcher would. Without this the shortcut found no game and an mml.ini of its
   own, and started the whole setup again. */
void launcher_adopt_shortcut(void)
{
    char exe[MAX_PATH], data[MAX_PATH], marker[MAX_PATH], v[8], *slash;
    if (GetEnvironmentVariableA("RECOMPLAUNCHER", v, sizeof v))
        return;   /* (the launcher itself started this) */
    if (!GetModuleFileNameA(NULL, exe, sizeof exe))
        return;
    slash = strrchr(exe, '\\');
    if (!slash)
        return;
    *slash = 0;
    _snprintf_s(data, sizeof data, _TRUNCATE, "%s\\recompdata", exe);
    _snprintf_s(marker, sizeof marker, _TRUNCATE, "%s\\Modernization\\recomplauncher-prepared.txt", data);
    if (GetFileAttributesA(marker) == INVALID_FILE_ATTRIBUTES)
        return;   /* (not set up by the launcher: Setup's install, or an unzipped release) */
    SetEnvironmentVariableA("RECOMPLAUNCHER", "1");
    SetEnvironmentVariableA("RECOMPLAUNCHER_DATA", data);   /* (the logs below then name the data folder) */
}
#endif

#if defined(MML_RUNNER) && !defined(__ANDROID__)
#define MARKER "Modernization\\recomplauncher-prepared.txt"

/* a line for the launcher (stdout, UTF-8: ours are ASCII) and for prepare.log */
static void say(const char *fmt, ...)
{
    char line[600];
    va_list ap;
    size_t n;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line - 2, fmt, ap);
    va_end(ap);
    log_printf("%s", line);
    n = strlen(line);
    line[n++] = '\n';
    line[n] = 0;
#ifdef _WIN32
    {   /* (a GUI program: stdout is the pipe the launcher gave it, if any) */
        HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
        DWORD w;
        if (out && out != INVALID_HANDLE_VALUE)
            WriteFile(out, line, (DWORD)n, &w, NULL);
    }
#else
    fputs(line, stdout);
    fflush(stdout);
#endif
}

static void progress(float f, const char *text)
{
    say("progress %.2f %s", f, text);
}

static int exists_in(const char *dir, const char *name)
{
    char p[MAX_PATH];
    _snprintf_s(p, sizeof p, _TRUNCATE, "%s\\%s", dir, name);
    return GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES;
}

/* which game a folder holds: 0 Mega Man Legends (US), 1 Rockman DASH (Japanese), -1 neither */
static int edition_of(const char *dir)
{
    DWORD at = GetFileAttributesA(dir);
    if (at != INVALID_FILE_ATTRIBUTES && !(at & FILE_ATTRIBUTE_DIRECTORY))   /* a disc image of the game's CD */
        return iso_edition(dir);
    if (exists_in(dir, "MEGAMAN.EXE"))
        return 0;
    if (exists_in(dir, "ROCKMAN.EXE"))
        return 1;
    return -1;
}

static void make_dir(const char *root, const char *sub)
{
    char p[MAX_PATH];
    _snprintf_s(p, sizeof p, _TRUNCATE, "%s\\%s", root, sub);
    CreateDirectoryA(p, NULL);
}

static void write_text(const char *root, const char *name, const char *text)
{
    char p[MAX_PATH];
    FILE *f = NULL;
    _snprintf_s(p, sizeof p, _TRUNCATE, "%s\\%s", root, name);
    if (fopen_s(&f, p, "wb") == 0 && f) {
        fputs(text, f);
        fclose(f);
    }
}

/* what an earlier run left: the patch it made (gamefiles_patch_id) and the game folder it came from */
static void read_marker(const char *root, char *patch, size_t pn, char *copy, size_t cn)
{
    char p[MAX_PATH], text[1400], *l, *e;
    FILE *f = NULL;
    size_t n = 0;
    patch[0] = copy[0] = 0;
    _snprintf_s(p, sizeof p, _TRUNCATE, "%s\\%s", root, MARKER);
    if (fopen_s(&f, p, "rb") != 0 || !f)
        return;
    n = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[n] = 0;
    for (l = text; *l; l = e) {
        e = strchr(l, '\n');
        if (e)
            *e++ = 0;
        else
            e = l + strlen(l);
        if (l[0] && l[strlen(l) - 1] == '\r')
            l[strlen(l) - 1] = 0;
        if (strncmp(l, "patch=", 6) == 0)
            strcpy_s(patch, pn, l + 6);
        else if (strncmp(l, "copy=", 5) == 0)
            strcpy_s(copy, cn, l + 5);
    }
}

/* the game's folder was wrong, not the PC: the launcher asks for it again with this line */
static int wrong_game(const char *why)
{
    say("wrong-input game %s", why);
    return 1;
}

int launcher_prepare(const char *root, const char *game)
{
    char patch[700], old_patch[700], old_copy[MAX_PATH], dest[MAX_PATH], msg[300], ini[MAX_PATH], text[2 * MAX_PATH + 800];
    int had_ini, ed = -1, ready = 0, k, last_pct = -1;
    float p;
    DWORD last;
    CreateDirectoryA(root, NULL);   /* (the launcher makes it; a run by hand may not have) */
    make_dir(root, "Modernization");
    {
        char log[MAX_PATH];
        _snprintf_s(log, sizeof log, _TRUNCATE, "%s\\Modernization\\prepare.log", root);
        log_open_file(log);
    }
    log_printf("prepare: %s into %s", game ? game : "(no game folder given)", root);
    _snprintf_s(ini, sizeof ini, _TRUNCATE, "%s\\mml.ini", root);
    strcpy_s(patch, sizeof patch, gamefiles_patch_id());
    read_marker(root, old_patch, sizeof old_patch, old_copy, sizeof old_copy);
    /* the folder Windows' start menu treats as the app's own: its program is the patched copy */
#ifdef _WIN32
    write_text(root, GAMEFILES_APP_MARKER,
               "This folder holds the Mega Man Legends Modernization Project's data for RecompLauncher.\n"
               "The game you picked is copied here and patched here. Leave this file.\n");
#endif
    /* every new release runs this step again: built for this patch from this copy: nothing to do */
    if (strcmp(old_patch, patch) == 0 && patch[0] && (!game || strcmp(old_copy, game) == 0) &&
        (gamefiles_version_ready(root, 0) || gamefiles_version_ready(root, 1))) {
        gamefiles_defaults(root);
        launcher_merge_ini(root);
        progress(1.0f, "Already built");
        return 0;
    }
    {   /* (a run that stops half way must not look finished) */
        char m[MAX_PATH];
        _snprintf_s(m, sizeof m, _TRUNCATE, "%s\\%s", root, MARKER);
        DeleteFileA(m);
    }
    progress(0.0f, "Looking at your game folder");
    if (!exists_in(root, "CAPCOM.AVI"))
        gamefiles_bundled_file("CAPCOM.AVI", root);   /* (our intro; the import keeps it) */
    if (game) {
        ed = edition_of(game);
        if (ed < 0) {
            DWORD at = GetFileAttributesA(game);
            if (at != INVALID_FILE_ATTRIBUTES && !(at & FILE_ATTRIBUTE_DIRECTORY))
                return wrong_game("That file isn't a disc image of Mega Man Legends or Rockman DASH. Choose the "
                                  ".iso (or the .cue of a .bin) of your game's CD, or the folder it is installed in.");
            return wrong_game("That folder has no MEGAMAN.EXE or ROCKMAN.EXE. Choose the folder your game is "
                              "installed in (the one with the DAT, BGM and SPH folders), or a disc image of its CD.");
        }
        gamefiles_dir(root, ed, dest, sizeof dest);
        gamefiles_import_from(game, dest, ed);
        last = GetTickCount();
        for (;;) {
            int st = gamefiles_import_poll(msg, sizeof msg, &p);
            if (st == IMPORT_DONE)
                break;
            if (st == IMPORT_FAILED || st == IMPORT_CANCELLED) {
                if (strncmp(msg, "That", 4) == 0)
                    return wrong_game(msg);
                say("%s", msg);
                return 1;
            }
            if (st == IMPORT_COPYING && (int)(p * 100) != last_pct) {   /* (a line per percent) */
                last_pct = (int)(p * 100);
                progress(0.05f + 0.85f * p, msg);
                last = GetTickCount();
            } else if (GetTickCount() - last > 15000) {   /* (a line now and then: silence looks like a hang) */
                progress(0.05f, msg);
                last = GetTickCount();
            }
            Sleep(250);
        }
    }
    for (k = 0; k < 2; k++) {   /* the games there: patched (the exe in the folder is the player's own) */
        gamefiles_dir(root, k, dest, sizeof dest);
        if (!exists_in(dest, k ? "ROCKMAN.EXE" : "MEGAMAN.EXE"))
            continue;
        progress(0.92f, k ? "Patching Rockman DASH" : "Patching Mega Man Legends");
        if (!gamefiles_finish(dest, msg, sizeof msg)) {
            if (game)
                return wrong_game(msg);
            say("%s", msg);
            return 1;
        }
        ready++;
    }
    if (!ready) {
        say("There is no game here yet. Pick your Mega Man Legends folder (with MEGAMAN.EXE) in the launcher.");
        return 1;
    }
    had_ini = exists_in(root, "mml.ini");
    gamefiles_defaults(root);
    launcher_merge_ini(root);
    (void)had_ini;
    if (game && (strcmp(old_copy, game) != 0))   /* (a new copy: its game is the one to play) */
        WritePrivateProfileStringA("general", "edition", ed == 1 ? "japanese" : "us", ini);
    _snprintf_s(text, sizeof text, _TRUNCATE, "patch=%s\ncopy=%s\n", patch, game ? game : old_copy);
    write_text(root, MARKER, text);
    progress(1.0f, "Ready");
    return 0;
}
#endif
