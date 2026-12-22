/* KERNEL32 shims: files on the C library (the same code serves the portable runtime) and memory.
 * The game reaches files through its C runtime (open/read/lseek/close over CreateFileA,
 * ReadFile, SetFilePointer, CloseHandle), so the Windows semantics it relies on are the ones
 * kept here: creation dispositions, the last-error codes the runtime turns into errno, a read
 * at the end giving 0 bytes. Handles we didn't make (events, standard handles, files the
 * game's own startup opened as machine code) go to Windows. */
#define _CRT_SECURE_NO_WARNINGS     /* fopen / stat: the portable runtime uses these as they are */
#define _CRT_NONSTDC_NO_WARNINGS
#include <windows.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "datafix.h"
#include "log.h"
#include "names.h"
#include "wavfile.h"
#include "recomp_rt.h"
#include "shim.h"
#include "soundpack.h"

#define MAX_FILES  64
#define HANDLE_BASE 0x7F000000u   /* far above any kernel handle value */
static FILE *g_files[MAX_FILES];
static int g_log;

/* files served from memory: a stage file we changed (datafix.c, names.c), read-only */
typedef struct {
    uint8_t *data;
    size_t size, pos;
} mem_file;
static mem_file g_mem[MAX_FILES];

static mem_file *mem_of(uint32_t h)
{
    uint32_t i = (h - HANDLE_BASE) / 4;
    if (h < HANDLE_BASE || (h & 3) || i >= MAX_FILES || !g_mem[i].data)
        return NULL;
    return &g_mem[i];
}

#ifdef _WIN32
#define fseek64 _fseeki64
#define ftell64 _ftelli64
#else
#define fseek64 fseeko
#define ftell64 ftello
#endif

static char *g_voices[MAX_FILES];      /* a voice bank (*.WBK) open here: its path */
static uint32_t g_voice_table[MAX_FILES];   /* the length of its table of clips, at the start */

static void note_voices(FILE *f, const char *path, int i)
{
    size_t n = strlen(path);
    free(g_voices[i]);
    g_voices[i] = n > 4 && _stricmp(path + n - 4, ".WBK") == 0 ? _strdup(path) : NULL;
    if (g_voices[i]) {
        uint8_t t[4] = { 0 };
        fseek64(f, 0, SEEK_SET);   /* (patched_file leaves a big file at its end) */
        if (fread(t, 1, 4, f) != 4)
            memset(t, 0, 4);
        memcpy(&g_voice_table[i], t, 4);
        fseek64(f, 0, SEEK_SET);
    }
}

/* a music file (BGM\\MUSICxx.WAV) the game's own reader can't cope with, as most audio programs write them
   (24 bits, float, more chunks: silence, GitHub issue #57): 16-bit PCM with its loop (wavfile.c). 1 = served */
static int tidy_music(FILE *f, const char *path, int i)
{
    const char *n = strrchr(path, '/'), *b = strrchr(path, '\\');
    uint8_t *d, *out = NULL;
    char why[120] = "";
    int64_t size;
    size_t on = 0;
    n = b && (!n || b > n) ? b : n;
    n = n ? n + 1 : path;
    if (_strnicmp(n, "MUSIC", 5) != 0 || strlen(n) != 11 || fseek64(f, 0, SEEK_END) != 0 || (size = ftell64(f)) <= 0 || size > (1 << 30))
        return 0;
    fseek64(f, 0, SEEK_SET);
    d = (uint8_t *)malloc((size_t)size);
    if (d && fread(d, 1, (size_t)size, f) == (size_t)size && !wav_plain(d, (size_t)size)) {
        out = wav_tidy(d, (size_t)size, &on, why, sizeof why);
        log_printf(out ? "bgm: %s made readable for the game (16 bits)" : "bgm: %s can't be played: %s", n, why);
    }
    free(d);
    fseek64(f, 0, SEEK_SET);
    if (!out)
        return 0;
    g_mem[i].data = out;
    g_mem[i].size = on;
    g_mem[i].pos = 0;
    return 1;
}

/* the file just opened for reading, as the game gets it: with our fixes to its data (datafix.c)
   and the Japanese names in its text (names.c). Into memory (1), or nothing to change (0) */
static int patched_file(FILE *f, const char *path, int i)
{
    int64_t size;
    uint8_t *d, *out = NULL;
    size_t got, n = 0;
    int fix = datafix_wants(path);
    if ((!fix && !names_active()) || fseek64(f, 0, SEEK_END) != 0 || (size = ftell64(f)) <= 0 || size > (64 << 20))
        return 0;
    d = (uint8_t *)malloc((size_t)size);
    fseek64(f, 0, SEEK_SET);
    got = d ? fread(d, 1, (size_t)size, f) : 0;
    fseek64(f, 0, SEEK_SET);
    if (got == (size_t)size) {
        int fixed = fix && datafix_file(path, d, (size_t)size);
        out = names_file(path, d, (size_t)size, &n);   /* (NULL when the names are off) */
        if (!out && fixed) {
            out = d;
            n = (size_t)size;
            d = NULL;
        }
    }
    free(d);
    if (!out)
        return 0;
    g_mem[i].data = out;
    g_mem[i].size = n;
    g_mem[i].pos = 0;
    return 1;
}

static void put32(uint32_t guest, uint32_t v)
{
    memcpy(HPTR(guest), &v, 4);
}

static FILE *file_of(uint32_t h)
{
    uint32_t i = (h - HANDLE_BASE) / 4;
    if (h < HANDLE_BASE || (h & 3) || i >= MAX_FILES)
        return NULL;
    return g_files[i];
}

/* the game's path as a host path (Windows: as it is; elsewhere: '/' separators) */
static void host_path(uint32_t guest, char *out, size_t n)
{
    const char *p = (const char *)HPTR(guest);
#ifdef _WIN32
    size_t k;
    for (k = 0; k + 1 < n && p[k]; k++)
        out[k] = p[k];
    out[k] = 0;
#else
    /* the path as the system has it: any letter case, and the version's own folder for its files
       (compat_set_edition_dir) */
    char tmp[MAX_PATH];
    snprintf(tmp, sizeof tmp, "%s", compat_path(p, out, n));
    snprintf(out, n, "%s", tmp);
#endif
}

/* a missing file, or a missing folder on the way to it */
static uint32_t not_found(const char *path)
{
    char dir[MAX_PATH];
    struct stat st;
    char *cut;
    strcpy_s(dir, sizeof dir, path);
    cut = strrchr(dir, '\\');
    if (!cut || strrchr(dir, '/') > cut)
        cut = strrchr(dir, '/');
    if (!cut)
        return ERROR_FILE_NOT_FOUND;
    *cut = 0;
    return stat(dir, &st) == 0 ? ERROR_FILE_NOT_FOUND : ERROR_PATH_NOT_FOUND;
}

static uint32_t error_from_errno(void)
{
    switch (errno) {
    case ENOENT: return ERROR_FILE_NOT_FOUND;
    case EACCES: return ERROR_ACCESS_DENIED;
    case EEXIST: return ERROR_FILE_EXISTS;
    case EMFILE: return ERROR_TOO_MANY_OPEN_FILES;
    default: return ERROR_GEN_FAILURE;
    }
}

/* CreateFileA(path, access, share, security, disposition, flags, template) */
static uint32_t sh_create_file(const uint32_t *a)
{
    char path[MAX_PATH];
    uint32_t access = a[1], disp = a[4];
    int rd = (access & (GENERIC_READ | GENERIC_ALL)) != 0, wr = (access & (GENERIC_WRITE | GENERIC_ALL)) != 0;
    struct stat st;
    int exists, i;
    FILE *f = NULL;
    host_path(a[0], path, sizeof path);
    exists = stat(path, &st) == 0;
    for (i = 0; i < MAX_FILES && (g_files[i] || g_mem[i].data); i++)
        ;
    if (i == MAX_FILES) {
        shim_set_error(ERROR_TOO_MANY_OPEN_FILES);
        return 0xFFFFFFFFu;
    }
    errno = ENOENT;
    switch (disp) {
    case CREATE_NEW:
        if (exists) {
            shim_set_error(ERROR_FILE_EXISTS);
            return 0xFFFFFFFFu;
        }
        f = fopen(path, rd ? "w+b" : "wb");
        break;
    case CREATE_ALWAYS:
    case TRUNCATE_EXISTING:
        if (disp == TRUNCATE_EXISTING && !exists)
            break;
        f = fopen(path, rd ? "w+b" : "wb");
        break;
    case OPEN_ALWAYS:
        f = exists ? fopen(path, wr ? "r+b" : "rb") : fopen(path, "w+b");
        break;
    default:   /* OPEN_EXISTING */
        if (exists)
            f = fopen(path, wr ? "r+b" : "rb");
        break;
    }
    if (g_log)
        log_printf("shims: CreateFileA \"%s\" access %08X disposition %u -> %s", path, access, disp,
                   f ? "open" : "failed");
    if (!f) {
        shim_set_error(errno == ENOENT ? not_found(path) : error_from_errno());
        return 0xFFFFFFFFu;
    }
    if (exists && !wr && disp == OPEN_EXISTING && (tidy_music(f, path, i) || patched_file(f, path, i))) {
        fclose(f);   /* (served from memory: g_mem[i]) */
        shim_set_error(0);
        return HANDLE_BASE + 4u * (uint32_t)i;
    }
    g_files[i] = f;
    note_voices(f, path, i);
    shim_set_error(exists && (disp == OPEN_ALWAYS || disp == CREATE_ALWAYS) ? ERROR_ALREADY_EXISTS : 0);
    return HANDLE_BASE + 4u * (uint32_t)i;
}

/* ReadFile / WriteFile(handle, buffer, count, done, overlapped) */
static uint32_t sh_read_file(const uint32_t *a)
{
    FILE *f = file_of(a[0]);
    mem_file *m = mem_of(a[0]);
    size_t n;
    if (m) {
        n = m->pos < m->size ? m->size - m->pos : 0;
        if (n > a[2])
            n = a[2];
        memcpy(HPTR(a[1]), m->data + m->pos, n);
        m->pos += n;
        if (a[3])
            put32(a[3], (uint32_t)n);
        shim_set_error(0);
        return 1;
    }
    if (!f) {
        DWORD done = 0;
        BOOL ok = ReadFile(HOST_HANDLE(a[0]), HPTR(a[1]), a[2], &done, NULL);
        if (a[3])
            put32(a[3], done);
        shim_set_error(ok ? 0 : GetLastError());
        return (uint32_t)ok;
    }
    {
        int i = (int)((a[0] - HANDLE_BASE) / 4);
        int64_t at = g_voices[i] ? ftell64(f) : -1;
        n = fread(HPTR(a[1]), 1, a[2], f);
        if (at >= 0 && n >= 8 && at + 8 <= (int64_t)g_voice_table[i])   /* where the clip about to play starts and ends */
            soundpack_clip(g_voices[i], (uint32_t)(at / 4), HPTR(a[1]));
    }
    if (a[3])
        put32(a[3], (uint32_t)n);
    if (n < a[2] && ferror(f)) {
        clearerr(f);
        shim_set_error(ERROR_READ_FAULT);
        return 0;
    }
    clearerr(f);
    return 1;
}

static uint32_t sh_write_file(const uint32_t *a)
{
    FILE *f = file_of(a[0]);
    size_t n;
    if (mem_of(a[0])) {   /* (opened for reading only) */
        shim_set_error(ERROR_ACCESS_DENIED);
        return 0;
    }
    if (!f) {
        DWORD done = 0;
        BOOL ok = WriteFile(HOST_HANDLE(a[0]), HPTR(a[1]), a[2], &done, NULL);
        if (a[3])
            put32(a[3], done);
        shim_set_error(ok ? 0 : GetLastError());
        return (uint32_t)ok;
    }
    n = fwrite(HPTR(a[1]), 1, a[2], f);
    if (a[3])
        put32(a[3], (uint32_t)n);
    if (n < a[2]) {
        shim_set_error(ERROR_WRITE_FAULT);
        return 0;
    }
    return 1;
}

/* SetFilePointer(handle, low, high (pointer, may be 0), method): the new position's low half.
   With a high half the distance is the 64-bit hi:lo, and the new high half goes back there;
   without one the distance is a signed 32-bit value and the result must stay below 4 GB. */
static uint32_t sh_set_file_pointer(const uint32_t *a)
{
    FILE *f = file_of(a[0]);
    mem_file *m = mem_of(a[0]);
    int64_t off = (int32_t)a[1], pos;
    int whence = a[3] == FILE_CURRENT ? SEEK_CUR : a[3] == FILE_END ? SEEK_END : SEEK_SET;
    if (m) {
        if (a[2]) {
            uint32_t hi;
            memcpy(&hi, HPTR(a[2]), 4);
            off = (int64_t)(((uint64_t)hi << 32) | a[1]);
        }
        off += whence == SEEK_CUR ? (int64_t)m->pos : whence == SEEK_END ? (int64_t)m->size : 0;
        if (off < 0 || off > 0xFFFFFFFFll) {
            shim_set_error(off < 0 ? ERROR_NEGATIVE_SEEK : ERROR_INVALID_PARAMETER);
            return 0xFFFFFFFFu;
        }
        m->pos = (size_t)off;
        if (a[2])
            put32(a[2], 0);
        shim_set_error(0);
        return (uint32_t)off;
    }
    if (!f) {
        LONG hi = a[2] ? *(LONG *)HPTR(a[2]) : 0;
        DWORD r = SetFilePointer(HOST_HANDLE(a[0]), (LONG)a[1], a[2] ? &hi : NULL, a[3]);
        if (a[2])
            memcpy(HPTR(a[2]), &hi, 4);
        shim_set_error(r == INVALID_SET_FILE_POINTER ? GetLastError() : 0);
        return r;
    }
    if (a[2]) {
        uint32_t hi;
        memcpy(&hi, HPTR(a[2]), 4);
        off = (int64_t)(((uint64_t)hi << 32) | a[1]);
    }
    if (whence == SEEK_CUR)
        off += ftell64(f);
    else if (whence == SEEK_END) {
        int64_t here = ftell64(f), end;
        fseek64(f, 0, SEEK_END);
        end = ftell64(f);
        fseek64(f, here, SEEK_SET);
        off += end;
    }
    if (off < 0 || (!a[2] && off > 0xFFFFFFFFll)) {
        shim_set_error(off < 0 ? ERROR_NEGATIVE_SEEK : ERROR_INVALID_PARAMETER);
        return 0xFFFFFFFFu;
    }
    if (fseek64(f, off, SEEK_SET) != 0 || (pos = ftell64(f)) < 0) {
        shim_set_error(ERROR_NEGATIVE_SEEK);
        return 0xFFFFFFFFu;
    }
    if (a[2])
        put32(a[2], (uint32_t)((uint64_t)pos >> 32));
    shim_set_error(0);
    return (uint32_t)pos;
}

static uint32_t sh_get_file_type(const uint32_t *a)
{
    if (file_of(a[0]) || mem_of(a[0]))
        return FILE_TYPE_DISK;
    return GetFileType(HOST_HANDLE(a[0]));
}

static uint32_t sh_close_handle(const uint32_t *a)
{
    FILE *f = file_of(a[0]);
    mem_file *m = mem_of(a[0]);
    BOOL ok;
    if (shim_event_close(a[0]))
        return 1;
    if (m) {
        free(m->data);
        memset(m, 0, sizeof *m);
        return 1;
    }
    if (f) {
        fclose(f);
        g_files[(a[0] - HANDLE_BASE) / 4] = NULL;
        return 1;
    }
    ok = CloseHandle(HOST_HANDLE(a[0]));
    shim_set_error(ok ? 0 : GetLastError());
    return (uint32_t)ok;
}

static uint32_t sh_flush_file_buffers(const uint32_t *a)
{
    FILE *f = file_of(a[0]);
    if (mem_of(a[0]))
        return 1;
    if (f)
        return fflush(f) == 0;
    return (uint32_t)FlushFileBuffers(HOST_HANDLE(a[0]));
}

static uint32_t sh_delete_file(const uint32_t *a)
{
    char path[MAX_PATH];
    host_path(a[0], path, sizeof path);
    if (remove(path) != 0) {
        shim_set_error(error_from_errno());
        return 0;
    }
    return 1;
}

static uint32_t sh_move_file(const uint32_t *a)
{
    char from[MAX_PATH], to[MAX_PATH];
    host_path(a[0], from, sizeof from);
    host_path(a[1], to, sizeof to);
    if (rename(from, to) != 0) {
        shim_set_error(error_from_errno());
        return 0;
    }
    return 1;
}

static uint32_t sh_get_file_attributes(const uint32_t *a)
{
    char path[MAX_PATH];
    struct stat st;
    host_path(a[0], path, sizeof path);
    if (stat(path, &st) != 0) {
        shim_set_error(error_from_errno());
        return INVALID_FILE_ATTRIBUTES;
    }
    return (st.st_mode & S_IFDIR) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE;
}

/* memory: on 32-bit Windows guest addresses are host addresses, so these hand over to Windows;
   the portable runtime allocates inside its reserved guest block instead (M3 item 4) */
static uint32_t sh_virtual_alloc(const uint32_t *a)
{
#ifdef MML_RUNNER
    uint32_t g = guest_virtual_alloc(a[0], a[1], a[2]);
    shim_set_error(g ? 0 : ERROR_NOT_ENOUGH_MEMORY);
    return g;
#else
    void *p = VirtualAlloc((void *)(uintptr_t)a[0], a[1], a[2], a[3]);
    shim_set_error(p ? 0 : GetLastError());
    return (uint32_t)(uintptr_t)p;
#endif
}

static uint32_t sh_virtual_free(const uint32_t *a)
{
#ifdef MML_RUNNER
    BOOL ok = guest_virtual_free(a[0], a[1], a[2]);
#else
    BOOL ok = VirtualFree((void *)(uintptr_t)a[0], a[1], a[2]);
#endif
    shim_set_error(ok ? 0 : GetLastError());
    return (uint32_t)ok;
}

static uint32_t sh_virtual_query(const uint32_t *a)
{
#ifdef MML_RUNNER
    return guest_virtual_query(a[0], a[1], a[2]);
#else
    return (uint32_t)VirtualQuery((const void *)(uintptr_t)a[0], (MEMORY_BASIC_INFORMATION *)HPTR(a[1]), a[2]);
#endif
}

void shim_kernel32_install(void)
{
    static const struct { const char *name; int nargs; shim_fn fn; } list[] = {
        { "CreateFileA", 7, sh_create_file },
        { "ReadFile", 5, sh_read_file },
        { "WriteFile", 5, sh_write_file },
        { "SetFilePointer", 4, sh_set_file_pointer },
        { "GetFileType", 1, sh_get_file_type },
        { "CloseHandle", 1, sh_close_handle },
        { "FlushFileBuffers", 1, sh_flush_file_buffers },
        { "DeleteFileA", 1, sh_delete_file },
        { "MoveFileA", 2, sh_move_file },
        { "GetFileAttributesA", 1, sh_get_file_attributes },
        { "VirtualAlloc", 4, sh_virtual_alloc },
        { "VirtualFree", 3, sh_virtual_free },
        { "VirtualQuery", 3, sh_virtual_query },
    };
    size_t k;
    for (k = 0; k < sizeof list / sizeof list[0]; k++)
        shim_add("KERNEL32.dll", list[k].name, list[k].nargs, list[k].fn);
}

void shim_kernel32_log(int on)
{
    g_log = on;
}
