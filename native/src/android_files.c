/* gamefiles.h's importer on Android: MmlActivity (Java) shows the system's folder picker and
 * copies the player's game folder into the app's storage on a thread of its own; this polls it.
 * The bundled intro comes out of the app's assets. */
#ifdef __ANDROID__
#include <jni.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_system.h>
#include <windows.h>   /* (native/compat) */

#include "gamefiles.h"
#include "log.h"
#include "ps1music.h"
#include "voice_build.h"

/* MmlActivity's class and a static method of it (NULL if not there) */
static jclass activity_class(JNIEnv *env)
{
    jobject a = (jobject)SDL_GetAndroidActivity();
    jclass c;
    if (!a)
        return NULL;
    c = (*env)->GetObjectClass(env, a);
    (*env)->DeleteLocalRef(env, a);
    return c;
}

static void clear_exception(JNIEnv *env)
{
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionDescribe(env);
        (*env)->ExceptionClear(env);
    }
}

int gamefiles_can_import(void)
{
    return 1;
}

int gamefiles_can_import_image(void)
{
    return 1;
}

/* the app again from the start (the start menu): MmlActivity.restartApp has a small activity in
   a process of its own end this one and start the app anew */
void android_restart(void)
{
    JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
    jclass c = env ? activity_class(env) : NULL;
    jmethodID m = c ? (*env)->GetStaticMethodID(env, c, "restartApp", "()V") : NULL;
    if (m)
        (*env)->CallStaticVoidMethod(env, c, m);
    else
        log_printf("android: no restartApp");
    clear_exception(env);
    if (c)
        (*env)->DeleteLocalRef(env, c);
}

void gamefiles_import_begin(const char *dir, int jp)
{
    JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
    jclass c = env ? activity_class(env) : NULL;
    jmethodID m = c ? (*env)->GetStaticMethodID(env, c, "importGame", "(Ljava/lang/String;Z)V") : NULL;
    char real[MAX_PATH];
    if (m) {
        jstring s = (*env)->NewStringUTF(env, compat_path(dir, real, sizeof real));
        (*env)->CallStaticVoidMethod(env, c, m, s, jp ? JNI_TRUE : JNI_FALSE);
        (*env)->DeleteLocalRef(env, s);
        log_printf("gamefiles: the folder picker (the %s version, into %s)", jp ? "Japanese" : "US", real);
    }
    clear_exception(env);
    if (c)
        (*env)->DeleteLocalRef(env, c);
}

/* the same from a disc image of the game's CD: MmlActivity.importGameImage (IsoImage.java) */
void gamefiles_import_image_begin(const char *dir, int jp)
{
    JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
    jclass c = env ? activity_class(env) : NULL;
    jmethodID m = c ? (*env)->GetStaticMethodID(env, c, "importGameImage", "(Ljava/lang/String;Z)V") : NULL;
    char real[MAX_PATH];
    if (m) {
        jstring s = (*env)->NewStringUTF(env, compat_path(dir, real, sizeof real));
        (*env)->CallStaticVoidMethod(env, c, m, s, jp ? JNI_TRUE : JNI_FALSE);
        (*env)->DeleteLocalRef(env, s);
        log_printf("gamefiles: the disc image picker (the %s version, into %s)", jp ? "Japanese" : "US", real);
    }
    clear_exception(env);
    if (c)
        (*env)->DeleteLocalRef(env, c);
}

int gamefiles_import_poll(char *status, size_t n, float *progress)
{
    JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
    jclass c = env ? activity_class(env) : NULL;
    jmethodID ms = c ? (*env)->GetStaticMethodID(env, c, "importStatus", "()[J") : NULL;
    jmethodID mm = c ? (*env)->GetStaticMethodID(env, c, "importMessage", "()Ljava/lang/String;") : NULL;
    jlongArray arr;
    jlong v[3] = { IMPORT_IDLE, 0, 0 };
    jstring msg;
    *progress = 0;
    if (n)
        status[0] = 0;
    if (!ms || !mm) {
        clear_exception(env);
        if (c)
            (*env)->DeleteLocalRef(env, c);
        return IMPORT_IDLE;
    }
    arr = (jlongArray)(*env)->CallStaticObjectMethod(env, c, ms);
    if (arr) {
        (*env)->GetLongArrayRegion(env, arr, 0, 3, v);
        (*env)->DeleteLocalRef(env, arr);
    }
    msg = (jstring)(*env)->CallStaticObjectMethod(env, c, mm);
    if (msg) {
        const char *s = (*env)->GetStringUTFChars(env, msg, NULL);
        if (s && n) {
            snprintf(status, n, "%s", s);
            (*env)->ReleaseStringUTFChars(env, msg, s);
        }
        (*env)->DeleteLocalRef(env, msg);
    }
    clear_exception(env);
    (*env)->DeleteLocalRef(env, c);
    if (v[2] > 0)
        *progress = (float)((double)v[1] / (double)v[2]);
    return (int)v[0];
}

/* name from the app's assets into dir (sub-folders as in name, '\\' or '/') */
int gamefiles_bundled_file(const char *name, const char *dir)
{
    char real[MAX_PATH], dest[MAX_PATH], asset[MAX_PATH], *p;
    JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
    jclass c = env ? activity_class(env) : NULL;
    jmethodID m = c ? (*env)->GetStaticMethodID(env, c, "extractAsset", "(Ljava/lang/String;Ljava/lang/String;)Z") : NULL;
    int ok = 0;
    snprintf(asset, sizeof asset, "%s", strrchr(name, '\\') ? strrchr(name, '\\') + 1 : name);
    /* (dir exists; the rest of the path may not yet: compat_path keeps it as given) */
    snprintf(dest, sizeof dest, "%s/%s", compat_path(dir, real, sizeof real), name);
    for (p = dest; *p; p++)
        if (*p == '\\')
            *p = '/';
    if (m) {
        jstring a = (*env)->NewStringUTF(env, asset), d = (*env)->NewStringUTF(env, dest);
        ok = (*env)->CallStaticBooleanMethod(env, c, m, a, d) != JNI_FALSE;
        (*env)->DeleteLocalRef(env, a);
        (*env)->DeleteLocalRef(env, d);
    }
    clear_exception(env);
    if (c)
        (*env)->DeleteLocalRef(env, c);
    return ok;
}

/* ---- the extras: the subtitles come from MmlActivity (Java, Subtitles.java), the Japanese
   voices from voice_build.c on a thread of its own ---- */
static int g_task;   /* 0, 1 subtitles, 2 voices, 3 the PlayStation music */
static volatile int g_vstate;
static volatile float g_vprogress;
static char g_vmsg[200], g_us[MAX_PATH], g_jp[MAX_PATH];

void gamefiles_subtitles_begin(const char *dir)
{
    JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
    jclass c = env ? activity_class(env) : NULL;
    jmethodID m = c ? (*env)->GetStaticMethodID(env, c, "downloadSubtitles", "(Ljava/lang/String;)V") : NULL;
    char win[MAX_PATH], real[MAX_PATH];
    if (m) {
        jstring s;
        _snprintf_s(win, sizeof win, _TRUNCATE, "%s\\Modernization", dir);
        s = (*env)->NewStringUTF(env, compat_path(win, real, sizeof real));
        (*env)->CallStaticVoidMethod(env, c, m, s);
        (*env)->DeleteLocalRef(env, s);
        g_task = 1;
        log_printf("gamefiles: downloading the subtitles into %s", real);
    }
    clear_exception(env);
    if (c)
        (*env)->DeleteLocalRef(env, c);
}

static int SDLCALL voices_thread(void *unused)
{
    char msg[200];
    int ok;
    (void)unused;
    ok = voice_build_jp(g_us, g_jp, msg, sizeof msg, &g_vprogress);
    snprintf(g_vmsg, sizeof g_vmsg, "%s", ok ? "Japanese voices built" : msg);
    g_vstate = ok ? TASK_DONE : TASK_FAILED;
    return 0;
}

void gamefiles_voices_begin(const char *us_dir, const char *jp_dir)
{
    SDL_Thread *t;
    snprintf(g_us, sizeof g_us, "%s", us_dir);
    snprintf(g_jp, sizeof g_jp, "%s", jp_dir);
    snprintf(g_vmsg, sizeof g_vmsg, "%s", "Building the Japanese voices from your Japanese version");
    g_vprogress = 0;
    g_vstate = TASK_RUNNING;
    g_task = 2;
    t = SDL_CreateThread(voices_thread, "mml-voices", NULL);
    if (t)
        SDL_DetachThread(t);
    else {
        snprintf(g_vmsg, sizeof g_vmsg, "%s", "Couldn't start the build");
        g_vstate = TASK_FAILED;
    }
}

/* the PlayStation music: MmlActivity shows the system's file picker and hands over the picked image's
   file descriptor (ps1Image: 0 while it is open, then the descriptor, -1 none picked, -2 no picker) */
static int g_ps1_fd;
static int g_ps1_picking;

static int SDLCALL ps1music_thread(void *unused)
{
    char msg[200] = "That file can't be read";
    FILE *f = fdopen(g_ps1_fd, "rb");
    int ok;
    (void)unused;
    ok = f && ps1music_build(g_us, NULL, f, msg, sizeof msg, &g_vprogress);
    snprintf(g_vmsg, sizeof g_vmsg, "%s", ok ? "PlayStation music made" : msg);
    g_vstate = ok ? TASK_DONE : TASK_FAILED;
    return 0;
}

static int call_int(const char *name)
{
    JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
    jclass c = env ? activity_class(env) : NULL;
    jmethodID m = c ? (*env)->GetStaticMethodID(env, c, name, "()I") : NULL;
    int r = m ? (*env)->CallStaticIntMethod(env, c, m) : -2;
    clear_exception(env);
    if (c)
        (*env)->DeleteLocalRef(env, c);
    return r;
}

void gamefiles_ps1music_begin(const char *dir)
{
    snprintf(g_us, sizeof g_us, "%s", dir);
    snprintf(g_vmsg, sizeof g_vmsg, "%s", "Pick the disc image of your PlayStation CD (the .bin; the first track's if there are two)");
    g_vprogress = 0;
    g_vstate = TASK_RUNNING;
    g_task = 3;
    g_ps1_picking = 1;
    call_int("pickPs1Image");
}

static void ps1music_picked(void)
{
    SDL_Thread *t;
    int fd = call_int("ps1Image");
    if (fd == 0)
        return;
    g_ps1_picking = 0;
    if (fd < 0) {
        snprintf(g_vmsg, sizeof g_vmsg, "%s", fd == -1 ? "No disc image picked" : "This device has no file picker");
        g_vstate = TASK_FAILED;
        return;
    }
    g_ps1_fd = fd;
    snprintf(g_vmsg, sizeof g_vmsg, "%s", "Making the music from your PlayStation disc");
    t = SDL_CreateThread(ps1music_thread, "mml-ps1music", NULL);
    if (t)
        SDL_DetachThread(t);
    else {
        snprintf(g_vmsg, sizeof g_vmsg, "%s", "Couldn't start");
        g_vstate = TASK_FAILED;
    }
}

int gamefiles_task_poll(char *status, size_t n, float *progress)
{
    *progress = 0;
    if (n)
        status[0] = 0;
    if (g_task == 3 && g_ps1_picking)
        ps1music_picked();
    if (g_task >= 2) {
        *progress = g_vprogress;
        if (n)
            snprintf(status, n, "%s", g_vmsg);
        return g_vstate;
    }
    if (g_task == 1) {
        JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
        jclass c = env ? activity_class(env) : NULL;
        jmethodID ms = c ? (*env)->GetStaticMethodID(env, c, "subtitlesState", "()I") : NULL;
        jmethodID mm = c ? (*env)->GetStaticMethodID(env, c, "subtitlesMessage", "()Ljava/lang/String;") : NULL;
        int st = TASK_IDLE;
        if (ms && mm) {
            jstring msg;
            st = (*env)->CallStaticIntMethod(env, c, ms);
            msg = (jstring)(*env)->CallStaticObjectMethod(env, c, mm);
            if (msg) {
                const char *s = (*env)->GetStringUTFChars(env, msg, NULL);
                if (s && n) {
                    snprintf(status, n, "%s", s);
                    (*env)->ReleaseStringUTFChars(env, msg, s);
                }
                (*env)->DeleteLocalRef(env, msg);
            }
        }
        clear_exception(env);
        if (c)
            (*env)->DeleteLocalRef(env, c);
        return st;
    }
    return TASK_IDLE;
}

int gamefiles_bundled_intro(const char *dir)
{
    char path[MAX_PATH];
    int ok;
    _snprintf_s(path, sizeof path, _TRUNCATE, "%s\\Modernization\\intro.mpg", dir);
    if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES)
        return 1;
    ok = gamefiles_bundled_file("Modernization\\intro.mpg", dir);
    log_printf("gamefiles: the bundled intro %s", ok ? "put in place" : "isn't in this build");
    return ok;
}
#else
typedef int android_files_unused;   /* elsewhere: gamefiles.c's own (no importer) */
#endif
